#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "support/files.h"

namespace maior::test {

// A disk image that hdiutil makes and mounts (macOS, no root); detached even when a check fails.
class MountedImage {
 public:
  static std::optional<std::filesystem::path> attach(const std::filesystem::path& image,
                                                     const std::filesystem::path& mount_point) {
    const auto created =
        run_command("hdiutil create -quiet -size 8m -fs APFS -volname maior-test " + quoted(image));
    if (created.exit_code != 0) return std::nullopt;
    const auto attached = run_command("hdiutil attach -quiet -nobrowse -mountpoint " +
                                      quoted(mount_point) + " " + quoted(image));
    if (attached.exit_code != 0) return std::nullopt;
    return mount_point;
  }

  explicit MountedImage(std::filesystem::path mount_point) : mount_point_(std::move(mount_point)) {}
  MountedImage(const MountedImage&) = delete;
  MountedImage& operator=(const MountedImage&) = delete;
  ~MountedImage() {
    const auto mount = quoted(mount_point_);
    if (run_command("hdiutil detach -quiet " + mount).exit_code != 0) {
      (void)run_command("hdiutil detach -quiet -force " + mount);
    }
  }

 private:
  std::filesystem::path mount_point_;
};

}  // namespace maior::test
