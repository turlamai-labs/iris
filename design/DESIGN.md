# Iris design contract

Scope: the desktop host's human flow — region select, window detection and
the magnifier, the annotation toolbar with editable shapes, the pin window,
history and settings — and the agent surface that produces the same image
without a human (`iris_capture` + `shapes`). The CLI and MCP contract is
`docs/OPERATIONS.md`; this file is about what a person sees and touches.

Phase 4 (2026-12-26) replaces the phase 3 contract. The owner's verdict on
phase 3 was that the host did not look or behave like a finished product;
the target is now **match Snipaste feature for feature on the human side,
and beat it where being agent-native gives Iris something Snipaste cannot
have**. The phase 3 record is kept at the end under "History".

Family baseline: `tlai-product/references/design-standard.md`. Token values
live only in `design/prototype/shared.css`; this file names them.

## Main task

A person presses a hotkey, picks a window or drags a rectangle, marks what
matters with any tool, fixes any mark they regret, and has the result on the
clipboard, saved, or pinned on screen — without leaving the overlay. Every
step is reversible; `Esc` always steps back one level and never loses the
selection by accident.

Agents do not use this screen: they call `iris_capture` with a region and a
`shapes` array and get the same pixels. The host sends exactly that array,
and the engine draws every shape, so a person's annotated screenshot and an
agent's call with the same geometry are the same PNG. Nothing the host draws
is "host-only".

## Position against Snipaste

| Area | Snipaste | Iris v1 target | Beyond |
| --- | --- | --- | --- |
| Region select | Drag, 8 handles, move, arrow-key nudge, remembers last region, repeat-last hotkey | Same | — |
| Window detection | Hover highlights the window, click selects it | Same | — |
| Magnifier | Grid loupe with coordinates and colour under the cursor | Same (11 × 11, `#RRGGBB`, `x, y`) | — |
| Mask | Cut-out of the scrim; outside dimmed | Same (hole, not a lighter fill) | — |
| Annotate | Rect, ellipse, arrow, line, pencil, highlighter, mosaic/blur, text, number marker | Same nine tools, every one an engine shape type | — |
| Edit marks | Select, move, resize, recolour, restroke, delete, undo/redo | Same | Shape list is plain JSON an agent can also produce or post-edit |
| Measure | — | Ruler tool: `Δx × Δy · distance px` | Reads back through `iris_capture` metadata for layout QA |
| Colour | Picker copies the value | Same | Agent `color` operation already exists |
| Pin | Shadow, zoom, opacity, mouse-through, context menu, many at once | Same | `--pin <png>` lets any tool or agent pin a file it produced |
| Output | Copy, save with name pattern, "copy and save" | Same | — |
| History | Tray list of recent captures | Same (20 / 50 / off) | — |
| Settings | Hotkeys, output, pin, general | Same | — |
| Agent use | None | MCP tools with the same shapes | The differentiator; documented in OPERATIONS |

Screen recording and GIF export are v2; not in this contract.

## Profile

- **Temperament: 极客 (keyboard-first tool).** Hotkey in, hotkey out; every
  tool has a one-key shortcut; feedback is a toast or a badge, never a modal
  except Save-as and Settings. Default theme follows the system; light and
  dark are a complete pair.
- **Accent: iris violet** (`--accent`) for the selection border, handles,
  the active tool, the primary action and the focus ring. Shape colours are
  the user's and are not accent colours.
- **Density: standard.** Toolbar buttons 32 × 32 px, icons 18 px (Lucide
  outline, 1.75 stroke); the toolbar is one row, never two.
- **Typography.** System UI sans for words; monospace with tabular figures
  for every pixel value (`--font-mono`).
- **Chrome.** Toolbar, popovers, toasts and settings use the family surface,
  border and radius tokens; the overlay itself has no chrome beyond the
  selection, two badges, the loupe and the toolbar.
- **Platform mapping.** Windows default hotkey `Ctrl+Alt+A`, repeat-last
  `Ctrl+Alt+R`; macOS `⌃⌥A` / `⌃⌥R`. Both rebindable. Save folder defaults
  to `Pictures\Iris` / `~/Pictures/Iris`; clipboard always gets the PNG.

## Screen: region select

States are in `design/prototype/capture-studio.html`, reproducible with
`#state=idle|hover|selected|annotated|pins|settings&theme=light|dark`.

| State | What the user sees | What they can do |
| --- | --- | --- |
| Idle | Virtual desktop dimmed by one scrim; hint pill at the top centre; the window under the cursor is outlined in accent with a title-and-size label; the loupe follows the cursor | Click a window to select it; drag to make a rectangle; `Esc` closes |
| Dragging | The rectangle is a hole in the scrim (four panes); size badge `W × H` above the top-left corner; position badge `X, Y` at the bottom-right; the loupe stays | Release to confirm; `Esc` cancels; arrow keys + `Shift` move by 1 / 10 px after release |
| Selected | The hole, the size badge, 8 handles, and one toolbar docked at the bottom-right of the selection (flips above / leftwards when the screen edge is near); the toolbar fades to 55 % when the pointer is far away and returns to full on approach | Resize, move, annotate, `Enter` copy, `Ctrl+T` pin, `Ctrl+S` save, `Esc` |
| Done | Overlay closes; a toast above the taskbar says what happened (`已复制到剪贴板 · 520 × 290 · 3 个图形`) and, for save, offers **打开文件夹** | Toast leaves after 2.2 s; the action link is clickable |
| Failed | Overlay and selection stay; a danger-bordered toast says the capture failed and nothing was written, with the error code as quiet detail | Retry with `Enter`; `Esc` closes |

Rules:

- A release with fewer than 4 px of drag is a click: it selects the window
  under the cursor if there is one, otherwise it is a mis-tap and returns to
  idle. It is never a 1 × 1 capture.
- Window bounds are the DWM extended frame bounds (the visible frame, not
  the invisible resize border). Multi-monitor and mixed-DPI: all numbers are
  physical pixels of the virtual desktop, matching the engine's `bounds`.
- The hole is a real hole: the desktop inside the selection is shown at full
  brightness. On WinUI 3 this is a layered window with a colour key (the
  hole is painted in the key colour); the fallback of a lighter fill is not
  accepted for v1.
- Nothing is written or copied until the user confirms. Cancelling leaves
  no file.
- "Remember last region" is on by default: the next hotkey press starts in
  the Selected state around the previous rectangle, handles ready.

## Screen: annotate (inside the selection)

Toolbar, left to right: **Select** `V` · **Rect** `1` · **Ellipse** `2` ·
**Arrow** `3` · **Line** `4` · **Pencil** `5` · **Highlighter** `6` ·
**Mosaic** `7` · **Text** `8` · **Number** `9` · **Measure** `M` · **Picker**
`I` · Undo `Ctrl+Z` · Redo `Ctrl+Y` · Colour and stroke (popover) · Pin
`Ctrl+T` · Copy `Enter` (primary) · Save `Ctrl+S` · Cancel `Esc`. Every
button has a tooltip with its key.

| Tool | Gesture | While dragging | Engine shape |
| --- | --- | --- | --- |
| Rect / Ellipse / Mosaic | Drag a box | Outline; mosaic shows a flat tile (where, not what) | `rect`, `ellipse`, `mosaic` (8 px cells averaged) |
| Arrow / Line | Drag from start to end | Line; arrow head is 4 × stroke, at least 12 px | `arrow`, `line` |
| Pencil | Drag | Freehand, points at least 2 px apart | `pencil` with a point list |
| Highlighter | Drag | 16 px stroke at 38 % alpha, squared ends | `highlighter` |
| Text | Click, type; `Enter` commits, `Shift+Enter` newline, `Esc` discards the text only | Inline editable box in the chosen colour, 20 px | `text` (multi-line, platform CJK face) |
| Number | Click | Filled circle 24 px with the next number, starting at 1 | `number` |
| Measure | Drag | Dashed line and a label `Δx × Δy · d px` | `measure` (drawn into the image; also returned in metadata) |
| Picker | Click inside the selection | Toast `已复制颜色 #RRGGBB`; returns to the previous tool | None; same value as the `color` operation |

Editing rules (Select tool, or clicking an existing mark with any tool):

- A selected mark shows a dashed box with 8 handles. Drag moves it; handles
  resize it; arrow keys nudge 1 px (`Shift` 10 px); `Delete` removes it.
- Colour and stroke changes from the popover apply to the selected mark
  first, and become the default for the next mark.
- Thin strokes (arrow, line, pencil, highlighter, measure) are grabbable
  within 8 px of their geometry so they are not hard to hit.
- All marks stay inside the selection; the host clamps them.
- Undo is per mark (add, delete, move, resize, restyle); redo is cleared on
  a new action.
- The colour popover: eight swatches (`#F0433A`, `#FF8A3D`, `#FFB020`,
  `#22C55E`, `#3B82F6`, `#8B5CF6`, `#EC4899`, `#111111`), a custom picker
  with a `#RRGGBB` field, and stroke widths 1 / 2 / 3 / 4 / 6.

## Screen: pin window

A pinned picture is the PNG the engine just wrote, in a borderless
always-on-top window with a drop shadow, at 100 % or fit-to-screen
(setting), placed where the selection was.

| Gesture | Result |
| --- | --- |
| Drag | Moves the window; a 2 px accent outline shows while hovered |
| Wheel, `Ctrl+wheel` | Zooms by 10 % per step around the cursor, 25 %–800 % |
| Double-click | Back to 100 % |
| `Ctrl+C` | Copies the PNG |
| `Esc`, context menu **Close** | Closes the window; the file is kept (setting: keep / ask) |
| Context menu | Copy · Save as… · Zoom 50 / 100 / 200 / Fit · Opacity 25 / 50 / 75 / 100 % · Mouse-through · Close |

Rules: a pin never edits the file; several pins may be open; `--pin <png>`
pins an existing file, which is how other tools and agents pin an image.

## Screen: tray, history, settings

- The tray icon's left click opens **history**: the last captures as
  thumbnails with `W × H`, shape count and time; hover shows Copy, Pin, Open.
- Right click opens the menu: 截图 · 重复上次区域 · 历史记录 · 设置 · 退出.
- **Settings** is one window with four tabs — 截图 (hotkeys, window
  detection, loupe, remember region), 输出 (folder, name pattern with
  `{yyyy-MM-dd_HH-mm-ss}`, PNG / JPG, what happens after copy), 贴图
  (initial zoom, shadow, mouse-through, close behaviour), 通用 (start with
  the system, theme, language, history size). Every row is label + hint on
  the left, control on the right; no modal inside the modal.

## Agent parity

- Every shape type in the toolbar is a shape type in `annotate.rkt` and in
  `rivet-schema.json`; the host never invents one the engine cannot draw.
- `iris_capture` accepts `shapes` and returns `bounds`; the host passes the
  selection and shapes through unchanged. A `measure` result is returned as
  metadata so an agent can read a layout without drawing anything.
- `--pin <png>` is the agent's entry to the pin window.

## Exceptions

- WinUI 3 has no per-pixel transparency: the hole is done with a layered
  window and a colour key. If that proves unreliable on a specific GPU
  driver, the fallback is four overlay windows around the hole; a lighter
  fill is not an accepted fallback.
- Text editing uses the platform IME; while an IME composition is active,
  `Enter` commits the composition, not the text box.

## Family identity review

Take away the accent: the decision worth remembering is **one overlay that
never asks a question** — pick, mark, fix, done, all with one-row chrome and
toasts, and the same JSON an agent would send. Walk-through: hotkey → hover
a window → click → mark with `3` → select it with `V` and move it → `Enter`
→ toast with size and shape count; the identical `shapes` array sent to
`iris_capture` yields the identical PNG. Family practice: content before
chrome (the desktop is the only content), recovery without loss (failure
keeps the overlay and the marks), one accent, monospace numbers.

## Reference breakdown

Reference product: Snipaste (Windows, current stable). The table above is
a feature inventory, not a measurement; round 2 measures loupe size,
toolbar button pitch, scrim opacity and toast timing against it and moves
the numbers into this section.

## Polish record

- **Round 1 — structure (2026-12-26):** rebuilt the prototype as one
  interactive page with six scenes; one-row icon toolbar docked to the
  selection edge; cut-out scrim; window highlight with title and size;
  loupe with grid and hex; eight editing handles on both the selection and
  a selected mark; pin renders a real snapshot of the region; settings and
  history added; light and dark verified. Fixed in this round: double-drawn
  marks, demo selection outside the fake window, blank loupe.
- **Round 2 — typography and copy:** pending; includes measuring against
  Snipaste.
- **Round 3 — states and motion:** pending.

## Exit conditions for the implementation baseline

- Rounds 2 and 3 done, owner says it is good.
- Walked in the prototype and in the real Windows host: idle → hover →
  click a window → drag a rectangle → every tool → edit a mark → `Enter`;
  `Esc` at every level; pin from the toolbar and from the tray history;
  settings; failure path; 200 % text; dark and light; two monitors with
  different scales.
- Every toolbar tool maps to an engine shape type that the engine renders;
  the host previews only.
- The hole is a hole, the loupe and the window highlight are real screen
  data, not mock numbers.
- macOS host waits for the Mac leg; nothing here is Windows-specific except
  the default hotkeys and the layered-window note.

## History

- **Phase 3 (2026-12-25, PR #14):** first toolbar (two rows of text
  buttons), five shapes, `--pin`, picker. The owner judged it below a
  shipping product; superseded by this contract. It remains the base the
  phase 4 host work starts from.
- **Phase 2 (2026-12-22):** region select, badges, toast spec; the first
  Windows host used a flat scrim because a hole was not available yet.
