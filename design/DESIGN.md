# Iris design contract

Scope: the desktop host's region select (phase 2). The CLI and MCP have no
interface; their contract is `docs/OPERATIONS.md`.

Family baseline: `tlai-product/references/design-standard.md` revision
`2026-12-21-review-priority`. Token values live only in
`design/prototype/shared.css`; this file names them.

## Main task

A person presses a hotkey, drags a rectangle, and has it on the clipboard
with zero further clicks. Saving as PNG and cancelling must be one keystroke
away, and the overlay must never trap the user.

Agents do not use this screen: they call `iris_capture` with a region and get
the same pixels. The host only adds the human gesture on top of the same
operation.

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
| Selected | Cut-out stays; size badge remains; a toolbar sits at the bottom-right corner with **Copy** (primary), Save, Cancel | `Enter` saves, `C` copies, `Esc` cancels, `Tab` reaches the buttons |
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

## Exceptions

None beyond the profile above. If a later slice needs a second accent for a
window-capture mode, it gets recorded here first.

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

## Exit conditions for the implementation baseline

- Rounds 2 and 3 done, owner says it is good.
- Walked in the prototype and again in the real host on Windows: idle →
  drag → release → copy; `Esc` at every step; failure path; 200 % text; dark
  and light.
- The host calls the `capture` operation with a region and reports the
  engine's `bounds`, never its own numbers.
- macOS host waits for the Mac leg; nothing in this contract is
  Windows-specific except the default hotkey.
