#include "pch.h"
#include "tray_icon.h"

#include <shellapi.h>

namespace iris {

namespace {

constexpr UINT kCallbackMessage = WM_APP + 1;
constexpr UINT kTrayIconId = 1;
wchar_t const* const kClassName = L"IrisTrayWindow";

}  // namespace

TrayIcon::~TrayIcon() { Remove(); }

bool TrayIcon::Show(std::wstring const& tooltip, HICON icon) {
  if (!hwnd_) {
    taskbar_created_message_ = ::RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW klass{};
    klass.style = 0;
    klass.lpfnWndProc = &TrayIcon::Proc;
    klass.hInstance = ::GetModuleHandleW(nullptr);
    klass.lpszClassName = kClassName;
    class_registered_ = ::RegisterClassW(&klass) != 0;
    if (!class_registered_ && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    // A tool window parked off-screen and kept "visible": WS_EX_TOOLWINDOW
    // keeps it off the taskbar and the alt-tab list, and a visible window
    // can take the foreground when the owner's menu needs it.
    hwnd_ = ::CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"IrisTray", WS_POPUP, -10000, -10000, 1,
                              1, nullptr, nullptr, klass.hInstance, this);
    if (!hwnd_) return false;
    ::ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  }
  if (!icon) {
    icon = static_cast<HICON>(
        ::LoadImageW(nullptr, IDI_APPLICATION, IMAGE_ICON, 0, 0, LR_SHARED | LR_DEFAULTSIZE));
  }
  icon_ = icon;

  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayIconId;
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  data.uCallbackMessage = kCallbackMessage;
  data.hIcon = icon_;
  wcsncpy_s(data.szTip, tooltip.c_str(), _TRUNCATE);
  // The icon may already be known to the shell (re-adding after Explorer
  // restarts); NIM_MODIFY covers that case.
  if (::Shell_NotifyIconW(NIM_MODIFY, &data)) {
    added_ = true;
    return true;
  }
  added_ = ::Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
  return added_;
}

void TrayIcon::SetTooltip(std::wstring const& tooltip) {
  if (!added_) return;
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayIconId;
  data.uFlags = NIF_TIP;
  wcsncpy_s(data.szTip, tooltip.c_str(), _TRUNCATE);
  (void)::Shell_NotifyIconW(NIM_MODIFY, &data);
}

void TrayIcon::Remove() {
  if (added_) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd_;
    data.uID = kTrayIconId;
    (void)::Shell_NotifyIconW(NIM_DELETE, &data);
    added_ = false;
  }
  if (hwnd_) {
    ::DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

LRESULT CALLBACK TrayIcon::Proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* self = reinterpret_cast<TrayIcon*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto const* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    self = static_cast<TrayIcon*>(create->lpCreateParams);
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    return ::DefWindowProcW(hwnd, message, wparam, lparam);
  }
  if (!self) return ::DefWindowProcW(hwnd, message, wparam, lparam);
  if (self->taskbar_created_message_ && message == self->taskbar_created_message_) {
    // Explorer restarted: the shell forgot every icon, so add ours again.
    self->added_ = false;
    (void)self->Show(L"Iris", self->icon_);
    return 0;
  }
  if (message == kCallbackMessage) {
    auto const event = LOWORD(lparam);
    POINT cursor{};
    ::GetCursorPos(&cursor);
    switch (event) {
      case WM_LBUTTONUP:
      case NIN_SELECT:
        if (self->on_activate) self->on_activate();
        return 0;
      case WM_RBUTTONUP:
      case WM_CONTEXTMENU:
        // Only on the button-up: a menu opened on the down would be closed
        // again by the up that follows.
        if (self->on_menu) self->on_menu(cursor);
        return 0;
      default:
        break;
    }
  }
  return ::DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace iris
