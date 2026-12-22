#lang racket/base

;; Picks the capture adapter for the machine Iris runs on. Only Windows and
;; macOS are declared platforms; anything else fails with a clear code
;; instead of a half-working capture path.

(provide current-adapter
         unsupported-platform?)

(require "../platform.rkt")

(require racket/path)
;; The adapter modules bind system libraries at load time, so they are
;; loaded lazily and only for the platform actually running. The path is
;; resolved relative to this file so the engine needs no package install.
(define adapter-dir
  (path->directory-path (path-only (syntax-source #'here))))

(define (load-adapter file name)
  (dynamic-require (build-path adapter-dir file) name))

(define (current-adapter)
  (case (system-type 'os)
    [(windows) ((load-adapter "windows.rkt" 'make-windows-adapter))]
    [(macosx) ((load-adapter "macos.rkt" 'make-macos-adapter))]
    [else
     (raise-iris 'unsupported
                 (format "screen capture is not supported on ~a; Iris declares Windows and macOS"
                         (system-type 'os)))]))

(define (unsupported-platform? e)
  (and (exn:fail:iris? e) (eq? (iris-error-code e) 'unsupported)))
