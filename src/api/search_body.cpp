#include "api/search_body.h"

#include "util/json.h"

namespace maior::api {

std::string search_body(std::uint64_t scan_id, const tree::Tree& tree,
                        const query::SearchResult& result) {
  JsonWriter w(JsonWriter::Style::compact);
  w.begin_object();
  w.integer("scan_id", scan_id);
  w.integer("total", result.total);
  w.boolean("truncated", result.total > result.items.size());
  w.begin_array("items");
  for (const tree::NodeRef node : result.items) {
    const tree::NodeRef parent = tree.parent(node);
    w.begin_object();
    w.integer("id", node.value());
    w.string("name", tree.name(node));
    w.integer("kind", tree.is_dir(node) ? 1 : 0);
    w.integer("parent_id", parent.value());
    w.string("parent_path", tree.path(parent));
    w.integer("allocated", tree.allocated(node));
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
