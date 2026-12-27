#include "pch.h"
#include "overlay_window.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <dwmapi.h>
#include <wincodec.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Text.h>

#include "winui_window.hpp"

namespace iris {

void Trace(char const* step) {
  wchar_t temp[MAX_PATH + 1]{};
  auto const length = ::GetTempPathW(MAX_PATH + 1, temp);
  std::wstring path(temp, length);
  ::CreateDirectoryW((path + L"iris").c_str(), nullptr);
  std::FILE* file = nullptr;
  if (_wfopen_s(&file, (path + L"iris\\host.log").c_str(), L"a, ccs=UTF-8") == 0 && file) {
    SYSTEMTIME now{};
    ::GetLocalTime(&now);
    std::fwprintf(file, L"%02d:%02d:%02d.%03d %hs\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, step);
    std::fclose(file);
  }
}

namespace {

using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;
using namespace winrt::Microsoft::UI::Xaml::Media::Imaging;
using namespace winrt::Microsoft::UI::Xaml::Shapes;
using winrt::Windows::Foundation::Point;
using winrt::Windows::System::VirtualKey;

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

// Canvas children: 0 snapshot, 1..4 panes, 5 window highlight, 6 window
// label, then one Canvas per mark, then the chrome (selection, handles,
// badges, hint, loupe, toolbar, popover).
constexpr uint32_t kShapeStart = 7;

constexpr int kMinDragPixels = 4;
constexpr float kHandleSize = 8;
constexpr float kLoupeSize = 120;
constexpr float kLoupeZoom = 8;
constexpr int kDefaultTextSize = 20;
constexpr int kDefaultHighlighterStroke = 16;

// Accent, as in the design tokens (iris violet).
constexpr BYTE kAccentR = 0x5B, kAccentG = 0x4F, kAccentB = 0xC4;

bool DarkTheme() {
  return Application::Current().RequestedTheme() == ApplicationTheme::Dark;
}

Brush solid(BYTE a, BYTE r, BYTE g, BYTE b) {
  return SolidColorBrush(winrt::Microsoft::UI::ColorHelper::FromArgb(a, r, g, b));
}

Brush Surface() { return DarkTheme() ? solid(255, 28, 27, 31) : solid(255, 255, 255, 255); }
Brush SurfaceSunken() { return DarkTheme() ? solid(255, 38, 37, 42) : solid(255, 243, 243, 246); }
Brush LineBrush() { return DarkTheme() ? solid(255, 58, 57, 63) : solid(255, 225, 225, 230); }
Brush TextBrush() { return DarkTheme() ? solid(255, 255, 255, 255) : solid(255, 26, 26, 28); }
Brush MutedBrush() { return DarkTheme() ? solid(255, 160, 160, 168) : solid(255, 110, 110, 118); }
Brush AccentBrush() { return solid(255, kAccentR, kAccentG, kAccentB); }
Brush AccentSoftBrush() { return solid(70, kAccentR, kAccentG, kAccentB); }
Brush TransparentBrush() { return SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()); }

// "#RRGGBB" -> an opaque brush.
Brush BrushOf(std::string const& hex) {
  auto const part = [&](std::size_t i) {
    return static_cast<BYTE>(std::stoi(hex.substr(i, 2), nullptr, 16));
  };
  return solid(255, part(1), part(3), part(5));
}

std::string ToUtf8(std::wstring const& wide) {
  if (wide.empty()) return {};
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

LONG Width(RECT const& r) { return r.right - r.left; }
LONG Height(RECT const& r) { return r.bottom - r.top; }

bool RectContains(RECT const& r, POINT p) {
  return p.x >= r.left && p.y >= r.top && p.x <= r.right && p.y <= r.bottom;
}

// Marks are stored in selection-local pixels.
void OffsetShape(Shape& shape, LONG dx, LONG dy) {
  shape.a.x += dx; shape.a.y += dy;
  shape.b.x += dx; shape.b.y += dy;
  for (auto& q : shape.points) { q.x += dx; q.y += dy; }
}

bool IsThin(Tool tool) {
  return tool == Tool::Arrow || tool == Tool::Line || tool == Tool::Pencil || tool == Tool::Highlighter ||
         tool == Tool::Measure;
}

// Lucide outline geometry, 24 units, as in the design prototype. A Viewbox
// scales it to the button's 18 px icon.
struct IconSpec {
  Tool tool;
  wchar_t const* path;
  wchar_t const* label;
  VirtualKey key;
};

IconSpec const kToolIcons[] = {
    {Tool::Select, L"M5 3l14 9-6 1-3 6z", L"选择 / 移动", VirtualKey::V},
    {Tool::Rect, L"M3 5h18v14H3zM5 7v10h14V7z", L"矩形", VirtualKey::Number1},
    {Tool::Ellipse, L"M12 4a9 8 0 1 0 0 16a9 8 0 1 0 0-16zM12 6a7 6 0 1 1 0 12a7 6 0 1 1 0-12z", L"椭圆", VirtualKey::Number2},
    {Tool::Arrow, L"M5 19L19 5M11 5h8v8", L"箭头", VirtualKey::Number3},
    {Tool::Line, L"M5 19L19 5", L"直线", VirtualKey::Number4},
    {Tool::Pencil, L"M4 20c4-1 3-5 6-6s3-4 5-5 3-3 5-5M14 18l6-6 2 2-6 6-2-2z", L"画笔", VirtualKey::Number5},
    {Tool::Highlighter, L"M9 11l4 4L20 8l-4-4-7 7zM9 15l-3 3h4l1-1", L"荧光笔", VirtualKey::Number6},
    {Tool::Mosaic, L"M4 4h4v4H4zM10 4h4v4h-4zM16 4h4v4h-4zM4 10h4v4H4zM10 10h4v4h-4zM16 10h4v4h-4zM4 16h4v4H4zM10 16h4v4h-4zM16 16h4v4h-4z",
     L"马赛克", VirtualKey::Number7},
    {Tool::Text, L"M5 6V4h14v2M12 4v16M9 20h6", L"文字", VirtualKey::Number8},
    {Tool::Number, L"M12 4a8 8 0 1 0 0 16a8 8 0 1 0 0-16zM10 9l2-1v8", L"序号", VirtualKey::Number9},
    {Tool::Measure, L"M3 17L17 3l4 4L7 21zM8 16l1.5 1.5M11 13l1.5 1.5M14 10l1.5 1.5M17 7l1.5 1.5", L"测量", VirtualKey::M},
    {Tool::Color, L"M14 4l6 6-9 9H5v-6zM12 6l6 6", L"取色", VirtualKey::I},
};

wchar_t const* kActionIcons[][2] = {
    {L"M9 14L4 9l5-5M4 9h10a6 6 0 0 1 0 12h-3", L"撤销"},
    {L"M15 14l5-5-5-5M20 9H10a6 6 0 0 0 0 12h3", L"重做"},
    {L"M9 4h6l-1 6 3 3v2H7v-2l3-3zM12 15v6", L"贴到屏幕"},
    {L"M8 8h12v12H8zM4 16V6a2 2 0 0 1 2-2h10", L"复制"},
    {L"M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6", L"保存"},
    {L"M6 6l12 12M18 6L6 18", L"取消"},
};

wchar_t const* kPalette[] = {L"#F0433A", L"#FF8A3D", L"#FFB020", L"#22C55E",
                             L"#3B82F6", L"#8B5CF6", L"#EC4899", L"#111111"};
int const kStrokes[] = {1, 2, 3, 4, 6};

Button MakeIconButton(wchar_t const* path, wchar_t const* label, wchar_t const* key) {
  Button button;
  button.Width(32);
  button.Height(32);
  button.Padding(Thickness{});
  button.Background(TransparentBrush());
  button.BorderThickness(Thickness{});
  button.CornerRadius(CornerRadius{4});
  auto icon = PathIcon();
  // The icon paths are XAML geometry strings; the XAML type converter turns
  // them into a Geometry. A path it rejects costs the icon, never the overlay.
  try {
    winrt::Windows::UI::Xaml::Interop::TypeName const geometry_type{L"Geometry",
                                                                     winrt::Windows::UI::Xaml::Interop::TypeKind::Metadata};
    icon.Data(winrt::Microsoft::UI::Xaml::Markup::XamlBindingHelper::ConvertValue(
                  geometry_type, winrt::box_value(winrt::hstring(path)))
                  .as<Geometry>());
  } catch (winrt::hresult_error const& e) {
    Trace(winrt::to_string(e.message()).c_str());
  }
  icon.Foreground(TextBrush());
  auto box = Viewbox();
  box.Width(18);
  box.Height(18);
  box.Child(icon);
  button.Content(box);
  if (key) {
    auto tip = StackPanel();
    tip.Orientation(Orientation::Horizontal);
    tip.Spacing(6);
    TextBlock name;
    name.Text(winrt::hstring(label));
    TextBlock combo;
    combo.Text(winrt::hstring(key));
    combo.Foreground(MutedBrush());
    combo.FontFamily(winrt::Microsoft::UI::Xaml::Media::FontFamily(L"Consolas"));
    tip.Children().Append(name);
    tip.Children().Append(combo);
    ToolTipService::SetToolTip(button, tip);
  } else {
    ToolTipService::SetToolTip(button, winrt::box_value(label));
  }
  return button;
}

// Decodes the snapshot PNG on a worker thread so the loupe can read real
// colours without going back to the screen (which the overlay now covers).
void DecodeSnapshot(std::shared_ptr<OverlayWindow::SnapshotPixels> pixels, std::wstring path, RECT desktop) {
  std::thread([pixels, path = std::move(path), desktop] {
    (void)::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
      auto factory = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory, CLSCTX_INPROC_SERVER);
      winrt::com_ptr<IWICStream> stream;
      winrt::check_hresult(factory->CreateStream(stream.put()));
      winrt::check_hresult(stream->InitializeFromFilename(path.c_str(), GENERIC_READ));
      winrt::com_ptr<IWICBitmapDecoder> decoder;
      winrt::check_hresult(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                             decoder.put()));
      winrt::com_ptr<IWICBitmapFrameDecode> frame;
      winrt::check_hresult(decoder->GetFrame(0, frame.put()));
      winrt::com_ptr<IWICFormatConverter> converter;
      winrt::check_hresult(factory->CreateFormatConverter(converter.put()));
      winrt::check_hresult(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                                 nullptr, 0, WICBitmapPaletteTypeCustom));
      UINT w = 0, h = 0;
      winrt::check_hresult(converter->GetSize(&w, &h));
      std::vector<BYTE> buffer(static_cast<std::size_t>(w) * h * 4);
      winrt::check_hresult(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(buffer.size()), buffer.data()));
      std::lock_guard<std::mutex> lock(pixels->mutex);
      pixels->bgra = std::move(buffer);
      pixels->width = static_cast<int>(w);
      pixels->height = static_cast<INT>(h);
      pixels->left = desktop.left;
      pixels->top = desktop.top;
      pixels->ready = true;
    } catch (...) {
    }
    ::CoUninitialize();
  }).detach();
}

}  // namespace

std::string ShapesToJson(std::vector<Shape> const& shapes) {
  auto const point = [](POINT p) {
    return "[" + std::to_string(p.x) + "," + std::to_string(p.y) + "]";
  };
  std::string out = "[";
  bool first = true;
  for (auto const& s : shapes) {
    if (!first) out += ",";
    first = false;
    std::string const color = "\"" + s.color + "\"";
    std::string const stroke = ",\"stroke\":" + std::to_string(s.stroke);
    switch (s.tool) {
      case Tool::Rect:
      case Tool::Ellipse:
      case Tool::Mosaic: {
        RECT const r = Normalize(s.a, s.b);
        out += std::string("{\"type\":\"") +
               (s.tool == Tool::Rect ? "rect" : s.tool == Tool::Ellipse ? "ellipse" : "mosaic") +
               "\",\"x\":" + std::to_string(r.left) + ",\"y\":" + std::to_string(r.top) +
               ",\"width\":" + std::to_string(Width(r)) + ",\"height\":" + std::to_string(Height(r));
        if (s.tool == Tool::Mosaic) {
          out += "}";
        } else {
          out += ",\"color\":" + color + stroke + "}";
        }
        break;
      }
      case Tool::Arrow:
      case Tool::Line:
      case Tool::Measure:
        out += std::string("{\"type\":\"") + (s.tool == Tool::Arrow ? "arrow" : s.tool == Tool::Line ? "line" : "measure") +
               "\",\"x\":" + std::to_string(s.a.x) + ",\"y\":" + std::to_string(s.a.y) + ",\"x2\":" +
               std::to_string(s.b.x) + ",\"y2\":" + std::to_string(s.b.y) + ",\"color\":" + color + stroke + "}";
        break;
      case Tool::Pencil:
      case Tool::Highlighter: {
        out += std::string("{\"type\":\"") + (s.tool == Tool::Pencil ? "pencil" : "highlighter") +
               "\",\"x\":0,\"y\":0,\"points\":[";
        for (std::size_t i = 0; i < s.points.size(); ++i) {
          if (i) out += ",";
          out += point(s.points[i]);
        }
        out += "],\"color\":" + color + stroke + "}";
        break;
      }
      case Tool::Text:
        out += "{\"type\":\"text\",\"x\":" + std::to_string(s.a.x) + ",\"y\":" + std::to_string(s.a.y) +
               ",\"text\":\"" + JsonEscape(ToUtf8(s.text)) + "\",\"color\":" + color +
               ",\"size\":" + std::to_string(kDefaultTextSize) + "}";
        break;
      case Tool::Number:
        out += "{\"type\":\"number\",\"x\":" + std::to_string(s.a.x) + ",\"y\":" + std::to_string(s.a.y) +
               ",\"color\":" + color + stroke;
        if (s.n > 0) out += ",\"n\":" + std::to_string(s.n);
        out += "}";
        break;
      case Tool::Select:
      case Tool::Color:
        break;  // not shapes
    }
  }
  return out + "]";
}

OverlayWindow::OverlayWindow(ConfirmHandler on_confirm, ColorHandler on_color, DismissHandler on_dismiss)
    : on_confirm_(std::move(on_confirm)), on_color_(std::move(on_color)), on_dismiss_(std::move(on_dismiss)) {}

OverlayWindow::~OverlayWindow() {
  if (window_) window_.Close();
}

void OverlayWindow::SetSnapshot(std::wstring png_path) {
  Trace("snapshot-begin");
  EnsureBuilt();
  desktop_ = VirtualDesktopBounds();
  {
    std::lock_guard<std::mutex> lock(pixels_->mutex);
    pixels_->ready = false;
  }
  DecodeSnapshot(pixels_, png_path, desktop_);

  auto bitmap = BitmapImage();
  std::wstring uri = L"file:///" + png_path;
  std::replace(uri.begin(), uri.end(), L'\\', L'/');
  bitmap.UriSource(winrt::Windows::Foundation::Uri(uri));
  snapshot_.Source(bitmap);
  loupe_image_.Source(bitmap);
  // The PNG is the whole virtual desktop at 1:1, so its DIP size follows
  // the monitor scale of the window that shows it.
  auto const scale = Dips();
  auto const w = static_cast<float>(Width(desktop_)) / static_cast<float>(scale);
  auto const h = static_cast<float>(Height(desktop_)) / static_cast<float>(scale);
  snapshot_.Width(w);
  snapshot_.Height(h);
  loupe_image_.Width(w);
  loupe_image_.Height(h);
  has_snapshot_ = true;
  Trace("snapshot-end");
}

void OverlayWindow::EnsureBuilt() {
  if (built_) return;
  built_ = true;

  window_ = Window{};
  Trace("window-created");
  window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);

  canvas_ = Canvas{};
  canvas_.Background(solid(255, 0, 0, 0));
  canvas_.IsTabStop(true);
  window_.Content(canvas_);

  snapshot_ = Image();
  snapshot_.Stretch(Stretch::None);
  snapshot_.IsHitTestVisible(false);
  canvas_.Children().Append(snapshot_);  // index 0

  for (int i = 0; i < 4; ++i) {
    auto pane = Shapes::Rectangle{};
    pane.Fill(solid(static_cast<uint8_t>(scrim_alpha_), 0, 0, 0));
    pane.IsHitTestVisible(false);
    canvas_.Children().Append(pane);  // 1..4
    panes_.push_back(pane);
  }

  window_hl_ = Border{};
  window_hl_.BorderThickness(Thickness{1});
  window_hl_.BorderBrush(AccentBrush());
  window_hl_.Background(AccentSoftBrush());
  window_hl_.IsHitTestVisible(false);
  window_hl_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(window_hl_);  // 5

  window_label_ = TextBlock();
  window_label_.FontSize(12);
  window_label_.Foreground(solid(255, 255, 255, 255));
  window_label_.Padding(Thickness{6, 2, 6, 2});
  window_label_.IsHitTestVisible(false);
  window_label_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(window_label_);  // 6

  Trace("chrome-begin");
  BuildChrome();
  Trace("chrome-done");
  BuildLoupe();
  Trace("loupe-done");
  BuildToolbar();
  Trace("toolbar-done");

  // Pointer geometry always comes from GetCursorPos so the rectangle is in
  // physical virtual-desktop pixels regardless of per-monitor DPI.
  canvas_.PointerPressed([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    POINT p{};
    ::GetCursorPos(&p);
    loupe_.Visibility(Visibility::Collapsed);
    POINT const local = HasSelection() ? Local(p) : POINT{};
    if (HasSelection()) {
      // Handles and existing marks first; then the tool's own gesture.
      if (tool_ == Tool::Select) {
        int const hit = ShapeAt(local);
        if (hit >= 0) {
          SelectShape(hit);
          PushUndo();
          drag_ = Drag::MoveShape;
          drag_shape_ = shapes_[hit];
          anchor_ = p;
          drag_handle_ = -1;
          canvas_.CapturePointer(e.Pointer());
          e.Handled(true);
          return;
        }
        SelectShape(-1);
        drag_ = Drag::MoveSelection;
        drag_sel_ = selection_px_;
        anchor_ = p;
        drag_handle_ = -1;
        canvas_.CapturePointer(e.Pointer());
        e.Handled(true);
        return;
      }
      if (tool_ == Tool::Color) {
        on_color_(p);
        return;
      }
      if (tool_ == Tool::Text) {
        OpenTextBox(p);
        e.Handled(true);
        return;
      }      if (tool_ == Tool::Number) {
        PushUndo();
        Shape marker;
        marker.tool = Tool::Number;
        marker.a = Local(ClampToSelection(p));
        marker.color = color_;
        marker.stroke = stroke_;
        marker.n = next_number_++;
        shapes_.push_back(marker);
        SelectShape(static_cast<int>(shapes_.size()) - 1);
        RenderShape(selected_);
        e.Handled(true);
        return;
      }
      int const hit = ShapeAt(local);
      if (hit >= 0 && tool_ != Tool::Text) {
        SelectShape(hit);
        PushUndo();
        drag_ = Drag::MoveShape;
        drag_shape_ = shapes_[hit];
        anchor_ = p;
        canvas_.CapturePointer(e.Pointer());
        e.Handled(true);
        return;
      }
      SelectShape(-1);
      PushUndo();
      BeginDraw(p);
      canvas_.CapturePointer(e.Pointer());
      e.Handled(true);
      return;
    }
    anchor_ = p;
    drag_ = Drag::New;
    canvas_.CapturePointer(e.Pointer());
    UpdateSelection(anchor_);
    e.Handled(true);
  });
  canvas_.PointerMoved([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    POINT p{};
    ::GetCursorPos(&p);
    if (drag_ == Drag::None) {
      if (!HasSelection()) {
        // Window under the cursor, like Snipaste's hover highlight.
        WindowRect const* found = nullptr;
        for (auto const& w : windows_) {
          if (RectContains(w.bounds, p)) {
            found = &w;
            break;
          }
        }
        if (found) {
          float const left = DipX(found->bounds.left), top = DipY(found->bounds.top);
          float const w = static_cast<float>(Width(found->bounds)) / static_cast<float>(Dips());
          float const h = static_cast<float>(Height(found->bounds)) / static_cast<float>(Dips());
          window_hl_.Visibility(Visibility::Visible);
          Canvas::SetLeft(window_hl_, left);
          Canvas::SetTop(window_hl_, top);
          window_hl_.Width(w);
          window_hl_.Height(h);
          window_label_.Text(winrt::hstring((found->title.empty() ? L"窗口" : found->title) + L"  ·  " +
                                            std::to_wstring(Width(found->bounds)) + L" × " +
                                            std::to_wstring(Height(found->bounds))));
          window_label_.Visibility(Visibility::Visible);
          Canvas::SetLeft(window_label_, left);
          Canvas::SetTop(window_label_, top >= 24 ? top - 26 : top + 4);
        } else {
          window_hl_.Visibility(Visibility::Collapsed);
          window_label_.Visibility(Visibility::Collapsed);
        }
      }
      if (!(HasSelection() && tool_ == Tool::Select)) UpdateLoupe(p);
      return;
    }
    switch (drag_) {
      case Drag::New: UpdateSelection(p); break;
      case Drag::MoveSelection: {
        RECT next = drag_sel_;
        ::OffsetRect(&next, p.x - anchor_.x, p.y - anchor_.y);
        selection_px_ = next;
        SetSelected(true);
        break;
      }
      case Drag::ResizeSelection: {
        RECT next = selection_px_;
        if (drag_handle_ == 0 || drag_handle_ == 3 || drag_handle_ == 6) next.left = std::min(p.x, next.right - 1);
        if (drag_handle_ == 0 || drag_handle_ == 1 || drag_handle_ == 2) next.top = std::min(p.y, next.bottom - 1);
        if (drag_handle_ == 2 || drag_handle_ == 4 || drag_handle_ == 7) next.right = std::max(p.x, next.left + 1);
        if (drag_handle_ == 5 || drag_handle_ == 6 || drag_handle_ == 7) next.bottom = std::max(p.y, next.top + 1);
        selection_px_ = next;
        SetSelected(true);
        break;
      }
      case Drag::Draw: UpdateDraw(p); break;
      case Drag::MoveShape: {
        if (selected_ < 0) break;
        Shape& shape = shapes_[selected_];
        // Marks live in selection-local pixels; keep them inside it.
        RECT const before = ShapeBounds(drag_shape_);
        POINT delta{p.x - anchor_.x, p.y - anchor_.y};
        delta.x = std::clamp(delta.x, -before.left, Width(selection_px_) - before.right);
        delta.y = std::clamp(delta.y, -before.top, Height(selection_px_) - before.bottom);
        shape = drag_shape_;
        OffsetShape(shape, delta.x, delta.y);
        RenderShape(selected_);
        break;
      }
      case Drag::ResizeShape: {
        if (selected_ < 0) break;
        Shape& shape = shapes_[selected_];
        POINT const q = ClampToSelection(p);
        if (IsThin(shape.tool)) {
          if (drag_handle_ == 0 || drag_handle_ == 6) { shape.a = q; }
          else if (drag_handle_ == 4 || drag_handle_ == 5 || drag_handle_ == 7) { shape.b = q; }
          else { shape.b = q; }
        } else if (shape.tool == Tool::Text || shape.tool == Tool::Number) {
          shape.a = q;
        } else {
          RECT before = ShapeBounds(shape);
          RECT next = before;
          if (drag_handle_ == 0 || drag_handle_ == 3 || drag_handle_ == 6) next.left = std::min(q.x, before.right - 2);
          if (drag_handle_ == 0 || drag_handle_ == 1 || drag_handle_ == 2) next.top = std::min(q.y, before.bottom - 2);
          if (drag_handle_ == 2 || drag_handle_ == 4 || drag_handle_ == 7) next.right = std::max(q.x, before.left + 2);
          if (drag_handle_ == 5 || drag_handle_ == 6 || drag_handle_ == 7) next.bottom = std::max(q.y, before.top + 2);
          shape.a = POINT{next.left, next.top};
          shape.b = POINT{next.right, next.bottom};
        }
        RenderShape(selected_);
        break;
      }
      case Drag::None: break;
    }
    PlaceChrome();
    e.Handled(true);
  });
  canvas_.PointerReleased([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (drag_ == Drag::None) return;
    POINT p{};
    ::GetCursorPos(&p);
    Drag const kind = drag_;
    drag_ = Drag::None;
    drag_handle_ = -1;
    canvas_.ReleasePointerCapture(e.Pointer());
    if (kind == Drag::New) {
      // The release position is authoritative: move events can be coalesced
      // away when the UI thread is busy.
      UpdateSelection(p);
      if (TooSmall(selection_px_)) {
        // A click without a drag selects the window under the cursor, if any.
        WindowRect const* found = nullptr;
        for (auto const& w : windows_) {
          if (RectContains(w.bounds, p)) {
            found = &w;
            break;
          }
        }
        if (found) {
          selection_px_ = found->bounds;
          window_hl_.Visibility(Visibility::Collapsed);
        } else {
          Cancel();
          return;
        }
      }
      SetSelected(true);
      return;
    }
    if (kind == Drag::Draw) CommitDraw();
    if (kind == Drag::MoveShape || kind == Drag::ResizeShape) PlaceShapeChrome();
    e.Handled(true);
  });
  canvas_.RightTapped([this](auto const&, auto const& e) {
    if (drag_ == Drag::Draw || text_box_ != nullptr) {
      DiscardDraft();
    } else if (selected_ >= 0) {
      SelectShape(-1);
    } else {
      Cancel();
    }
    e.Handled(true);
  });

  auto bind = [this](VirtualKey key, winrt::Windows::System::VirtualKeyModifiers modifiers,
                     std::function<void()> action) {
    KeyboardAccelerator accelerator;
    accelerator.Key(key);
    accelerator.Modifiers(modifiers);
    accelerator.Invoked([action = std::move(action), key](auto const&, auto const& args) {
      Trace(("accel " + std::to_string(static_cast<int>(key))).c_str());
      action();
      args.Handled(true);
    });
    canvas_.KeyboardAccelerators().Append(accelerator);
  };
  using Mod = winrt::Windows::System::VirtualKeyModifiers;
  // While a text box is open the keystrokes belong to it (Enter commits,
  // Esc discards); every other accelerator waits.
  bind(VirtualKey::Escape, Mod::None, [this] {
    if (text_box_ != nullptr) return DiscardDraft();
    if (selected_ >= 0) return SelectShape(-1);
    Cancel();
  });
  bind(VirtualKey::Enter, Mod::None, [this] { text_box_ != nullptr ? CommitText() : Confirm(Action::Copy); });
  bind(VirtualKey::C, Mod::Control, [this] { if (text_box_ == nullptr) Confirm(Action::Copy); });
  bind(VirtualKey::S, Mod::Control, [this] { if (text_box_ == nullptr) Confirm(Action::Save); });
  bind(VirtualKey::T, Mod::Control, [this] { if (text_box_ == nullptr) Confirm(Action::Pin); });
  bind(VirtualKey::Z, Mod::Control, [this] { if (text_box_ == nullptr) Undo(); });
  bind(VirtualKey::Y, Mod::Control, [this] { if (text_box_ == nullptr) Redo(); });
  bind(VirtualKey::Delete, Mod::None, [this] {
    if (text_box_ != nullptr || selected_ < 0) return;
    PushUndo();
    EraseShapeVisual(selected_);
    shapes_.erase(shapes_.begin() + selected_);
    SelectShape(-1);
  });
  auto nudge = [this](int dx, int dy, bool fine) {
    if (selected_ >= 0) {
      PushUndo();
      OffsetShape(shapes_[selected_], dx, dy);
      RenderShape(selected_);
      return;
    }
    if (!HasSelection()) return;
    ::OffsetRect(&selection_px_, dx, dy);
    SetSelected(true);
  };
  auto step = [](bool fine) { return fine ? 10 : 1; };
  bind(VirtualKey::Left, Mod::None, [nudge] { nudge(-1, 0, false); });
  bind(VirtualKey::Right, Mod::None, [nudge] { nudge(1, 0, false); });
  bind(VirtualKey::Up, Mod::None, [nudge] { nudge(0, -1, false); });
  bind(VirtualKey::Down, Mod::None, [nudge] { nudge(0, 1, false); });
  bind(VirtualKey::Left, Mod::Shift, [nudge, step] { nudge(-step(true), 0, true); });
  bind(VirtualKey::Right, Mod::Shift, [nudge, step] { nudge(step(true), 0, true); });
  bind(VirtualKey::Up, Mod::Shift, [nudge, step] { nudge(0, -step(true), true); });
  bind(VirtualKey::Down, Mod::Shift, [nudge, step] { nudge(0, step(true), true); });
  for (auto const& spec : kToolIcons) {
    bind(spec.key, Mod::None, [this, tool = spec.tool] { if (text_box_ == nullptr) SelectTool(tool); });
  }

  // A tool window without a layered dim: the dimming is drawn by the four
  // panes so the selection can be a real hole onto the snapshot.
  Trace("built-end");
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  auto const ex = ::GetWindowLongW(hwnd, GWL_EXSTYLE);
  ::SetWindowLongW(hwnd, GWL_EXSTYLE, ex | WS_EX_TOOLWINDOW);
  ::SetWindowSubclass(hwnd, TrackSubclass, 2, 0);
}

void OverlayWindow::BuildChrome() {
  selection_ = Shapes::Rectangle{};
  selection_.Fill(SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
  selection_.Stroke(AccentBrush());
  selection_.StrokeThickness(1);
  selection_.IsHitTestVisible(false);
  selection_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(selection_);  // chrome 0

  auto make_handle = [&](std::vector<Border>& into) {
    for (int i = 0; i < 8; ++i) {
      auto handle = Border();
      handle.Width(kHandleSize);
      handle.Height(kHandleSize);
      handle.Background(Surface());
      handle.BorderBrush(AccentBrush());
      handle.BorderThickness(Thickness{1.5});
      handle.CornerRadius(CornerRadius{2});
      handle.Visibility(Visibility::Collapsed);
      into.push_back(handle);
      canvas_.Children().Append(handle);
    }
  };
  make_handle(handles_);  // chrome 1..8

  shape_frame_ = Border{};
  shape_frame_.BorderThickness(Thickness{1});
  shape_frame_.BorderBrush(AccentBrush());
  shape_frame_.Background(SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
  shape_frame_.IsHitTestVisible(false);
  shape_frame_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(shape_frame_);  // chrome 9
  make_handle(shape_handles_);  // chrome 10..17

  size_label_ = TextBlock();
  size_label_.FontSize(12);
  size_label_.Foreground(TextBrush());
  size_label_.FontFamily(FontFamily(L"Consolas"));
  size_badge_ = Border{};
  size_badge_.Background(SurfaceSunken());
  size_badge_.BorderBrush(LineBrush());
  size_badge_.BorderThickness(Thickness{1});
  size_badge_.CornerRadius(CornerRadius{4});
  size_badge_.Padding(Thickness{6, 2, 6, 2});
  size_badge_.Child(size_label_);
  size_badge_.Visibility(Visibility::Collapsed);
  size_badge_.IsHitTestVisible(false);
  canvas_.Children().Append(size_badge_);  // chrome 18

  pos_label_ = TextBlock();
  pos_label_.FontSize(12);
  pos_label_.Foreground(MutedBrush());
  pos_label_.FontFamily(FontFamily(L"Consolas"));
  pos_badge_ = Border{};
  pos_badge_.Background(SurfaceSunken());
  pos_badge_.BorderBrush(LineBrush());
  pos_badge_.BorderThickness(Thickness{1});
  pos_badge_.CornerRadius(CornerRadius{4});
  pos_badge_.Padding(Thickness{6, 2, 6, 2});
  pos_badge_.Child(pos_label_);
  pos_badge_.Visibility(Visibility::Collapsed);
  pos_badge_.IsHitTestVisible(false);
  canvas_.Children().Append(pos_badge_);  // chrome 19

  auto hint_text = TextBlock();
  hint_text.Text(L"拖拽框选 · 悬停识别窗口 · Esc 取消");
  hint_text.FontSize(13);
  hint_text.Foreground(TextBrush());
  hint_ = Border{};
  hint_.Background(Surface());
  hint_.BorderBrush(LineBrush());
  hint_.BorderThickness(Thickness{1});
  hint_.CornerRadius(CornerRadius{16});
  hint_.Padding(Thickness{12, 6, 12, 6});
  hint_.Child(hint_text);
  hint_.Visibility(Visibility::Collapsed);
  hint_.IsHitTestVisible(false);
  canvas_.Children().Append(hint_);  // chrome 20

  // Handles share one handler pair: press picks the corner, the canvas
  // (with pointer capture) does the dragging.
  auto wire = [this](std::vector<Border> const& handles, Drag kind) {
    for (int i = 0; i < 8; ++i) {
      handles[i].PointerPressed([this, kind, i](auto const&, PointerRoutedEventArgs const& e) {
        drag_ = kind;
        drag_handle_ = i;
        POINT p{};
        ::GetCursorPos(&p);
        anchor_ = p;
        if (kind == Drag::ResizeShape) PushUndo();
        canvas_.CapturePointer(e.Pointer());
        e.Handled(true);
      });
    }
  };
  wire(handles_, Drag::ResizeSelection);
  wire(shape_handles_, Drag::ResizeShape);
}

void OverlayWindow::BuildLoupe() {
  loupe_ = Border{};
  loupe_.Background(Surface());
  loupe_.BorderBrush(LineBrush());
  loupe_.BorderThickness(Thickness{1});
  loupe_.CornerRadius(CornerRadius{8});
  loupe_.Padding(Thickness{6, 6, 6, 6});
  loupe_.Visibility(Visibility::Collapsed);
  loupe_.IsHitTestVisible(false);

  auto panel = StackPanel();
  loupe_canvas_ = Canvas();
  loupe_canvas_.Width(kLoupeSize);
  loupe_canvas_.Height(kLoupeSize);
  auto clip = RectangleGeometry();
  clip.Rect({0, 0, kLoupeSize, kLoupeSize});
  loupe_canvas_.Clip(clip);
  loupe_image_ = Image();
  loupe_image_.Stretch(Stretch::None);
  loupe_canvas_.Children().Append(loupe_image_);
  for (int i = 1; i < 10; ++i) {
    auto v = Shapes::Line();
    v.X1(i * kLoupeSize / 10); v.Y1(0); v.X2(i * kLoupeSize / 10); v.Y2(kLoupeSize);
    v.Stroke(solid(40, 0, 0, 0));
    v.StrokeThickness(1);
    loupe_canvas_.Children().Append(v);
    auto h = Shapes::Line();
    h.X1(0); h.Y1(i * kLoupeSize / 10); h.X2(kLoupeSize); h.Y2(i * kLoupeSize / 10);
    h.Stroke(solid(40, 0, 0, 0));
    h.StrokeThickness(1);
    loupe_canvas_.Children().Append(h);
  }
  loupe_canvas_.IsHitTestVisible(false);
  auto cross = Shapes::Rectangle();
  cross.Width(kLoupeSize / 10);
  cross.Height(kLoupeSize / 10);
  cross.Stroke(AccentBrush());
  cross.StrokeThickness(2);
  cross.Fill(SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
  Canvas::SetLeft(cross, kLoupeSize / 2 - kLoupeSize / 20);
  Canvas::SetTop(cross, kLoupeSize / 2 - kLoupeSize / 20);
  loupe_canvas_.Children().Append(cross);

  loupe_text_ = TextBlock();
  loupe_text_.FontSize(12);
  loupe_text_.FontFamily(FontFamily(L"Consolas"));
  loupe_text_.Foreground(TextBrush());
  loupe_text_.Margin(Thickness{0, 4, 0, 0});
  panel.Children().Append(loupe_canvas_);
  panel.Children().Append(loupe_text_);
  loupe_.Child(panel);
  canvas_.Children().Append(loupe_);  // chrome 21
}

void OverlayWindow::BuildToolbar() {
  auto panel = StackPanel();
  panel.Orientation(Orientation::Horizontal);
  panel.Spacing(2);

  for (auto const& spec : kToolIcons) {
    auto key = std::wstring(1, static_cast<wchar_t>(spec.key));
    auto button = MakeIconButton(spec.path, spec.label, key.c_str());
    button.Tag(winrt::box_value(static_cast<int>(spec.tool)));
    button.Click([this](winrt::Windows::Foundation::IInspectable const& sender, auto const&) {
      SelectTool(static_cast<Tool>(winrt::unbox_value<int>(sender.as<Button>().Tag())));
    });
    tool_buttons_.push_back(button);
    panel.Children().Append(button);
  }
  panel.Children().Append(MakeIconButton(kActionIcons[0][0], kActionIcons[0][1], L"Ctrl+Z"));
  auto undo_button = panel.Children().GetAt(panel.Children().Size() - 1).as<Button>();
  undo_button.Click([this](auto const&, auto const&) { Undo(); });
  panel.Children().Append(MakeIconButton(kActionIcons[1][0], kActionIcons[1][1], L"Ctrl+Y"));
  auto redo_button = panel.Children().GetAt(panel.Children().Size() - 1).as<Button>();
  redo_button.Click([this](auto const&, auto const&) { Redo(); });

  auto separator = [&] {
    auto line = Shapes::Rectangle();
    line.Width(1);
    line.Height(20);
    line.Fill(LineBrush());
    line.Margin(Thickness{6, 0, 6, 0});
    panel.Children().Append(line);
  };
  separator();

  // Colour and stroke: a swatch that opens a popover.
  auto swatch = Button();
  swatch.Width(32);
  swatch.Height(32);
  swatch.Padding(Thickness{});
  swatch.Background(SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
  swatch.BorderThickness(Thickness{});
  swatch.CornerRadius(CornerRadius{4});
  auto swatch_grid = Grid();
  auto swatch_fill = Shapes::Rectangle();
  swatch_fill.Width(18);
  swatch_fill.Height(18);
  swatch_fill.RadiusX(5);
  swatch_fill.RadiusY(5);
  swatch_fill.Fill(BrushOf(color_));
  swatch_fill.Stroke(LineBrush());
  swatch_fill.StrokeThickness(1);
  swatch_grid.Children().Append(swatch_fill);
  auto swatch_line = Shapes::Rectangle();
  swatch_line.Height(static_cast<double>(stroke_));
  swatch_line.Width(14);
  swatch_line.RadiusX(2);
  swatch_line.RadiusY(2);
  swatch_line.Fill(Surface());
  swatch_line.VerticalAlignment(VerticalAlignment::Center);
  swatch_line.HorizontalAlignment(HorizontalAlignment::Center);
  swatch_grid.Children().Append(swatch_line);
  swatch.Content(swatch_grid);
  ToolTipService::SetToolTip(swatch, winrt::box_value(L"颜色与粗细"));
  swatch.Click([this](auto const&, auto const&) { OpenColorPopover(); });
  swatch.Tag(winrt::box_value(L"swatch"));
  panel.Children().Append(swatch);
  separator();

  // Actions: pin, copy (primary), save, cancel.
  for (int i = 2; i < 6; ++i) {
    wchar_t const* key = i == 2 ? L"Ctrl+T" : i == 3 ? L"Enter" : i == 4 ? L"Ctrl+S" : L"Esc";
    auto button = MakeIconButton(kActionIcons[i][0], kActionIcons[i][1], key);
    if (i == 3) {
      button.Background(AccentBrush());
      button.Foreground(solid(255, 255, 255, 255));
    }
    Action const action = i == 2 ? Action::Pin : i == 3 ? Action::Copy : i == 4 ? Action::Save : Action::Copy;
    button.Click([this, i, action](auto const&, auto const&) {
      if (i == 5) return Cancel();
      Confirm(action);
    });
    panel.Children().Append(button);
  }

  toolbar_ = Border{};
  toolbar_.Background(Surface());
  toolbar_.BorderBrush(LineBrush());
  toolbar_.BorderThickness(Thickness{1});
  toolbar_.CornerRadius(CornerRadius{8});
  toolbar_.Padding(Thickness{4, 4, 4, 4});
  toolbar_.Child(panel);
  toolbar_.Visibility(Visibility::Collapsed);
  canvas_.Children().Append(toolbar_);  // chrome 22

  color_pop_ = Border{};
  color_pop_.Background(Surface());
  color_pop_.BorderBrush(LineBrush());
  color_pop_.BorderThickness(Thickness{1});
  color_pop_.CornerRadius(CornerRadius{8});
  color_pop_.Padding(Thickness{10, 10, 10, 10});
  color_pop_.Visibility(Visibility::Collapsed);
  color_pop_.Width(232);
  canvas_.Children().Append(color_pop_);  // chrome 23

  // The swatch and stroke visuals are refreshed whenever the colour changes.
  auto weak = toolbar_.as<UIElement>();
  (void)weak;
}

void OverlayWindow::OpenColorPopover() {
  auto panel = StackPanel();
  auto heading = TextBlock();
  heading.Text(L"颜色");
  heading.FontSize(12);
  heading.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
  heading.Foreground(MutedBrush());
  panel.Children().Append(heading);
  auto grid = Grid();
  for (int i = 0; i < 8; ++i) grid.ColumnDefinitions().Append(ColumnDefinition());
  for (int i = 0; i < 8; ++i) {
    auto button = Button();
    button.Width(24);
    button.Height(24);
    button.Padding(Thickness{});
    button.CornerRadius(CornerRadius{4});
    button.Background(BrushOf(ToUtf8(kPalette[i])));
    button.Tag(winrt::box_value(kPalette[i]));
    button.Click([this](winrt::Windows::Foundation::IInspectable const& sender, auto const&) {
      color_ = ToUtf8(winrt::unbox_value<winrt::hstring>(sender.as<Button>().Tag()).c_str());
      if (selected_ >= 0) {
        PushUndo();
        shapes_[selected_].color = color_;
        RenderShape(selected_);
      }
      RefreshSwatch();
      CloseColorPopover();
      SelectTool(tool_);
    });
    Grid::SetColumn(button, i);
    grid.Children().Append(button);
  }
  panel.Children().Append(grid);
  auto widths = StackPanel();
  widths.Orientation(Orientation::Horizontal);
  widths.Spacing(6);
  widths.Margin(Thickness{0, 10, 0, 0});
  for (int const w : kStrokes) {
    auto button = Button();
    button.Width(36);
    button.Height(28);
    button.Padding(Thickness{});
    button.CornerRadius(CornerRadius{4});
    button.BorderThickness(Thickness{1});
    button.BorderBrush(w == stroke_ ? AccentBrush() : LineBrush());
    button.Background(w == stroke_ ? AccentSoftBrush() : SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
    auto bar = Shapes::Rectangle();
    bar.Height(static_cast<double>(w));
    bar.Width(18);
    bar.RadiusX(2);
    bar.RadiusY(2);
    bar.Fill(TextBrush());
    button.Content(bar);
    button.Tag(winrt::box_value(w));
    button.Click([this](winrt::Windows::Foundation::IInspectable const& sender, auto const&) {
      stroke_ = winrt::unbox_value<int>(sender.as<Button>().Tag());
      if (selected_ >= 0) {
        PushUndo();
        shapes_[selected_].stroke = stroke_;
        RenderShape(selected_);
      }
      RefreshSwatch();
      CloseColorPopover();
    });
    widths.Children().Append(button);
  }
  panel.Children().Append(widths);
  color_pop_.Child(panel);
  color_pop_.Visibility(Visibility::Visible);
  // Below the toolbar, clamped to the window.
  auto const scale = Dips();
  auto const left = std::clamp<float>(static_cast<float>(Canvas::GetLeft(toolbar_)), 0,
                                      static_cast<float>(Width(desktop_)) / static_cast<float>(scale) - 240);
  auto const top = static_cast<float>(Canvas::GetTop(toolbar_)) + toolbar_.ActualHeight() + 6;
  Canvas::SetLeft(color_pop_, left);
  Canvas::SetTop(color_pop_, top);
}

void OverlayWindow::CloseColorPopover() { color_pop_.Visibility(Visibility::Collapsed); }

void OverlayWindow::RefreshSwatch() {
  if (toolbar_ == nullptr) return;
  auto panel = toolbar_.Child().as<StackPanel>();
  for (auto const& child : panel.Children()) {
    if (auto button = child.try_as<Button>(); button && button.Tag() &&
        winrt::unbox_value<winrt::hstring>(button.Tag()) == L"swatch") {
      auto grid = button.Content().as<Grid>();
      grid.Children().GetAt(0).as<Shapes::Rectangle>().Fill(BrushOf(color_));
      auto line = grid.Children().GetAt(1).as<Shapes::Rectangle>();
      line.Height(static_cast<double>(stroke_));
      return;
    }
  }
}

LRESULT CALLBACK OverlayWindow::TrackSubclass(HWND hwnd, UINT message, WPARAM wparam,
                                               LPARAM lparam, UINT_PTR, DWORD_PTR) {
  auto const result = ::DefSubclassProc(hwnd, message, wparam, lparam);
  if (message == WM_GETMINMAXINFO) {
    auto info = reinterpret_cast<MINMAXINFO*>(lparam);
    info->ptMaxPosition = {::GetSystemMetrics(SM_XVIRTUALSCREEN), ::GetSystemMetrics(SM_YVIRTUALSCREEN)};
    info->ptMaxSize = {::GetSystemMetrics(SM_CXVIRTUALSCREEN), ::GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    info->ptMaxTrackSize = info->ptMaxSize;
  }
  return result;
}

void OverlayWindow::EnumerateWindows() {
  windows_.clear();
  struct Context {
    std::vector<WindowRect>* out;
    HWND self;
    DWORD pid;
  } context{&windows_, rivet::system::NativeWindowHandle(window_), ::GetCurrentProcessId()};
  ::EnumWindows(
      [](HWND hwnd, LPARAM parameter) -> BOOL {
        auto* context = reinterpret_cast<Context*>(parameter);
        if (hwnd == context->self) return TRUE;
        DWORD pid = 0;
        ::GetWindowThreadProcessId(hwnd, &pid);
        if (pid == context->pid) return TRUE;
        if (!::IsWindowVisible(hwnd) || ::IsIconic(hwnd)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        RECT bounds{};
        if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) {
          return TRUE;
        }
        if (bounds.right - bounds.left < kMinDragPixels || bounds.bottom - bounds.top < kMinDragPixels) return TRUE;
        wchar_t title[256]{};
        auto const length = ::GetWindowTextW(hwnd, title, 256);
        WindowRect entry;
        entry.hwnd = hwnd;
        entry.bounds = bounds;
        entry.title.assign(title, static_cast<std::size_t>(length));
        context->out->push_back(entry);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&context));
}

void OverlayWindow::Show(RECT remembered) {
  Trace("show-begin");
  EnsureBuilt();
  desktop_ = VirtualDesktopBounds();
  EnumerateWindows();
  if (remembered.right - remembered.left < kMinDragPixels) remembered = remembered_;
  visible_ = true;
  loupe_.Visibility(Visibility::Collapsed);

  window_.Activate();
  Trace("activated");
  auto const presenter =
      window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>();
  presenter.SetBorderAndTitleBar(false, false);
  presenter.IsAlwaysOnTop(true);
  auto const focus = [this] {
    try {
      (void)canvas_.Focus(FocusState::Programmatic);
      return true;
    } catch (winrt::hresult_error const&) {
      return false;
    }
  };
  ResetSelection(remembered);

  auto const fit = [this] {
    auto const hwnd = rivet::system::NativeWindowHandle(window_);
    ::RECT bounds = VirtualDesktopBounds();
    (void)::SetWindowPos(hwnd, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  };
  fit();
  LayoutAll();
  // Drop the non-client frame the default presenter leaves behind (a thin
  // white edge and a client-area offset); the canvas is the whole window.
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  ::SetWindowLongW(hwnd, GWL_STYLE, ::GetWindowLongW(hwnd, GWL_STYLE) & ~(WS_CAPTION | WS_THICKFRAME | WS_DLGFRAME | WS_BORDER));
  ::SetWindowLongW(hwnd, GWL_EXSTYLE, ::GetWindowLongW(hwnd, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE));
  fit();
  if (!focus()) {
    window_.DispatcherQueue().TryEnqueue([focus, fit, this] {
      fit();
      LayoutAll();
      (void)focus();
    });
  } else {
    window_.DispatcherQueue().TryEnqueue([fit, this] {
      fit();
      LayoutAll();
    });
  }
}

void OverlayWindow::Hide() {
  if (!visible_) return;
  visible_ = false;
  drag_ = Drag::None;
  text_box_ = nullptr;
  loupe_.Visibility(Visibility::Collapsed);
  window_hl_.Visibility(Visibility::Collapsed);
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  ::ShowWindow(hwnd, SW_HIDE);
}

bool OverlayWindow::HasSelection() const {
  return selection_.Visibility() == Visibility::Visible && !TooSmall(selection_px_);
}

double OverlayWindow::Dips() const {
  // Before the window is shown there is no XamlRoot yet; treat that as 100%
  // and lay out again from Show() once the real scale is known.
  if (auto const root = canvas_.XamlRoot()) {
    auto const scale = root.RasterizationScale();
    if (scale > 0) return scale;
  }
  return 1.0;
}

// Sizes the snapshot to the window in DIPs and re-lays the chrome; called
// once the XamlRoot exists.
void OverlayWindow::LayoutAll() {
  if (!has_snapshot_) return;
  auto const scale = Dips();
  auto const w = static_cast<float>(Width(desktop_)) / static_cast<float>(scale);
  auto const h = static_cast<float>(Height(desktop_)) / static_cast<float>(scale);
  snapshot_.Width(w);
  snapshot_.Height(h);
  loupe_image_.Width(w);
  loupe_image_.Height(h);
  if (HasSelection()) {
    SetSelected(true);
  } else {
    panes_[0].Width(w);
    panes_[0].Height(h);
    Canvas::SetLeft(hint_, (w - 270) / 2);
  }
}

float OverlayWindow::DipX(LONG physical_x) const {
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);
  return static_cast<float>(physical_x - origin.left) / static_cast<float>(Dips());
}

float OverlayWindow::DipY(LONG physical_y) const {
  RECT origin{};
  ::GetWindowRect(rivet::system::NativeWindowHandle(window_), &origin);
  return static_cast<float>(physical_y - origin.top) / static_cast<float>(Dips());
}

// Virtual-desktop pixel -> selection-local pixel.
POINT OverlayWindow::Local(POINT physical) const {
  return POINT{physical.x - selection_px_.left, physical.y - selection_px_.top};
}

POINT OverlayWindow::ClampToSelection(POINT physical) const {
  POINT out{};
  out.x = std::clamp(physical.x, selection_px_.left, selection_px_.right);
  out.y = std::clamp(physical.y, selection_px_.top, selection_px_.bottom);
  return out;
}

void OverlayWindow::ResetSelection(RECT remembered) {
  drag_ = Drag::None;
  text_box_ = nullptr;
  shapes_.clear();
  undo_.clear();
  redo_.clear();
  selected_ = -1;
  next_number_ = 1;
  while (!shape_layers_.empty()) EraseShapeVisual(static_cast<int>(shape_layers_.size()) - 1);
  selection_px_ = RECT{};
  selection_.Visibility(Visibility::Collapsed);
  size_badge_.Visibility(Visibility::Collapsed);
  pos_badge_.Visibility(Visibility::Collapsed);
  toolbar_.Visibility(Visibility::Collapsed);
  CloseColorPopover();
  PlaceShapeChrome();
  hint_.Visibility(Visibility::Visible);
  window_hl_.Visibility(Visibility::Collapsed);
  window_label_.Visibility(Visibility::Collapsed);
  // One pane covers everything until there is a selection.
  panes_[0].Visibility(Visibility::Visible);
  Canvas::SetLeft(panes_[0], 0);
  Canvas::SetTop(panes_[0], 0);
  panes_[0].Width(static_cast<float>(Width(desktop_)) / static_cast<float>(Dips()));
  panes_[0].Height(static_cast<float>(Height(desktop_)) / static_cast<float>(Dips()));
  for (int i = 1; i < 4; ++i) panes_[i].Visibility(Visibility::Collapsed);
  Canvas::SetLeft(hint_, (static_cast<float>(Width(desktop_)) / static_cast<float>(Dips()) - 270) / 2);
  Canvas::SetTop(hint_, 18);
  SelectTool(Tool::Select);

  // "Remember last region": start from the previous rectangle, clipped to the
  // desktop; the user adjusts it or drags a new one.
  RECT const desktop = desktop_;
  RECT const r = remembered;
  if (r.right - r.left >= kMinDragPixels && r.bottom - r.top >= kMinDragPixels) {
    RECT const clipped{std::max(r.left, desktop.left), std::max(r.top, desktop.top),
                       std::min(r.right, desktop.right), std::min(r.bottom, desktop.bottom)};
    if (!TooSmall(clipped)) {
      selection_px_ = clipped;
      SetSelected(true);
    }
  }
}

void OverlayWindow::SelectTool(Tool tool) {
  if (tool != Tool::Select) SelectShape(-1);
  tool_ = tool;
  CloseColorPopover();
  for (auto const& button : tool_buttons_) {
    bool const active = tool == static_cast<Tool>(winrt::unbox_value<int>(button.Tag()));
    button.Background(active ? AccentSoftBrush() : SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
    if (auto box = button.Content().try_as<Viewbox>()) {
      if (auto icon = box.Child().try_as<PathIcon>()) icon.Foreground(active ? AccentBrush() : TextBrush());
    }
  }
}

void OverlayWindow::SelectShape(int index) {
  selected_ = index;
  PlaceShapeChrome();
}

bool OverlayWindow::UpdateSelection(POINT current) {
  selection_px_ = Normalize(anchor_, current);
  if (TooSmall(selection_px_)) return false;
  SetSelected(true);
  return true;
}

// Lays out the four panes around the selection (a real hole), the border,
// the handles and the badges.
void OverlayWindow::SetSelected(bool selected) {
  if (!selected || TooSmall(selection_px_)) return;
  auto const scale = static_cast<float>(Dips());
  float const w = static_cast<float>(Width(desktop_)) / scale;
  float const h = static_cast<float>(Height(desktop_)) / scale;
  float const left = DipX(selection_px_.left), top = DipY(selection_px_.top);
  float const sw = static_cast<float>(Width(selection_px_)) / scale;
  float const sh = static_cast<float>(Height(selection_px_)) / scale;
  // pane 0: above; 1: below; 2: left of; 3: right of.
  struct Spec { float x, y, w, h; };
  Spec const specs[] = {
      {0, 0, w, top},
      {0, top + sh, w, h - top - sh},
      {0, top, left, sh},
      {left + sw, top, w - left - sw, sh},
  };
  for (int i = 0; i < 4; ++i) {
    panes_[i].Visibility(specs[i].w > 0 && specs[i].h > 0 ? Visibility::Visible : Visibility::Collapsed);
    Canvas::SetLeft(panes_[i], specs[i].x);
    Canvas::SetTop(panes_[i], specs[i].y);
    panes_[i].Width(specs[i].w);
    panes_[i].Height(specs[i].h);
  }
  Canvas::SetLeft(selection_, left);
  Canvas::SetTop(selection_, top);
  selection_.Width(sw);
  selection_.Height(sh);
  selection_.Visibility(Visibility::Visible);
  hint_.Visibility(Visibility::Collapsed);
  PlaceChrome();
}

void OverlayWindow::PlaceChrome() {
  if (selection_.Visibility() != Visibility::Visible) return;
  float const left = DipX(selection_px_.left), top = DipY(selection_px_.top);
  float const sw = static_cast<float>(Width(selection_px_)) / static_cast<float>(Dips());
  float const sh = static_cast<float>(Height(selection_px_)) / static_cast<float>(Dips());
  float const extent_w = static_cast<float>(Width(desktop_)) / static_cast<float>(Dips());
  float const extent_h = static_cast<float>(Height(desktop_)) / static_cast<float>(Dips());

  size_label_.Text(winrt::hstring(std::to_wstring(Width(selection_px_)) + L" × " + std::to_wstring(Height(selection_px_))));
  Canvas::SetLeft(size_badge_, left);
  Canvas::SetTop(size_badge_, top >= 30 ? top - 28 : top + sh + 6);
  size_badge_.Visibility(Visibility::Visible);
  if (drag_ == Drag::New) {
    pos_label_.Text(winrt::hstring(std::to_wstring(selection_px_.left) + L", " + std::to_wstring(selection_px_.top)));
    Canvas::SetLeft(pos_badge_, left + sw - 70);
    Canvas::SetTop(pos_badge_, top + sh + 6);
    pos_badge_.Visibility(Visibility::Visible);
  } else {
    pos_badge_.Visibility(Visibility::Collapsed);
  }

  float const half = kHandleSize / 2;
  float const hx[] = {left, left + sw / 2, left + sw, left + sw, left + sw, left + sw / 2, left, left};
  float const hy[] = {top, top, top, top + sh / 2, top + sh, top + sh, top + sh, top + sh / 2};
  for (int i = 0; i < 8; ++i) {
    handles_[i].Visibility(Visibility::Visible);
    Canvas::SetLeft(handles_[i], hx[i] - half);
    Canvas::SetTop(handles_[i], hy[i] - half);
  }

  if (toolbar_.Visibility() != Visibility::Visible) toolbar_.Visibility(Visibility::Visible);
  float const tw = toolbar_.ActualWidth() > 0 ? static_cast<float>(toolbar_.ActualWidth()) : 620.f;
  float const th = toolbar_.ActualHeight() > 0 ? static_cast<float>(toolbar_.ActualHeight()) : 42.f;
  float toolbar_left = std::clamp(left + sw - tw, 8.f, std::max(8.f, extent_w - tw - 8));
  float toolbar_top = top + sh + 8;
  if (toolbar_top + th > extent_h - 8) toolbar_top = top - th - 8;
  Canvas::SetLeft(toolbar_, toolbar_left);
  Canvas::SetTop(toolbar_, std::max(8.f, toolbar_top));
}

void OverlayWindow::PlaceShapeChrome() {
  bool const show = selected_ >= 0 && tool_ == Tool::Select;
  shape_frame_.Visibility(show ? Visibility::Visible : Visibility::Collapsed);
  for (auto& handle : shape_handles_) handle.Visibility(Visibility::Collapsed);
  if (!show) return;
  RECT const b = ShapeBounds(shapes_[selected_]);
  float const left = DipX(selection_px_.left + b.left), top = DipY(selection_px_.top + b.top);
  float const w = static_cast<float>(Width(b)) / static_cast<float>(Dips());
  float const h = static_cast<float>(Height(b)) / static_cast<float>(Dips());
  Canvas::SetLeft(shape_frame_, left);
  Canvas::SetTop(shape_frame_, top);
  shape_frame_.Width(w);
  shape_frame_.Height(h);
  float const half = kHandleSize / 2;
  float const hx[] = {left, left + w / 2, left + w, left + w, left + w, left + w / 2, left, left};
  float const hy[] = {top, top, top, top + h / 2, top + h, top + h, top + h, top + h / 2};
  for (int i = 0; i < 8; ++i) {
    shape_handles_[i].Visibility(Visibility::Visible);
    Canvas::SetLeft(shape_handles_[i], hx[i] - half);
    Canvas::SetTop(shape_handles_[i], hy[i] - half);
  }
}

RECT OverlayWindow::ShapeBounds(Shape const& shape) const {
  switch (shape.tool) {
    case Tool::Pencil:
    case Tool::Highlighter: {
      RECT r{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
      for (auto const& q : shape.points) {
        r.left = std::min(r.left, q.x); r.top = std::min(r.top, q.y);
        r.right = std::max(r.right, q.x); r.bottom = std::max(r.bottom, q.y);
      }
      if (shape.points.empty()) return RECT{};
      return r;
    }
    case Tool::Number:
      return RECT{shape.a.x - 12, shape.a.y - 12, shape.a.x + 12, shape.a.y + 12};
    case Tool::Text:
      return RECT{shape.a.x, shape.a.y, shape.a.x + 120, shape.a.y + kDefaultTextSize * 3 / 2};
    default:
      return Normalize(shape.a, shape.b);
  }
}

int OverlayWindow::ShapeAt(POINT local) const {
  for (int i = static_cast<int>(shapes_.size()) - 1; i >= 0; --i) {
    RECT b = ShapeBounds(shapes_[i]);
    LONG const pad = IsThin(shapes_[i].tool) ? 8 : 4;
    RECT const inflated{b.left - pad, b.top - pad, b.right + pad, b.bottom + pad};
    if (RectContains(inflated, local)) return i;
  }
  return -1;
}

// Rebuilds one mark's layer at its bounding box.
void OverlayWindow::RenderShape(int index) {
  EraseShapeVisual(index);
  Shape const& shape = shapes_[index];
  RECT const b = ShapeBounds(shape);
  auto layer = Canvas();
  float const scale = static_cast<float>(Dips());
  layer.Width(std::max(1.f, static_cast<float>(Width(b)) / scale));
  layer.Height(std::max(1.f, static_cast<float>(Height(b)) / scale));
  Canvas::SetLeft(layer, DipX(selection_px_.left + b.left));
  Canvas::SetTop(layer, DipY(selection_px_.top + b.top));
  RenderShapeInto(layer, shape, index == selected_);
  shape_layers_.insert(shape_layers_.begin() + index, layer);
  canvas_.Children().InsertAt(kShapeStart + static_cast<uint32_t>(index), layer);
}

void OverlayWindow::EraseShapeVisual(int index) {
  if (index < 0 || index >= static_cast<int>(shape_layers_.size())) return;
  uint32_t const at = kShapeStart + static_cast<uint32_t>(index);
  if (at < canvas_.Children().Size()) canvas_.Children().RemoveAt(at);
  shape_layers_.erase(shape_layers_.begin() + index);
}

void OverlayWindow::RenderShapeInto(Canvas const& layer, Shape const& shape, bool selected) {
  RECT const b = ShapeBounds(shape);
  float const scale = static_cast<float>(Dips());
  auto const px = [&](LONG v) { return static_cast<float>(v) / scale; };
  auto const at = [&](POINT q) {
    return Point(px(q.x - b.left), px(q.y - b.top));
  };
  Brush const ink = BrushOf(shape.color);
  float const stroke = static_cast<float>(shape.stroke) / scale;
  bool const highlight = shape.tool == Tool::Highlighter;
  auto const transparent = SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent());

  auto style = [&](Shapes::Shape const& s) {
    s.Stroke(ink);
    s.StrokeThickness(stroke);
    if (highlight) s.Opacity(0.38);
    s.StrokeStartLineCap(PenLineCap::Round);
    s.StrokeEndLineCap(PenLineCap::Round);
    s.StrokeLineJoin(PenLineJoin::Round);
  };
  switch (shape.tool) {
    case Tool::Rect: {
      auto rect = Shapes::Rectangle();
      rect.Width(px(Width(b)));
      rect.Height(px(Height(b)));
      rect.Fill(transparent);
      style(rect);
      layer.Children().Append(rect);
      break;
    }
    case Tool::Ellipse: {
      auto ellipse = Shapes::Ellipse();
      ellipse.Width(px(Width(b)));
      ellipse.Height(px(Height(b)));
      ellipse.Fill(transparent);
      style(ellipse);
      layer.Children().Append(ellipse);
      break;
    }
    case Tool::Mosaic: {
      auto rect = Shapes::Rectangle();
      rect.Width(px(Width(b)));
      rect.Height(px(Height(b)));
      rect.Fill(solid(165, 128, 128, 128));
      rect.Stroke(solid(220, 255, 255, 255));
      rect.StrokeThickness(1);
      layer.Children().Append(rect);
      break;
    }
    case Tool::Line: {
      auto line = Shapes::Line();
      line.X1(0); line.Y1(0);
      line.X2(px(Width(b))); line.Y2(px(Height(b)));
      style(line);
      layer.Children().Append(line);
      break;
    }
    case Tool::Measure: {
      auto line = Shapes::Line();
      line.X1(0); line.Y1(0);
      line.X2(px(Width(b))); line.Y2(px(Height(b)));
      style(line);
      line.StrokeDashArray([scale] {
        DoubleCollection dashes;
        dashes.Append(4); dashes.Append(3);
        return dashes;
      }());
      layer.Children().Append(line);
      auto label = TextBlock();
      LONG const dx = shape.b.x - shape.a.x, dy = shape.b.y - shape.a.y;
      label.Text(winrt::hstring(std::to_wstring(std::abs(dx)) + L" × " + std::to_wstring(std::abs(dy)) + L" · " +
                                 std::to_wstring(static_cast<LONG>(std::sqrt(static_cast<double>(dx * dx + dy * dy)))) + L" px"));
      label.FontSize(12);
      label.FontFamily(FontFamily(L"Consolas"));
      label.Foreground(BrushOf(shape.color));
      Canvas::SetLeft(label, px(Width(b)) / 2 - 40);
      Canvas::SetTop(label, px(Height(b)) / 2 - 11);
      layer.Children().Append(label);
      break;
    }
    case Tool::Arrow: {
      auto const a = at(shape.a);
      auto const end = at(shape.b);
      double const dx = end.X - a.X, dy = end.Y - a.Y;
      double const len = std::sqrt(dx * dx + dy * dy);
      if (len < 1.0) break;
      float const head = static_cast<float>(std::max(12.0, 4.0 * shape.stroke) / scale);
      float const ux = static_cast<float>(dx / len), uy = static_cast<float>(dy / len);
      float const base_x = end.X - ux * head, base_y = end.Y - uy * head;
      auto line = Shapes::Line();
      line.X1(a.X); line.Y1(a.Y); line.X2(base_x); line.Y2(base_y);
      style(line);
      layer.Children().Append(line);
      auto head_shape = Shapes::Polygon();
      PointCollection points;
      points.Append(Point{base_x - uy * head / 2, base_y + ux * head / 2});
      points.Append(end);
      points.Append(Point{base_x + uy * head / 2, base_y - ux * head / 2});
      head_shape.Points(points);
      head_shape.Fill(ink);
      layer.Children().Append(head_shape);
      break;
    }
    case Tool::Pencil:
    case Tool::Highlighter: {
      if (shape.points.size() < 2) break;
      auto polyline = Shapes::Polyline();
      PointCollection points;
      for (auto const& q : shape.points) points.Append(at(q));
      polyline.Points(points);
      style(polyline);
      layer.Children().Append(polyline);
      break;
    }
    case Tool::Text: {
      auto label = TextBlock();
      label.Text(winrt::hstring(shape.text));
      label.FontSize(kDefaultTextSize / scale);
      label.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
      label.Foreground(ink);
      layer.Children().Append(label);
      break;
    }
    case Tool::Number: {
      float const r = std::max(12.f, 3.f * stroke);
      auto disc = Shapes::Ellipse();
      disc.Width(2 * r);
      disc.Height(2 * r);
      disc.Fill(ink);
      disc.Stroke(Surface());
      disc.StrokeThickness(2);
      layer.Children().Append(disc);
      auto digit = TextBlock();
      digit.Text(winrt::hstring(std::to_wstring(shape.n > 0 ? shape.n : next_number_)));
      digit.FontSize(std::max(11.f, 1.5f * stroke));
      digit.FontWeight(winrt::Windows::UI::Text::FontWeights::Bold());
      digit.Foreground(Surface());
      digit.TextAlignment(TextAlignment::Center);
      Canvas::SetLeft(digit, r - 8);
      Canvas::SetTop(digit, r - 10);
      digit.Width(16);
      layer.Children().Append(digit);
      break;
    }
    case Tool::Select:
    case Tool::Color: break;
  }
  (void)selected;
}

void OverlayWindow::BeginDraw(POINT physical) {
  DiscardDraft();
  Shape draft;
  draft.tool = tool_;
  draft.color = color_;
  draft.stroke = tool_ == Tool::Highlighter ? kDefaultHighlighterStroke : stroke_;
  POINT const q = ClampToSelection(physical);
  draft.a = Local(q);
  draft.b = draft.a;
  if (tool_ == Tool::Pencil || tool_ == Tool::Highlighter) draft.points.push_back(draft.a);
  drag_ = Drag::Draw;
  // The draft is a shape like any other until it is committed.
  shapes_.push_back(draft);
  SelectShape(-1);
  RenderShape(static_cast<int>(shapes_.size()) - 1);
}

void OverlayWindow::UpdateDraw(POINT physical) {
  if (shapes_.empty()) return;
  Shape& shape = shapes_.back();
  POINT const q = Local(ClampToSelection(physical));
  if (shape.tool == Tool::Pencil || shape.tool == Tool::Highlighter) {
    POINT const last = shape.points.back();
    if (std::abs(last.x - q.x) + std::abs(last.y - q.y) >= 2) shape.points.push_back(q);
  } else {
    shape.b = q;
  }
  RenderShape(static_cast<int>(shapes_.size()) - 1);
}

void OverlayWindow::CommitDraw() {
  if (shapes_.empty()) return;
  Shape const& shape = shapes_.back();
  RECT const b = ShapeBounds(shape);
  bool empty = false;
  switch (shape.tool) {
    case Tool::Pencil:
    case Tool::Highlighter: empty = shape.points.size() < 2; break;
    case Tool::Arrow:
    case Tool::Line:
    case Tool::Measure: empty = shape.a.x == shape.b.x && shape.a.y == shape.b.y; break;
    default: empty = TooSmall(b); break;
  }
  if (empty) {
    EraseShapeVisual(static_cast<int>(shapes_.size()) - 1);
    shapes_.pop_back();
    undo_.pop_back();  // nothing happened; drop the snapshot taken on press
    return;
  }
  if (shape.tool == Tool::Number) next_number_ = std::max(next_number_, shape.n + 1);
}

void OverlayWindow::DiscardDraft() {
  if (text_box_ != nullptr) {
    text_box_ = nullptr;
    // The editable box was the draft's only visual; drop the empty draft.
    if (!shapes_.empty() && shapes_.back().tool == Tool::Text && shapes_.back().text.empty()) {
      EraseShapeVisual(static_cast<int>(shapes_.size()) - 1);
      shapes_.pop_back();
      if (!undo_.empty()) undo_.pop_back();
    }
  }
  if (drag_ == Drag::Draw && !shapes_.empty()) {
    EraseShapeVisual(static_cast<int>(shapes_.size()) - 1);
    shapes_.pop_back();
    if (!undo_.empty()) undo_.pop_back();
  }
  drag_ = Drag::None;
}

void OverlayWindow::OpenTextBox(POINT physical) {
  CommitText();
  DiscardDraft();
  auto const local = Local(ClampToSelection(physical));
  Shape text;
  text.tool = Tool::Text;
  text.a = local;
  text.color = color_;
  PushUndo();
  SelectShape(-1);
  shapes_.push_back(text);
  int const index = static_cast<int>(shapes_.size()) - 1;

  text_box_ = TextBox();
  text_box_.MinWidth(120);
  text_box_.MaxWidth(480);
  text_box_.FontSize(kDefaultTextSize / Dips());
  text_box_.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
  text_box_.Foreground(BrushOf(color_));
  text_box_.Background(SolidColorBrush(winrt::Microsoft::UI::Colors::Transparent()));
  text_box_.BorderBrush(AccentBrush());
  text_box_.BorderThickness(Thickness{});
  text_box_.Padding(Thickness{2, 2, 2, 2});
  text_box_.AcceptsReturn(true);
  text_box_.TextWrapping(TextWrapping::Wrap);
  text_box_.PlaceholderText(L"输入文字");
  text_box_.KeyDown([this](winrt::Windows::Foundation::IInspectable const&, KeyRoutedEventArgs const& e) {
    auto const shift_down = (winrt::Microsoft::UI::Input::InputKeyboardSource::GetKeyStateForCurrentThread(
                                 VirtualKey::Shift) &
                             winrt::Windows::UI::Core::CoreVirtualKeyStates::Down) ==
                            winrt::Windows::UI::Core::CoreVirtualKeyStates::Down;
    if (e.Key() == VirtualKey::Enter && !shift_down) {
      CommitText();
      e.Handled(true);
    } else if (e.Key() == VirtualKey::Escape) {
      DiscardDraft();
      SelectShape(-1);
      (void)canvas_.Focus(FocusState::Programmatic);
      e.Handled(true);
    }
  });
  RenderShape(index);
  if (index < static_cast<int>(shape_layers_.size())) {
    Canvas::SetLeft(text_box_, 0);
    Canvas::SetTop(text_box_, 0);
    shape_layers_[index].Children().Append(text_box_);
  }
  (void)text_box_.Focus(FocusState::Programmatic);
}

void OverlayWindow::CommitText() {
  if (text_box_ == nullptr) return;
  auto const text = std::wstring(text_box_.Text().c_str());
  int const index = static_cast<int>(shapes_.size()) - 1;
  if (index < 0 || shapes_[index].tool != Tool::Text) return;
  if (text.empty()) {
    DiscardDraft();
    return;
  }
  shapes_[index].text = text;
  text_box_ = nullptr;
  RenderShape(index);
  (void)canvas_.Focus(FocusState::Programmatic);
}

void OverlayWindow::PushUndo() {
  undo_.push_back(shapes_);
  redo_.clear();
}

void OverlayWindow::Undo() {
  if (text_box_ != nullptr) return DiscardDraft();
  if (undo_.empty()) return;
  redo_.push_back(shapes_);
  shapes_ = undo_.back();
  undo_.pop_back();
  RebuildShapes();
}

void OverlayWindow::Redo() {
  if (redo_.empty()) return;
  undo_.push_back(shapes_);
  shapes_ = redo_.back();
  redo_.pop_back();
  RebuildShapes();
}

void OverlayWindow::RebuildShapes() {
  while (!shape_layers_.empty()) EraseShapeVisual(static_cast<int>(shape_layers_.size()) - 1);
  selected_ = -1;
  for (int i = 0; i < static_cast<int>(shapes_.size()); ++i) RenderShape(i);
  PlaceShapeChrome();
}

void OverlayWindow::Confirm(Action action) {
  if (!visible_ || TooSmall(selection_px_)) return;
  CommitText();
  if (text_box_ != nullptr) return;
  // A draft still in progress is committed as drawn.
  drag_ = Drag::None;
  Decision decision;
  decision.physical = selection_px_;
  decision.action = action;
  decision.shapes = shapes_;
  remembered_ = selection_px_;
  Hide();
  on_confirm_(decision);
}

void OverlayWindow::Cancel() {
  if (!visible_) return;
  Hide();
  if (on_dismiss_) on_dismiss_();
}

void OverlayWindow::UpdateLoupe(POINT physical) {
  if (!has_snapshot_) return;
  auto const scale = Dips();
  float const local_x = static_cast<float>(physical.x - desktop_.left) / static_cast<float>(scale);
  float const local_y = static_cast<float>(physical.y - desktop_.top) / static_cast<float>(scale);
  auto transform = ScaleTransform();
  transform.ScaleX(kLoupeZoom);
  transform.ScaleY(kLoupeZoom);
  transform.CenterX(local_x);
  transform.CenterY(local_y);
  loupe_image_.RenderTransform(transform);
  Canvas::SetLeft(loupe_image_, kLoupeSize / 2 - local_x);
  Canvas::SetTop(loupe_image_, kLoupeSize / 2 - local_y);

  std::wstring hex;
  {
    std::lock_guard<std::mutex> lock(pixels_->mutex);
    if (pixels_->ready) {
      LONG const x = physical.x - pixels_->left, y = physical.y - pixels_->top;
      if (x >= 0 && y >= 0 && x < pixels_->width && y < pixels_->height) {
        BYTE const* px = pixels_->bgra.data() + (static_cast<std::size_t>(y) * pixels_->width + x) * 4;
        wchar_t buf[8];
        std::swprintf(buf, 8, L"#%02X%02X%02X", px[2], px[1], px[0]);
        hex = buf;
      }
    }
  }
  loupe_text_.Text(winrt::hstring((hex.empty() ? L"…" : hex) + L"   " + std::to_wstring(physical.x) + L", " +
                                  std::to_wstring(physical.y)));
  float const w = static_cast<float>(Width(desktop_)) / static_cast<float>(scale);
  float const h = static_cast<float>(Height(desktop_)) / static_cast<float>(scale);
  float const px = DipX(physical.x), py = DipY(physical.y);
  bool const flip_x = px > w - 170, flip_y = py > h - 200;
  Canvas::SetLeft(loupe_, px + (flip_x ? -150 : 18));
  Canvas::SetTop(loupe_, py + (flip_y ? -190 : 18));
  loupe_.Visibility(Visibility::Visible);
}

void OverlayWindow::Toast(std::wstring const& message, RECT around) {
  // A short-lived tool window above the taskbar of the monitor the
  // selection was on; it owns itself and closes on its own timer.
  auto toast = winrt::Microsoft::UI::Xaml::Window();
  toast.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);
  auto border = Border();
  // Fixed light colours: the toast has no theme of its own and must be
  // readable whatever the application theme is.
  border.Background(solid(255, 255, 255, 255));
  border.BorderBrush(solid(255, 225, 225, 230));
  border.BorderThickness(Thickness{1});
  border.CornerRadius(CornerRadius{8});
  border.Padding(Thickness{12, 8, 12, 8});
  border.HorizontalAlignment(HorizontalAlignment::Center);
  border.VerticalAlignment(VerticalAlignment::Center);
  auto text = TextBlock();
  text.Text(winrt::hstring(message));
  text.FontSize(13);
  text.Foreground(solid(255, 26, 26, 28));
  border.Child(text);
  toast.Content(border);
  // Activate first: the presenter change only sticks on a live window, and
  // the default frame would eat most of a 40 px toast.
  toast.Activate();
  auto const presenter = toast.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>();
  presenter.SetBorderAndTitleBar(false, false);
  presenter.IsAlwaysOnTop(true);
  auto const hwnd = rivet::system::NativeWindowHandle(toast);
  ::SetWindowLongW(hwnd, GWL_STYLE, ::GetWindowLongW(hwnd, GWL_STYLE) & ~(WS_CAPTION | WS_THICKFRAME | WS_DLGFRAME | WS_BORDER));
  ::SetWindowLongW(hwnd, GWL_EXSTYLE,
                   (::GetWindowLongW(hwnd, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE)) | WS_EX_TOOLWINDOW |
                       WS_EX_NOACTIVATE);
  HMONITOR monitor = ::MonitorFromRect(&around, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  ::GetMonitorInfoW(monitor, &info);
  // Position with SetWindowPos + FRAMECHANGED (twice: now and after the first
  // layout pass) so the client area is the whole window and the text is not
  // clipped by a leftover frame; HWND_TOPMOST keeps it above normal windows.
  RECT const work = info.rcWork;
  int const x = work.left + static_cast<int>(work.right - work.left - 360) / 2;
  auto const place = [toast, x, work] {
    auto const h = rivet::system::NativeWindowHandle(toast);
    ::SetWindowPos(h, HWND_TOPMOST, x, work.bottom - 64, 360, 44,
                   SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  };
  place();
  toast.DispatcherQueue().TryEnqueue([place] { place(); });
  auto timer = toast.DispatcherQueue().CreateTimer();
  timer.Interval(std::chrono::milliseconds(2200));
  timer.Tick([toast](auto const&, auto const&) { toast.Close(); });
  timer.Start();
}

std::string OverlayWindow::CurrentColor() const { return color_; }
int OverlayWindow::CurrentStroke() const { return stroke_; }

}  // namespace iris
