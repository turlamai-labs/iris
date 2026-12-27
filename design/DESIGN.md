# Iris design contract

Scope: the desktop host's human flow — region select (phase 2), the
annotation toolbar, the color picker and the pin window (phase 3). The CLI
and MCP have no interface; their contract is `docs/OPERATIONS.md`.

Family baseline: `tlai-product/references/design-standard.md` revision
`2026-12-21-review-priority`. Token values live only in
`design/prototype/shared.css`; this file names them.

## Main task

A person presses a hotkey, drags a rectangle, marks what matters and has
the result on the clipboard — or pinned on screen — with zero further
clicks. Saving as PNG and cancelling must be one keystroke away, and the
overlay must never trap the user.

Agents do not use this screen: they call `iris_capture` with a region (and
optional `shapes`) and get the same pixels. The host only adds the human
gesture and the live preview on top of the same operation; every shape the
host draws is rendered by the engine, never by the host, so a person's
annotated screenshot and an agent's `--shapes` call are the same image.

## Profile

- **Temperament: 极客 (keyboard-first tool).** The product is a hotkey away,
  has one screen, and shows the system's own numbers (pixel coordinates).
  Feedback goes to an inline status line, never a modal. Default theme follows
  the system; light and dark are a complete pair.
- **Accent: iris violet** (`--accent`). One accent serves the selection
  border, the primary action and the focus ring. No second brand colour.
- **Density: standard.** Controls are 32–36 px tall; the overlay carries
  very little text, so density is not a lever here.
- **Typography.** System UI sans for words; monospace with tabular figures for
  every pixel value (`--font-mono`), because the size badge is read while
  dragging and must not jitter.
- **Icons.** Lucide outline, 16 px, 1.75 stroke, inline SVG in the prototype;
  the native host uses the platform symbol set with the same meaning.
- **Platform mapping.** Hotkey defaults: Windows `Win+Shift+S` is taken by
  the system, so Iris uses `Ctrl+Alt+A`-class combinations and lets the
  user rebind; macOS follows the system convention (`⌘⇧4` is taken, Iris
  uses `⌃⌥A`-class). Escape cancels on both. Clipboard and save locations
  follow platform norms (`%TEMP%\iris\`, `$TMPDIR/iris/`).

## Screen: region select

States (all in `design/prototype/region-select.html`, reproducible with
`#state=idle|selected|failed&theme=light|dark`):

| State | What the user sees | What they can do |
| --- | --- | --- |
| Idle | Whole virtual desktop dimmed by one scrim; one hint line at the top centre | Drag anywhere; `Esc` closes |
| Dragging | The rectangle is cut out of the scrim (four panes); a size badge `W × H` sits above its top-left corner; a position badge `X, Y` follows the cursor | Release to confirm; `Esc` cancels |
| Selected | Cut-out stays; size badge remains; a toolbar sits at the bottom-right corner: one row of tools (**Rect** `1`, **Ellipse** `2`, **Arrow** `3`, **Text** `4`, **Mosaic** `5`, **Color** `6`, Undo `Ctrl+Z`, a five-swatch colour menu) above one row of actions with **Copy and save** (primary), Save, Pin, Cancel | `Enter` copies, `S` saves, `P` pins, `Esc` cancels, `Tab` reaches the buttons |
| Done | Overlay closes; an inline toast under the former selection says what happened and where the file went | Nothing to do; toast leaves after 1.6 s |
| Failed | Overlay stays; the toast under the selection says the capture failed and nothing was saved, with the error code as quiet detail | Retry by dragging again; `Esc` closes |

Rules:

- A click without a drag (fewer than 4 px) is treated as a mis-tap and returns
  to idle, not as a 1×1 capture.
- Nothing is written or copied until the user confirms (release, `Enter`,
  `C`, or a button). Cancelling leaves no file.
- The clipboard always receives the PNG bitmap; **Save** writes a file with
  the same generated name the CLI uses (`capture-<timestamp>.png`).
- The size and position badges show physical pixels and match the `bounds`
  the engine returns; on a 150 % monitor the user sees the real pixel count,
  not scaled points.

## Screen: annotate (inside the selection)

| Tool | Gesture | What the user sees while dragging | What the engine draws |
| --- | --- | --- | --- |
| Rect / Ellipse | Drag a box inside the selection | Outline in the chosen colour, 3 px | The same outline, `rect` / `ellipse` |
| Arrow | Drag from tail to head | Thick line with a filled head (4 × stroke, at least 12 px) | `arrow` with the same head |
| Text | Click, type, `Enter` | An inline text box at the click point; `Esc` discards the text only | `text`, 20 px, in the platform's CJK face |
| Mosaic | Drag a box | A flat grey tile (the preview shows where, not what) | `mosaic`: 8 px cells averaged |
| Color | Click any point | Nothing on the overlay; the main window's status line reports the value | Nothing; `#RRGGBB` goes to the clipboard |

Rules:

- Shapes live in selection-local physical pixels; the host sends them
  untouched as the engine's `shapes` array and the engine draws them before
  writing the PNG.
- Drawing is clamped to the selection, so nothing lands outside the image.
- `Ctrl+Z` removes the last shape; a second `Esc` cancels the capture.
  Cancelling never leaves a file.
- The colour menu offers five values (`#F0433A`, `#FFB020`, `#22C55E`,
  `#3B82F6`, `#111111`); the default is the first. A custom colour is a
  later slice.

## Screen: pin window

A pinned picture is the PNG the engine just wrote, shown in a borderless,
always-on-top tool window at 1:1 physical pixels, centred on the monitor
the cursor is on.

| Gesture | Result |
| --- | --- |
| Drag | Moves the window |
| Wheel | Zooms by 10 % per step around the cursor, from 25 % to 800 % |
| `Esc`, context menu **Close** | Closes the window; the file stays where it was saved |
| `Ctrl+C`, context menu **Copy** | Puts the PNG on the clipboard |

Rules:

- A pin never edits the file; it is a view of a saved capture.
- Several pins may be open at once; each closes independently.
- `--pin <png>` on launch (or a second launch) pins an existing file, which
  is how other tools and agents pin an image they produced.

## Exceptions

None beyond the profile above. A window-capture mode or a custom colour
picker gets recorded here first.

## Family identity review

Take away the logo and the accent: the decision worth remembering is that
**the overlay shows real pixel numbers while you drag and asks for nothing
after release** — the human flow and the agent flow produce the same PNG with
the same geometry. Walk-through: hotkey → drag across two monitors with
different scales → release → toast reports the physical size and the file
path; the same rectangle fed to `iris_capture` yields the identical image.
Family practice visible here: content before chrome (the desktop itself is
the only content; UI is four panes, a line and two badges) and recovery
without loss (failure keeps the overlay and the selection so a retry is one
drag).

## Reference breakdown

No reference product was measured for this slice; values come from the
family baseline (§4). If a later round compares against a reference, the
measured table goes here.

## Polish record

- **Round 1 — structure and spacing (2026-12-22):** fixed the scrim to four
  panes plus a clear cut-out; moved the size badge above the top-left corner
  so it never collides with the toolbar; lowered the dark scrim from 0.45 to
  0.30 so the desktop stays readable; lightened the dark scrim only, light
  stays 0.35. Owner review pending.
- **Round 2 — typography and copy:** pending.
- **Round 3 — states and motion:** pending; `reduced motion` already drops
  the toast transition.
- **Windows host, first build (2026-12-22):** walked in the real host on a
  three-monitor desktop (150 %, 150 %, 100 %): hotkey → drag → release →
  `Enter` wrote a 374 × 190 PNG, put it on the clipboard and reported the
  path; `Esc` closed the overlay without a file. Where the build differs
  from the contract above, the build is what ships until a later round:
  - The scrim is the whole overlay window at 43 % opacity, and the
    selection is a lighter translucent fill with a 1 px border, not a
    cut-out with four panes: WinUI 3 windows cannot be transparent per
    pixel, so a hole is not available.
  - There is no position badge; only the size badge follows the drag.
  - There is no toast under the selection: the overlay closes and the main
    window's status line says what was copied or saved and where.
  - `Enter` and `C` both copy and save; `S` saves only.
- **Phase 3 — annotate, color, pin (2026-12-25):** the toolbar grew a tool
  row and a **Pin** action; the shapes are the engine's `shapes` array,
  previewed live with WinUI shapes and rendered once by the engine. The
  position badge and the toast under the selection are still open from
  phase 2 (issue #8).

## Exit conditions for the implementation baseline

- Rounds 2 and 3 done, owner says it is good.
- Walked in the prototype and again in the real host on Windows: idle →
  drag → release → copy; `Esc` at every step; failure path; 200 % text; dark
  and light.
- The host calls the `capture` operation with a region and reports the
  engine's `bounds`, never its own numbers.
- Every shape the host previews is rendered by the engine; the host draws
  previews only.
- A pin shows the engine's PNG unchanged and closes without touching it.
- macOS host waits for the Mac leg; nothing in this contract is
  Windows-specific except the default hotkey.
