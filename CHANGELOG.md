# Changelog

All notable changes to Iris are documented here.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versioning is SemVer.

## [Unreleased]

### Added

- Capture engine on Windows: monitors, top-level windows, and capture of a
  window (id or title), a monitor (id or index), a region, or the whole
  desktop to PNG, in physical pixels on the virtual desktop. Covered or
  hidden windows are captured with `PrintWindow`; a blank result falls back
  to the screen and reports `method: "screen"`.
- CLI (`racket/cli.rkt`) with one JSON object per command and exit codes
  0/2/3/4/5 for ok, usage, target, capture/output/platform and unsupported.
- MCP server (`racket/mcp.rkt`) on `mcp-stdio` exposing `iris_monitors`,
  `iris_windows` and `iris_capture`.
- Operation table in `racket/iris/ops.rkt`: every operation carries a
  summary, an input schema and a permission (`observe` or `capture`); the
  CLI and MCP are thin adapters over it.
- Windows desktop app (Rivet / WinUI 3): global hotkey `Ctrl + Alt + A`,
  a translucent always-on-top overlay across every monitor, drag to select
  with a physical-pixel size badge, then `Enter`/`C` to copy the PNG to the
  clipboard and save it, `S` to save only, `Esc` to cancel. A second launch
  with `--capture` opens the overlay in the running instance. The app calls
  the same `capture` operation through one Rivet RPC (`app/backend.rkt`).

### Fixed

- `monitors` and every capture now report physical pixels for displays whose
  scale differs from the system DPI. `racket.exe` is system-DPI aware, so
  the earlier process-level call was refused and a 100 % monitor next to a
  150 % one was reported 1.5× too large; the engine now switches the calling
  thread to per-monitor awareness instead.

## [0.0.0]

Initial repository: operation table, Windows backend, CLI, MCP, tests.
