#include "pch.h"
#include "app_settings.h"

#include <fstream>
#include <sstream>
#include <shlobj.h>

namespace iris {

namespace {

std::filesystem::path SettingsPath() {
  wchar_t* local = nullptr;
  if (FAILED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) || !local) {
    return {};
  }
  std::filesystem::path dir(local);
  ::CoTaskMemFree(local);
  return dir / L"Iris" / L"settings.json";
}

// Reads `"key":value` from the flat object; returns `fallback` when absent.
int ReadInt(std::string const& text, char const* key, int fallback) {
  auto const needle = std::string("\"") + key + "\":";
  auto const at = text.find(needle);
  if (at == std::string::npos) return fallback;
  return std::atoi(text.c_str() + at + needle.size());
}

bool ReadBool(std::string const& text, char const* key, bool fallback) {
  auto const needle = std::string("\"") + key + "\":";
  auto const at = text.find(needle);
  if (at == std::string::npos) return fallback;
  return text.compare(at + needle.size(), 4, "true") == 0;
}

std::string ReadString(std::string const& text, char const* key, std::string const& fallback) {
  auto const needle = std::string("\"") + key + "\":\"";
  auto const at = text.find(needle);
  if (at == std::string::npos) return fallback;
  auto const start = at + needle.size();
  auto const end = text.find('"', start);
  if (end == std::string::npos) return fallback;
  return text.substr(start, end - start);
}

}  // namespace

std::string AppSettings::DirUtf8() {
  auto const path = SettingsPath();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  auto const wide = path.parent_path().wstring();
  int const size = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                         nullptr, 0, nullptr, nullptr);
  std::string utf8(static_cast<std::size_t>(size), '\0');
  if (size > 0) {
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(),
                          size, nullptr, nullptr);
  }
  return utf8;
}

AppSettings AppSettings::Load() {
  AppSettings settings;
  std::error_code ec;
  auto const path = SettingsPath();
  if (!std::filesystem::is_regular_file(path, ec)) return settings;
  std::ifstream in(path, std::ios::binary);
  if (!in) return settings;
  std::stringstream buffer;
  buffer << in.rdbuf();
  auto const text = buffer.str();
  settings.scrim_alpha = std::clamp(ReadInt(text, "scrim", settings.scrim_alpha), 20, 160);
  settings.theme = ReadString(text, "theme", settings.theme);
  if (settings.theme != "light" && settings.theme != "dark") settings.theme = "system";
  settings.launch_hidden = ReadBool(text, "launchHidden", settings.launch_hidden);
  settings.auto_start = ReadBool(text, "autoStart", settings.auto_start);
  return settings;
}

void AppSettings::Save() const {
  auto const path = SettingsPath();
  if (path.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return;
  out << "{\"scrim\":" << scrim_alpha << ",\"theme\":\"" << theme
      << "\",\"launchHidden\":" << (launch_hidden ? "true" : "false")
      << ",\"autoStart\":" << (auto_start ? "true" : "false") << "}\n";
}

}  // namespace iris
