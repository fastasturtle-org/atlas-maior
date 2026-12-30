#include "runner/serve.h"

#include <array>
#include <cstdio>
#include <format>
#include <print>

#include "bench/bench.h"
#include "runner/lock.h"
#include "runner/paths.h"
#include "runner/probe.h"
#include "scan/cross.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "util/utf8.h"

namespace maior::runner {
namespace {

Response empty_response(const Context& context) {
  return Response{.runner_version = MAIOR_VERSION, .runner_commit = context.commit};
}

std::expected<cli::Summary, std::string> run_scan(const ScanRequest& request) {
  std::vector<std::string> cross;
  for (const auto& path : request.cross) cross.push_back(path.generic_string());
  const CrossPlan plan = plan_crossings(request.path, cross);
  const ScanOptions options{
      .threads = request.threads, .file_mode = request.files.has_value(), .cross = &plan};
  auto summary = cli::scan_summary(request.path.generic_string(), options, request.files);
  if (!summary) {
    return std::unexpected(std::format("cannot scan {}: {}",
                                       to_utf8_lossy(request.path.generic_string()),
                                       cli::error_message(summary.error())));
  }
  summary->warnings = plan.warnings;
  return std::move(*summary);
}

std::expected<BenchResult, std::string> run_bench(const Context& context,
                                                  const BenchRequest& request, bool access) {
  std::error_code error;
  const auto path = std::filesystem::canonical(request.path, error);
  if (error) {
    return std::unexpected(std::format("cannot use {}: {}",
                                       to_utf8_lossy(request.path.generic_string()),
                                       cli::error_message(error)));
  }
  const bench::Config config{
      .path = path,
      .mode = {.cold = request.cold, .runs = request.runs},
      .only_tool = request.tool,
      .maior = {.program = context.maior_bin,
                .prefix = {"scan"},
                .version = bench::maior_version(context.maior_bin)},
      .threads = request.threads,
      .commit = context.commit,
  };
  auto result = bench::run(config);
  if (!result) return std::unexpected(result.error());
  result->report.runner_access = access;
  if (auto written = write_atomic(context.state_dir, kOutputFile, result->report.render());
      !written) {
    return std::unexpected(written.error());
  }
  return BenchResult{.report_stem = result->stem, .report_file = context.state_dir / kOutputFile};
}

std::expected<os::Child, std::string> start_server(const Context& context,
                                                   const ServeRequest& request) {
  std::vector<std::string> argv{context.maior_bin.string(), "serve", request.path.string(),
                                "--no-open", "--from-runner"};
  if (request.threads) argv.insert(argv.end(), {"--threads", std::to_string(*request.threads)});
  if (request.port) argv.insert(argv.end(), {"--port", std::to_string(*request.port)});
  if (request.public_url) argv.insert(argv.end(), {"--public-url", *request.public_url});
  if (request.no_cache) argv.emplace_back("--no-cache");
  if (request.allow_delete) argv.emplace_back("--allow-delete");
  // One word each: a path is never taken for an option.
  for (const auto& path : request.cross) argv.push_back("--cross=" + path.string());
  if (request.token) {
    const auto token_file = context.state_dir / kTokenFile;
    std::error_code ignored;
    std::filesystem::remove(token_file, ignored);
    if (auto written = os::write_new_file(token_file, *request.token, kStateFileMode); !written) {
      return std::unexpected(std::format("cannot write {}: {}", token_file.string(),
                                         cli::error_message(written.error())));
    }
    argv.insert(argv.end(), {"--token-file", token_file.string()});
  }
  auto server = os::spawn(argv, os::Output::capture, os::Output::inherit);
  if (!server) {
    return std::unexpected(std::format("cannot start {}: {}", context.maior_bin.string(),
                                       cli::error_message(server.error())));
  }
  return std::move(*server);
}

// The first line of the server's stdout is its URL. Anything else before it is an error text.
std::expected<std::string, std::string> read_url(const Fd& output) {
  std::string text;
  std::array<char, 1024> buffer{};
  while (true) {
    const std::size_t end = text.find('\n');
    if (end != std::string::npos) return text.substr(0, end);
    const auto count = os::read_some(output, buffer);
    if (!count) return std::unexpected(cli::error_message(count.error()));
    if (*count == 0) return std::unexpected("the server ended before it printed its URL");
    text.append(buffer.data(), *count);
  }
}

bool is_url(std::string_view line) {
  return line.starts_with("http://") || line.starts_with("https://");
}

// Lives as long as the server: the server has the runner's access only while the runner runs.
// The result goes out as soon as the URL is known; the client then has nothing more to wait
// for.
std::expected<Response, std::string> run_server(const Context& context,
                                                const ServeRequest& request) {
  const Access access = check_access(protected_dir(context.home));
  Response response = empty_response(context);
  response.op = "serve";
  response.full_disk_access = access.present();
  response.access = access;

  auto server = start_server(context, request);
  std::optional<std::string> url;
  if (!server) {
    response.error = server.error();
  } else if (auto line = read_url(server->output); !line || !is_url(*line)) {
    response.error = line ? std::format("the server printed no URL: {}", *line) : line.error();
  } else {
    url = std::move(*line);
  }
  std::error_code ignored;
  std::filesystem::remove(context.state_dir / kTokenFile, ignored);
  if (url) response.serve = ServeResult{.url = *url, .pid = server->pid};
  response.ok = response.serve.has_value();
  if (auto written = write_atomic(context.state_dir, kResultFile, response_json(response));
      !written) {
    if (server) (void)os::terminate(server->pid);
    return std::unexpected(written.error());
  }
  if (!server) return response;

  if (url) {
    const std::array pids{request.client_pid, server->pid};
    const auto stop = os::wait_for_stop(pids);
    if (!stop || stop->exited_pid != server->pid) (void)os::terminate(server->pid);
  } else {
    (void)os::terminate(server->pid);
  }
  const auto status = os::wait_child(server->pid);
  std::print(stderr, "maior-runner: the server ended ({})\n",
             status && status->code ? std::format("exit code {}", *status->code) : "by a signal");
  return response;
}

Response run(const Context& context, const Request& request) {
  const Access access = check_access(protected_dir(context.home));
  Response response = empty_response(context);
  response.op = std::string(op_name(request));
  response.full_disk_access = access.present();
  response.access = access;
  std::optional<std::string> error;
  if (const auto* scan = std::get_if<ScanRequest>(&request)) {
    auto summary = run_scan(*scan);
    if (summary) {
      response.scan = std::move(*summary);
    } else {
      error = summary.error();
    }
  } else if (const auto* bench = std::get_if<BenchRequest>(&request)) {
    auto result = run_bench(context, *bench, access.present());
    if (result) {
      response.bench = std::move(*result);
    } else {
      error = result.error();
    }
  }
  response.ok = !error;
  response.error = std::move(error);
  return response;
}

}  // namespace

std::expected<void, std::string> write_atomic(const std::filesystem::path& dir,
                                              std::string_view name, std::string_view text) {
  const auto target = dir / name;
  if (auto written = os::replace_file(target, text, kStateFileMode); !written) {
    return std::unexpected(
        std::format("cannot write {}: {}", target.string(), cli::error_message(written.error())));
  }
  return {};
}

std::expected<Response, std::string> serve(const Context& context) {
  if (auto prepared = prepare_state_dir(context.state_dir); !prepared) {
    return std::unexpected(prepared.error());
  }
  auto lock = Lock::acquire(context.state_dir, os::process_id());
  if (!lock) return std::unexpected(lock.error());

  const auto request_path = context.state_dir / kRequestFile;
  Response response;
  const auto text = read_state_file(request_path);
  if (!text) {
    response = empty_response(context);
    response.error = std::format("cannot read {}", request_path.string());
  } else {
    // Remove before running it: a second kickstart mustn't replay the request.
    std::error_code ignored;
    std::filesystem::remove(request_path, ignored);
    const auto request = parse_request(*text);
    if (const auto* serve = request ? std::get_if<ServeRequest>(&*request) : nullptr) {
      return run_server(context, *serve);
    }
    if (request) {
      response = run(context, *request);
    } else {
      response = empty_response(context);
      response.error = request.error();
    }
  }
  if (auto written = write_atomic(context.state_dir, kResultFile, response_json(response));
      !written) {
    return std::unexpected(written.error());
  }
  return response;
}

}  // namespace maior::runner
