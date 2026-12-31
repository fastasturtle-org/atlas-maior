#if defined(_WIN32)
#include "scan/windows_util.h"
#else
#include <sys/mman.h>
#endif

#include <algorithm>
#include <array>
#include <new>
#include <utility>

#include "scan/os.h"

namespace maior::os {

EntryBuffer::EntryBuffer(std::size_t size)
    : words_((std::max<std::size_t>(size, 4096) + 7) / sizeof(std::uint64_t)) {}

std::span<std::byte> EntryBuffer::bytes() { return std::as_writable_bytes(std::span(words_)); }

bool read_exact(const Fd& fd, std::span<std::byte> bytes) {
  std::span<char> remaining(reinterpret_cast<char*>(bytes.data()), bytes.size());
  while (!remaining.empty()) {
    const auto count = read_some(fd, remaining);
    if (!count || *count == 0) return false;
    remaining = remaining.subspan(*count);
  }
  return true;
}

std::expected<std::string, std::error_code> read_all(const Fd& fd) {
  std::string text;
  std::array<char, 16 * 1024> chunk{};
  while (true) {
    const auto count = read_some(fd, chunk);
    if (!count) return std::unexpected(count.error());
    if (*count == 0) return text;
    text.append(chunk.data(), *count);
  }
}

std::expected<CommandOutput, std::error_code> run_command(std::span<const std::string> argv,
                                                          Output err) {
  auto child = spawn(argv, Output::capture, err);
  if (!child) return std::unexpected(child.error());
  auto text = read_all(child->output);
  auto status = wait_child(child->pid);
  if (!text) return std::unexpected(text.error());
  if (!status) return std::unexpected(status.error());
  return CommandOutput{.status = *status, .text = std::move(*text)};
}

std::expected<StopEvent, std::error_code> wait_for_stop(std::span<const int> pids) {
  StopWatch watch(pids);
  return watch.wait();
}

namespace {

class PageMemory final : public std::pmr::memory_resource {
 private:
  static constexpr std::size_t kSmall = 256 * 1024;

  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    if (bytes < kSmall) return std::pmr::new_delete_resource()->allocate(bytes, alignment);
#if defined(_WIN32)
    void* block = ::VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (block == nullptr) throw std::bad_alloc();
#else
    void* block = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (block == MAP_FAILED) throw std::bad_alloc();
#endif
    return block;
  }

  void do_deallocate(void* block, std::size_t bytes, std::size_t alignment) override {
    if (bytes < kSmall) {
      std::pmr::new_delete_resource()->deallocate(block, bytes, alignment);
    } else {
#if defined(_WIN32)
      ::VirtualFree(block, 0, MEM_RELEASE);
#else
      ::munmap(block, bytes);
#endif
    }
  }

  [[nodiscard]] bool do_is_equal(const memory_resource& other) const noexcept override {
    return this == &other;
  }
};

}  // namespace

std::pmr::memory_resource* page_memory() {
  static PageMemory memory;
  return &memory;
}

}  // namespace maior::os
