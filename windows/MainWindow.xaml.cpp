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
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.h>

namespace winrt::IrisHost::implementation {

namespace {

constexpr int kHotkeyId = 1;
constexpr UINT kHotkeyModifiers = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
constexpr UINT kHotkeyVirtualKey = 'A';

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
  if (message == WM_HOTKEY && wparam == kHotkeyId && self) {
    self->StartCapture();
    return 0;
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
      hotkey_registered_ = false;
    }
    if (subclass_installed_) {
      ::RemoveWindowSubclass(hwnd, HotkeySubclass, 1);
      subclass_installed_ = false;
    }
    overlay_.reset();
    pins_.clear();
    StopBackendOrderly();
  });

  try {
    auto const hwnd = WindowHandle();
    subclass_installed_ = ::SetWindowSubclass(hwnd, HotkeySubclass, 1,
                                               reinterpret_cast<DWORD_PTR>(this)) != FALSE;
    hotkey_registered_ =
        ::RegisterHotKey(hwnd, kHotkeyId, kHotkeyModifiers, kHotkeyVirtualKey) != FALSE;
  } catch (std::exception const&) {
    // A missing interop handle is reported through the status bar below.
  }
  if (!hotkey_registered_) {
    HintText().Text(L"截图热键 Ctrl + Alt + A 被其他程序占用，请用下方「立即截图」按钮。");
  }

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
  auto const dispatcher = DispatcherQueue();
  auto const weak = get_weak();
  auto const action = decision.action;
  pin_origin_ = POINT{r.left, r.top};
  // The shapes are drawn by the engine before the PNG is written, in the
  // same coordinates the host used for the live preview.
  auto const shapes = iris::ShapesToJson(decision.shapes);
  // The overlay has just hidden itself; give the compositor one beat so the
  // dimming is gone before the engine copies the screen.
  auto const timer = dispatcher.CreateTimer();
  timer.Interval(std::chrono::milliseconds(120));
  timer.Tick([this, r, shapes, action, dispatcher, weak, timer](auto const&, auto const&) mutable {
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
