#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <thread>
#include <vector>

#include "api/api.h"
#include "query/search.h"
#include "server/service.h"
#include "support/sample_tree.h"
#include "util/json_value.h"

namespace maior::server {
namespace {

constexpr std::uint16_t kPort = 4321;
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

// Odd scans get one tree, even scans another, so an answer must fit the tree of its scan id.
tree::Tree tree_of_scan(std::uint64_t scan) {
  return test::random_tree(scan % 2 == 0 ? 11 : 12, scan % 2 == 0 ? 40000 : 30000);
}

TEST_CASE("searches during tree swaps each see one whole tree") {
  const query::SearchQuery query("f1");
  const std::array<std::uint64_t, 2> expected{
      query::search(tree_of_scan(2), query).total,
      query::search(tree_of_scan(1), query).total,
  };
  REQUIRE(expected[0] != expected[1]);

  std::atomic<std::uint64_t> scans{0};
  Service service(
      "/random",
      [&](const std::string&, ScanProgress&,
          std::stop_token) -> std::expected<ScanOutcome, std::string> {
        return ScanOutcome{.tree = tree_of_scan(++scans)};
      },
      [](const std::string&) { return true; });
  service.start_rescan();
  service.wait_until_idle();
  const api::Api api(service, api::AccessRules{.token = std::string(kToken), .port = kPort}, {});

  std::atomic<bool> stop{false};
  std::atomic<int> answers{0};
  std::atomic<int> wrong{0};
  std::vector<std::jthread> searchers;
  for (int i = 0; i < 4; ++i) {
    searchers.emplace_back([&] {
      while (!stop) {
        const api::Response response = api.handle(api::Request{
            .method = "GET",
            .path = "/api/v1/search",
            .params = {{"q", "f1"}, {"limit", "20"}},
            .host = std::format("127.0.0.1:{}", kPort),
            .token = std::string(kToken),
        });
        const auto body = parse_json(response.body);
        const bool fits = response.status == 200 && body &&
                          body->find("total")->number()->count ==
                              expected.at(body->find("scan_id")->number()->count.value_or(0) % 2);
        if (!fits) ++wrong;
        ++answers;
      }
    });
  }
  for (int i = 0; i < 40; ++i) {
    service.start_rescan();
    service.wait_until_idle();
  }
  stop = true;
  searchers.clear();
  CHECK(wrong == 0);
  CHECK(answers > 0);
  CHECK(service.status().ready->id == 41);
}

TEST_CASE("searches on many threads at once agree") {
  const tree::Tree tree = test::random_tree(4, 50000);
  const query::SearchQuery query("f2");
  const query::SearchResult one = query::search(tree, query, {.limit = 30, .threads = 1});
  std::atomic<int> differ{0};
  {
    std::vector<std::jthread> callers;
    for (int i = 0; i < 3; ++i) {
      callers.emplace_back([&] {
        for (int round = 0; round < 20; ++round) {
          const auto split = query::search(tree, query, {.limit = 30, .threads = 4});
          if (split.items != one.items || split.total != one.total) ++differ;
        }
      });
    }
  }
  CHECK(differ == 0);
}

}  // namespace
}  // namespace maior::server
