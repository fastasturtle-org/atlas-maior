#include <signal.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "scan/os.h"
#include "support/files.h"
#include "support/system.h"
#include "support/temp_dir.h"

namespace maior::os {
namespace {

using Args = std::vector<std::string>;

TEST_CASE("the exit code and the output of a child are returned", "[posix]") {
  const auto result =
      run_command(Args{"/bin/sh", "-c", "echo out; echo err >&2; exit 3"}, Output::discard);
  REQUIRE(result);
  CHECK(result->status.code == 3);
  CHECK(result->text == "out\n");
}

TEST_CASE("both outputs can share the pipe", "[posix]") {
  const auto result = run_command(Args{"/bin/sh", "-c", "echo out; echo err >&2"}, Output::capture);
  REQUIRE(result);
  CHECK(result->status.code == 0);
  CHECK(result->text == "out\nerr\n");
}

TEST_CASE("a program is found in PATH", "[posix]") {
  const auto result = run_command(Args{"true"}, Output::discard);
  REQUIRE(result);
  CHECK(result->status.code == 0);
}

TEST_CASE("a missing program is an error") {
  const auto child = spawn(Args{"/no/such/program"}, Output::discard, Output::discard);
  REQUIRE_FALSE(child);
  CHECK(child.error() == std::errc::no_such_file_or_directory);
}

TEST_CASE("a child stopped by a signal has no exit code", "[posix]") {
  const auto result = run_command(Args{"/bin/sh", "-c", "kill -9 $$"}, Output::discard);
  REQUIRE(result);
  CHECK_FALSE(result->status.code);
}

TEST_CASE("wait_child gives the resources of the child", "[posix]") {
  const auto child =
      spawn(Args{"/bin/sh", "-c", "i=0; while [ $i -lt 20000 ]; do i=$((i+1)); done"},
            Output::discard, Output::discard);
  REQUIRE(child);
  const auto status = wait_child(child->pid);
  REQUIRE(status);
  CHECK(status->code == 0);
  CHECK(status->max_rss > 0);
  CHECK(status->user_us + status->system_us > 0);
}

#if !defined(_WIN32)
TEST_CASE("the child gets no other descriptor of this process", "[posix]") {
  const test::TempDir dir;
  test::write_text(dir.path() / "open", "x");
  std::FILE* file = std::fopen((dir.path() / "open").c_str(), "r");  // not close-on-exec
  REQUIRE(file);
  const std::string fd = std::to_string(fileno(file));
  const auto inside = run_command(Args{"/bin/sh", "-c", "test -e /dev/fd/" + fd}, Output::discard);
  std::fclose(file);
  REQUIRE(inside);
  CHECK(inside->status.code == 1);
}
#endif

TEST_CASE("a process that has exited is not alive", "[posix]") {
  CHECK(process_alive(process_id()));
  const auto child = spawn(Args{"/usr/bin/true"}, Output::discard, Output::discard);
  REQUIRE(child);
  REQUIRE(wait_child(child->pid));
  CHECK_FALSE(process_alive(child->pid));
  CHECK_FALSE(process_alive(0));
  CHECK_FALSE(process_alive(-1));
}

TEST_CASE("a new file never replaces a file") {
  const test::TempDir dir;
  const auto path = dir.path() / "lock";
  REQUIRE(write_new_file(path, "one"));
  const auto again = write_new_file(path, "two");
  REQUIRE_FALSE(again);
  CHECK(again.error() == std::errc::file_exists);
  CHECK(test::read_text(path) == "one");
}

TEST_CASE("an exact read needs the whole buffer, even after a short final read") {
  const test::TempDir dir;
  test::set_file_mode(dir.path(), 0700);
  const auto path = dir.path() / "data";
  REQUIRE(write_new_file(path, std::string_view("a\0b", 3), 0600));
  const auto input = open_private_input(path);
  REQUIRE(input);
  std::array<char, 2> buffer{};
  const auto bytes = std::as_writable_bytes(std::span(buffer));
  CHECK(read_exact(input->fd, {}));
  REQUIRE(read_exact(input->fd, bytes));
  CHECK(buffer[0] == 'a');
  CHECK(buffer[1] == '\0');
  CHECK_FALSE(read_exact(input->fd, bytes));
  CHECK(buffer[0] == 'b');
  CHECK_FALSE(read_exact(input->fd, bytes));
  CHECK(read_exact(input->fd, {}));
}

TEST_CASE("system values are read", "[macos]") {
  MAIOR_ONLY_MACOS();
  CHECK(sysctl_number("hw.memsize").value_or(0) > 0);
  CHECK(sysctl_number("hw.ncpu").value_or(0) > 0);
  CHECK_FALSE(sysctl_text("kern.osproductversion").value_or("").empty());
  CHECK_FALSE(sysctl_text("no.such.name"));
  const auto self = executable_path();
  REQUIRE(self);
  CHECK(self->filename() == "os_tests");
}

TEST_CASE("a pipe is read in pieces up to the end", "[posix]") {
  auto child =
      spawn(Args{"/bin/sh", "-c", "printf 'first line\\nrest'"}, Output::capture, Output::discard);
  REQUIRE(child);
  std::string text;
  std::array<char, 4> buffer{};
  while (true) {
    const auto count = read_some(child->output, buffer);
    REQUIRE(count);
    if (*count == 0) break;
    text.append(buffer.data(), *count);
  }
  CHECK(text == "first line\nrest");
  CHECK(wait_child(child->pid)->code == 0);
}

TEST_CASE("the wait for a stop ends when a watched process ends", "[posix]") {
  auto child = spawn(Args{"/bin/sleep", "0.2"}, Output::discard, Output::discard);
  REQUIRE(child);
  const std::array pids{child->pid};
  const auto event = wait_for_stop(pids);
  REQUIRE(event);
  CHECK(event->exited_pid == child->pid);
  CHECK(event->signal == 0);
  (void)wait_child(child->pid);
  // Gone already: no wait at all.
  const auto again = wait_for_stop(pids);
  REQUIRE(again);
  CHECK(again->exited_pid == child->pid);
}

TEST_CASE("a timed child wait leaves the exit status for its owner") {
#if defined(_WIN32)
  const Args args{"sort.exe"};
#else
  const Args args{"/bin/cat"};
#endif
  auto child = spawn(args, Output::discard, Output::discard, Input::pipe);
  REQUIRE(child);
  CHECK_FALSE(child_exited(child->pid, std::chrono::milliseconds(10)));
  child->input = Fd{};
  CHECK(child_exited(child->pid, std::chrono::seconds(3)));
  CHECK(child_exited(child->pid, std::chrono::milliseconds::zero()));
  const auto status = wait_child(child->pid);
  REQUIRE(status);
  CHECK(status->code == 0);
}

TEST_CASE("the wait for a stop reports SIGTERM and the process lives on") {
  std::thread sender([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    (void)terminate(process_id());
  });
  const auto event = wait_for_stop({});
  sender.join();
  REQUIRE(event);
  CHECK(event->signal == SIGTERM);
  CHECK(event->exited_pid == 0);
}

TEST_CASE("a SIGTERM between the start of the watch and the wait is not lost") {
  StopWatch watch({});
  REQUIRE(terminate(process_id()));
  const auto event = watch.wait();
  REQUIRE(event);
  CHECK(event->signal == SIGTERM);
}

TEST_CASE("a terminated child ends by the signal", "[posix]") {
  auto child = spawn(Args{"/bin/sleep", "10"}, Output::discard, Output::discard);
  REQUIRE(child);
  CHECK(process_alive(child->pid));
  REQUIRE(terminate(child->pid));
  const auto status = wait_child(child->pid);
  REQUIRE(status);
  CHECK_FALSE(status->code);
  CHECK_FALSE(terminate(0));
}

TEST_CASE("page memory gives big and small blocks that can be written") {
  std::pmr::memory_resource* memory = page_memory();
  CHECK(memory->is_equal(*page_memory()));
  for (const std::size_t size : {std::size_t{24}, std::size_t{4} << 20}) {
    INFO(size);
    auto* block = static_cast<unsigned char*>(memory->allocate(size, 16));
    REQUIRE(block != nullptr);
    CHECK(reinterpret_cast<std::uintptr_t>(block) % 16 == 0);
    std::memset(block, 0xab, size);
    CHECK(block[size - 1] == 0xab);
    memory->deallocate(block, size, 16);
  }
}

}  // namespace
}  // namespace maior::os
