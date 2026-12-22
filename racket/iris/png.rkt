#lang racket/base

;; Image -> PNG on disk. The platform adapters hand the Core raw BGRA
;; pixels; this module is the one place that turns them into a file, so
;; both platforms produce byte-identical output for the same pixels.

(provide write-png!)

(require racket/class
         racket/draw
         "platform.rkt")

(define (write-png! img path)
  (define w (image-width img))
  (define h (image-height img))
  (define src (image-pixels img))
  (unless (= (* 4 w h) (bytes-length src))
    (raise-arguments-error 'write-png!
                           "pixel buffer size does not match dimensions"
                           "expected" (* 4 w h)
                           "given" (bytes-length src)))
  ;; racket/draw wants A R G B per pixel; the adapters produce B G R A.
  (define argb (make-bytes (* 4 w h)))
  (for ([i (in-range 0 (* 4 w h) 4)])
    (bytes-set! argb i 255)
    (bytes-set! argb (+ i 1) (bytes-ref src (+ i 2)))
    (bytes-set! argb (+ i 2) (bytes-ref src (+ i 1)))
    (bytes-set! argb (+ i 3) (bytes-ref src i)))
  (define bm (make-bitmap w h #f))
  (send bm set-argb-pixels 0 0 w h argb)
  (unless (send bm save-file path 'png)
    (raise-arguments-error 'write-png! "could not write PNG" "path" path))
  path)
