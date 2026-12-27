#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>

namespace iris {

// Annotation tools. The order is the toolbar order.
enum class Tool { Select = 0, Rect, Ellipse, Arrow, Line, Pencil, Highlighter, Mosaic, Text, Number, Measure, Color };

// What the user asked for once the selection is confirmed.
enum class Action { Copy, Save, Pin };

// One drawn mark, in selection-local physical pixels: (0, 0) is the
// selection's top-left corner, which is also the origin of the PNG the
// engine writes, so the host never converts anything before sending.
struct Shape {
  Tool tool{Tool::Rect};
  POINT a{};                      // top-left / start point / text corner / marker centre
  POINT b{};                      // bottom-right / end point
  std::vector<POINT> points;      // pencil and highlighter path
  int n{0};                       // number marker label; 0 = let the engine number it
  std::wstring text;
  std::string color{"#F0433A"};
  int stroke{3};
};

// The engine's `shapes` JSON array, exactly as iris capture --shapes takes it.
std::string ShapesToJson(std::vector<Shape> const& shapes);

// Appends one timestamped line to %TEMP%\iris\host.log (host diagnostics).
void Trace(char const* step);

// Full-virtual-desktop topmost overlay used for region selection and
// annotation. On show it displays a snapshot of the desktop taken by the
// engine; the area outside the selection is dimmed by four panes, so the
// selection itself is a clear window onto the (frozen) desktop. Geometry
// is reported in physical pixels because the capture engine takes them;
// all XAML placement is converted with the window's rasterization scale.
class OverlayWindow {
 public:
  struct Decision {
    RECT physical{};
    Action action{Action::Copy};
    std::vector<Shape> shapes;
  };

  using ConfirmHandler = std::function<void(Decision)>;
  using ColorHandler = std::function<void(POINT physical)>;
  // Called whenever the overlay hides itself without confirming.
  using DismissHandler = std::function<void()>;

  OverlayWindow(ConfirmHandler on_confirm, ColorHandler on_color, std::function<void()> on_dismiss);
  ~OverlayWindow();

  // The desktop PNG the engine just wrote; shown at 1:1 behind everything.
  void SetSnapshot(std::wstring png_path);
  // Shows the overlay over every monitor and gives it keyboard focus. A
  // second call while visible resets any in-progress drag and shapes.
  // `remembered` is the previous selection, if the user wants it back.
  void Show(RECT remembered = RECT{});
  void Hide();
  // Scrim darkness outside the selection (0 transparent .. 200 heavy).
  void SetScrimAlpha(int alpha) { scrim_alpha_ = alpha; }
  // Shows a short message above the taskbar of the monitor the overlay was on.
  static void Toast(std::wstring const& message, RECT around);

  // Decoded snapshot pixels (BGRA, virtual-desktop size), filled on a
  // worker thread after SetSnapshot so the loupe can read real colours.
  struct SnapshotPixels {
    std::mutex mutex;
    std::vector<BYTE> bgra;
    int width = 0;
    int height = 0;
    LONG left = 0;   // virtual-desktop origin of pixel (0, 0)
    LONG top = 0;
    bool ready = false;
  };

 private:
  void EnsureBuilt();
  void LayoutAll();
  void BuildChrome();
  void BuildToolbar();
  void BuildLoupe();
  void EnumerateWindows();
  void ResetSelection(RECT remembered);
  bool UpdateSelection(POINT current);
  void SetSelected(bool selected);
  void PlaceChrome();
  void PlaceShapeChrome();
  void SelectTool(Tool tool);
  void SelectShape(int index);
  void BeginDraw(POINT physical);
  void UpdateDraw(POINT physical);
  void CommitDraw();
  void DiscardDraft();
  void OpenTextBox(POINT physical);
  void CommitText();
  void PushUndo();
  void Undo();
  void Redo();
  void Confirm(Action action);
  void Cancel();
  bool HasSelection() const;
  int ShapeAt(POINT local) const;
  RECT ShapeBounds(Shape const& shape) const;
  POINT ClampToSelection(POINT physical) const;
  double Dips() const;  // rasterization scale: physical px per DIP
  float DipX(LONG physical_x) const;
  float DipY(LONG physical_y) const;
  POINT Local(POINT physical) const;
  void RenderShape(int index);
  void RenderShapeInto(winrt::Microsoft::UI::Xaml::Controls::Canvas const& layer, Shape const& shape, bool selected);
  void EraseShapeVisual(int index);
  void UpdateLoupe(POINT physical);
  void OpenColorPopover();
  void CloseColorPopover();
  void RefreshSwatch();
  void RebuildShapes();
  std::string CurrentColor() const;
  int CurrentStroke() const;

  std::shared_ptr<SnapshotPixels> pixels_ = std::make_shared<SnapshotPixels>();
  static LRESULT CALLBACK TrackSubclass(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR reference, DWORD_PTR data);

  struct WindowRect {
    HWND hwnd{};
    RECT bounds{};
    std::wstring title;
  };
  enum class Drag { None, New, MoveSelection, ResizeSelection, Draw, MoveShape, ResizeShape };

  // Chrome appended after every shape layer; shape layers are inserted
  // before it so badges, handles, loupe and toolbar stay on top.
  winrt::Microsoft::UI::Xaml::Window window_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Canvas canvas_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Image snapshot_{nullptr};
  std::vector<winrt::Microsoft::UI::Xaml::Shapes::Rectangle> panes_;
  winrt::Microsoft::UI::Xaml::Shapes::Rectangle selection_{nullptr};
  std::vector<winrt::Microsoft::UI::Xaml::Controls::Border> handles_;  // 8, for the selection
  winrt::Microsoft::UI::Xaml::Controls::TextBlock size_label_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border size_badge_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::TextBlock pos_label_{};
  winrt::Microsoft::UI::Xaml::Controls::Border pos_badge_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border hint_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border window_hl_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::TextBlock window_label_{};
  winrt::Microsoft::UI::Xaml::Controls::Border loupe_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Canvas loupe_canvas_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Image loupe_image_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::TextBlock loupe_text_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border toolbar_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border color_pop_{nullptr};
  winrt::Microsoft::UI::Xaml::Controls::Border shape_frame_{nullptr};
  std::vector<winrt::Microsoft::UI::Xaml::Controls::Border> shape_handles_;  // 8
  winrt::Microsoft::UI::Xaml::Controls::TextBox text_box_{nullptr};
  std::vector<winrt::Microsoft::UI::Xaml::Controls::Button> tool_buttons_;
  std::vector<winrt::Microsoft::UI::Xaml::Controls::Canvas> shape_layers_;

  ConfirmHandler on_confirm_;
  ColorHandler on_color_;
  std::function<void()> on_dismiss_;
  std::vector<WindowRect> windows_;
  RECT desktop_{};   // virtual desktop, physical
  POINT anchor_{};
  RECT selection_px_{};  // physical pixels, normalized
  RECT drag_sel_{};     // selection when a move/resize started
  Shape drag_shape_{};  // mark when a move/resize started
  RECT remembered_{};   // last confirmed selection, physical
  std::vector<Shape> shapes_;
  std::vector<std::vector<Shape>> undo_, redo_;
  int selected_{-1};
  Tool tool_{Tool::Select};
  Drag drag_{Drag::None};
  int drag_handle_{-1};
  int next_number_{1};
  std::string color_{"#F0433A"};
  int stroke_{3};
  int scrim_alpha_{80};
  bool built_{false};
  bool visible_{false};
  bool has_snapshot_{false};
};

}  // namespace iris
