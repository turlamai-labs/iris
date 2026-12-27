#pragma once

#include <string>

namespace iris {

// User-facing preferences kept between runs. The file is a tiny flat JSON
// object under %LOCALAPPDATA%\Iris\settings.json; only the keys below are
// read, unknown ones are ignored so older and newer builds share the file.
struct AppSettings {
  int scrim_alpha{80};             // 20..160, darkness outside the selection
  std::string theme{"system"};     // system | light | dark
  bool launch_hidden{true};        // start in the tray, no window (Snipaste)
  bool auto_start{false};          // HKCU Run entry

  static AppSettings Load();
  void Save() const;
  // The folder that holds settings.json (created on demand).
  static std::string DirUtf8();
};

}  // namespace iris
