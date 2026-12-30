#include "ssh/install.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#endif

#include "scan/os.h"
#include "ssh/checks.h"
#include "ssh/install_internal.h"
#include "ssh/remote_command.h"

namespace maior::ssh {
namespace {

using namespace std::chrono_literals;

// Run in one OpenSSH connection. Only locally selected version and digest strings become shell
// arguments. The remote shell identifies its own architecture before opening anything for write.
// Use a directory lock so installation needs no persistent lock file. The temporary file and the
// final executable share a private directory and filesystem.
constexpr std::string_view kInstall = R"sh(set -eu;
export PATH=/usr/bin:/bin LC_ALL=C CDPATH=;
umask 077;
case "$(uname -sm)" in
  "Linux x86_64") arch=x86_64; digest=$2 ;;
  "Linux aarch64") arch=aarch64; digest=$3 ;;
  *) exit 80 ;;
esac;
[ -n "$digest" ] || exit 80;
for tool in stat id flock mktemp sha256sum chmod mv cat rm timeout; do
  command -v "$tool" >/dev/null || exit 81;
done;
case "$HOME" in /*) ;; *) exit 82 ;; esac;
[ "$HOME" != / ] && cd -P "$HOME" && [ "$(pwd -P)" = "$HOME" ] || exit 82;
uid=$(id -u);
private=0;
for dir in . .local share maior ssh; do
  [ ! -L "$dir" ] || exit 82;
  [ -d "$dir" ] || mkdir "$dir" 2>/dev/null || [ -d "$dir" ] || exit 82;
  [ ! -L "$dir" ] && cd -P "$dir" || exit 82;
  [ "$(stat -c %u .)" = "$uid" ] || exit 82;
  mode=$(stat -c %a .);
  [ "$private" = 1 ] || [ "$((0$mode & 0022))" -eq 0 ] || exit 82;
  if [ "$((0$mode & 0011))" -eq 0 ]; then private=1; fi;
done;
[ "$mode" = 700 ] || exit 82;
exec 9< .;
flock -w 20 9 || exit 83;
check_target() {
  [ ! -L maior ] && { [ ! -e maior ] ||
    { [ -f maior ] && [ "$(stat -c %u:%h maior)" = "$uid:1" ]; }; };
};
check_target || exit 82;
tmp=$(mktemp .maior.XXXXXXXX) || exit 84;
trap 'rm -f -- "$tmp"' EXIT;
trap 'exit 84' HUP INT TERM;
printf '\nmaior-upload/1 %s\n' "$arch";
timeout 120 cat > "$tmp" || exit 84;
sum=$(sha256sum < "$tmp") || exit 85;
[ "${sum%% *}" = "$digest" ] || exit 85;
chmod 700 "$tmp" || exit 84;
version=$(timeout 10 "./$tmp" --version </dev/null 2>/dev/null) || exit 86;
[ "$version" = "$1" ] || exit 86;
check_target || exit 82;
mv -fT -- "$tmp" maior || exit 87;
trap - EXIT)sh";

const LinuxImage* image_for(std::span<const LinuxImage> images, std::string_view arch) {
  if (arch != "x86_64" && arch != "aarch64") return nullptr;
  for (const auto& image : images) {
    if (image.arch == arch && !image.bytes.empty() && image.sha256.size() == 64 &&
        image.sha256.find_first_not_of("0123456789abcdef") == std::string_view::npos)
      return &image;
  }
  return nullptr;
}

std::vector<std::string> arguments(const std::string& ssh, const std::string& host,
                                   std::span<const LinuxImage> images) {
  std::vector<std::string> args{ssh, "-T"};
  for (const auto* setting :
       {"BatchMode=yes", "StrictHostKeyChecking=yes", "ConnectTimeout=10", "ServerAliveInterval=15",
        "ServerAliveCountMax=3", "ControlPath=none", "ControlMaster=no", "ControlPersist=no",
        "ForwardAgent=no", "ForwardX11=no", "ClearAllForwardings=yes", "PermitLocalCommand=no",
        "UpdateHostKeys=no", "AddKeysToAgent=no"}) {
    args.emplace_back("-o");
    args.emplace_back(setting);
  }
  std::string script(kInstall);
  std::ranges::replace(script, '\n', ' ');
  std::string command =
      std::format("sh -c {} maior-install {}", shell_word(script), shell_word(version_text()));
  for (const auto* arch : {"x86_64", "aarch64"}) {
    const auto* image = image_for(images, arch);
    command += " " + shell_word(image ? image->sha256 : "");
  }
  args.emplace_back("--");
  args.push_back(host);
  args.push_back(std::move(command));
  return args;
}

// A login banner may precede the request. No remote output is passed to the command line,
// the user interface or a log. The host can select only an image already in the local build.
const LinuxImage* requested_image(const Fd& output, std::span<const LinuxImage> images,
                                  std::stop_token stop) {
  constexpr std::string_view prefix = "maior-upload/1 ";
  std::string line;
  std::array<char, 1024> buffer{};
  for (std::size_t total = 0; total < 16384 && !stop.stop_requested();) {
    const auto count = os::read_some(output, buffer, stop);
    if (!count || !*count) return nullptr;
    total += *count;
    for (const char c : std::string_view(buffer.data(), *count)) {
      if (c != '\n') {
        line += c;
        continue;
      }
      if (line.ends_with('\r')) line.pop_back();
      if (line.starts_with(prefix))
        return image_for(images, std::string_view(line).substr(prefix.size()));
      line.clear();
    }
  }
  return nullptr;
}

bool send_image(const Fd& input, std::string_view bytes, std::stop_token stop) {
#if defined(_WIN32)
  // Closing our Windows job on cancellation also releases a blocked pipe write.
  return !stop.stop_requested() && os::write_all(input, bytes).has_value();
#else
  // A proxy child can keep stdin open after ssh exits. Never wait on it in a blocking write.
  const int flags = ::fcntl(input.get(), F_GETFL);
  if (flags == -1 || ::fcntl(input.get(), F_SETFL, flags | O_NONBLOCK) == -1) return false;
  while (!bytes.empty() && !stop.stop_requested()) {
    pollfd ready{.fd = input.get(), .events = POLLOUT, .revents = 0};
    const int result = ::poll(&ready, 1, 25);
    if (result < 0 && errno != EINTR) return false;
    if (result <= 0) continue;
    if (!(ready.revents & POLLOUT)) return false;
    const auto written = ::write(input.get(), bytes.data(), bytes.size());
    if (written < 0 && (errno == EINTR || errno == EAGAIN)) continue;
    if (written <= 0) return false;
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
  return bytes.empty();
#endif
}

std::string failure(int code) {
  switch (code) {
    case 80:
      return "No bundled helper for this operating system or processor.";
    case 81:
      return "The Linux host needs standard file tools, flock and sha256sum.";
    case 82:
      return "The helper folder is linked, shared or not owned by the SSH account.";
    case 83:
      return "Another helper installation is still running.";
    case 84:
      return "Could not write a temporary helper on the host.";
    case 85:
      return "The transferred helper failed its SHA-256 check.";
    case 86:
      return "The transferred helper could not run or reported a different version.";
    case 87:
      return "Could not replace the managed helper on the host.";
    default:
      return "The SSH transfer did not complete. Check the trusted host key and key-based login.";
  }
}

}  // namespace

std::expected<void, std::string> detail::install_images(const std::string& ssh,
                                                        const std::string& host,
                                                        std::stop_token stop,
                                                        std::span<const LinuxImage> images,
                                                        std::chrono::milliseconds timeout) {
  if (stop.stop_requested()) return std::unexpected("Helper transfer cancelled.");
  if (!valid_host(host)) return std::unexpected("Invalid SSH host name.");
  if (!image_for(images, "x86_64") && !image_for(images, "aarch64"))
    return std::unexpected("This build has no bundled Linux helper.");
  const auto args = arguments(ssh, host, images);
  const auto deadline = std::chrono::steady_clock::now() + timeout;
#if defined(_WIN32)
  auto child = os::start_ssh_process(args);
#else
  os::ignore_broken_pipe();
  auto child = os::spawn(args, os::Output::capture, os::Output::discard, os::Input::pipe);
#endif
  if (!child) return std::unexpected("Could not start OpenSSH for the helper transfer.");
#if defined(_WIN32)
  std::jthread diagnostics([&](std::stop_token ending) {
    std::array<char, 4096> buffer{};
    while (!ending.stop_requested()) {
      const auto count = os::read_some(child->diagnostics, buffer, ending);
      if (!count || !*count) return;
    }
  });
#endif
  bool sent = false;
  std::jthread transfer([&](std::stop_token ending) {
    const auto* image = requested_image(child->output, images, ending);
    if (image && !stop.stop_requested()) sent = send_image(child->input, image->bytes, ending);
    child->input = Fd{};
  });
  const std::stop_callback stopped(
      stop, [source = transfer.get_stop_source()]() mutable { source.request_stop(); });
  std::optional<int> code;
  while (!code && !stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
#if defined(_WIN32)
    code = os::ssh_exit(child->process, 25ms);
#else
    int status = 0;
    const auto ended = ::waitpid(child->pid, &status, WNOHANG);
    if (ended == child->pid) {
      code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    } else if (ended < 0 && errno != EINTR) {
      code = -1;
    } else {
      std::this_thread::sleep_for(25ms);
    }
#endif
  }
  transfer.request_stop();
#if defined(_WIN32)
  child->job = Fd{};
  if (!code) (void)os::ssh_exit(child->process, 2s);
#else
  if (!code) {
    (void)os::kill_process(child->pid);
    (void)os::wait_child(child->pid);
  }
#endif
  transfer.join();
  if (stop.stop_requested()) return std::unexpected("Helper transfer cancelled.");
  if (!code) return std::unexpected("The SSH helper transfer timed out.");
  if (*code != 0 || !sent) return std::unexpected(failure(*code));
  return {};
}

std::expected<void, std::string> install_linux(const std::string& ssh, const std::string& host,
                                               std::stop_token stop) {
  return detail::install_images(ssh, host, stop, linux_images(), 120s);
}

}  // namespace maior::ssh
