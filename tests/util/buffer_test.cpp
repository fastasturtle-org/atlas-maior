#include "util/buffer.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <utility>

#include "support/counting_memory.h"

namespace maior {
namespace {

TEST_CASE("a buffer takes one block and gives it back") {
  test::CountingMemory memory;
  {
    Buffer<std::uint64_t> buffer(100, &memory);
    CHECK(buffer.size() == 100);
    CHECK(memory.blocks() == 1);
    CHECK(memory.bytes() == 800);
    CHECK(buffer[99] == 0);
    buffer[99] = 7;
    CHECK(*(buffer.end() - 1) == 7);
  }
  CHECK(memory.blocks() == 0);
  CHECK(memory.bytes() == 0);
}

TEST_CASE("moving a buffer moves its block") {
  test::CountingMemory memory;
  Buffer<char> first(std::span<const char>(std::array{'a', 'b', 'c'}), &memory);
  const char* data = first.data();
  Buffer<char> second = std::move(first);
  CHECK(second.data() == data);
  CHECK(first.empty());  // NOLINT(bugprone-use-after-move)
  CHECK(memory.total_blocks() == 1);

  Buffer<char> third;
  third = std::move(second);
  CHECK(third.data() == data);
  CHECK(third[2] == 'c');
  CHECK(memory.total_blocks() == 1);
  third = Buffer<char>();
  CHECK(memory.blocks() == 0);
}

TEST_CASE("an empty buffer takes nothing") {
  test::CountingMemory memory;
  const Buffer<int> buffer(0, &memory);
  CHECK(buffer.empty());
  CHECK(memory.total_blocks() == 0);
}

}  // namespace
}  // namespace maior
