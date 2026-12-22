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

## [0.0.0]

Initial repository: operation table, Windows backend, CLI, MCP, tests.
