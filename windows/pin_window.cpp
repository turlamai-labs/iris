#include "pch.h"
#include "pin_window.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Windows.Storage.Streams.h>
#include <wincodec.h>

#include "clipboard.hpp"
#include "winui_window.hpp"

namespace iris {

namespace {

using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;

constexpr double kMinZoom = 0.25;
constexpr double kMaxZoom = 8.0;
constexpr double kZoomStep = 1.25;

winrt::Microsoft::UI::Xaml::Controls::MenuFlyoutItem MenuItem(std::wstring const& label,
                                                  std::function<void()> action) {
  using namespace winrt::Microsoft::UI::Xaml::Controls;
  MenuFlyoutItem item;
  item.Text(winrt::hstring(label));
  item.Click([action = std::move(action)](auto const&, auto const&) { action(); });
  return item;
}

}  // namespace

bool PngPixelSize(std::filesystem::path const& path, SIZE& size) {
  winrt::com_ptr<IWICImagingFactory> factory;
  if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IWICImagingFactory), factory.put_void()))) {
    return false;
  }
  winrt::com_ptr<IWICStream> stream;
  if (FAILED(factory->CreateStream(stream.put()))) return false;
  if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_READ))) return false;
  winrt::com_ptr<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                               decoder.put()))) {
    return false;
  }
  winrt::com_ptr<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, frame.put()))) return false;
  UINT width = 0;
  UINT height = 0;
  if (FAILED(frame->GetSize(&width, &height))) return false;
  size = SIZE{static_cast<LONG>(width), static_cast<LONG>(height)};
  return true;
}

PinWindow::PinWindow(std::filesystem::path png, POINT screen, ClosedHandler on_closed)
    : path_(std::move(png)), screen_(screen), on_closed_(std::move(on_closed)) {
  if (!PngPixelSize(path_, pixels_)) {
    throw std::runtime_error("cannot read PNG size");
  }
}

PinWindow::~PinWindow() {
  if (window_) window_.Close();
}

void PinWindow::Build() {
  built_ = true;
  window_ = Window{};
  window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);
  window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .IsAlwaysOnTop(true);
  // Tool windows skip the taskbar and Alt+Tab.
  window_.AppWindow().IsShownInSwitchers(false);

  auto border = Border{};
  border.Background(SolidColorBrush(winrt::Microsoft::UI::ColorHelper::FromArgb(255, 24, 24, 28)));
  border.BorderBrush(SolidColorBrush(winrt::Microsoft::UI::ColorHelper::FromArgb(255, 90, 90, 96)));
  border.BorderThickness(Thickness{1});
  border.Padding(Thickness{0});

  root_ = Grid{};
  border.Child(root_);
  window_.Content(border);

  image_ = Image{};
  image_.Stretch(Stretch::None);
  // WinUI needs forward slashes in file URIs.
  std::wstring uri = path_.wstring();
  std::replace(uri.begin(), uri.end(), L'\\', L'/');
  image_.Source(winrt::Microsoft::UI::Xaml::Media::Imaging::BitmapImage(
      winrt::Windows::Foundation::Uri(winrt::hstring(L"file:///" + uri))));
  root_.Children().Append(image_);

  // The context menu mirrors the keyboard: close and copy.
  auto menu = MenuFlyout{};
  menu.Items().Append(MenuItem(L"复制图片  Ctrl+C", [this] { CopyToClipboard(); }));
  menu.Items().Append(MenuItem(L"实际大小  Ctrl+0", [this] {
    zoom_ = 1.0;
    MoveAndResize();
  }));
  menu.Items().Append(MenuItem(L"关闭  Esc", [this] { window_.Close(); }));
  root_.ContextFlyout(menu);
  root_.RightTapped([this](auto const&, auto const& e) { e.Handled(false); });

  root_.PointerPressed([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    drag_cursor_ = screen_;
    ::GetCursorPos(&drag_cursor_);
    drag_origin_ = screen_;
    dragging_ = true;
    root_.CapturePointer(e.Pointer());
    e.Handled(true);
  });
  root_.PointerMoved([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (!dragging_) return;
    POINT now{};
    ::GetCursorPos(&now);
    screen_.x = drag_origin_.x + (now.x - drag_cursor_.x);
    screen_.y = drag_origin_.y + (now.y - drag_cursor_.y);
    MoveAndResize();
    e.Handled(true);
  });
  root_.PointerReleased([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    if (!dragging_) return;
    dragging_ = false;
    root_.ReleasePointerCapture(e.Pointer());
    e.Handled(true);
  });

  // Wheel zoom is centred on the cursor: the image point under the cursor
  // stays there before and after the zoom.
  root_.PointerWheelChanged([this](winrt::Windows::Foundation::IInspectable const&, PointerRoutedEventArgs const& e) {
    auto const delta = e.GetCurrentPoint(root_).Properties().MouseWheelDelta();
    if (delta == 0) return;
    POINT cursor{};
    ::GetCursorPos(&cursor);
    ApplyZoom(cursor, delta > 0 ? kZoomStep : 1.0 / kZoomStep);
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
    root_.KeyboardAccelerators().Append(accelerator);
  };
  using VK = winrt::Windows::System::VirtualKey;
  using Mod = winrt::Windows::System::VirtualKeyModifiers;
  bind(VK::Escape, Mod::None, [this] { window_.Close(); });
  bind(VK::C, Mod::Control, [this] { CopyToClipboard(); });
  auto actual_size = [this] {
    zoom_ = 1.0;
    MoveAndResize();
  };
  bind(VK::Number0, Mod::Control, actual_size);

  window_.Closed([this](auto const&, auto const&) {
    if (on_closed_) on_closed_(this);
  });
}

double PinWindow::Scale() const { return root_.XamlRoot().RasterizationScale(); }

// Size of the image in DIPs at the current zoom.
winrt::Windows::Foundation::Point PinWindow::ImageDips() const {
  auto const scale = Scale();
  return {static_cast<float>(pixels_.cx * zoom_ / scale),
          static_cast<float>(pixels_.cy * zoom_ / scale)};
}

// Physical size of the window from the image size and zoom.
void PinWindow::ApplyZoom(POINT anchor_screen, double factor) {
  auto const next = std::clamp(zoom_ * factor, kMinZoom, kMaxZoom);
  if (next == zoom_) return;

  // Where the anchor sits inside the window, as a fraction of the image.
  double const span_x = static_cast<double>(std::max<LONG>(static_cast<LONG>(pixels_.cx * zoom_), 1));
  double const span_y = static_cast<double>(std::max<LONG>(static_cast<LONG>(pixels_.cy * zoom_), 1));
  double const fx = (anchor_screen.x - screen_.x) / span_x;
  double const fy = (anchor_screen.y - screen_.y) / span_y;
  zoom_ = next;
  // Keep the same image point under the cursor.
  screen_.x = anchor_screen.x - static_cast<LONG>(fx * pixels_.cx * zoom_);
  screen_.y = anchor_screen.y - static_cast<LONG>(fy * pixels_.cy * zoom_);
  MoveAndResize();
}

void PinWindow::MoveAndResize() {
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  auto const w = static_cast<int>(std::lround(pixels_.cx * zoom_)) + 2;
  auto const h = static_cast<int>(std::lround(pixels_.cy * zoom_)) + 2;
  ::SetWindowPos(hwnd, HWND_TOPMOST, screen_.x, screen_.y, w, h, SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void PinWindow::Show() {
  Build();
  window_.Activate();
  // The presenter change only sticks on a live window; then drop the
  // non-client frame the default presenter leaves behind (same recipe as the
  // overlay) so the pin is just the image and its one-pixel edge.
  window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);
  window_.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .IsAlwaysOnTop(true);
  auto const hwnd = rivet::system::NativeWindowHandle(window_);
  ::SetWindowLongW(hwnd, GWL_STYLE, ::GetWindowLongW(hwnd, GWL_STYLE) &
                                      ~(WS_CAPTION | WS_THICKFRAME | WS_DLGFRAME | WS_BORDER));
  ::SetWindowLongW(hwnd, GWL_EXSTYLE,
                   (::GetWindowLongW(hwnd, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE)) |
                       WS_EX_TOOLWINDOW);
  // Place after activation so the XAML root exists for the scale query.
  MoveAndResize();
  (void)root_.Focus(FocusState::Programmatic);
}

void PinWindow::CopyToClipboard() const {
  (void)CopyPngToClipboard(rivet::system::NativeWindowHandle(window_), path_);
}

}  // namespace iris
