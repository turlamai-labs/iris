# Operations

The operation table in `racket/iris/ops.rkt` is the whole product. The CLI
(`racket/cli.rkt`) and the MCP server (`racket/mcp.rkt`) are thin adapters
over it: each entry names an operation and passes a JSON object as input.

This document is the normative description of the three operations, their
inputs, their outputs and the error codes. CLI flags and MCP tool names map
onto it one to one.

## Conventions

- **Pixels** are physical pixels, never scaled points.
- **Coordinates** are on the virtual desktop. The primary monitor's top-left
  corner is `(0, 0)`; monitors to its left or above it have negative `x` or
  `y`.
- **Rectangles** are `{x, y, width, height}`. `(x, y)` is the top-left
  corner; `width` and `height` are at least 1.
- **Monitor ids** are the operating system's names (`\\.\DISPLAY1` on
  Windows). They are stable within a session but not across reboots or
  replugs; a `monitor` argument also accepts a plain index into the
  `monitors` list.
- **Window ids** are the operating system's window handles. They are only
  meaningful between two calls in the same session.
- **Scale** is the monitor's scale factor (`1.5` means 150 %).

## Operations

### `monitors` (permission `observe`)

Input: none.

Output:

| Field | Type | Meaning |
| --- | --- | --- |
| `monitors[].id` | string | Monitor id |
| `monitors[].name` | string | Human-readable name (same as `id` on Windows today) |
| `monitors[].bounds` | rect | Full monitor bounds |
| `monitors[].workArea` | rect | Bounds minus taskbar and menu bar |
| `monitors[].scale` | number | Scale factor |
| `monitors[].primary` | boolean | Primary monitor flag |

### `windows` (permission `observe`)

Input:

| Field | Type | Meaning |
| --- | --- | --- |
| `title` | string, optional | Keep only windows whose title contains this substring (case-insensitive) |

A window is listed when it is a visible top-level window with a title, not
the cloaked kind the OS uses for UWP suspend, and not owned by the Iris
process itself.

Output:

| Field | Type | Meaning |
| --- | --- | --- |
| `windows[].id` | integer | Window id |
| `windows[].title` | string | Title |
| `windows[].pid` | integer | Owning process id |
| `windows[].process` | string | Executable name |
| `windows[].bounds` | rect | Window bounds including the invisible DWM border |
| `windows[].minimized` | boolean | Minimized flag |

### `capture` (permission `capture`)

Input — exactly one target plus an optional output:

| Field | Type | Meaning |
| --- | --- | --- |
| `window` | integer | Window id from `windows` |
| `title` | string | Case-insensitive substring; must match exactly one window |
| `monitor` | string or integer | Monitor id, or index into `monitors` |
| `region` | rect | Physical pixels on the virtual desktop |
| `out` | string, optional | PNG file path, or a directory for a generated name |

Passing more than one of `window`, `title`, `monitor`, `region` is
`invalid-argument`. Passing none captures the whole desktop.

Without `out` the file is written to the system temp directory as
`iris/capture-<YYYY-MM-DD_HH-MM-SS-mmm>.png`. When `out` names an existing
directory the same generated name is used inside it.

Output:

| Field | Type | Meaning |
| --- | --- | --- |
| `path` | string | Absolute PNG path |
| `width`, `height` | integer | Pixel size of the file |
| `bounds` | rect | The rectangle actually captured |
| `monitor` | string or null | Monitor containing the top-left corner of `bounds` |
| `scale` | number or null | That monitor's scale factor |
| `method` | string | `screen` or `print-window` |
| `source` | object | What was asked for; see below |
| `elapsedMs` | integer | Wall time of the capture and encode |

`source` for a window target:

| Field | Type | Meaning |
| --- | --- | --- |
| `kind` | string | `"window"` |
| `window` | object | The resolved window, same shape as in `windows` |

`source` for a monitor, region or desktop target:

| Field | Type | Meaning |
| --- | --- | --- |
| `kind` | string | `"monitor"`, `"region"` or `"desktop"` |
| `monitor` | object or null | Monitor containing the top-left corner of `bounds` |
| `requested` | rect | What was asked for |
| `clipped` | boolean | `true` when `bounds` is smaller than `requested` |

### Capture methods

- `print-window`: the window was asked to paint itself, so the PNG shows the
  window as if it were unobstructed. Used for window targets.
- `screen`: the pixels were copied from the screen. Used for monitor, region
  and desktop targets, and as a fallback when a window paints nothing
  (some GPU-rendered windows do). The caller can tell the two apart.

## Errors

Every error is `{"ok": false, "code": "...", "error": "...", "details": {...}}`.
The CLI maps codes to exit codes; usage problems also answer with this object
on stdout while the help text goes to stderr. The MCP server returns the same
object as an error result.

| Code | Exit | When |
| --- | --- | --- |
| `invalid-argument` | 2 | A field has the wrong type or shape; more than one target given |
| `unknown-operation` | 2 | The operation name does not exist |
| `target-not-found` | 3 | No window or monitor matches; `details.monitors` lists the monitor ids |
| `ambiguous-target` | 3 | `title` matches several windows; `details.candidates` lists them so the caller can pick an id |
| `window-minimized` | 3 | The window exists but is minimized |
| `invalid-region` | 3 | `region` has non-positive size or lies outside every display; `details.desktop` is the desktop rectangle |
| `capture-failed` | 4 | The OS refused the capture |
| `output-failed` | 4 | The PNG could not be written to `out` |
| `platform-failed` | 4 | The platform backend raised while listing monitors or windows |
| `unsupported` | 5 | The current platform has no backend for the operation (macOS today) |

## Adding an operation

1. Add an `op` entry in `ops.rkt` with a summary, an input schema and a
   permission (`observe` reads the desktop; `capture` writes a file).
2. Extend the fake adapter in `racket/tests/ops-test.rkt` and cover the new
   operation without a desktop session.
3. The CLI and MCP pick it up from the table; add a CLI flag only if the
   generic `--input`-style mapping is not enough.
