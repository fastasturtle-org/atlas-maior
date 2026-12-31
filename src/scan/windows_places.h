#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "scan/windows_desktop.h"

namespace maior::os::win {

struct FolderChoice {
  std::filesystem::path path;
  WindowLaunch launch = WindowLaunch::command;
};

struct Place {
  enum class Icon { home, drive, folder };
  std::wstring name;
  std::wstring path;
  Icon icon = Icon::folder;
};

[[nodiscard]] std::vector<Place> local_places();
[[nodiscard]] bool dark_appearance();
[[nodiscard]] std::wstring display_place(std::wstring_view raw);
[[nodiscard]] std::optional<std::filesystem::path> browse_folder(HWND parent);

struct WindowArt;

class PlacesWindow {
 public:
  enum Control { browse = 101, places, recents, clear };
  using Picker = std::optional<std::filesystem::path> (*)(HWND);

  PlacesWindow(std::filesystem::path data, std::vector<Place> shortcuts, Picker picker);
  PlacesWindow(const PlacesWindow&) = delete;
  PlacesWindow& operator=(const PlacesWindow&) = delete;
  ~PlacesWindow();

  [[nodiscard]] HWND create(HINSTANCE instance, bool dark);
  [[nodiscard]] std::optional<FolderChoice> run();
  [[nodiscard]] bool handle(const MSG& message);
  [[nodiscard]] const std::optional<FolderChoice>& choice() const { return choice_; }

 private:
  static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK child_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
  LRESULT message(UINT, WPARAM, LPARAM);
  bool create_children();
  void layout();
  void refresh(bool dark);
  void set_items(Control id, const std::vector<Place>& items);
  void activate(int id);
  void select_path(const std::filesystem::path& path);
  void hover(int id, int row);
  void paint(HDC dc);
  void draw(const DRAWITEMSTRUCT& item);

  HWND hwnd_ = nullptr;
  HWND tip_ = nullptr;
  std::wstring tip_text_;
  HICON icon_ = nullptr;
  std::filesystem::path data_;
  std::vector<Place> shortcuts_;
  std::vector<Place> recent_;
  Picker picker_;
  std::optional<FolderChoice> choice_;
  int hot_ = 0;
  int row_ = -1;
  int pressed_row_ = -1;
  int pressed_list_ = 0;
  bool failed_ = false;
  bool picking_ = false;
  std::unique_ptr<WindowArt> art_;
};

}  // namespace maior::os::win
