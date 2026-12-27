# Changelog

All notable changes to Iris are documented here.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versioning is SemVer.

## [Unreleased]

### Added

- A real main window instead of the status page: a History tab with
  thumbnails of the latest captures (right-click to copy, pin, open or
  delete; double-click opens) and a Settings tab (hotkeys, start with
  Windows, start hidden in the tray, light/dark/system theme, scrim
  darkness). Preferences persist in `%LOCALAPPDATA%\Iris\settings.json`.
  Iris now starts in the tray like Snipaste; launching it again opens the
  window, and `--capture` / `--pin` never raise it. The scrim is lighter by
  default (alpha 80) and adjustable.
- Tray icon and repeat hotkey: Iris lives in the notification area with a
  menu (capture, repeat last region, show window, open folder, quit); the
  close button hides the main window to the tray and says so once, and
  `Ctrl+Alt+Z` re-captures the last region without the overlay, copy to
  clipboard and all. The menu is a small XAML window, not a Win32 popup, so
  it follows the product's look. The window and taskbar button carry the
  product icon.
- The Windows host (WinUI 3) rewritten around the design contract: the
  overlay shows the frozen desktop with a cut-out scrim over the selection,
  window detection with a highlighted frame and a title/size label, an 8×
  loupe with a pixel grid and hex readout, eight selection handles, a
  size badge and a one-row icon toolbar that hugs the selection. Every tool
  from the contract is live: select, rect, ellipse, arrow, line, pencil,
  highlighter, mosaic, text, number, measure and color picker, with undo
  and redo, shape selection and dragging, keyboard nudging and the
  `Enter` / `Ctrl+S` / `Ctrl+T` / `Esc` decisions. Pins are borderless,
  always on top, draggable, wheel-zoomed around the cursor and appear where
  the capture was taken. Results are reported by a toast above the taskbar
  as well as in the main window.
- Five more shape types for `capture --shapes` and `annotate` (phase 4,
  design contract in `design/DESIGN.md`): `line`, `pencil` and
  `highlighter` (freehand through a `points` array), `number` (filled
  marker, numbered in order unless `n` is given) and `measure` (dashed
  line with a `Δx × Δy · length px` label). `capture` and `annotate`
  also return `measures`, the geometry of every measure shape, so an
  agent can read a layout without looking at the picture. The MCP schema
  lists the new kinds and fields.
- `design/prototype/capture-studio.html`: an interactive prototype of the
  human flow aimed at Snipaste parity — window detection, loupe, cut-out
  scrim, editable marks, one-row toolbar, pin, history, settings — in six
  scenes and both themes. It replaces `region-select.html`.
- Annotation, color picking and pinning, so Iris serves a person at the
  keyboard as well as an agent (phase 3):
  - `racket/iris/annotate.rkt` parses and renders five shape types —
    `rect`, `ellipse`, `arrow`, `text`, `mosaic` — with `racket/draw`, in
    physical pixels from the image's top-left corner. `capture` takes an
    optional `shapes` array and reports how many it drew; new `annotate`
    (permission `edit`) draws on an existing PNG and new `color` (permission
    `capture`) reads one desktop pixel as `#rrggbb`. The operation table is
    the single source, so the CLI (`capture --shapes`, `annotate`, `color
    --at`) and the MCP server (`iris_capture`, `iris_annotate`, `iris_color`)
    get them automatically.
  - The Windows host grew an annotation toolbar under the selection
    (rectangle, ellipse, arrow, text, mosaic, color picker; digit keys,
    `Ctrl + Z`, palette), live preview while dragging, a `P` action and a
    `--pin <png>` argument that open a borderless always-on-top pin window
    (drag to move, wheel to zoom around the cursor, `Ctrl + C`, `Esc`).
    The host never touches pixels: it hands the shapes to `capture-region`
    as the same JSON `--shapes` takes, so a person's and an agent's output
    are identical.
- `capture-region` RPC takes an optional `shapes` string and there is a
  new `color-at` RPC (`app/backend.rkt`); `rivet-schema.json` is the updated
  baseline. This is a deliberate additive contract change.
- `design/DESIGN.md` phase 3 and the region-select prototype describe the
  toolbar, color and pin behavior; `docs/OPERATIONS*.md` document the two
  operations and the shape format.

### Changed

- The desktop host's scope: it used to be region select, copy and save only;
  annotation and pinning are now part of the product (`AGENTS.md`,
  README, site).
- Online update engine for the desktop host (#4): `update-check`,
  `update-download` and `update-state` RPCs on top of
  `rivet/distribution` (transport via Waybill). The feed is Ed25519-signed
  and verified against the public key built into the app before anything is
  parsed or downloaded; downloads are checked against the signed SHA-256
  and staged under the data directory. The host's update button follows the
  next design round; the engine routes are ready.
- Release pipeline (`release.yml`): tag `v*` builds the MSI and the portable
  zip, signs `update-manifest.json` and publishes it with SHA256SUMS. The
  pipeline refuses to run without the signing key or when the key does not
  match the embedded public key (`scripts/check-update-signing-key.rkt`).
- `scripts/update-keys.sh` (key generation, prints the public half only),
  `scripts/make-update-manifest.sh`, `scripts/verify-update-feed.rkt`.
- README install section with asset names, checksum verification and the
  update trust model.

### Changed

- Rivet pin moved from v0.17.0 to cb4ce9b5 in `native.yml`, `ci.yml` and
  `release.yml`: its updater delegates HTTPS, timeouts and digest checks to
  Waybill. Artifact downloads now require HTTPS.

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
