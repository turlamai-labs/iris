#lang racket/base

;; BGRA -> ARGB conversion (#5): byte-identical to the reference
;; per-pixel swap, and fast enough that a whole-desktop capture does not
;; regress. The timing bound is deliberately loose so slow CI runners
;; pass; it catches an order-of-magnitude regression, not a few percent.

(require rackunit
         racket/class
         racket/draw
         racket/file
         "../iris/platform.rkt"
         "../iris/png.rkt")

(define (reference-swap src)
  (define out (make-bytes (bytes-length src)))
  (for ([i (in-range 0 (bytes-length src) 4)])
    (bytes-set! out i 255)
    (bytes-set! out (+ i 1) (bytes-ref src (+ i 2)))
    (bytes-set! out (+ i 2) (bytes-ref src (+ i 1)))
    (bytes-set! out (+ i 3) (bytes-ref src i)))
  out)

(define (random-bgra pixels)
  (define bs (make-bytes (* 4 pixels)))
  (for ([i (in-range (bytes-length bs))])
    (bytes-set! bs i (random 256)))
  bs)

;; --- identical output, alpha forced opaque -------------------------------

(define src (random-bgra 1000))
(define out (bgra->argb! src (make-bytes (bytes-length src))))
(check-equal? out (reference-swap src))
(check-equal? (bytes-ref out 0) 255)
(check-equal? (subbytes out 0 4) (bytes 255 (bytes-ref src 2) (bytes-ref src 1) (bytes-ref src 0)))

;; --- the written PNG is the same as with the reference swap --------------

(define img (image 3 2 (bytes 1 2 3 0  4 5 6 0  7 8 9 0
                                 10 11 12 0  13 14 15 0  16 17 18 0)))
(define fast-png (make-temporary-file "iris-fast-~a.png"))
(define ref-png (make-temporary-file "iris-ref-~a.png"))
(void (write-png! img fast-png))
(define ref-bitmap (make-bitmap 3 2 #f))
(send ref-bitmap set-argb-pixels 0 0 3 2 (reference-swap (image-pixels img)))
(send ref-bitmap save-file ref-png 'png)
(check-equal? (file->bytes fast-png) (file->bytes ref-png))
(delete-file fast-png)
(delete-file ref-png)

;; --- timing: a 2560x1440 frame swaps well under a second ----------------

(define frame (random-bgra (* 2560 1440)))
(define argb (make-bytes (bytes-length frame)))
;; warm up: the first run of the loop pays for inline-cache setup
(void (bgra->argb! frame argb))
(collect-garbage)
(define t0 (current-inexact-milliseconds))
(void (bgra->argb! frame argb))
(define elapsed (- (current-inexact-milliseconds) t0))
(printf "bgra->argb! 2560x1440: ~a ms\n" (inexact->exact (round elapsed)))
(check-true (< elapsed 1000) "channel swap of one 1440p frame took over a second")

(displayln "png-test: ok")
