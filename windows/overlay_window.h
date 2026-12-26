#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>

namespace iris {

// Annotation tools. The order is the toolbar order and the digit keys.
enum class Tool { Select = 0, Rect, Ellipse, Arrow, Text, Mosaic, Color };

// What the user asked for once the selection is confirmed.
enum class Action { CopySave, SaveOnly, Pin };

// One drawn shape, in selection-local physical pixels: (0, 0) is the
// selection's top-left corner, which is also the origin of the PNG the
// engine writes, so the host never converts anything before sending.
struct Shape {
  Tool tool{Tool::Rect};
  POINT a{};  // top-left, or the arrow's tail, or the text's top-left
  POINT b{};  // bottom-right, or the arrow's head
  std::wstring text;
  std::string color{"#F0433A"};
  int stroke{3};
};

// The engine's `shapes` JSON array, exactly as iris capture --shapes takes it.
std::string ShapesToJson(std::vector<Shape> const& shapes);

// Full-virtual-desktop topmost overlay used for region selection and
// annotation. The host shows it, the user drags a rectangle (physical
// pixels on the virtual desktop), optionally draws shapes inside it, then
// confirms or cancels. Geometry is reported in physical pixels because the
// capture engine takes them; all XAML placement is converted with the
// window's rasterization scale.
class OverlayWindow {
 public:
  struct Decision {
    RECT physical{};
    Action action{Action::CopySave};
    std::vector<Shape> shapes;
  };

  using ConfirmHandler = std::function<void(Decision)>;
  // Called with a virtual-desktop point when the color tool is clicked.
  using ColorHandler = std::function<void(POINT physical)>;

  OverlayWindow(ConfirmHandler on_confirm, ColorHandler on_color);
  ~OverlayWindow();

  // Shows the overlay over every monitor and gives it keyboard focus. A
  // second call while visible resets any in-progress drag and shapes.
  void Show();
  void Hide();

 private:
  void EnsureBuilt();
  void BuildToolbar();
  void ResetSelection();
  void UpdateSelection(POINT current);
  void PlaceChrome();
  void SelectTool(Tool tool);
  void BeginShape(POINT physical);
  void UpdateShape(POINT physical);
  void CommitShape();
  void DiscardDraft();
  void OpenTextBox(POINT physical);
  void CommitText();
  void Undo();
  void Confirm(Action action);
  void Cancel();
  bool HasSelection() const;
  POINT ClampToSelection(POINT physical) const;
  double Dips() const;  // rasterization scale: physical px per DIP
  void AddElement(winrt::Microsoft::UI::Xaml::UIElement const& element, uint32_t shape_index);
  void EraseElement(uint32_t shape_index);
  void ClearDraftVisuals();
  std::string CurrentColor() const;
  static LRESULT CALLBACK TrackSubclass(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR reference, DWORD_PTR data);

  // Chrome appended before any shape; shapes are inserted after it so the
  // badges and the toolbar always stay on top.
  static constexpr uint32_t kChromeCount = 3;

  winrt::Microsoft::UI::Xaml::Window window_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Canvas canvas_{nullptr};
  winrt::Microsoft::UI::Xaml::Shapes::Rectangle selection_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::TextBlock size_label_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border size_badge_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border toolbar_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::ComboBox color_box_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::TextBox text_box_{nullptr};
  std::vector<winrt::Microsoft::UI::Xaml::Controls::Button> tool_buttons_;
  ConfirmHandler on_confirm_;
  ColorHandler on_color_;
  POINT anchor_{};
  RECT selection_px_{};  // physical pixels, normalized
  std::vector<Shape> shapes_;
  std::vector<uint32_t> shape_element_counts_;  // XAML elements per shape, for undo
  std::vector<winrt::Microsoft::UI::Xaml::UIElement> draft_elements_;
  Shape draft_{};
  Tool tool_{Tool::Select};
  bool dragging_{false};
  bool drawing_{false};
  bool built_{false};
  bool visible_{false};
};

}  // namespace iris
