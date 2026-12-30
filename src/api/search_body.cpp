#include "api/search_body.h"

#include "util/json.h"

namespace maior::api {

std::string search_body(std::uint64_t scan_id, const tree::Tree& tree,
                        const query::SearchResult& result) {
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_object();
  w.key("scan_id");
  w.integer(scan_id);
  w.key("total");
  w.integer(result.total);
  w.key("truncated");
  w.boolean(result.total > result.items.size());
  w.key("items");
  w.begin_array();
  for (const tree::NodeRef node : result.items) {
    const tree::NodeRef parent = tree.parent(node);
    w.begin_object();
    w.key("id");
    w.integer(node.value());
    w.key("name");
    w.string(tree.name(node));
    w.key("kind");
    w.integer(tree.is_dir(node) ? 1 : 0);
    w.key("parent_id");
    w.integer(parent.value());
    w.key("parent_path");
    w.string(tree.path(parent));
    w.key("allocated");
    w.integer(tree.allocated(node));
    w.key("modified");
    if (const auto modified = tree.modified(node)) {
      w.integer(*modified);
    } else {
      w.null();
    }
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text();
}

}  // namespace maior::api
