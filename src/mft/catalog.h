#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "mft/protocol.h"
#include "mft/reader.h"

namespace maior::mft {

struct Child {
  Frame frame;
  std::string name;
};

// Used only inside the reader. A caller must first open the containing directory
// under the interactive user's token. Incomplete directories require a live listing.
class Catalog {
 public:
  bool load(const Geometry& geometry, const ReadVolume& source, FunctionRef<bool()> cancelled);
  [[nodiscard]] ReaderExit failure() const { return failure_; }
  [[nodiscard]] Layout layout() const { return layout_; }
  // Match the raw records against the live versioned directory entries from Windows.
  // A new name invalidates the parent. A lost or changed name cannot pass the lookup.
  void observe(std::uint64_t id, std::uint64_t parent, std::int64_t usn, std::u16string_view name,
               bool directory, bool reparse);
  [[nodiscard]] bool children(const os::DirInfo& parent, std::vector<Child>& out,
                              ListingMask* reasons = nullptr) const;

 private:
  static constexpr std::uint32_t kEnd = UINT32_MAX;
  // An omitted row uses its unused index for the child record's sequence
  // and reasons. A live name can then be matched even if it moved.
  static constexpr std::uint32_t kOmitted = 1u << 31;
  static_assert(kMaxEntries < kOmitted);
  static_assert(listing_bit(ListingReason::incomplete_child) < (1u << 14));
  struct Folder {
    std::uint32_t first = kEnd;
    std::uint32_t row = kEnd;
    UnixTime modified = kNoTime;
    std::uint16_t sequence = 0;
    std::uint16_t reasons = 0;
  };
  static_assert(sizeof(Folder) == 16);
  struct Row {
    std::uint64_t id;
    std::uint64_t parent;
    std::int64_t usn;
    std::uint64_t logical;
    std::uint64_t allocated;
    UnixTime created;
    UnixTime modified;
    std::uint32_t next;
    std::uint32_t offset;
    std::uint16_t length;
    bool dir;
    bool current = false;
  };
  bool add(const RecordFacts& record, const ParseOutput& names);
  bool reject(ReaderExit error) {
    failure_ = error;
    return false;
  }
  ReaderExit failure_ = ReaderExit::table;
  Layout layout_ = Layout::unknown;
  std::vector<Folder> folders_;
  std::vector<Row> rows_;
  std::u16string names_;
};

}  // namespace maior::mft
