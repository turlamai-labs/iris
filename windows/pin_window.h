#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>

#include <winrt/Microsoft.UI.Xaml.Controls.h>

namespace iris {

// A pinned image: a borderless, always-on-top window showing one PNG at a
// zoom the user chooses. Drag to move, wheel to zoom, `Esc` or the context
// menu to close, `Ctrl+C` or the menu to copy. The window is shown at 1:1
// physical pixels first so a pinned screenshot reads exactly like the
// screen it came from.
class PinWindow {
 public:
  // `on_closed` runs on the UI thread when the user closes the window, so
  // the owner can drop its reference.
  using ClosedHandler = std::function<void(PinWindow*)>;

  PinWindow(std::filesystem::path png, POINT screen, ClosedHandler on_closed);
  ~PinWindow();

  void Show();

 private:
  void Build();
  void ApplyZoom(POINT anchor_screen, double factor);
  void MoveAndResize();
  winrt::Windows::Foundation::Point ImageDips() const;
  double Scale() const;  // physical px per DIP on the window's monitor
  void CopyToClipboard() const;

  std::filesystem::path path_;
  POINT screen_;  // top-left in physical screen pixels
  ClosedHandler on_closed_;
  winrt::Microsoft::UI::Xaml::Window window_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Grid root_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Image image_{nullptr};
  SIZE pixels_{};  // image size in physical pixels
  double zoom_{1.0};
  POINT drag_cursor_{};
  POINT drag_origin_{};
  bool dragging_{false};
  bool built_{false};
};

// Decodes a PNG's pixel size without keeping the decoded pixels.
bool PngPixelSize(std::filesystem::path const& path, SIZE& size);

}  // namespace iris
