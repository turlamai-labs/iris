# Iris

Agent-friendly screen capture for Windows and macOS. One engine, two thin
entry points: a CLI and an MCP server. Every capture is a PNG plus the exact
geometry it was taken from.

- [CLI](#cli) · [MCP](#mcp) · [Desktop app](#desktop-app-windows) · [Build from source](#build-from-source)
- [中文说明](README.zh-CN.md)

## What it does

Iris answers three questions for a person or an agent: *what screens are
there*, *what windows are there*, and *give me that rectangle as a PNG*.

- **Monitors** — id, bounds and work area in physical pixels on the virtual
  desktop (negative coordinates allowed), scale factor, primary flag.
- **Windows** — top-level windows with title, process name, id, bounds and
  minimized state.
- **Capture** — a window (by id or title), a monitor (by id or index), a
  region `{x, y, width, height}`, or the whole desktop. Returns the PNG path
  together with the exact bounds, the monitor it landed on, the scale, the
  capture method and elapsed time.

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
racket racket/cli.rkt capture [--window ID | --title S | --monitor ID | --region X,Y,W,H] [--out FILE]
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
`mcp-stdio`. It exposes the same three operations as tools:

| Tool | Maps to |
| --- | --- |
| `iris_monitors` | `monitors` |
| `iris_windows` | `windows` (`title` filter optional) |
| `iris_capture` | `capture` (`window`, `title`, `monitor`, `region`, `out`) |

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
| Windows 10/11 | Working: monitors, windows, capture (pure Racket FFI, no compiler needed) and the desktop app with hotkey region capture. |
| macOS | Planned (ScreenCaptureKit, screen-recording permission). The engine loads a stub today and reports `unsupported`. |
| Linux | Not planned until the Linux desktop story is stable. |

## Desktop app (Windows)

A small Windows app wraps the same engine for the keyboard: press
**Ctrl + Alt + A**, drag a rectangle over any monitor, release, then press
`Enter` (or `C`) to copy the PNG to the clipboard and save it to
`%TEMP%\iris\capture-<timestamp>.png`; `S` saves only, `Esc` cancels. A size
badge shows the selection in physical pixels while dragging. The file name
and geometry match what `iris capture --region` produces for the same
rectangle. Starting the app a second time with `--capture` opens the
overlay in the running instance, so the hotkey can be bound by other tools.

Build it on Windows with [Rivet](https://github.com/turlamai/rivet) and
Visual Studio 2022 (C++ desktop workload, Windows App SDK):

```
raco pkg install --auto --no-docs https://github.com/turlamai/rivet.git#v0.17.0
raco rivet build        # output: .rivet/stage/RivetHost.exe
```

## Build from source

Requirements: Racket 9.x (CS). No C compiler for the engine — the Windows
backend is pure FFI. The desktop app additionally needs the Rivet toolchain
above.

```
raco pkg install --auto --no-docs https://github.com/turlamai/mcp-stdio.git
raco test racket/tests
racket scripts/mcp-smoke.rkt
raco test tests/           # Windows: captures a 16 × 16 PNG once
```

`racket/tests/` runs against a fake adapter and needs no desktop session.
`scripts/mcp-smoke.rkt` drives the real MCP server over an in-process pipe.

## License

AGPL-3.0-or-later. See [LICENSE](LICENSE).
