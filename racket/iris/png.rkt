#lang racket/base

;; Image -> PNG on disk. The platform adapters hand the Core raw BGRA
;; pixels; this module is the one place that turns them into a file, so
;; both platforms produce byte-identical output for the same pixels.

(provide write-png!
         bgra->argb!)

(require racket/class
         racket/draw
         racket/unsafe/ops
         "platform.rkt")

;; racket/draw wants A R G B per pixel; the adapters produce B G R A.
;; Alpha is forced to opaque (the adapters report no alpha for a
;; desktop capture). The loop runs once per pixel of a whole-desktop
;; capture (38 M pixels at 8640x4440), so it uses the unchecked byte
;; accessors: the index arithmetic stays inside both buffers by
;; construction (#5 — the checked version took ~2.4x longer).
(define (bgra->argb! src argb)
  (define n (bytes-length src))
  (for ([i (in-range 0 n 4)])
    (unsafe-bytes-set! argb i 255)
    (unsafe-bytes-set! argb (+ i 1) (unsafe-bytes-ref src (+ i 2)))
    (unsafe-bytes-set! argb (+ i 2) (unsafe-bytes-ref src (+ i 1)))
    (unsafe-bytes-set! argb (+ i 3) (unsafe-bytes-ref src i)))
  argb)

(define (write-png! img path)
  (define w (image-width img))
  (define h (image-height img))
  (define src (image-pixels img))
  (unless (= (* 4 w h) (bytes-length src))
    (raise-arguments-error 'write-png!
                           "pixel buffer size does not match dimensions"
                           "expected" (* 4 w h)
                           "given" (bytes-length src)))
  (define argb (bgra->argb! src (make-bytes (* 4 w h))))
  (define bm (make-bitmap w h #f))
  (send bm set-argb-pixels 0 0 w h argb)
  (unless (send bm save-file path 'png)
    (raise-arguments-error 'write-png! "could not write PNG" "path" path))
  path)
