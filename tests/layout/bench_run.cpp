#include "layout/bench_run.h"

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <sstream>
#include <string>

#include "bench/bench.h"
#include "bench/report.h"
#include "layout/bench_reads.h"
#include "layout/check.h"
#include "layout/tree_dump.h"
#include "rules/builtin.h"
#include "rules/catalog.h"
#include "scan/os.h"
#include "scan/timing.h"
#include "support/synthetic_tree.h"
#include "tree/builder.h"
#include "util/json.h"

namespace {

std::size_t block_size(void* block) {
#if defined(__APPLE__)
  return malloc_size(block);
#elif defined(_WIN32)
  return _msize(block);
#else
  return malloc_usable_size(block);
#endif
}

// The heap of the process, counted only while a build is measured.
bool g_counting = false;
std::atomic<std::size_t> g_live{0};
std::atomic<std::size_t> g_peak{0};

void* counted(std::size_t size) {
  void* block = std::malloc(size == 0 ? 1 : size);
  if (block == nullptr) throw std::bad_alloc();
  if (g_counting) {
    const std::size_t live = g_live += block_size(block);
    std::size_t peak = g_peak.load();
    while (live > peak && !g_peak.compare_exchange_weak(peak, live)) {
    }
  }
  return block;
}

void released(void* block) {
  if (block == nullptr) return;
  if (g_counting) g_live -= block_size(block);
  std::free(block);
}

}  // namespace

void* operator new(std::size_t size) { return counted(size); }
void* operator new[](std::size_t size) { return counted(size); }
void operator delete(void* block) noexcept { released(block); }
void operator delete[](void* block) noexcept { released(block); }
void operator delete(void* block, std::size_t) noexcept { released(block); }
void operator delete[](void* block, std::size_t) noexcept { released(block); }

namespace maior::layout {
namespace {

constexpr UnixTime kSyntheticNow = 1'800'000'000;
constexpr std::string_view kProductBuild = "product builder";

template <class... Args>
void add(std::string& out, std::format_string<Args...> format, Args&&... args) {
  std::format_to(std::back_inserter(out), format, std::forward<Args>(args)...);
}

std::vector<std::string> candidate_names() {
  std::vector<std::string> names;
  for_each_layout(AllCandidates{}, [&]<class L>() { names.emplace_back(L::kName); });
  return names;
}

std::shared_ptr<const rules::RuleSet> builtin_rules() {
  const auto sources = rules::builtin_sources();
  auto catalog = std::make_shared<rules::Catalog>(rules::load_catalog(sources, {}));
  std::vector<rules::LoadError> errors;
  return rules::RuleSet::compile(catalog, {}, "/Users/me", errors);
}

// --- one build in a child process -------------------------------------------------------------

struct BuildNumbers {
  double wall = 0;
  double user = 0;
  double system = 0;
  std::size_t heap_peak = 0;  // above the heap before the build
  std::uint64_t rss_before = 0;
  std::uint64_t rss_after = 0;
  bool slept = false;
};

// The records a scan gives, made from the product tree: own sizes, parents first.
struct Record {
  std::uint32_t parent = 0;
  tree::NodeKind kind = tree::NodeKind::file;
  std::string_view name;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  tree::NodeTimes times;
};

std::vector<Record> scan_records(const tree::Tree& tree) {
  std::vector<Record> records(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const NodeRef node(i);
    Record& record = records[i];
    record.kind = tree.kind(node);
    record.name = tree.name(node);
    record.allocated = tree.allocated(node);
    record.logical = tree.is_dir(node) ? 0 : tree.logical(node);
    record.times = {.created = tree.created(node).value_or(kNoTime),
                    .modified = tree.modified(node).value_or(kNoTime)};
    for (const NodeRef child : tree.children(node)) {
      records[child.value()].parent = i;
      record.allocated -= tree.allocated(child);
    }
  }
  return records;
}

template <Layout L>
std::size_t build_once(const tree::Tree& tree) {
  const L layout(tree);
  return layout.size();
}

int build_child_main(const std::filesystem::path& file, std::string_view candidate) {
  auto dump = read_dump(file);
  if (!dump) {
    std::fprintf(stderr, "%s\n", dump.error().c_str());
    return 2;
  }
  std::vector<Record> records;
  if (candidate == kProductBuild) records = scan_records(dump->tree);
  const auto before = os::self_usage();
  g_live = 0;
  g_peak = 0;
  g_counting = true;
  const Timer timer;
  std::size_t built = 0;
  if (candidate == kProductBuild) {
    tree::TreeBuilder builder(records.empty() ? "" : records[0].name,
                              records.empty() ? 0 : records[0].allocated);
    builder.reserve(records.size(), 0);
    builder.set_time_limit(dump->time_limit);
    if (!records.empty()) builder.set_times(tree::kRoot, records[0].times);
    std::vector<NodeRef> refs(records.size(), tree::kRoot);
    for (std::size_t i = 1; i < records.size(); ++i) {
      const Record& r = records[i];
      refs[i] = builder.add(refs[r.parent], r.kind, r.name, r.allocated, r.logical, r.times);
    }
    built = std::move(builder).build().size();
  } else {
    for_each_layout(AllCandidates{}, [&]<class L>() {
      if (L::kName == candidate) built = build_once<L>(dump->tree);
    });
  }
  const Span span = timer.elapsed();
  g_counting = false;
  const auto after = os::self_usage();
  if (built != dump->tree.size() || !before || !after) {
    std::fprintf(stderr, "unknown candidate %.*s\n", static_cast<int>(candidate.size()),
                 candidate.data());
    return 2;
  }
  std::printf("%.6f %.6f %.6f %zu %llu %llu %d\n", span.wall,
              static_cast<double>(after->user_us - before->user_us) / 1e6,
              static_cast<double>(after->system_us - before->system_us) / 1e6, g_peak.load(),
              static_cast<unsigned long long>(before->max_rss),
              static_cast<unsigned long long>(after->max_rss), span.slept() ? 1 : 0);
  return 0;
}

std::optional<BuildNumbers> build_in_child(const std::filesystem::path& self,
                                           const std::filesystem::path& file,
                                           std::string_view candidate) {
  const std::vector<std::string> argv{self.string(), "build-child", file.string(),
                                      std::string(candidate)};
  const auto output = os::run_command(argv, os::Output::inherit);
  if (!output || output->status.code != 0) return std::nullopt;
  std::istringstream in(output->text);
  BuildNumbers numbers;
  int slept = 0;
  in >> numbers.wall >> numbers.user >> numbers.system >> numbers.heap_peak >> numbers.rss_before >>
      numbers.rss_after >> slept;
  if (!in) return std::nullopt;
  numbers.slept = slept != 0;
  return numbers;
}

// --- statistics --------------------------------------------------------------------------------

struct Sample {
  double wall = 0;
  double user = 0;
  double system = 0;
  bool slept = false;
};

double median(std::vector<double> values) {
  if (values.empty()) return 0;
  std::ranges::sort(values);
  const std::size_t n = values.size();
  return n % 2 == 1 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

// The rule of maior-bench (bench/report.h): system CPU more than kDisturbedFactor times the
// median. For reads of milliseconds the floor is a tenth of the median wall time instead of a
// fixed 0.1 s.
std::vector<bool> disturbed(const std::vector<Sample>& samples) {
  std::vector<bool> marks(samples.size(), false);
  std::vector<double> system;
  std::vector<double> wall;
  for (const Sample& s : samples) {
    if (s.slept) continue;
    system.push_back(s.system);
    wall.push_back(s.wall);
  }
  if (system.size() < bench::kDisturbedMinRuns) return marks;
  const double usual = median(system);
  const double floor = 0.1 * median(wall);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const Sample& s = samples[i];
    marks[i] = !s.slept && s.system > bench::kDisturbedFactor * usual && s.system - usual > floor;
  }
  return marks;
}

struct Stats {
  double median_wall = 0;
  double min_wall = 0;
  double median_user = 0;
  double median_cpu = 0;  // user + system
  std::size_t used = 0;
  std::size_t left_out = 0;
};

Stats stats_of(const std::vector<Sample>& samples) {
  const std::vector<bool> marks = disturbed(samples);
  std::vector<double> wall;
  std::vector<double> user;
  std::vector<double> cpu;
  Stats stats;
  for (std::size_t i = 0; i < samples.size(); ++i) {
    if (samples[i].slept || marks[i]) {
      ++stats.left_out;
      continue;
    }
    wall.push_back(samples[i].wall);
    user.push_back(samples[i].user);
    cpu.push_back(samples[i].user + samples[i].system);
  }
  stats.used = wall.size();
  if (wall.empty()) return stats;
  stats.median_wall = median(wall);
  stats.min_wall = *std::ranges::min_element(wall);
  stats.median_user = median(user);
  stats.median_cpu = median(cpu);
  return stats;
}

template <class F>
Sample measure(F&& run, std::uint64_t& result) {
  const auto before = os::self_usage();
  const Timer timer;
  result = run();
  const Span span = timer.elapsed();
  const auto after = os::self_usage();
  Sample sample{.wall = span.wall, .slept = span.slept()};
  if (before && after) {
    sample.user = static_cast<double>(after->user_us - before->user_us) / 1e6;
    sample.system = static_cast<double>(after->system_us - before->system_us) / 1e6;
  }
  return sample;
}

std::string load_average() {
  const auto output =
      os::run_command(std::vector<std::string>{"/usr/bin/uptime"}, os::Output::discard);
  if (!output) return "unknown";
  std::string text = output->text;
  const std::size_t at = text.find("load average");
  text = at == std::string::npos ? text : text.substr(at);
  while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
  return text;
}

// --- the run -----------------------------------------------------------------------------------

struct Options {
  std::vector<std::string> inputs;
  std::set<std::string> candidates;  // empty: all
  std::size_t rounds = 5;
  std::uint32_t seed = 1;
  std::filesystem::path out = "bench/results/layout";
  std::optional<std::filesystem::path> cache;
  bool builds = true;
};

struct InputResult {
  std::string name;
  std::size_t nodes = 0;
  std::size_t dirs = 0;
  std::string load_before;
  std::string load_after;
  std::vector<std::string> candidates;
  std::vector<FieldBytes> bytes;
  std::vector<std::string> reads;
  // [candidate][read]
  std::vector<std::vector<std::vector<Sample>>> read_samples;
  // by build name: the candidates, then the product builder
  std::map<std::string, std::vector<BuildNumbers>> builds;
};

bool wanted(const Options& options, std::string_view name) {
  return name == Baseline::kName || options.candidates.empty() ||
         options.candidates.contains(std::string(name));
}

std::filesystem::path resolve_input(const std::string& input, const Options& options) {
  if (!input.starts_with("synth:")) return input;
  const std::size_t colon = input.find(':', 6);
  const std::uint32_t nodes = static_cast<std::uint32_t>(std::stoul(input.substr(6, colon - 6)));
  const std::uint32_t seed = colon == std::string::npos
                                 ? 1
                                 : static_cast<std::uint32_t>(std::stoul(input.substr(colon + 1)));
  const std::filesystem::path dir = options.cache.value_or(options.out);
  std::filesystem::create_directories(dir);
  const std::filesystem::path file = dir / std::format("synth-{}-{}.tree", nodes, seed);
  if (!std::filesystem::exists(file)) {
    const Dump dump{.tree = test::synthetic_tree(
                        {.seed = seed, .nodes = nodes, .now = kSyntheticNow, .projects = true}),
                    .scan_time = kSyntheticNow,
                    .time_limit = add_seconds(kSyntheticNow, kFutureSlack)};
    if (auto written = write_dump(file, dump); !written) throw std::runtime_error(written.error());
  }
  return file;
}

InputResult run_input(const std::string& input, const Options& options,
                      const std::filesystem::path& self) {
  const std::filesystem::path file = resolve_input(input, options);
  auto dump = read_dump(file);
  if (!dump) throw std::runtime_error(dump.error());
  const tree::Tree& tree = dump->tree;
  InputResult result{.name = input.starts_with("synth:") ? input : file.stem().string(),
                     .nodes = tree.size(),
                     .load_before = load_average()};
  for (std::uint32_t i = 0; i < tree.size(); ++i) result.dirs += tree.is_dir(NodeRef(i)) ? 1 : 0;
  std::fprintf(stderr, "%s: %zu nodes; %s\n", result.name.c_str(), result.nodes,
               result.load_before.c_str());

  std::vector<std::string> names;
  for (const std::string& name : candidate_names()) {
    if (wanted(options, name)) names.push_back(name);
  }

  if (options.builds) {
    std::vector<std::string> builds = names;
    builds.emplace_back(kProductBuild);
    for (std::size_t round = 0; round < options.rounds; ++round) {
      for (std::size_t k = 0; k < builds.size(); ++k) {
        const std::string& name = builds[(k + round) % builds.size()];
        const auto numbers = build_in_child(self, file, name);
        if (!numbers) throw std::runtime_error(std::format("build of {} failed", name));
        result.builds[name].push_back(*numbers);
      }
      std::fprintf(stderr, "  build round %zu done\n", round + 1);
    }
  }

  const UnixTime reference = dump->scan_time == kNoTime ? kSyntheticNow : dump->scan_time;
  const Picks picks = make_picks(tree, options.seed, reference);
  std::vector<Built> built;
  for_each_layout(AllCandidates{}, [&]<class L>() {
    if (!wanted(options, L::kName)) return;
    auto layout = std::make_shared<const L>(tree);
    const Differences found = compare_nodes(*layout, tree, 0);
    if (!found.empty()) {
      throw std::runtime_error(
          std::format("{} differs from the tree:\n{}", L::kName, found.text()));
    }
    built.push_back(make_built<L>(std::move(layout), picks));
    std::fprintf(stderr, "  %s: %.2f B/node\n", built.back().name.c_str(),
                 static_cast<double>(built.back().bytes.total()) /
                     static_cast<double>(std::max<std::size_t>(tree.size(), 1)));
  });

  for (const Built& b : built) {
    result.candidates.push_back(b.name);
    result.bytes.push_back(b.bytes);
  }
  for (const Read& read : built.front().reads) result.reads.push_back(read.name);
  result.read_samples.assign(built.size(), std::vector<std::vector<Sample>>(result.reads.size()));
  std::vector<std::uint64_t> expected(result.reads.size());
  for (std::size_t round = 0; round < options.rounds; ++round) {
    for (std::size_t r = 0; r < result.reads.size(); ++r) {
      for (std::size_t k = 0; k < built.size(); ++k) {
        const std::size_t c = (k + round) % built.size();
        std::uint64_t value = 0;
        result.read_samples[c][r].push_back(measure(built[c].reads[r].run, value));
        // The baseline goes first in round 0 and sets the answer every run must give.
        if (round == 0 && c == 0) {
          expected[r] = value;
        } else if (value != expected[r]) {
          throw std::runtime_error(std::format("{}: {} gives {}, the baseline {}", result.reads[r],
                                               built[c].name, value, expected[r]));
        }
      }
    }
    std::fprintf(stderr, "  read round %zu done\n", round + 1);
  }
  result.load_after = load_average();
  return result;
}

// --- report ------------------------------------------------------------------------------------

double per_node(std::size_t bytes, std::size_t nodes) {
  return static_cast<double>(bytes) / static_cast<double>(std::max<std::size_t>(nodes, 1));
}

std::string render(const std::vector<InputResult>& results, const Options& options,
                   std::string_view date) {
  std::string out;
  add(out, "# Tree layouts ({})\n\n", date);
  add(out, "{} interleaved rounds, seed {}. Machine: {}.\n", options.rounds, options.seed,
      bench::machine());
  out +=
      "Bytes are exact (capacity of the arrays). Times: median of the rounds that are not "
      "disturbed (system CPU above 1.5 x the median and by more than a tenth of the median wall "
      "time) and where the Mac did not sleep; `min` is the smallest; CPU is user + system of the "
      "process. The order of the candidates changes each round.\n";
  for (const InputResult& input : results) {
    add(out, "\n## {}: {} nodes, {} directories\n\n", input.name, input.nodes, input.dirs);
    add(out, "Load before: {}; after: {}.\n\n", input.load_before, input.load_after);
    out += "### Bytes per node\n\n";
    out +=
        "| candidate | total | structure | allocated | logical | counts | times | names | "
        "padding | MiB |\n|---|---|---|---|---|---|---|---|---|---|\n";
    for (std::size_t c = 0; c < input.candidates.size(); ++c) {
      const FieldBytes& b = input.bytes[c];
      const std::size_t n = input.nodes;
      add(out,
          "| {} | {:.2f} | {:.2f} | {:.2f} | {:.2f} | {:.2f} | {:.2f} | {:.2f} | {:.2f} | {:.1f} "
          "|\n",
          input.candidates[c], per_node(b.total(), n), per_node(b.structure, n),
          per_node(b.allocated, n), per_node(b.logical, n), per_node(b.counts, n),
          per_node(b.times, n), per_node(b.names, n), per_node(b.padding, n),
          static_cast<double>(b.total()) / (1 << 20));
    }
    if (!input.builds.empty()) {
      out += "\n### Build from the product tree (one child process each)\n\n";
      out +=
          "| build | wall ms median | min | CPU ms | heap peak MiB | RSS peak - start MiB | "
          "left out |\n|---|---|---|---|---|---|---|\n";
      std::vector<std::string> order = input.candidates;
      order.emplace_back(kProductBuild);
      for (const std::string& name : order) {
        const auto found = input.builds.find(name);
        if (found == input.builds.end()) continue;
        std::vector<Sample> samples;
        std::vector<double> heap;
        std::vector<double> rss;
        for (const BuildNumbers& b : found->second) {
          samples.push_back({.wall = b.wall, .user = b.user, .system = b.system, .slept = b.slept});
          heap.push_back(static_cast<double>(b.heap_peak) / (1 << 20));
          rss.push_back(static_cast<double>(b.rss_after - std::min(b.rss_after, b.rss_before)) /
                        (1 << 20));
        }
        const Stats s = stats_of(samples);
        add(out, "| {} | {:.1f} | {:.1f} | {:.1f} | {:.1f} | {:.1f} | {} |\n", name,
            s.median_wall * 1e3, s.min_wall * 1e3, s.median_cpu * 1e3, median(heap), median(rss),
            s.left_out);
      }
      add(out,
          "\n`{}`: the product TreeBuilder from scan records (own sizes, parents first), "
          "for scale.\n",
          kProductBuild);
    }
    out += "\n### Reads: median wall ms (min)\n\n| candidate |";
    for (const std::string& read : input.reads) add(out, " {} |", read);
    out += "\n|---|";
    for (std::size_t r = 0; r < input.reads.size(); ++r) out += "---|";
    out += "\n";
    for (std::size_t c = 0; c < input.candidates.size(); ++c) {
      add(out, "| {} |", input.candidates[c]);
      for (std::size_t r = 0; r < input.reads.size(); ++r) {
        const Stats s = stats_of(input.read_samples[c][r]);
        add(out, " {:.2f} ({:.2f}) |", s.median_wall * 1e3, s.min_wall * 1e3);
      }
      out += "\n";
    }
    out += "\n### Reads: median CPU ms, and the ratio to the baseline\n\n| candidate |";
    for (const std::string& read : input.reads) add(out, " {} |", read);
    out += "\n|---|";
    for (std::size_t r = 0; r < input.reads.size(); ++r) out += "---|";
    out += "\n";
    for (std::size_t c = 0; c < input.candidates.size(); ++c) {
      add(out, "| {} |", input.candidates[c]);
      for (std::size_t r = 0; r < input.reads.size(); ++r) {
        const double cpu = stats_of(input.read_samples[c][r]).median_cpu;
        const double base = stats_of(input.read_samples[0][r]).median_cpu;
        add(out, " {:.2f} ({:.2f}x) |", cpu * 1e3, base > 0 ? cpu / base : 0.0);
      }
      out += "\n";
    }
    std::size_t left_out = 0;
    for (const auto& by_read : input.read_samples) {
      for (const auto& samples : by_read) left_out += stats_of(samples).left_out;
    }
    add(out, "\nRead samples left out (disturbed or slept): {}.\n", left_out);
  }
  return out;
}

std::string render_json(const std::vector<InputResult>& results, const Options& options,
                        std::string_view date) {
  JsonWriter json;
  json.begin_object();
  json.key("date");
  json.string(date);
  json.key("rounds");
  json.integer(options.rounds);
  json.key("seed");
  json.integer(options.seed);
  json.key("inputs");
  json.begin_array();
  for (const InputResult& input : results) {
    json.begin_object();
    json.key("name");
    json.string(input.name);
    json.key("nodes");
    json.integer(input.nodes);
    json.key("dirs");
    json.integer(input.dirs);
    json.key("load_before");
    json.string(input.load_before);
    json.key("load_after");
    json.string(input.load_after);
    json.key("candidates");
    json.begin_array();
    for (std::size_t c = 0; c < input.candidates.size(); ++c) {
      const FieldBytes& b = input.bytes[c];
      json.begin_object();
      json.key("name");
      json.string(input.candidates[c]);
      json.key("bytes");
      json.begin_object();
      for (const auto& [key, value] : {std::pair<std::string_view, std::size_t>{"total", b.total()},
                                       {"structure", b.structure},
                                       {"allocated", b.allocated},
                                       {"logical", b.logical},
                                       {"counts", b.counts},
                                       {"times", b.times},
                                       {"names", b.names},
                                       {"padding", b.padding}}) {
        json.key(key);
        json.integer(value);
      }
      json.end_object();
      json.key("reads");
      json.begin_object();
      for (std::size_t r = 0; r < input.reads.size(); ++r) {
        json.key(input.reads[r]);
        json.begin_array();
        for (const Sample& s : input.read_samples[c][r]) {
          json.begin_object();
          json.key("wall");
          json.number(s.wall);
          json.key("user");
          json.number(s.user);
          json.key("system");
          json.number(s.system);
          json.key("slept");
          json.boolean(s.slept);
          json.end_object();
        }
        json.end_array();
      }
      json.end_object();
      json.end_object();
    }
    json.end_array();
    json.key("builds");
    json.begin_object();
    for (const auto& [name, numbers] : input.builds) {
      json.key(name);
      json.begin_array();
      for (const BuildNumbers& b : numbers) {
        json.begin_object();
        json.key("wall");
        json.number(b.wall);
        json.key("user");
        json.number(b.user);
        json.key("system");
        json.number(b.system);
        json.key("heap_peak");
        json.integer(b.heap_peak);
        json.key("rss_before");
        json.integer(b.rss_before);
        json.key("rss_after");
        json.integer(b.rss_after);
        json.key("slept");
        json.boolean(b.slept);
        json.end_object();
      }
      json.end_array();
    }
    json.end_object();
    json.end_object();
  }
  json.end_array();
  json.end_object();
  return json.text() + "\n";
}

std::string now_stem() {
  const std::time_t time = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  const std::tm parts = os::local_time(time);
  std::array<char, 32> text{};
  const std::size_t size = std::strftime(text.data(), text.size(), "%Y-%m-%d-%H%M%S", &parts);
  return std::string(text.data(), size);
}

std::size_t parse_size(std::string_view text) { return std::stoul(std::string(text)); }

}  // namespace

Picks make_picks(const tree::Tree& tree, std::uint32_t seed, UnixTime age_reference) {
  Picks picks{.queries = {"index", "test js", "readme", "отчёт"},
              .age_reference = age_reference,
              .rules = builtin_rules()};
  if (tree.empty()) return picks;
  std::mt19937 random(seed);
  std::vector<NodeRef> dirs;
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    if (tree.is_dir(NodeRef(i))) dirs.push_back(NodeRef(i));
  }
  for (int k = 0; k < 10'000; ++k) picks.folders.push_back(dirs[random() % dirs.size()]);
  for (int k = 0; k < 100; ++k) picks.map_folders.push_back(dirs[random() % dirs.size()]);
  for (int k = 0; k < 100'000; ++k) {
    picks.nodes.emplace_back(static_cast<std::uint32_t>(random() % tree.size()));
  }
  for (int k = 0; k < 10'000; ++k) {
    picks.paths.push_back(tree.path(NodeRef(static_cast<std::uint32_t>(random() % tree.size()))));
  }
  return picks;
}

int list_candidates() {
  for (const std::string& name : candidate_names()) std::printf("%s\n", name.c_str());
  return 0;
}

int build_child(const std::vector<std::string_view>& args) {
  if (args.size() != 2) return 2;
  return build_child_main(args[0], args[1]);
}

int run_bench(const std::filesystem::path& self, const std::vector<std::string_view>& args) {
  Options options;
  const std::vector<std::string> known = candidate_names();
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    const auto value = [&]() -> std::string_view {
      if (i + 1 >= args.size()) throw std::invalid_argument(std::format("{} needs a value", arg));
      return args[++i];
    };
    if (arg == "--candidate") {
      const std::string name(value());
      if (!std::ranges::contains(known, name)) {
        throw std::invalid_argument(std::format("unknown candidate {}", name));
      }
      options.candidates.insert(name);
    } else if (arg == "--rounds") {
      options.rounds = std::max<std::size_t>(1, parse_size(value()));
    } else if (arg == "--seed") {
      options.seed = static_cast<std::uint32_t>(parse_size(value()));
    } else if (arg == "--out") {
      options.out = value();
    } else if (arg == "--cache") {
      options.cache = value();
    } else if (arg == "--no-build") {
      options.builds = false;
    } else if (arg.starts_with("--")) {
      throw std::invalid_argument(std::format("unknown option {}", arg));
    } else {
      options.inputs.emplace_back(arg);
    }
  }
  if (options.inputs.empty()) throw std::invalid_argument("no input");

  std::vector<InputResult> results;
  for (const std::string& input : options.inputs)
    results.push_back(run_input(input, options, self));
  const std::string stem = now_stem();
  const auto written =
      bench::write_new(options.out, "layout-" + stem, render(results, options, stem));
  if (!written) throw std::runtime_error(written.error().message());
  std::filesystem::path json = *written;
  json.replace_extension(".json");
  if (const auto saved = os::write_new_file(json, render_json(results, options, stem)); !saved) {
    throw std::runtime_error(saved.error().message());
  }
  std::printf("%s\n%s\n", written->string().c_str(), json.string().c_str());
  return 0;
}

}  // namespace maior::layout
