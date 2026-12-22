#lang racket/base

;; Picks the capture adapter for the machine Iris runs on. Only Windows and
;; macOS are declared platforms; anything else fails with a clear code
;; instead of a half-working capture path.
;;
;; The adapter is chosen while compiling, not while running: a packaged
;; host carries the engine as one compiled bundle, so nothing may be
;; loaded from source files at run time. Each platform build therefore
;; contains only its own adapter, and the foreign libraries that adapter
;; needs are bound when the engine loads.

(provide current-adapter
         unsupported-platform?)

(require "../platform.rkt"
         (for-syntax racket/base))

(define-for-syntax windows-build? (eq? (system-type 'os) 'windows))
(define-for-syntax adapter-file (if windows-build? "windows.rkt" "macos.rkt"))
(define-for-syntax adapter-name (if windows-build? "windows" "macos"))

(define-syntax (adapter-require stx)
  (datum->syntax stx (list 'require (list 'file adapter-file))))
(define-syntax (adapter-constructor stx)
  (datum->syntax stx (string->symbol (format "make-~a-adapter" adapter-name))))

(adapter-require)

(define (current-adapter)
  (case (system-type 'os)
    [(windows macosx) ((adapter-constructor))]
    [else
     (raise-iris 'unsupported
                 (format "screen capture is not supported on ~a; Iris declares Windows and macOS"
                         (system-type 'os)))]))

(define (unsupported-platform? e)
  (and (exn:fail:iris? e) (eq? (iris-error-code e) 'unsupported)))
