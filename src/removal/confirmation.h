#pragma once

#include <cstdint>
#include <stop_token>
#include <string>
#include <vector>

#include "removal/set_folders.h"

namespace maior::removal {

struct Question {
  std::string host;  // the name of the SSH host that the human gave; empty: this machine
  std::string path;
  bool dir = false;
  std::uint64_t allocated = 0;
  std::uint64_t files = 0;
};

struct SetPlace {
  std::string path;
  std::uint64_t allocated = 0;
};

// The whole delete set in one question: the places in the tree, their sizes without the kept
// items, the largest places by name, and the folders that hold all of them.
struct SetQuestion {
  std::string host;  // as in Question
  std::uint64_t places = 0;
  std::uint64_t allocated = 0;
  std::uint64_t files = 0;
  std::vector<SetPlace> largest;   // at most kSetDialogPaths, largest first
  std::vector<SetFolder> folders;  // all places by folder, home as "~" (set_folders.h)
  std::uint64_t kept = 0;
};

inline constexpr std::size_t kSetDialogPaths = 3;

enum class Answer { remove, keep };

// The human's yes for one delete or one delete set. The product wires the system dialog (dialog.h)
// and nothing else.
class Confirmation {
 public:
  virtual ~Confirmation() = default;
  // Blocks until the answer. A stop request must end the wait with keep.
  [[nodiscard]] virtual Answer ask(const Question& question, std::stop_token stop) = 0;
  [[nodiscard]] virtual Answer ask(const SetQuestion& question, std::stop_token stop) = 0;
};

}  // namespace maior::removal
