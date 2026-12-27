#pragma once

#include "pch.h"
#include "MainWindow.g.h"
#include "system_services.hpp"
#include "winui_window.hpp"
#include "GeneratedBackend.hpp"
#include "overlay_window.h"
#include "pin_window.h"
#include "tray_icon.h"

#include <filesystem>
#include <memory>
#include <vector>

namespace winrt::IrisHost::implementation {

struct MainWindow : MainWindowT<MainWindow> {
  MainWindow();

  // Stable HWND access for the global hotkey and the clipboard owner.
  [[nodiscard]] HWND WindowHandle() { return rivet::system::NativeWindowHandle(*this); }

  // Shows the selection overlay; also the WM_HOTKEY entry point.
  void StartCapture();

  // Captures the last selected region again, without the overlay (Snipaste's
  // "repeat" hotkey). Falls back to a fresh capture when there is no region.
  void RepeatLastCapture();

  // Ends the process from the tray menu; the window's close button only
  // hides it to the tray.
  void QuitApplication();

  enum TrayCommand {
    kTrayCapture = 1,
    kTrayRepeat = 2,
    kTrayShow = 3,
    kTrayFolder = 4,
    kTrayQuit = 5,
  };
  // The tray's right-click menu: a small borderless XAML window at the
  // cursor, closed on a click outside or on a command.
  void ShowTrayMenu(POINT screen);
  void RunTrayCommand(int id);

  // A second launch with --capture starts a capture and --pin <png> pins a
  // file; any other activation just raises the existing window (done by App).
  void ReceiveActivationArguments(std::vector<std::wstring> arguments);

  // Thread-safe orderly backend stop shared by window close and OS shutdown.
  void StopBackendOrderly();

  void Capture_Click(winrt::Windows::Foundation::IInspectable const& sender,
                     Microsoft::UI::Xaml::RoutedEventArgs const& args);
  void Folder_Click(winrt::Windows::Foundation::IInspectable const& sender,
                    Microsoft::UI::Xaml::RoutedEventArgs const& args);

 private:
  winrt::fire_and_forget InitializeBackendAsync();
  // Takes the desktop snapshot the overlay freezes, then shows the overlay.
  std::filesystem::path SnapshotPath() const;
  void RestoreMainWindow();
  void OnCaptureDismissed();
  void OnCaptureDecision(iris::OverlayWindow::Decision decision);
  // Runs the engine on `region` once the overlay's dimming is gone and
  // reports the result for `action`.
  void CaptureRegionAsync(RECT region, std::string shapes, iris::Action action);
  void InstallTray();
  void OnColorPick(POINT physical);
  void ShowCaptureResult(rivet_app::CaptureResult const& result, iris::Action action);
  winrt::fire_and_forget SaveAsAsync(std::filesystem::path source, std::wstring size);
  static winrt::Windows::Foundation::Collections::IVector<winrt::hstring> single_vector(winrt::hstring value);
  static std::wstring timestamp();
  // `origin` is where the pinned image appears (the captured region's
  // top-left); when `use_origin` is false it appears at the cursor.
  void PinImage(std::filesystem::path png, POINT origin, bool use_origin);
  std::filesystem::path CaptureFolder() const;
  void SetReadyUi();
  void SetErrorUi(std::string const& message);
  void SetStatus(std::wstring const& message);

  std::shared_ptr<rivet::windows::Backend> backend_;
  std::unique_ptr<iris::OverlayWindow> overlay_;
  std::vector<std::shared_ptr<iris::PinWindow>> pins_;
  bool closed_{false};
  bool hotkey_registered_{false};
  bool subclass_installed_{false};
  bool capturing_{false};              // snapshot taken or overlay up, until it closes
  bool base_hidden_for_capture_{false};
  POINT pin_origin_{};  // top-left of the last capture, where a pin appears
  RECT last_region_{};  // the last confirmed selection, for the repeat hotkey
  bool has_last_region_{false};
  bool quitting_{false};        // set by the tray's Quit: the next close is real
  bool tray_hint_shown_{false}; // "still running in the tray" toast, once
  iris::TrayIcon tray_;
};

}  // namespace winrt::IrisHost::implementation

namespace winrt::IrisHost::factory_implementation {

struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};

}  // namespace winrt::IrisHost::factory_implementation
