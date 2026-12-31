#include "ssh/child.h"

#include <array>
#include <string>

#include "scan/os.h"

namespace maior::ssh {

void append_options(std::vector<std::string>& argv, Connection use) {
  const auto option = [&](const char* value) {
    argv.emplace_back("-o");
    argv.emplace_back(value);
  };
  argv.emplace_back("-T");
  // Only a terminal session has a user to answer an authentication prompt.
  const bool terminal = use == Connection::terminal;
  option(terminal ? "ExitOnForwardFailure=yes" : "BatchMode=yes");
  option("StrictHostKeyChecking=yes");
  if (terminal) {
    option("UpdateHostKeys=no");
    option("PermitLocalCommand=no");
  }
  option("ConnectTimeout=10");
  option("ServerAliveInterval=15");
  option("ServerAliveCountMax=3");
  if (use == Connection::tunnel || use == Connection::stream) option("ExitOnForwardFailure=yes");
  // A shared master could outlive our process and keep pipes open.
  option("ControlPath=none");
  if (use == Connection::install) {
    option("ControlMaster=no");
    option("ControlPersist=no");
  }
  option("ForwardAgent=no");
  option("ForwardX11=no");
  if (use == Connection::install) option("ClearAllForwardings=yes");
  if (!terminal) option("PermitLocalCommand=no");
  if (use == Connection::stream) {
    option("ClearAllForwardings=yes");
    option("ControlMaster=no");
    option("ControlPersist=no");
  }
  if (use == Connection::stream || use == Connection::install) {
    option("UpdateHostKeys=no");
    option("AddKeysToAgent=no");
  }
}

void InputPipe::set(Fd fd) {
  const std::lock_guard lock(mutex_);
  fd_ = std::move(fd);
}

void InputPipe::write_line(std::string_view line) {
  const std::lock_guard lock(mutex_);
  if (fd_.get() != -1) (void)os::write_all(fd_, std::string(line) + '\n');
}

void stop_child(int pid, std::chrono::milliseconds grace, std::chrono::milliseconds after_term,
                FunctionRef<bool(std::chrono::milliseconds)> exited) {
  if (exited(grace)) return;
  (void)os::terminate(pid);
  if (!exited(after_term)) (void)os::kill_process(pid);
}

void read_lines(const Fd& output, std::stop_token stop, FunctionRef<void(std::string_view)> line) {
  // A question line is far below this limit. Discard longer lines as a whole.
  constexpr std::size_t kMaxLine = 1024 * 1024;
  std::string pending;
  bool skipping = false;
  std::array<char, 4096> chunk{};
  while (!stop.stop_requested()) {
    const auto count = os::read_some(output, chunk, stop);
    if (!count || *count == 0) break;
    std::string_view rest(chunk.data(), *count);
    while (!rest.empty() && !stop.stop_requested()) {
      const auto end = rest.find('\n');
      const auto part = rest.substr(0, end);
      if (pending.size() + part.size() > kMaxLine) skipping = true;
      if (!skipping) pending += part;
      if (end == rest.npos) break;
      if (!skipping) line(pending);
      pending.clear();
      skipping = false;
      rest.remove_prefix(end + 1);
    }
  }
  if (!pending.empty() && !skipping && !stop.stop_requested()) line(pending);
}

}  // namespace maior::ssh
