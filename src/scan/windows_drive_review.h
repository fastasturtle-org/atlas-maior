#pragma once

#include <utility>

#include "scan/os.h"
#include "util/drive_review.h"

namespace maior::os {

// The handle opened after confirmation denies rename and deletion by another handle.
// A metadata-only check can never be used to enter or dispose of the directory.
class ReviewedDriveFolder {
 public:
  [[nodiscard]] static bool local_drive(std::string_view root);
  [[nodiscard]] static std::expected<ReviewedDriveFolder, std::error_code> open(
      const Dir& volume, std::string_view root, std::string_view name, bool for_removal);
  [[nodiscard]] const DriveReview& review() const { return review_; }
  [[nodiscard]] bool unchanged() const;
  [[nodiscard]] std::expected<Dir, std::error_code> enter() const;
  [[nodiscard]] std::expected<void, std::error_code> remove() const;

 private:
  ReviewedDriveFolder(Fd handle, DriveReview review, std::string name, bool for_removal)
      : handle_(std::move(handle)),
        review_(std::move(review)),
        name_(std::move(name)),
        for_removal_(for_removal) {}
  Fd handle_;
  DriveReview review_;
  std::string name_;
  bool for_removal_;
};

}  // namespace maior::os
