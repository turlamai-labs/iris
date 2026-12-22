#lang racket/base

;; Iris desktop host backend. The host owns the gesture (hotkey, drag,
;; toolbar); this backend only turns a confirmed rectangle into a PNG
;; through the same operation table the CLI and MCP use. Coordinates are
;; physical pixels on the virtual desktop, exactly as `iris_capture` takes
;; them.

(require rivet/backend
         (file "../racket/iris/platform.rkt")
         (file "../racket/iris/ops.rkt")
         (file "../racket/iris/platform/current.rkt"))

(provide start
         run-capture)  ; also called directly by the smoke test

;; What the host gets back. `error` is empty on success; otherwise it is the
;; Iris error code (`invalid-region`, `capture-failed`, ...) so the host can
;; show the same wording as the CLI. `scale-percent` is 150 for a 150 %
;; monitor (RVT1 has no float type).
(define-record CaptureResult ([ok : Bool]
                              [path : String]
                              [x : Int64]
                              [y : Int64]
                              [width : Int64]
                              [height : Int64]
                              [monitor : String]
                              [scale-percent : Int64]
                              [method : String]
                              [error : String]))

(define-rpc (capture-region [x Int64] [y Int64]
                            [width Int64] [height Int64]
                            [out String] : CaptureResult)
  (run-capture x y width height out))

(define (failure code)
  (CaptureResult #f "" 0 0 0 0 "" 0 "" code))

;; A failed capture must never escape as a raw exception: the host shows
;; the code, so everything is folded into a result.
(define (run-capture x y width height out)
  (define input (hasheq 'region (hasheq 'x x 'y y 'width width 'height height)))
  (define input* (if (string=? out "") input (hash-set input 'out out)))
  (with-handlers ([exn:fail:iris?
                   (lambda (e) (failure (symbol->string (iris-error-code e))))]
                  [exn:fail?
                   (lambda (e) (failure (format "capture-failed: ~a" (exn-message e))))])
    (define r (run-op (current-adapter) 'capture input*))
    (define scale (or (hash-ref r 'scale #f) 1.0))
    (CaptureResult #t
                  (hash-ref r 'path)
                  (hash-ref (hash-ref r 'bounds) 'x)
                  (hash-ref (hash-ref r 'bounds) 'y)
                  (hash-ref (hash-ref r 'bounds) 'width)
                  (hash-ref (hash-ref r 'bounds) 'height)
                  (if (hash? (hash-ref r 'monitor)) (hash-ref (hash-ref r 'monitor) 'id) "")
                  (inexact->exact (round (* 100 scale)))
                  (hash-ref r 'method)
                  "")))

(define (start in-fd out-fd)
  (serve-fds in-fd out-fd))
