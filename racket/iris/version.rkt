#lang racket/base

;; Single version literal for every Iris entry point (CLI, MCP, desktop
;; backend). scripts/check-release-version.sh pins it to VERSION,
;; rivet.rktd and the CHANGELOG heading.

(provide iris-version)

(define iris-version "0.0.0")
