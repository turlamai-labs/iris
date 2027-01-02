# Iris

Screen capture for people and agents on Windows and macOS. One engine, two
thin entry points — a CLI and an MCP server — plus a Windows desktop app that
drives the same engine. Every capture is a PNG plus the exact geometry it
was taken from.

- [CLI](#cli) · [MCP](#mcp) · [Desktop app](#desktop-app-windows) · [Build from source](#build-from-source)
- [中文说明](README.zh-CN.md)

## What it does

Iris answers these questions for a person or an agent: *what screens are
there*, *what windows are there*, *give me that rectangle as a PNG*, *put a
box, an arrow or a blur on it*, and *what colour is that pixel*.

- **Monitors** — id, bounds and work area in physical pixels on the virtual
  desktop (negative coordinates allowed), scale factor, primary flag.
- **Windows** — top-level windows with title, process name, id, bounds and
  minimized state.
- **Capture** — a window (by id or title), a monitor (by id or index), a
  region `{x, y, width, height}`, or the whole desktop. Returns the PNG path
  together with the exact bounds, the monitor it landed on, the scale, the
  capture method and elapsed time.
- **Annotate** — rectangles, ellipses, arrows, text and mosaic; `capture
  --shapes` draws them while capturing, `annotate` draws on an existing PNG.
  Coordinates are physical pixels from the image's top-left corner.
- **Color** — `color --at X,Y` returns the `#rrggbb` of one desktop pixel.

Pixels are always **physical pixels** in **virtual-desktop coordinates** with
the primary monitor's top-left corner as the origin. A capture reports
`clipped: true` when a region hung off the desktop and was cut back.

A window that is covered by other windows is captured as it looks on its own
(`PrintWindow`); if that yields nothing, Iris falls back to what is on screen
and says `method: "screen"` so the caller knows. A minimized window is an
error (`window-minimized`), not a surprise.

## CLI

Every command prints exactly one JSON object on stdout.

```
racket racket/cli.rkt monitors
racket racket/cli.rkt windows [--title SUBSTRING]
racket racket/cli.rkt capture [--window ID | --title S | --monitor ID | --region X,Y,W,H] [--shapes JSON|@FILE] [--out FILE]
racket racket/cli.rkt annotate --path FILE --shapes JSON|@FILE [--out FILE]
racket racket/cli.rkt color --at X,Y
racket racket/cli.rkt operations [--schema]
racket racket/cli.rkt version
```

Example:

```
$ racket racket/cli.rkt capture --title "notes.md" --out C:\tmp\notes.png
{"ok":true,"path":"C:\\tmp\\notes.png","width":800,"height":600,
 "bounds":{"x":100,"y":100,"width":800,"height":600},
 "monitor":"\\\\.\\DISPLAY1","scale":1.5,"method":"print-window",
 "source":{"kind":"window","id":101,"title":"notes.md - Editor"},
 "elapsedMs":412}
```

`--monitor` accepts a monitor id or a plain index into the `monitors` list.
Without `--out`, the PNG goes to `%TEMP%\iris\capture-<timestamp>.png`
(`$TMPDIR` on macOS). When `--out` is a directory, a generated name is used.

`--shapes` is a JSON array of shapes, e.g.
`[{"type":"rect","x":10,"y":20,"width":200,"height":120}]`; `@FILE` reads it
from a file. Shape types and fields: [docs/OPERATIONS.md](docs/OPERATIONS.md#shapes).

### Exit codes

| Code | Meaning |
| --- | --- |
| 0 | ok |
| 2 | usage or argument error (`invalid-argument`, `unknown-operation`) |
| 3 | target problem (`target-not-found`, `ambiguous-target`, `window-minimized`, `invalid-region`) |
| 4 | capture, output or platform failure (`capture-failed`, `output-failed`, `platform-failed`) |
| 5 | the current platform cannot do this (`unsupported`) |

Errors carry a `code` and, where useful, `details` (for example the
candidate windows that matched an ambiguous title).

## MCP

`racket/mcp.rkt` is an MCP server over stdio built on the family library
`mcp-stdio`. It exposes the same operation table as tools:

| Tool | Maps to |
| --- | --- |
| `iris_monitors` | `monitors` |
| `iris_windows` | `windows` (`title` filter optional) |
| `iris_capture` | `capture` (`window`, `title`, `monitor`, `region`, `shapes`, `out`) |
| `iris_annotate` | `annotate` (`path`, `shapes`, `out`) |
| `iris_color` | `color` (`x`, `y`) |

Example client configuration (Claude Desktop / any stdio MCP client):

```json
{
  "mcpServers": {
    "iris": {
      "command": "racket",
      "args": ["<path-to-iris>/racket/mcp.rkt"]
    }
  }
}
```

Tool results are JSON text; an Iris error is returned as an MCP error result
with the same `code` as the CLI.

## Platform status

| Platform | Status |
| --- | --- |
| Windows 10/11 | Working: monitors, windows, capture, annotation and color (pure Racket FFI, no compiler needed) and the desktop app with hotkey region capture, annotation, color picking and pinning. |
| macOS | Planned (ScreenCaptureKit, screen-recording permission). The engine loads a stub today and reports `unsupported`. |
| Linux | Not planned until the Linux desktop story is stable. |

## Install (Windows)

Released builds live on the [releases page](https://github.com/turlamai-labs/iris/releases). Two assets carry the same engine:

- `iris-<version>-windows-x64.msi` — installer; the Start menu entry starts the hotkey app.
- `iris-<version>-windows-x64.zip` — portable; unpack anywhere and run `Iris.exe`, nothing is registered.

Every asset ships with a `.sha256` sidecar and the release also carries `SHA256SUMS`:

```
sha256sum --check SHA256SUMS
```

Windows installers have no publisher signature, so SmartScreen may warn on first launch. Updates: the app checks the release feed on start and only installs a package whose Ed25519 signature matches the key built into the app, then verifies the download's SHA-256 before handing it to the installer. Nothing is installed without your confirmation.

## Desktop app (Windows)

A small Windows app wraps the same engine for the keyboard and mouse: press
**Ctrl + Alt + A**, drag a rectangle over any monitor, release, then press
`Enter` (or `C`) to copy the PNG to the clipboard and save it to
`%TEMP%\iris\capture-<timestamp>.png`; `S` saves only, `P` pins the image to
the screen, `Esc` cancels. A size badge shows the selection in physical
pixels while dragging.

After the release a toolbar appears under the selection: keys `1`–`6` (or
the buttons) switch between rectangle, ellipse, arrow, text, mosaic and the
color picker; drag inside the selection to draw a shape (text: click, type,
`Enter`), `Ctrl + Z` undoes the last one, the palette picks the colour. The
host only previews live; the engine renders the final image from exactly the
same JSON `--shapes` takes, so what a person draws and what an agent draws
is the same picture. The color tool copies the `#rrggbb` under the click.

The pin window keeps the capture on top: drag to move, wheel to zoom around
the cursor, `Ctrl + C` to copy, `Esc` or the context menu to close. The file
name and geometry match what `iris capture --region` produces for the same
rectangle. Starting the app a second time with `--capture` opens the
overlay in the running instance, so the hotkey can be bound by other tools;
`--pin <png>` pins an existing PNG.

Iris lives in the notification area. Its tray menu offers capture, repeat
the last region (`Ctrl + Alt + Z`, without the overlay, copy to clipboard
and all), show the window, open the capture folder and quit; closing the
window hides it to the tray and says so once. The main window has a
**History** tab with thumbnails of the latest captures (right-click to
copy, pin, open or delete; double-click opens) and a **Settings** tab
(hotkeys, start with Windows, start hidden in the tray, light/dark/system
theme, scrim darkness). Preferences persist in
`%LOCALAPPDATA%\Iris\settings.json`; launching Iris again opens the
window, while `--capture` and `--pin` never raise it.

Build it on Windows with [Rivet](https://github.com/turlamai-labs/rivet) and
Visual Studio 2022 (C++ desktop workload, Windows App SDK):

```
raco pkg install --auto --no-docs https://github.com/turlamai-labs/rivet.git#cb4ce9b573466420
raco rivet build        # output: .rivet/stage/RivetHost.exe
```

## Build from source

Requirements: Racket 9.x (CS). No C compiler for the engine — the Windows
backend is pure FFI. The desktop app additionally needs the Rivet toolchain
above.

```
raco pkg install --auto --no-docs https://github.com/turlamai-labs/mcp-stdio.git \
  https://github.com/turlamai-labs/rivet.git#cb4ce9b573466420 crypto
raco test racket/tests
racket scripts/mcp-smoke.rkt
raco test tests/           # Windows: captures a 16 × 16 PNG once
```

`racket/tests/` runs against a fake adapter and needs no desktop session.
`racket/tests/update-test.rkt` exercises the update trust chain offline.
`scripts/mcp-smoke.rkt` drives the real MCP server over an in-process pipe.
Releasing: push a `v<version>` tag; `release.yml` builds the MSI and the
portable zip, signs `update-manifest.json` with the key in
`UPDATE_ED25519_PRIVATE_KEY_B64` and refuses to publish without it
(`scripts/make-update-manifest.sh`, `scripts/verify-update-feed.rkt`).
Key rotation: `scripts/update-keys.sh`.

## License

AGPL-3.0-or-later. See [LICENSE](LICENSE).
