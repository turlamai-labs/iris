# Security Policy

Iris is a local screen capture tool: it lists displays and windows and writes
PNG files to paths the caller names. It sends nothing anywhere and starts no
resident process — it runs, reports, exits.

## Reporting a vulnerability

Email **security@jrtx.site** (or open a GitHub security advisory on this
repository). Include reproduction steps, affected versions, and your
assessment of impact. You will get an acknowledgment within 72 hours.

Please do not open public issues for security problems.

## Scope

In scope:

- **Output path handling** (`racket/iris/ops.rkt`): `--out` names a file or a
  directory; Iris only creates the parent directory of the final path and
  only writes one PNG there. A hostile `out` must fail with `output-failed`
  and exit code 4, never write outside the named path.
- **Window enumeration and the `title` filter** (`platform/windows.rkt`):
  titles come from other processes and are echoed back as JSON strings.
  They must be emitted as data, never interpreted.
- **MCP surface** (`racket/mcp.rkt`): tool inputs are validated against the
  operation schemas before any capture; an Iris error is returned as an MCP
  error result with the CLI's `code`, not as a crash.
- **CLI identity contract**: exactly one JSON object per command and exit
  codes that never lie (0 ok, 2 usage, 3 target, 4 capture/output/platform,
  5 unsupported).

Out of scope: the screen content itself (it belongs to whoever owns the
machine), the OS window manager, and the Racket runtime. Capturing a screen
the user did not agree to capture is a deployment problem, not an Iris bug;
on macOS Iris will require the system screen-recording permission.

## Design notes reviewers should know

- **No network, no telemetry.** The only I/O is reading screen pixels and
  writing the PNG the caller asked for.
- **Agent-first errors.** Every failure is a stable `code` plus bounded text;
  an agent never has to parse prose.
- **Explicit fallbacks.** When `PrintWindow` yields a blank image Iris
  falls back to a screen capture and reports `method: "screen"` so a caller
  can tell covered-window captures from on-screen ones.

## Supported versions

Security fixes land on `main` first and ship with the next tagged release.
During the 0.x preview there is no LTS branch.
