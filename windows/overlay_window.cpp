#include "pch.h"
#include "overlay_window.h"

#include <algorithm>
#include <functional>
#include <string>

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.System.h>

#include "winui_window.hpp"

namespace iris {

namespace {

using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;

BOOL CALLBACK CollectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM parameter) {
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (::GetMonitorInfoW(monitor, &info)) {
    auto bounds = reinterpret_cast<::RECT*>(parameter);
    ::UnionRect(bounds, bounds, &info.rcMonitor);
  }
  return TRUE;
}

::RECT VirtualDesktopBounds() {
  ::RECT bounds{};
  ::EnumDisplayMonitors(nullptr, nullptr, CollectMonitor, reinterpret_cast<LPARAM>(&bounds));
  return bounds;
}

constexpr int kMinDragPixels = 4;      // smaller releases count as a stray click
constexpr BYTE kDimAlpha = 110;         // whole-window dim, 0..255
constexpr float kToolbarWidth = 300;    // DIP estimate used only for clamping
constexpr float kToolbarHeight = 44;
constexpr float kBadgeHeight = 26;

Brush solid(BYTE a, BYTE r, BYTE g, BYTE b) {
  return SolidColorBrush(winrt::Microsoft::UI::ColorHelper::FromArgb(a, r, g, b));
}

RECT Normalize(POINT a, POINT b) {
  RECT r{};
  r.left = std::min(a.x, b.x);
  r.top = std::min(a.y, b.y);
  r.right = std::max(a.x, b.x);
  r.bottom = std::max(a.y, b.y);
  return r;
}

bool TooSmall(RECT const& r) {
  return r.right - r.left < kMinDragPixels || r.bottom - r.top < kMinDragPixels;
}

}  // namespace

OverlayWindow::OverlayWindow(ConfirmHandler on_confirm)
    : on_confirm_(std::move(on_confirm)) {}

OverlayWindow::~OverlayWindow() {
  if (window_) window_.Close();
}

void OverlayWindow::EnsureBuilt() {
  if (built_) return;
  built_ = true;

  window_ = Window{};
  // The overlay never shows a title bar or borders; it is moved and sized
  // only through SetWindowPos.
  window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);

  canvas_ = Canvas{};
  canvas_.Background(solid(255, 0, 0, 0));
  canvas_.IsTabStop(true);
  window_.Content(canvas_);

  selection_ = Shapes::Rectangle{};
  selection_.Fill(solid(60, 255, 255, 255));
  selection_.Stroke(solid(255, 255, 255, 255));
  selection_.StrokeThickness(1);
  selection_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(selection_);

  size_label_ = TextBlock{};
  size_label_.FontSize(13);
  size_label_.Foreground(solid(255, 255, 255, 255));
  size_badge_ = Border{};
  size_badge_.Background(solid(210, 20, 20, 24));
  size_badge_.Padding(Thickness{8, 3, 8, 3});
  size_badge_.CornerRadius(CornerRadius{4});
  size_badge_.Child(size_label_);
  size_badge_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(size_badge_);

  auto buttons = StackPanel{};
  buttons.Orientation(Orientation::Horizontal);
  buttons.Spacing(8);
  auto copy = Button{};
  copy.Content(winrt::box_value(L"复制并保存"));
  copy.Click([this](auto const&, auto const&) { Confirm(true); });
  auto save = Button{};
  save.Content(winrt::box_value(L"仅保存"));
  save.Click([this](auto const&, auto const&) { Confirm(false); });
  auto cancel = Button{};
  cancel.Content(winrt::box_value(L"取消"));
  cancel.Click([this](auto const&, auto const&) { Cancel(); });
  buttons.Children().Append(copy);
  buttons.Children().Append(save);
  buttons.Children().Append(cancel);
  toolbar_ = Border{};
  toolbar_.Background(solid(240, 28, 27, 31));
  toolbar_.CornerRadius(CornerRadius{8});
  toolbar_.Padding(Thickness{10, 8, 10, 8});
  toolbar_.Child(buttons);
  toolbar_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(toolbar_);

  // Pointer geometry always comes from GetCursorPos so the rectangle is in
  // physical virtual-desktop pixels regardless of per-monitor DPI.
  canvas_.PointerPressed([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    ::GetCursorPos(&anchor_);
    dragging_ = true;
    toolbar_.Visibility(Visibility::Collapsed);
    canvas_.CapturePointer(e.Pointer());
    UpdateSelection(anchor_);
    e.Handled(true);
  });
  canvas_.PointerMoved([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (!dragging_) return;
    POINT p{};
    ::GetCursorPos(&p);
    UpdateSelection(p);
    e.Handled(true);
  });
  canvas_.PointerReleased([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (!dragging_) return;
    dragging_ = false;
    canvas_.ReleasePointerCapture(e.Pointer());
    POINT p{};
    ::GetCursorPos(&p);
    UpdateSelection(p);
    if (TooSmall(selection_px_)) {
      Cancel();
      return;
    }
    toolbar_.Visibility(Visibility::Visible);
    PlaceChrome();
    e.Handled(true);
  });
  canvas_.RightTapped([this](auto const&, auto const& e) {
    Cancel();
    e.Handled(true);
  });

  auto bind = [this](winrt::Windows::System::VirtualKey key,
                     std::function<void()> action) {
    KeyboardAccelerator accelerator;
    accelerator.Key(key);
    accelerator.Invoked([action = std::move(action)](auto const&, auto const& args) {
      action();
      args.Handled(true);
    });
    canvas_.KeyboardAccelerators().Append(accelerator);
  };
  bind(winrt::Windows::System::VirtualKey::Escape, [this] { Cancel(); });
  bind(winrt::Windows::System::VirtualKey::Enter, [this] { Confirm(true); });
  bind(winrt::Windows::System::VirtualKey::C, [this] { Confirm(true); });
  bind(winrt::Windows::System::VirtualKey::S, [this] { Confirm(false); });

  // The overlay is a tool window dimmed through a uniform layered alpha;
  // WinUI cannot render per-pixel transparency, so the selection is
  // highlighted with a translucent fill rather than a clear hole.
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  auto const ex = ::GetWindowLongW(hwnd, GWL_EXSTYLE);
  ::SetWindowLongW(hwnd, GWL_EXSTYLE, ex | WS_EX_TOOLWINDOW | WS_EX_LAYERED);
  if (!::SetLayeredWindowAttributes(hwnd, 0, kDimAlpha, LWA_ALPHA)) {
    ::SetWindowLongW(hwnd, GWL_EXSTYLE, ex | WS_EX_TOOLWINDOW);
    canvas_.Background(solid(kDimAlpha, 0, 0, 0));
  }

  // Windows caps a window at the default maximum track size, which is tied
  // to the primary monitor; the overlay must span every monitor, so the
  // limit is raised to the whole virtual desktop.
  ::SetWindowSubclass(hwnd, TrackSubclass, 2, 0);
}

LRESULT CALLBACK OverlayWindow::TrackSubclass(HWND hwnd, UINT message, WPARAM wparam,
                                               LPARAM lparam, UINT_PTR, DWORD_PTR) {
  auto const result = ::DefSubclassProc(hwnd, message, wparam, lparam);
  if (message == WM_GETMINMAXINFO) {
    auto info = reinterpret_cast<MINMAXINFO*>(lparam);
    info->ptMaxPosition = {::GetSystemMetrics(SM_XVIRTUALSCREEN),
                           ::GetSystemMetrics(SM_YVIRTUALSCREEN)};
    info->ptMaxSize = {::GetSystemMetrics(SM_CXVIRTUALSCREEN),
                       ::GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    info->ptMaxTrackSize = info->ptMaxSize;
  }
  return result;
}

void OverlayWindow::Show() {
  EnsureBuilt();
  ResetSelection();

  window_.Activate();
  auto const app_window = window_.AppWindow();
  app_window.Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);
  app_window.Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .IsAlwaysOnTop(true);

  // WinUI applies its own initial size while the first XAML layout pass
  // runs, so the overlay is fitted to the whole virtual desktop twice:
  // immediately after activation and again once the dispatcher is idle.
  auto const fit = [this] {
    auto const hwnd = rivet::system::NativeWindowHandle(window_);
    // Monitor rectangles are always physical, unlike the virtual-screen
    // metrics which some runtime configurations report scaled.
    ::RECT bounds = VirtualDesktopBounds();
    auto const x = bounds.left;
    auto const y = bounds.top;
    auto const w = bounds.right - bounds.left;
    auto const h = bounds.bottom - bounds.top;
    (void)::SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h,
                         SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  };
  fit();
  (void)canvas_.Focus(FocusState::Programmatic);
  visible_ = true;
  window_.DispatcherQueue().TryEnqueue([fit] { fit(); });
}

void OverlayWindow::Hide() {
  if (!visible_) return;
  visible_ = false;
  dragging_ = false;
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  ::ShowWindow(hwnd, SW_HIDE);
}

void OverlayWindow::ResetSelection() {
  dragging_ = false;
  selection_px_ = RECT{};
  selection_.Visibility(Visibility::Collapsed);
  size_badge_.Visibility(Visibility::Collapsed);
  toolbar_.Visibility(Visibility::Collapsed);
}

void OverlayWindow::UpdateSelection(POINT current) {
  selection_px_ = Normalize(anchor_, current);
  if (TooSmall(selection_px_)) return;

  auto const scale = canvas_.XamlRoot().RasterizationScale();
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);
  auto const left = (selection_px_.left - origin.left) / scale;
  auto const top = (selection_px_.top - origin.top) / scale;
  auto const width = (selection_px_.right - selection_px_.left) / scale;
  auto const height = (selection_px_.bottom - selection_px_.top) / scale;

  Canvas::SetLeft(selection_, left);
  Canvas::SetTop(selection_, top);
  selection_.Width(width);
  selection_.Height(height);
  selection_.Visibility(Visibility::Visible);
  PlaceChrome();
}

// Positions the size badge and (when visible) the toolbar around the
// selection in DIPs, flipping to the other side at screen edges.
void OverlayWindow::PlaceChrome() {
  if (selection_.Visibility() != Visibility::Visible) return;

  auto const scale = canvas_.XamlRoot().RasterizationScale();
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);
  auto const left = (selection_px_.left - origin.left) / scale;
  auto const top = (selection_px_.top - origin.top) / scale;
  auto const width = (selection_px_.right - selection_px_.left) / scale;
  auto const height = (selection_px_.bottom - selection_px_.top) / scale;
  auto const extent_w = static_cast<float>(::GetSystemMetrics(SM_CXVIRTUALSCREEN)) / scale;
  auto const extent_h = static_cast<float>(::GetSystemMetrics(SM_CYVIRTUALSCREEN)) / scale;

  std::wstring const size_text = std::to_wstring(selection_px_.right - selection_px_.left) +
                                     L" × " + std::to_wstring(selection_px_.bottom - selection_px_.top);
  size_label_.Text(winrt::hstring(size_text));
  auto badge_top = (top >= kBadgeHeight + 8) ? (top - kBadgeHeight - 6) : (top + height + 6);
  Canvas::SetLeft(size_badge_, left);
  Canvas::SetTop(size_badge_, badge_top);
  size_badge_.Visibility(Visibility::Visible);

  if (toolbar_.Visibility() != Visibility::Visible) return;
  auto toolbar_left = left + width - kToolbarWidth;
  if (toolbar_left < 0) toolbar_left = 0;
  if (toolbar_left + kToolbarWidth > extent_w) toolbar_left = extent_w - kToolbarWidth;
  auto toolbar_top = top + height + 8;
  if (toolbar_top + kToolbarHeight > extent_h) toolbar_top = top - kToolbarHeight - 8;
  Canvas::SetLeft(toolbar_, toolbar_left);
  Canvas::SetTop(toolbar_, toolbar_top);
}

void OverlayWindow::Confirm(bool copy_to_clipboard) {
  if (!visible_ || TooSmall(selection_px_)) return;
  Decision decision;
  decision.physical = selection_px_;
  decision.copy_to_clipboard = copy_to_clipboard;
  Hide();
  on_confirm_(decision);
}

void OverlayWindow::Cancel() {
  if (!visible_) return;
  Hide();
}

}  // namespace iris
