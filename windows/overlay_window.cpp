#include "pch.h"
#include "overlay_window.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Text.h>

#include "winui_window.hpp"

namespace iris {

namespace {

using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;
using namespace winrt::Microsoft::UI::Xaml::Shapes;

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
constexpr float kToolbarWidth = 640;    // DIP estimate used only for clamping
constexpr float kToolbarHeight = 92;
constexpr float kBadgeHeight = 26;
constexpr int kDefaultTextSize = 20;    // physical px, same as the engine

struct ToolSpec {
  Tool tool;
  wchar_t const* label;
};

ToolSpec const kTools[] = {
    {Tool::Rect, L"矩形 1"},   {Tool::Ellipse, L"椭圆 2"}, {Tool::Arrow, L"箭头 3"},
    {Tool::Text, L"文字 4"},   {Tool::Mosaic, L"马赛克 5"}, {Tool::Color, L"取色 6"},
};

wchar_t const* kColors[] = {L"#F0433A", L"#FFB020", L"#22C55E", L"#3B82F6", L"#111111"};

Brush solid(BYTE a, BYTE r, BYTE g, BYTE b) {
  return SolidColorBrush(winrt::Microsoft::UI::ColorHelper::FromArgb(a, r, g, b));
}

// "#RRGGBB" -> an opaque brush.
Brush BrushOf(std::string const& hex) {
  auto const part = [&](std::size_t i) {
    return static_cast<BYTE>(std::stoi(hex.substr(i, 2), nullptr, 16));
  };
  return solid(255, part(1), part(3), part(5));
}

std::string ToUtf8(std::wstring const& wide) {
  auto const size = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                          nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size,
                        nullptr, nullptr);
  return out;
}

// Escapes a string for a JSON string literal.
std::string JsonEscape(std::string const& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char const c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += c;
        }
    }
  }
  return out;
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

std::string ShapesToJson(std::vector<Shape> const& shapes) {
  std::string out = "[";
  bool first = true;
  for (auto const& s : shapes) {
    if (!first) out += ",";
    first = false;
    std::string const color = "\"" + s.color + "\"";
    RECT const r = Normalize(s.a, s.b);
    switch (s.tool) {
      case Tool::Rect:
      case Tool::Ellipse:
        out += std::string("{\"type\":\"") + (s.tool == Tool::Rect ? "rect" : "ellipse") +
               "\",\"x\":" + std::to_string(r.left) + ",\"y\":" + std::to_string(r.top) +
               ",\"width\":" + std::to_string(r.right - r.left) +
               ",\"height\":" + std::to_string(r.bottom - r.top) + ",\"color\":" + color +
               ",\"stroke\":" + std::to_string(s.stroke) + "}";
        break;
      case Tool::Arrow:
        out += "{\"type\":\"arrow\",\"x\":" + std::to_string(s.a.x) + ",\"y\":" + std::to_string(s.a.y) +
               ",\"x2\":" + std::to_string(s.b.x) + ",\"y2\":" + std::to_string(s.b.y) +
               ",\"color\":" + color + ",\"stroke\":" + std::to_string(s.stroke) + "}";
        break;
      case Tool::Text:
        out += "{\"type\":\"text\",\"x\":" + std::to_string(s.a.x) + ",\"y\":" + std::to_string(s.a.y) +
               ",\"text\":\"" + JsonEscape(ToUtf8(s.text)) + "\",\"color\":" + color +
               ",\"size\":" + std::to_string(kDefaultTextSize) + "}";
        break;
      case Tool::Mosaic:
        out += "{\"type\":\"mosaic\",\"x\":" + std::to_string(r.left) + ",\"y\":" + std::to_string(r.top) +
               ",\"width\":" + std::to_string(r.right - r.left) +
               ",\"height\":" + std::to_string(r.bottom - r.top) + "}";
        break;
      case Tool::Select:
      case Tool::Color:
        break;  // not shapes
    }
  }
  return out + "]";
}

OverlayWindow::OverlayWindow(ConfirmHandler on_confirm, ColorHandler on_color)
    : on_confirm_(std::move(on_confirm)), on_color_(std::move(on_color)) {}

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
  canvas_.Children().Append(selection_);  // kChromeCount 0

  size_label_ = TextBlock{};
  size_label_.FontSize(13);
  size_label_.Foreground(solid(255, 255, 255, 255));
  size_badge_ = Border{};
  size_badge_.Background(solid(210, 20, 20, 24));
  size_badge_.Padding(Thickness{8, 3, 8, 3});
  size_badge_.CornerRadius(CornerRadius{4});
  size_badge_.Child(size_label_);
  size_badge_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(size_badge_);  // kChromeCount 1

  BuildToolbar();
  canvas_.Children().Append(toolbar_);  // kChromeCount 2

  // Pointer geometry always comes from GetCursorPos so the rectangle is in
  // physical virtual-desktop pixels regardless of per-monitor DPI.
  canvas_.PointerPressed([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    POINT p{};
    ::GetCursorPos(&p);
    if (HasSelection()) {
      if (tool_ == Tool::Select) return;
      if (tool_ == Tool::Text) {
        OpenTextBox(p);
        return;
      }
      if (tool_ == Tool::Color) {
        on_color_(p);
        return;
      }
      BeginShape(p);
      canvas_.CapturePointer(e.Pointer());
      e.Handled(true);
      return;
    }
    anchor_ = p;
    dragging_ = true;
    toolbar_.Visibility(Visibility::Collapsed);
    canvas_.CapturePointer(e.Pointer());
    UpdateSelection(anchor_);
    e.Handled(true);
  });
  canvas_.PointerMoved([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (!dragging_ && !drawing_) return;
    POINT p{};
    ::GetCursorPos(&p);
    if (drawing_) {
      UpdateShape(p);
    } else {
      UpdateSelection(p);
    }
    e.Handled(true);
  });
  canvas_.PointerReleased([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (drawing_) {
      canvas_.ReleasePointerCapture(e.Pointer());
      CommitShape();
      e.Handled(true);
      return;
    }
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
    if (drawing_ || text_box_ != nullptr) {
      DiscardDraft();
    } else {
      Cancel();
    }
    e.Handled(true);
  });

  auto bind = [this](winrt::Windows::System::VirtualKey key,
                     winrt::Windows::System::VirtualKeyModifiers modifiers,
                     std::function<void()> action) {
    KeyboardAccelerator accelerator;
    accelerator.Key(key);
    accelerator.Modifiers(modifiers);
    accelerator.Invoked([action = std::move(action)](auto const&, auto const& args) {
      action();
      args.Handled(true);
    });
    canvas_.KeyboardAccelerators().Append(accelerator);
  };
  using VK = winrt::Windows::System::VirtualKey;
  using Mod = winrt::Windows::System::VirtualKeyModifiers;
  // While a text box is open the keystrokes belong to it (Enter commits,
  // Esc discards); every other accelerator waits.
  bind(VK::Escape, Mod::None, [this] { text_box_ != nullptr ? DiscardDraft() : Cancel(); });
  bind(VK::Enter, Mod::None, [this] { text_box_ != nullptr ? CommitText() : Confirm(Action::CopySave); });
  bind(VK::C, Mod::None, [this] { if (text_box_ == nullptr) Confirm(Action::CopySave); });
  bind(VK::S, Mod::None, [this] { if (text_box_ == nullptr) Confirm(Action::SaveOnly); });
  bind(VK::P, Mod::None, [this] { if (text_box_ == nullptr) Confirm(Action::Pin); });
  bind(VK::Z, Mod::Control, [this] { if (text_box_ == nullptr) Undo(); });
  bind(VK::Number1, Mod::None, [this] { SelectTool(Tool::Rect); });
  bind(VK::Number2, Mod::None, [this] { SelectTool(Tool::Ellipse); });
  bind(VK::Number3, Mod::None, [this] { SelectTool(Tool::Arrow); });
  bind(VK::Number4, Mod::None, [this] { SelectTool(Tool::Text); });
  bind(VK::Number5, Mod::None, [this] { SelectTool(Tool::Mosaic); });
  bind(VK::Number6, Mod::None, [this] { SelectTool(Tool::Color); });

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

void OverlayWindow::BuildToolbar() {
  auto panel = StackPanel{};
  panel.Spacing(6);

  // Row 1: tools, undo, color.
  auto tools = StackPanel{};
  tools.Orientation(Orientation::Horizontal);
  tools.Spacing(4);
  for (auto const& spec : kTools) {
    auto button = Button{};
    button.Content(winrt::box_value(spec.label));
    button.Padding(Thickness{10, 4, 10, 4});
    button.Tag(winrt::box_value(static_cast<int>(spec.tool)));
    button.Click([this](winrt::Windows::Foundation::IInspectable const& sender, auto const&) {
      SelectTool(static_cast<Tool>(winrt::unbox_value<int>(sender.as<Button>().Tag())));
    });
    tool_buttons_.push_back(button);
    tools.Children().Append(button);
  }
  auto undo = Button{};
  undo.Content(winrt::box_value(L"撤销 Ctrl+Z"));
  undo.Click([this](auto const&, auto const&) { Undo(); });
  tools.Children().Append(undo);

  color_box_ = ComboBox{};
  color_box_.Width(72);
  ToolTipService::SetToolTip(color_box_, winrt::box_value(L"颜色"));
  for (auto const* hex : kColors) {
    auto item = ComboBoxItem{};
    auto swatch = Border{};
    swatch.Width(40);
    swatch.Height(14);
    swatch.CornerRadius(CornerRadius{3});
    swatch.Background(BrushOf(ToUtf8(hex)));
    item.Content(swatch);
    item.Tag(winrt::box_value(std::wstring(hex)));
    color_box_.Items().Append(item);
  }
  color_box_.SelectedIndex(0);
  tools.Children().Append(color_box_);
  panel.Children().Append(tools);

  // Row 2: what to do with the selection.
  auto actions = StackPanel{};
  actions.Orientation(Orientation::Horizontal);
  actions.Spacing(8);
  auto make = [&](wchar_t const* label, Action action) {
    auto button = Button{};
    button.Content(winrt::box_value(label));
    button.Click([this, action](auto const&, auto const&) { Confirm(action); });
    actions.Children().Append(button);
  };
  make(L"复制并保存 Enter", Action::CopySave);
  make(L"仅保存 S", Action::SaveOnly);
  make(L"贴图 P", Action::Pin);
  auto cancel = Button{};
  cancel.Content(winrt::box_value(L"取消 Esc"));
  cancel.Click([this](auto const&, auto const&) { Cancel(); });
  actions.Children().Append(cancel);
  panel.Children().Append(actions);

  toolbar_ = Border{};
  toolbar_.Background(solid(244, 28, 27, 31));
  toolbar_.CornerRadius(CornerRadius{8});
  toolbar_.Padding(Thickness{10, 8, 10, 8});
  toolbar_.Child(panel);
  toolbar_.Visibility(Visibility::Collapsed);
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
  visible_ = true;
  // Keyboard focus is what makes Esc/Enter/C/S/P and the digit keys work;
  // the canvas is only focusable once it is loaded, so the first attempt is
  // retried on the dispatcher as well.
  auto const focus = [this] {
    try {
      (void)canvas_.Focus(FocusState::Programmatic);
      return true;
    } catch (winrt::hresult_error const&) {
      return false;
    }
  };
  if (!focus()) {
    window_.DispatcherQueue().TryEnqueue([focus, fit] {
      fit();
      (void)focus();
    });
  } else {
    window_.DispatcherQueue().TryEnqueue([fit] { fit(); });
  }
}

void OverlayWindow::Hide() {
  if (!visible_) return;
  visible_ = false;
  dragging_ = false;
  drawing_ = false;
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  ::ShowWindow(hwnd, SW_HIDE);
}

bool OverlayWindow::HasSelection() const {
  return selection_.Visibility() == Visibility::Visible && !TooSmall(selection_px_);
}

double OverlayWindow::Dips() const { return canvas_.XamlRoot().RasterizationScale(); }

POINT OverlayWindow::ClampToSelection(POINT physical) const {
  POINT out{};
  out.x = std::clamp(physical.x, selection_px_.left, selection_px_.right);
  out.y = std::clamp(physical.y, selection_px_.top, selection_px_.bottom);
  return out;
}

void OverlayWindow::ResetSelection() {
  dragging_ = false;
  drawing_ = false;
  DiscardDraft();
  // Shapes sit right after the chrome; remove them back to front.
  while (!shape_element_counts_.empty()) Undo();
  selection_px_ = RECT{};
  selection_.Visibility(Visibility::Collapsed);
  size_badge_.Visibility(Visibility::Collapsed);
  toolbar_.Visibility(Visibility::Collapsed);
  SelectTool(Tool::Select);
}

void OverlayWindow::SelectTool(Tool tool) {
  tool_ = tool;
  for (auto const& button : tool_buttons_) {
    button.FontWeight(tool == static_cast<Tool>(winrt::unbox_value<int>(button.Tag()))
                          ? winrt::Windows::UI::Text::FontWeights::Bold()
                          : winrt::Windows::UI::Text::FontWeights::Normal());
  }
}

void OverlayWindow::UpdateSelection(POINT current) {
  selection_px_ = Normalize(anchor_, current);
  if (TooSmall(selection_px_)) return;

  auto const scale = Dips();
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

  auto const scale = Dips();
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

void OverlayWindow::AddElement(UIElement const& element, uint32_t shape_index) {
  // `shape_index` is the number of committed shapes the element follows; a
  // draft passes shapes_.size() and lands after every committed element.
  uint32_t offset = kChromeCount;
  for (uint32_t i = 0; i < shape_index && i < shape_element_counts_.size(); ++i) {
    offset += shape_element_counts_[i];
  }
  canvas_.Children().InsertAt(offset, element);
}

void OverlayWindow::EraseElement(uint32_t shape_index) {
  uint32_t offset = kChromeCount;
  for (uint32_t i = 0; i < shape_index && i < shape_element_counts_.size(); ++i) {
    offset += shape_element_counts_[i];
  }
  if (offset < canvas_.Children().Size()) canvas_.Children().RemoveAt(offset);
}

// Erases every draft element (they sit right after the committed ones).
void OverlayWindow::ClearDraftVisuals() {
  while (!draft_elements_.empty()) {
    EraseElement(static_cast<uint32_t>(shape_element_counts_.size()));
    draft_elements_.pop_back();
  }
}

void OverlayWindow::BeginShape(POINT physical) {
  DiscardDraft();
  draft_ = Shape{};
  draft_.tool = tool_;
  draft_.color = CurrentColor();
  draft_.a = ClampToSelection(physical);
  draft_.b = draft_.a;
  drawing_ = true;
  UpdateShape(draft_.b);
}

std::string OverlayWindow::CurrentColor() const {
  if (color_box_ == nullptr || color_box_.SelectedItem() == nullptr) return "#F0433A";
  return ToUtf8(winrt::unbox_value<winrt::hstring>(color_box_.SelectedItem().as<ComboBoxItem>().Tag()).c_str());
}

void OverlayWindow::UpdateShape(POINT physical) {
  draft_.b = ClampToSelection(physical);
  // Rebuild the draft: at most two small elements, cheaper than diffing.
  ClearDraftVisuals();

  auto const scale = Dips();
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);
  // Selection-local physical -> overlay DIPs.
  auto const dip = [&](POINT p) {
    return winrt::Windows::Foundation::Point(
        static_cast<float>((selection_px_.left + p.x - origin.left) / scale),
        static_cast<float>((selection_px_.top + p.y - origin.top) / scale));
  };
  auto const a = dip(draft_.a);
  auto const b = dip(draft_.b);
  auto const stroke = static_cast<float>(draft_.stroke) / static_cast<float>(scale);
  Brush const ink = BrushOf(draft_.color);
  auto const transparent = SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent());

  switch (draft_.tool) {
    case Tool::Rect:
    case Tool::Mosaic: {
      auto rect = Shapes::Rectangle{};
      rect.Width(std::abs(b.X - a.X));
      rect.Height(std::abs(b.Y - a.Y));
      Canvas::SetLeft(rect, std::min(a.X, b.X));
      Canvas::SetTop(rect, std::min(a.Y, b.Y));
      if (draft_.tool == Tool::Mosaic) {
        // A flat grey tile; the engine pixelates the real pixels.
        rect.Fill(solid(165, 128, 128, 128));
        rect.Stroke(solid(220, 255, 255, 255));
        rect.StrokeThickness(1);
      } else {
        rect.Fill(transparent);
        rect.Stroke(ink);
        rect.StrokeThickness(stroke);
      }
      draft_elements_.push_back(rect);
      break;
    }
    case Tool::Ellipse: {
      auto ellipse = Shapes::Ellipse{};
      ellipse.Width(std::abs(b.X - a.X));
      ellipse.Height(std::abs(b.Y - a.Y));
      Canvas::SetLeft(ellipse, std::min(a.X, b.X));
      Canvas::SetTop(ellipse, std::min(a.Y, b.Y));
      ellipse.Fill(transparent);
      ellipse.Stroke(ink);
      ellipse.StrokeThickness(stroke);
      draft_elements_.push_back(ellipse);
      break;
    }
    case Tool::Arrow: {
      // Same head as the engine: 4 × stroke long (at least 12 px), half as wide.
      auto const dx = static_cast<double>(draft_.b.x) - draft_.a.x;
      auto const dy = static_cast<double>(draft_.b.y) - draft_.a.y;
      auto const len = std::sqrt(dx * dx + dy * dy);
      if (len < 1.0) break;
      double const head = std::max(12.0, 4.0 * draft_.stroke) / scale;
      double const ux = dx / len;
      double const uy = dy / len;
      float const head_dip = static_cast<float>(head);
      float const half = head_dip / 2.0f;
      float const base_x = b.X - static_cast<float>(ux) * head_dip;
      float const base_y = b.Y - static_cast<float>(uy) * head_dip;

      auto line = Shapes::Line{};
      line.X1(a.X);
      line.Y1(a.Y);
      line.X2(base_x);
      line.Y2(base_y);
      line.Stroke(ink);
      line.StrokeThickness(stroke);
      line.StrokeStartLineCap(PenLineCap::Round);
      line.StrokeEndLineCap(PenLineCap::Round);
      auto head_shape = Shapes::Polygon{};
      PointCollection points;
      points.Append(winrt::Windows::Foundation::Point{base_x - static_cast<float>(uy) * half,
                                                      base_y + static_cast<float>(ux) * half});
      points.Append(b);
      points.Append(winrt::Windows::Foundation::Point{base_x + static_cast<float>(uy) * half,
                                                      base_y - static_cast<float>(ux) * half});
      head_shape.Points(points);
      head_shape.Fill(ink);
      draft_elements_.push_back(line);
      draft_elements_.push_back(head_shape);
      break;
    }
    case Tool::Text:
    case Tool::Select:
    case Tool::Color:
      break;
  }
  for (auto const& element : draft_elements_) {
    AddElement(element, static_cast<uint32_t>(shape_element_counts_.size()));
  }
}

void OverlayWindow::CommitShape() {
  drawing_ = false;
  RECT const r = Normalize(draft_.a, draft_.b);
  // A click without a drag is a mis-tap, not a 1x1 shape.
  bool const empty = (draft_.tool == Tool::Arrow) ? (draft_.a.x == draft_.b.x && draft_.a.y == draft_.b.y)
                                                   : TooSmall(r);
  if (empty) {
    DiscardDraft();
    return;
  }
  shapes_.push_back(draft_);
  shape_element_counts_.push_back(static_cast<uint32_t>(draft_elements_.size()));
  draft_elements_.clear();  // the visuals now belong to the committed shape
}

void OverlayWindow::DiscardDraft() {
  ClearDraftVisuals();
  drawing_ = false;
  text_box_ = nullptr;
}

void OverlayWindow::OpenTextBox(POINT physical) {
  DiscardDraft();
  auto const local = ClampToSelection(physical);
  auto const scale = Dips();
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);

  text_box_ = TextBox{};
  text_box_.MinWidth(160);
  text_box_.MaxWidth(480);
  text_box_.FontSize(kDefaultTextSize / scale);
  text_box_.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
  text_box_.Foreground(BrushOf(CurrentColor()));
  text_box_.Background(solid(235, 28, 27, 31));
  text_box_.BorderThickness(Thickness{1});
  text_box_.BorderBrush(solid(200, 255, 255, 255));
  text_box_.Padding(Thickness{6, 3, 6, 3});
  text_box_.AcceptsReturn(false);
  text_box_.PlaceholderText(winrt::to_hstring(L"输入文字，Enter 确认，Esc 取消"));
  text_box_.KeyDown([this](winrt::Windows::Foundation::IInspectable const&, KeyRoutedEventArgs const& e) {
    if (e.Key() == winrt::Windows::System::VirtualKey::Enter) {
      CommitText();
      e.Handled(true);
    } else if (e.Key() == winrt::Windows::System::VirtualKey::Escape) {
      DiscardDraft();
      (void)canvas_.Focus(FocusState::Programmatic);
      e.Handled(true);
    }
  });
  Canvas::SetLeft(text_box_, static_cast<float>((selection_px_.left + local.x - origin.left) / scale));
  Canvas::SetTop(text_box_, static_cast<float>((selection_px_.top + local.y - origin.top) / scale));
  // The box is the text shape's draft visual until it is committed.
  draft_ = Shape{};
  draft_.tool = Tool::Text;
  draft_.a = local;
  draft_.color = CurrentColor();
  draft_elements_.push_back(text_box_);
  AddElement(text_box_, static_cast<uint32_t>(shape_element_counts_.size()));
  (void)text_box_.Focus(FocusState::Programmatic);
}

void OverlayWindow::CommitText() {
  if (text_box_ == nullptr) return;
  auto const text = std::wstring(text_box_.Text().c_str());
  auto const local = draft_.a;
  auto const color = draft_.color;
  DiscardDraft();  // removes the editable box
  if (text.empty()) return;

  // Replace the editable box with a plain label showing the committed text.
  auto const scale = Dips();
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);
  auto label = TextBlock{};
  label.Text(winrt::hstring(text));
  label.FontSize(kDefaultTextSize / scale);
  label.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
  label.Foreground(BrushOf(color));
  Canvas::SetLeft(label, static_cast<float>((selection_px_.left + local.x - origin.left) / scale));
  Canvas::SetTop(label, static_cast<float>((selection_px_.top + local.y - origin.top) / scale));

  Shape committed{};
  committed.tool = Tool::Text;
  committed.a = local;
  committed.text = text;
  committed.color = color;
  shapes_.push_back(committed);
  shape_element_counts_.push_back(1);
  AddElement(label, static_cast<uint32_t>(shape_element_counts_.size()) - 1);
}

void OverlayWindow::Undo() {
  if (!shape_element_counts_.empty()) {
    // Remove the last committed shape's elements, then the shape itself.
    auto const count = shape_element_counts_.back();
    shape_element_counts_.pop_back();
    shapes_.pop_back();
    for (uint32_t i = 0; i < count; ++i) {
      EraseElement(static_cast<uint32_t>(shape_element_counts_.size()));
    }
    return;
  }
  DiscardDraft();
}


void OverlayWindow::Confirm(Action action) {
  if (!visible_ || TooSmall(selection_px_)) return;
  CommitText();
  Decision decision;
  decision.physical = selection_px_;
  decision.action = action;
  decision.shapes = shapes_;
  Hide();
  on_confirm_(decision);
}

void OverlayWindow::Cancel() {
  if (!visible_) return;
  Hide();
}

}  // namespace iris
