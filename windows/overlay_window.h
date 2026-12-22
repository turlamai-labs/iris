#pragma once

#include <windows.h>

#include <functional>

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>

namespace iris {

// Full-virtual-desktop topmost overlay used for region selection. The host
// shows it, the user drags a rectangle (physical pixels on the virtual
// desktop), then confirms or cancels. Geometry is reported in physical
// pixels because the capture engine takes them; all XAML placement is
// converted with the window's rasterization scale.
class OverlayWindow {
 public:
  // `physical` is the confirmed rectangle in virtual-desktop pixels.
  // `copy_to_clipboard` distinguishes "copy and save" from "save only".
  struct Decision {
    RECT physical{};
    bool copy_to_clipboard{true};
  };

  using ConfirmHandler = std::function<void(Decision)>;

  explicit OverlayWindow(ConfirmHandler on_confirm);
  ~OverlayWindow();

  // Shows the overlay over every monitor and gives it keyboard focus. A
  // second call while visible resets any in-progress drag.
  void Show();
  void Hide();

 private:
  void EnsureBuilt();
  void ResetSelection();
  void UpdateSelection(POINT current);
  void PlaceChrome();
  void FinishDrag(POINT end);
  void Confirm(bool copy_to_clipboard);
  void Cancel();
  static LRESULT CALLBACK TrackSubclass(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR reference, DWORD_PTR data);

  winrt::Microsoft::UI::Xaml::Window window_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Canvas canvas_{nullptr};
  winrt::Microsoft::UI::Xaml::Shapes::Rectangle selection_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::TextBlock size_label_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border size_badge_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border toolbar_{nullptr};
  ConfirmHandler on_confirm_;
  POINT anchor_{};
  RECT selection_px_{};  // physical pixels, normalized
  bool dragging_{false};
  bool built_{false};
  bool visible_{false};
};

}  // namespace iris
