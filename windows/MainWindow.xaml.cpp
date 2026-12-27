#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include "clipboard.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

#include <shobjidl_core.h>
#include <shellapi.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.h>

namespace winrt::IrisHost::implementation {

namespace {

constexpr int kHotkeyId = 1;
constexpr UINT kHotkeyModifiers = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
constexpr UINT kHotkeyVirtualKey = 'A';
// Repeat the last region without the overlay.
constexpr int kRepeatHotkeyId = 2;
constexpr UINT kRepeatHotkeyVirtualKey = 'Z';

std::filesystem::path executable_path() {
  std::wstring buffer(32768, L'\0');
  auto const length = ::GetModuleFileNameW(nullptr, buffer.data(),
                                          static_cast<DWORD>(buffer.size()));
  if (length == 0 || length == buffer.size()) {
    throw std::runtime_error("GetModuleFileNameW failed");
  }
  buffer.resize(length);
  return std::filesystem::path(buffer);
}

std::string utf8(std::filesystem::path const& path) {
  auto const wide = path.wstring();
  if (wide.empty()) return {};
  auto const size = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                                          static_cast<int>(wide.size()),
                                          nullptr, 0, nullptr, nullptr);
  if (size <= 0) throw std::runtime_error("WideCharToMultiByte failed");
  std::string result(static_cast<std::size_t>(size), '\0');
  if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                            static_cast<int>(wide.size()),
                            result.data(), size, nullptr, nullptr) != size) {
    throw std::runtime_error("WideCharToMultiByte failed");
  }
  return result;
}

rivet::windows::RacketRuntimeConfig runtime_config() {
  auto const exe = executable_path();
  auto const root = exe.parent_path();
  auto const runtime = root / L"runtime";

  rivet::windows::RacketRuntimeConfig config;
  config.executable_path = utf8(exe);
  config.petite_boot = utf8(runtime / L"petite.boot");
  config.scheme_boot = utf8(runtime / L"scheme.boot");
  config.racket_boot = utf8(runtime / L"racket.boot");
  config.backend_bundle = utf8(root / L"res" / L"core.zo");
  config.module_name = rivet_app::kModuleName;
  config.entry_symbol = rivet_app::kEntryName;
  config.dll_dir = runtime.wstring();
  return config;
}

std::wstring temp_dir() {
  std::wstring buffer(MAX_PATH + 1, L'\0');
  auto const length = ::GetTempPathW(static_cast<DWORD>(buffer.size()), buffer.data());
  buffer.resize(length);
  return buffer;
}

// WM_HOTKEY arrives on the main window's message loop; a subclass is the
// only way to observe it without replacing the WinUI window procedure.
LRESULT CALLBACK HotkeySubclass(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                UINT_PTR, DWORD_PTR reference) {
  auto* self = reinterpret_cast<MainWindow*>(reference);
  if (message == WM_HOTKEY && self) {
    if (wparam == kHotkeyId) {
      self->StartCapture();
      return 0;
    }
    if (wparam == kRepeatHotkeyId) {
      self->RepeatLastCapture();
      return 0;
    }
  }
  return ::DefSubclassProc(hwnd, message, wparam, lparam);
}

// Puts a short UTF-16 string on the clipboard (the picked colour).
bool CopyTextToClipboard(HWND owner, std::wstring const& text) {
  auto const bytes = (text.size() + 1) * sizeof(wchar_t);
  auto const handle = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!handle) return false;
  auto const target = ::GlobalLock(handle);
  if (!target) {
    ::GlobalFree(handle);
    return false;
  }
  std::memcpy(target, text.c_str(), bytes);
  ::GlobalUnlock(handle);
  if (!::OpenClipboard(owner)) {
    ::GlobalFree(handle);
    return false;
  }
  bool ok = false;
  if (::EmptyClipboard()) ok = ::SetClipboardData(CF_UNICODETEXT, handle) != nullptr;
  if (!ok) ::GlobalFree(handle);
  ::CloseClipboard();
  return ok;
}

}  // namespace

MainWindow::MainWindow() {
  InitializeComponent();
  Title(L"Iris");
  (void)rivet::system::ApplyAppIcon(*this);

  Closed([this](auto const&, auto const&) {
    closed_ = true;
    auto const hwnd = WindowHandle();
    if (hotkey_registered_) {
      ::UnregisterHotKey(hwnd, kHotkeyId);
      ::UnregisterHotKey(hwnd, kRepeatHotkeyId);
      hotkey_registered_ = false;
    }
    if (subclass_installed_) {
      ::RemoveWindowSubclass(hwnd, HotkeySubclass, 1);
      subclass_installed_ = false;
    }
    tray_.Remove();
    overlay_.reset();
    pins_.clear();
    StopBackendOrderly();
  });

  // The close button hides to the tray like Snipaste; only the tray's Quit
  // (or a system shutdown) really closes the window.
  AppWindow().Closing([this](auto const&, auto const& args) {
    if (quitting_ || !tray_.visible()) return;
    args.Cancel(true);
    AppWindow().Hide();
    if (tray_hint_shown_) return;
    tray_hint_shown_ = true;
    iris::OverlayWindow::Toast(L"Iris 已收进托盘，右键托盘图标可退出", RECT{});
  });

  try {
    auto const hwnd = WindowHandle();
    subclass_installed_ = ::SetWindowSubclass(hwnd, HotkeySubclass, 1,
                                               reinterpret_cast<DWORD_PTR>(this)) != FALSE;
    hotkey_registered_ =
        ::RegisterHotKey(hwnd, kHotkeyId, kHotkeyModifiers, kHotkeyVirtualKey) != FALSE;
    (void)::RegisterHotKey(hwnd, kRepeatHotkeyId, kHotkeyModifiers, kRepeatHotkeyVirtualKey);
  } catch (std::exception const&) {
    // A missing interop handle is reported through the status bar below.
  }
  if (!hotkey_registered_) {
    HintText().Text(L"截图热键 Ctrl + Alt + A 被其他程序占用，请用下方「立即截图」按钮。");
  }
  InstallTray();

  overlay_ = std::make_unique<iris::OverlayWindow>(
      [this](iris::OverlayWindow::Decision decision) { OnCaptureDecision(decision); },
      [this](POINT physical) { OnColorPick(physical); },
      [this] { OnCaptureDismissed(); });
  InitializeBackendAsync();
}

void MainWindow::StopBackendOrderly() {
  if (auto backend = std::atomic_load(&backend_); backend != nullptr) {
    backend->stop();
  }
}

winrt::fire_and_forget MainWindow::InitializeBackendAsync() {
  auto const dispatcher = DispatcherQueue();
  auto const weak = get_weak();
  auto backend = std::make_shared<rivet::windows::Backend>(runtime_config());

  try {
    rivet::system::InstallShutdownHook([this] { StopBackendOrderly(); });
  } catch (std::exception const&) {
    // Shutdown coverage never blocks startup; window close still stops it.
  }

  try {
    // Booting the embedded runtime blocks on file I/O, so startup runs off
    // the UI thread; capture traffic afterwards is completion-driven.
    co_await winrt::resume_background();
    backend->start();

    if (!dispatcher.TryEnqueue([weak, backend] {
          if (auto window = weak.get(); window && !window->closed_) {
            std::atomic_store(&window->backend_, backend);
            window->SetReadyUi();
          } else {
            std::thread([backend] { backend->stop(); }).detach();
          }
        })) {
      backend->stop();
    }
  } catch (std::exception const& e) {
    auto message = std::string(e.what());
    dispatcher.TryEnqueue([weak, message = std::move(message)] {
      if (auto window = weak.get()) window->SetErrorUi(message);
    });
  }
}

void MainWindow::StartCapture() {
  if (closed_ || capturing_ || !overlay_) return;
  auto backend = std::atomic_load(&backend_);
  if (!backend || !backend->running()) {
    SetErrorUi("Racket backend is not running");
    return;
  }
  // The overlay shows a frozen copy of the desktop, so the main window has
  // to be out of the picture before the engine takes it.
  capturing_ = true;
  base_hidden_for_capture_ = !AppWindow().IsVisible();
  AppWindow().Hide();
  auto const dispatcher = DispatcherQueue();
  auto const weak = get_weak();
  auto const snapshot_path = SnapshotPath();
  auto const snapshot_u8 = utf8(snapshot_path);
  {
    auto const line = "request " + std::to_string(::GetSystemMetrics(SM_CXVIRTUALSCREEN)) + "x" +
                      std::to_string(::GetSystemMetrics(SM_CYVIRTUALSCREEN)) + " at " +
                      std::to_string(::GetSystemMetrics(SM_XVIRTUALSCREEN)) + "," +
                      std::to_string(::GetSystemMetrics(SM_YVIRTUALSCREEN));
    iris::Trace(line.c_str());
  }
  try {
    rivet_app::API api(*backend);
    (void)api.capture_region_async(
        ::GetSystemMetrics(SM_XVIRTUALSCREEN), ::GetSystemMetrics(SM_YVIRTUALSCREEN),
        ::GetSystemMetrics(SM_CXVIRTUALSCREEN), ::GetSystemMetrics(SM_CYVIRTUALSCREEN), snapshot_u8, "",
        [dispatcher, weak, snapshot_path](rivet_app::Result<rivet_app::CaptureResult> result) {
          auto const shown = [weak, snapshot_path](bool ok, std::string error) {
            auto window = weak.get();
            if (!window || window->closed_) return;
            window->capturing_ = false;
            if (!ok) {
              window->RestoreMainWindow();
              window->SetErrorUi("desktop snapshot failed: " + error);
              return;
            }
            window->overlay_->SetSnapshot(snapshot_path.wstring());
            window->overlay_->Show();
          };
          try {
            auto const value = result.get();
            auto const line = "snapshot " + std::to_string(value.width) + "x" + std::to_string(value.height) + " at " +
                              std::to_string(value.x) + "," + std::to_string(value.y) + " ok=" + (value.ok ? "1" : "0") +
                              " " + value.error;
            iris::Trace(line.c_str());
            (void)dispatcher.TryEnqueue([shown, value = std::move(value)] {
              shown(value.ok, value.ok ? std::string{} : value.error);
            });
          } catch (std::exception const& e) {
            auto message = std::string(e.what());
            (void)dispatcher.TryEnqueue([shown, message = std::move(message)] { shown(false, message); });
          }
        });
  } catch (std::exception const& e) {
    capturing_ = false;
    RestoreMainWindow();
    SetErrorUi(e.what());
  }
}

std::filesystem::path MainWindow::SnapshotPath() const {
  return CaptureFolder() / L"desktop.png";
}

// The overlay is gone: the main window comes back unless the user had it
// hidden before the capture started.
void MainWindow::RestoreMainWindow() {
  if (closed_ || base_hidden_for_capture_) return;
  AppWindow().Show();
}

void MainWindow::OnCaptureDismissed() {
  capturing_ = false;
  RestoreMainWindow();
}

void MainWindow::ReceiveActivationArguments(std::vector<std::wstring> arguments) {
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (arguments[i] == L"--capture") {
      StartCapture();
    } else if (arguments[i] == L"--pin" && i + 1 < arguments.size()) {
      PinImage(std::filesystem::path(arguments[++i]), POINT{}, false);
    }
  }
}

void MainWindow::Capture_Click(winrt::Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&) {
  StartCapture();
}

void MainWindow::Folder_Click(winrt::Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&) {
  auto const folder = CaptureFolder();
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  ::ShellExecuteW(WindowHandle(), L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void MainWindow::OnCaptureDecision(iris::OverlayWindow::Decision decision) {
  capturing_ = false;
  auto const& r = decision.physical;
  // The shapes are drawn by the engine before the PNG is written, in the
  // same coordinates the host used for the live preview.
  auto const shapes = iris::ShapesToJson(decision.shapes);
  last_region_ = r;
  has_last_region_ = true;
  pin_origin_ = POINT{r.left, r.top};
  CaptureRegionAsync(r, shapes, decision.action);
}

void MainWindow::RepeatLastCapture() {
  if (closed_ || capturing_) return;
  if (!has_last_region_) return StartCapture();
  auto backend = std::atomic_load(&backend_);
  if (!backend || !backend->running()) {
    SetErrorUi("Racket backend is not running");
    return;
  }
  // Nothing is shown; only the main window (if any) must be out of the
  // picture before the engine copies the screen.
  capturing_ = true;
  base_hidden_for_capture_ = !AppWindow().IsVisible();
  AppWindow().Hide();
  CaptureRegionAsync(last_region_, "", iris::Action::Copy);
}

void MainWindow::CaptureRegionAsync(RECT r, std::string shapes, iris::Action action) {
  auto const dispatcher = DispatcherQueue();
  auto const weak = get_weak();
  // The overlay has just hidden itself; give the compositor one beat so the
  // dimming is gone before the engine copies the screen.
  auto const timer = dispatcher.CreateTimer();
  timer.Interval(std::chrono::milliseconds(120));
  timer.Tick([this, r, shapes = std::move(shapes), action, dispatcher, weak, timer](
                 auto const&, auto const&) mutable {
    timer.Stop();
    auto backend = std::atomic_load(&backend_);
    if (closed_ || !backend || !backend->running()) {
      RestoreMainWindow();
      SetErrorUi("Racket backend is not running");
      return;
    }
    try {
    rivet_app::API api(*backend);
    (void)api.capture_region_async(
        r.left, r.top, r.right - r.left, r.bottom - r.top, "", shapes,
        // The completion runs on a backend thread; only the dispatcher
        // hop touches the window.
        [dispatcher, weak, action](rivet_app::Result<rivet_app::CaptureResult> result) {
          try {
            auto value = result.get();
            (void)dispatcher.TryEnqueue([weak, value = std::move(value), action] {
              if (auto window = weak.get(); window && !window->closed_) {
                window->ShowCaptureResult(value, action);
              }
            });
          } catch (std::exception const& e) {
            auto message = std::string(e.what());
            (void)dispatcher.TryEnqueue([weak, message = std::move(message)] {
              if (auto window = weak.get(); window && !window->closed_) {
                window->SetErrorUi(message);
              }
            });
          }
        });
  } catch (std::exception const& e) {
    RestoreMainWindow();
    SetErrorUi(e.what());
  }
  });
  timer.Start();
}

// The color tool: one pixel from the engine, copied as "#RRGGBB".
void MainWindow::OnColorPick(POINT physical) {
  auto backend = std::atomic_load(&backend_);
  if (closed_ || !backend || !backend->running()) return;
  auto const dispatcher = DispatcherQueue();
  auto const weak = get_weak();
  try {
    rivet_app::API api(*backend);
    (void)api.color_at_async(
        physical.x, physical.y,
        [dispatcher, weak](rivet_app::Result<rivet_app::ColorResult> result) {
          try {
            auto value = result.get();
            (void)dispatcher.TryEnqueue([weak, value = std::move(value)] {
              auto window = weak.get();
              if (!window || window->closed_) return;
              if (!value.ok) {
                window->SetErrorUi("color failed: " + value.error);
                return;
              }
              auto const hex = winrt::to_hstring(value.hex);
              (void)CopyTextToClipboard(window->WindowHandle(), std::wstring(hex.c_str()));
              iris::OverlayWindow::Toast(std::wstring(L"已复制颜色 ") + hex.c_str(), RECT{});
            });
          } catch (std::exception const& e) {
            auto message = std::string(e.what());
            (void)dispatcher.TryEnqueue([weak, message = std::move(message)] {
              if (auto window = weak.get(); window && !window->closed_) window->SetErrorUi(message);
            });
          }
        });
  } catch (std::exception const& e) {
    SetErrorUi(e.what());
  }
}

// UI thread: the backend has written the PNG and reports the real bounds.
void MainWindow::ShowCaptureResult(rivet_app::CaptureResult const& result, iris::Action action) {
  capturing_ = false;
  if (!result.ok) {
    RestoreMainWindow();
    SetErrorUi("capture failed: " + result.error);
    return;
  }

  auto const path = std::filesystem::path(winrt::to_hstring(result.path).c_str());
  LastPathText().Text(winrt::to_hstring(result.path));
  auto const size = std::to_wstring(result.width) + L" × " + std::to_wstring(result.height);

  if (action == iris::Action::Pin) {
    RestoreMainWindow();
    PinImage(path, pin_origin_, true);
    SetStatus(L"已贴到屏幕（" + size + L"）");
    return;
  }

  // Copy and Save both keep a file in the history folder first; the user
  // never loses a capture because a picker was cancelled.
  if (!iris::CopyPngToClipboard(WindowHandle(), path)) {
    RestoreMainWindow();
    SetErrorUi("image saved, but copying to the clipboard failed");
    return;
  }
  if (action == iris::Action::Copy) {
    RestoreMainWindow();
    SetStatus(L"已复制到剪贴板并保存（" + size + L"）");
    iris::OverlayWindow::Toast(L"已复制到剪贴板", RECT{});
    return;
  }

  // Save: ask where; cancelling keeps the clipboard copy and the history file.
  SaveAsAsync(path, size);
}

// The picker must be awaited on the UI thread; cancelling keeps the
// clipboard copy and the history file.
winrt::fire_and_forget MainWindow::SaveAsAsync(std::filesystem::path source, std::wstring size) {
  auto const weak = get_weak();
  auto lifetime = get_strong();
  bool saved = false;
  std::wstring saved_to;
  try {
    winrt::Windows::Storage::Pickers::FileSavePicker picker;
    picker.as<::IInitializeWithWindow>()->Initialize(WindowHandle());
    picker.SuggestedStartLocation(winrt::Windows::Storage::Pickers::PickerLocationId::PicturesLibrary);
    picker.DefaultFileExtension(L".png");
    picker.FileTypeChoices().Insert(L"PNG", single_vector(winrt::hstring(L".png")));    picker.SuggestedFileName(L"Iris " + timestamp());
    if (auto file = co_await picker.PickSaveFileAsync()) {
      std::filesystem::copy_file(source, file.Path().c_str(), std::filesystem::copy_options::overwrite_existing);
      saved = true;
      saved_to = file.Path().c_str();
    }
  } catch (winrt::hresult_error const& e) {
    if (auto window = weak.get(); window && !window->closed_) window->SetErrorUi(std::string("save failed: ") + winrt::to_string(e.message()));
  } catch (std::exception const& e) {
    if (auto window = weak.get(); window && !window->closed_) window->SetErrorUi(e.what());
  }
  // Back on the UI thread for the status line; the picker may have resumed
  // us on a worker thread.
  auto const shown = [weak, saved, saved_to = std::move(saved_to), size = std::move(size)] {
    auto window = weak.get();
    if (!window || window->closed_) return;
    window->RestoreMainWindow();
    if (saved) {
      window->SetStatus(L"已保存到 " + saved_to + L"（" + size + L"）");
    } else {
      window->SetStatus(L"已复制到剪贴板，取消另存");
    }
  };
  if (!DispatcherQueue().TryEnqueue(shown)) shown();
}

winrt::Windows::Foundation::Collections::IVector<winrt::hstring> MainWindow::single_vector(winrt::hstring value) {
  return winrt::single_threaded_vector<winrt::hstring>({std::move(value)});
}

std::wstring MainWindow::timestamp() {
  SYSTEMTIME now{};
  ::GetLocalTime(&now);
  wchar_t buffer[64]{};
  std::swprintf(buffer, 64, L"%04d-%02d-%02d %02d-%02d-%02d", now.wYear, now.wMonth, now.wDay, now.wHour,
                now.wMinute, now.wSecond);
  return buffer;
}

// Pins a PNG near the cursor; the window owns itself until the user
// closes it.
void MainWindow::PinImage(std::filesystem::path png, POINT origin, bool use_origin) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(png, ec)) {
    SetErrorUi("no image to pin: " + std::string(png.string()));
    return;
  }
  POINT at{};
  if (use_origin) {
    at = origin;
  } else {
    ::GetCursorPos(&at);
  }
  auto pin = std::make_shared<iris::PinWindow>(
      std::move(png), at, [this](iris::PinWindow* closed) {
        pins_.erase(std::remove_if(pins_.begin(), pins_.end(),
                                   [closed](auto const& p) { return p.get() == closed; }),
                    pins_.end());
      });
  pins_.push_back(pin);
  pin->Show();
}

std::filesystem::path MainWindow::CaptureFolder() const {
  return std::filesystem::path(temp_dir()) / L"iris";
}

namespace {

// True when the executable carries its own icon group (a release build embeds
// assets/branding/app.ico; a staged developer build may not).
BOOL CALLBACK HasIconGroup(HMODULE, LPCWSTR, LPWSTR, LONG_PTR found) {
  *reinterpret_cast<bool*>(found) = true;
  return FALSE;  // stop at the first one
}

// The product icon: embedded in the executable when present, otherwise the
// .ico in the source tree next to the staged executable, otherwise the stock
// application icon.
HICON LoadProductIcon(std::filesystem::path const& exe) {
  bool embedded = false;
  ::EnumResourceNamesW(::GetModuleHandleW(nullptr), RT_GROUP_ICON, &HasIconGroup,
                       reinterpret_cast<LONG_PTR>(&embedded));
  if (embedded) {
    // Resource id 1 is the group rivet embeds from assets/branding/app.ico;
    // ask for the tray's own small size so the shell need not rescale a
    // 256 px image.
    int const edge = ::GetSystemMetrics(SM_CXSMICON);
    if (auto icon = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr),
                                                    MAKEINTRESOURCEW(1), IMAGE_ICON, edge, edge,
                                                    LR_DEFAULTCOLOR))) {
      return icon;
    }
  }
  // <repo>/.rivet/stage/RivetHost.exe -> <repo>/assets/branding/app.ico
  auto const ico = exe.parent_path().parent_path().parent_path() / L"assets" / L"branding" / L"app.ico";
  if (auto icon = static_cast<HICON>(
          ::LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE))) {
    return icon;
  }
  return static_cast<HICON>(
      ::LoadImageW(nullptr, IDI_APPLICATION, IMAGE_ICON, 0, 0, LR_SHARED | LR_DEFAULTSIZE));
}

}  // namespace

void MainWindow::InstallTray() {
  HICON icon = LoadProductIcon(executable_path());
  tray_.on_activate = [this] {
    AppWindow().Show();
    (void)::SetForegroundWindow(WindowHandle());
  };
  tray_.on_menu = [this](POINT screen) { ShowTrayMenu(screen); };
  if (!tray_.Show(L"Iris — Ctrl+Alt+A 截图 · Ctrl+Alt+Z 重复上次区域", icon)) {
    // No tray (shell refused): closing the window then really closes it.
    iris::Trace("tray-refused");
  } else {
    iris::Trace("tray-added");
    // The same icon on the window and its taskbar button.
    auto const big = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1),
                                                     IMAGE_ICON, 0, 0, LR_DEFAULTCOLOR));
    ::SendMessageW(WindowHandle(), WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big ? big : icon));
    ::SendMessageW(WindowHandle(), WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
  }
}

namespace {

using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Media;

// One row of the tray menu: a flat button, or a dimmed disabled one.
Button TrayMenuRow(std::wstring const& label, std::wstring const& hint, bool enabled, int id,
                   std::function<void(int)> on_pick) {
  Button button;
  button.IsEnabled(enabled);
  button.HorizontalContentAlignment(HorizontalAlignment::Stretch);
  button.Padding(Thickness{14, 0, 14, 0});
  button.Height(36);
  button.Background(nullptr);
  button.BorderThickness(Thickness{0});
  button.CornerRadius(CornerRadius{6});
  button.Resources().Insert(winrt::box_value(L"ButtonBackgroundPointerOver"),
                            SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 240, 240, 244)));
  button.Resources().Insert(winrt::box_value(L"ButtonBackgroundPressed"),
                            SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 228, 228, 236)));
  button.Resources().Insert(winrt::box_value(L"ButtonForeground"),
                            SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 26, 26, 28)));
  button.Resources().Insert(winrt::box_value(L"ButtonForegroundPointerOver"),
                            SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 26, 26, 28)));
  button.Resources().Insert(winrt::box_value(L"ButtonForegroundDisabled"),
                            SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 160, 160, 168)));
  auto layout = Grid();
  auto text = TextBlock();
  text.Text(winrt::hstring(label));
  text.FontSize(13);
  text.VerticalAlignment(VerticalAlignment::Center);
  layout.Children().Append(text);
  if (!hint.empty()) {
    auto keys = TextBlock();
    keys.Text(winrt::hstring(hint));
    keys.FontSize(12);
    keys.Foreground(SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 140, 140, 150)));
    keys.VerticalAlignment(VerticalAlignment::Center);
    keys.HorizontalAlignment(HorizontalAlignment::Right);
    layout.Children().Append(keys);
  }
  button.Content(layout);
  button.Click([on_pick, id](auto const&, auto const&) { on_pick(id); });
  return button;
}

Shapes::Rectangle TrayMenuSeparator() {
  Shapes::Rectangle line;
  line.Height(1);
  line.Fill(SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 230, 230, 236)));
  line.Margin(Thickness{8, 4, 8, 4});
  return line;
}

}  // namespace

void MainWindow::ShowTrayMenu(POINT screen) {
  // The menu owns itself: a borderless window that closes as soon as it is
  // deactivated (click elsewhere) or a row is picked.
  auto menu = winrt::Microsoft::UI::Xaml::Window();
  auto border = Border();
  border.Background(SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 255, 255, 255)));
  border.BorderBrush(SolidColorBrush(::winrt::Microsoft::UI::ColorHelper::FromArgb(255, 220, 220, 228)));
  border.BorderThickness(Thickness{1});
  border.CornerRadius(CornerRadius{8});
  border.Padding(Thickness{4});
  border.Resources().Insert(winrt::box_value(L"OverlayCornerRadius"), winrt::box_value(8));
  auto rows = StackPanel();
  // Rows are wired before the window is shown; the menu closes first and
  // the command runs afterwards so a capture never sees the menu window.
  auto const command = [this, menu](int id) {
    menu.Close();
    menu.DispatcherQueue().TryEnqueue([this, id] { RunTrayCommand(id); });
  };
  auto add = [&](std::wstring const& label, std::wstring const& hint, bool enabled, int id) {
    Button row = TrayMenuRow(label, hint, enabled, id, command);
    rows.Children().Append(row);
  };
  add(L"截图", L"Ctrl+Alt+A", true, kTrayCapture);
  add(L"重复上次区域", L"Ctrl+Alt+Z", has_last_region_, kTrayRepeat);
  rows.Children().Append(TrayMenuSeparator());
  add(L"显示主窗口", L"", true, kTrayShow);
  add(L"打开截图文件夹", L"", true, kTrayFolder);
  rows.Children().Append(TrayMenuSeparator());
  add(L"退出 Iris", L"", true, kTrayQuit);
  border.Child(rows);
  menu.Content(border);
  int const height = 5 * 36 + 2 * 9 + 10;
  menu.Activated([menu](auto const&, auto const& args) {
    if (args.WindowActivationState() == WindowActivationState::Deactivated) menu.Close();
  });
  // Activate first: the presenter change only sticks on a live window, and
  // the default frame would surround a 220 px menu.
  menu.Activate();
  menu.AppWindow().Presenter().as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()
      .SetBorderAndTitleBar(false, false);
  auto const hwnd = rivet::system::NativeWindowHandle(menu);
  ::SetWindowLongW(hwnd, GWL_STYLE,
                   ::GetWindowLongW(hwnd, GWL_STYLE) & ~(WS_CAPTION | WS_THICKFRAME | WS_DLGFRAME | WS_BORDER));
  ::SetWindowLongW(hwnd, GWL_EXSTYLE, (::GetWindowLongW(hwnd, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE)) |
                                         WS_EX_TOOLWINDOW);
  // Keep the whole menu on the monitor's work area.
  POINT at{screen.x + 2, screen.y + 2};
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  ::GetMonitorInfoW(::MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &info);
  at.x = std::min(at.x, static_cast<LONG>(info.rcWork.right - 220 - 8));
  at.y = std::min(at.y, static_cast<LONG>(info.rcWork.bottom - height - 8));
  auto const place = [hwnd, at, height] {
    ::SetWindowPos(hwnd, HWND_TOPMOST, at.x, at.y, 220, height, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  };
  place();
  menu.DispatcherQueue().TryEnqueue([place] { place(); });
}

void MainWindow::RunTrayCommand(int id) {
  switch (id) {
    case kTrayCapture: StartCapture(); break;
    case kTrayRepeat: RepeatLastCapture(); break;
    case kTrayShow:
      AppWindow().Show();
      (void)::SetForegroundWindow(WindowHandle());
      break;
    case kTrayFolder: {
      auto const folder = CaptureFolder();
      std::error_code ec;
      std::filesystem::create_directories(folder, ec);
      ::ShellExecuteW(WindowHandle(), L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      break;
    }
    case kTrayQuit: QuitApplication(); break;
    default: break;
  }
}

void MainWindow::QuitApplication() {
  quitting_ = true;
  tray_.Remove();
  Close();
}

void MainWindow::SetReadyUi() {
  CaptureButton().IsEnabled(true);
  FolderButton().IsEnabled(true);
  SetStatus(hotkey_registered_ ? L"截图引擎已就绪，按 Ctrl + Alt + A 开始截图。"
                               : L"截图引擎已就绪，点「立即截图」开始截图。");
}

void MainWindow::SetStatus(std::wstring const& message) {
  StatusBar().Severity(Microsoft::UI::Xaml::Controls::InfoBarSeverity::Informational);
  StatusBar().Message(winrt::hstring(message));
}

void MainWindow::SetErrorUi(std::string const& message) {
  StatusBar().Severity(Microsoft::UI::Xaml::Controls::InfoBarSeverity::Error);
  StatusBar().Message(winrt::to_hstring(message));
}

}  // namespace winrt::IrisHost::implementation
