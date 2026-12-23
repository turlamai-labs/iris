# Changelog

All notable changes to Iris are documented here.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versioning is SemVer.

## [Unreleased]

### Changed

- The BGRA→ARGB channel swap before PNG encoding uses unchecked byte
  accessors and is exported as `bgra->argb!` (#5). Output is
  byte-identical. Measured on the dev machine: the swap of a whole
  8640×4440 desktop went from ~330 ms to ~130 ms, a 2560×1440 frame
  takes ~13 ms. The PNG encode itself (`racket/draw` `save-file`) is
  the larger share of a whole-desktop write (~2.1 s for 38 M pixels) and
  is unchanged. `racket/tests/png-test.rkt` compares the swap and the
  written PNG against the reference implementation and fails if a
  1440p swap takes over a second.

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
