#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace iris {

// A notification-area (tray) icon with its own tool window parked off-screen,
// so the icon keeps working while the main window is hidden. Left click
// activates the owner; right click asks the owner to show its menu (the
// owner draws it as a XAML window, so it matches the rest of the product).
class TrayIcon {
 public:
  using ActivateHandler = std::function<void()>;
  using MenuHandler = std::function<void(POINT screen)>;

  TrayIcon() = default;
  TrayIcon(TrayIcon const&) = delete;
  TrayIcon& operator=(TrayIcon const&) = delete;
  ~TrayIcon();

  // `tooltip` is limited to 128 characters by the shell. Returns false when
  // the shell refuses the icon (the owner then carries on without a tray).
  bool Show(std::wstring const& tooltip, HICON icon);
  void Remove();
  void SetTooltip(std::wstring const& tooltip);
  bool visible() const { return added_; }
  HWND hwnd() const { return hwnd_; }

  ActivateHandler on_activate;
  MenuHandler on_menu;

 private:
  static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  HWND hwnd_{};
  HICON icon_{};
  bool class_registered_{false};
  bool added_{false};
  UINT taskbar_created_message_{0};
};

}  // namespace iris
