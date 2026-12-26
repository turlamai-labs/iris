#lang racket/base

;; macOS capture adapter. Not implemented yet: ScreenCaptureKit (window and
;; display capture, works for covered windows), CGDisplay bounds and
;; backingScaleFactor for geometry, and the Screen Recording permission
;; that must be granted before anything can be captured. It is written on
;; a macOS machine in the platform-host slice (see the tracking issue in
;; AGENTS.md); until then every operation fails with `unsupported`.

(provide make-macos-adapter)

(require "../geometry.rkt"
         "../platform.rkt")

(define (not-implemented name)
  (lambda _ (raise-iris 'unsupported (format "macOS capture is not implemented yet (~a)" name))))

(define (make-macos-adapter)
  (adapter 'macos
           (not-implemented 'monitors)
           (not-implemented 'windows)
           (not-implemented 'capture)
           (not-implemented 'capture)
           "PingFang SC"))
