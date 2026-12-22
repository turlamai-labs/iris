#lang racket/base

;; Generates assets/branding/app.ico for the Windows host. Rivet requires a
;; real .ico on disk and the project has no designer yet, so the mark is
;; derived from the design accent and drawn procedurally: an iris-purple
;; rounded square with a white viewfinder frame and a filled iris in the
;; middle. Re-run after changing the geometry:
;;
;;   racket scripts/make-icon.rkt

(require racket/file
         racket/list
         racket/match
         racket/math
         racket/path
         racket/runtime-path)

(define-runtime-path out "../assets/branding/app.ico")

(define size 256)
(define accent (list 91 79 196))     ; #5b4fc4 from design/prototype/shared.css
(define white (list 255 255 255))
(define center (/ size 2))

;; Signed distance to a rounded rectangle centred on the icon; negative
;; inside. `half` is the half edge and `radius` the corner radius.
(define (rounded-sdf x y half radius)
  (define qx (- (abs x) (- half radius)))
  (define qy (- (abs y) (- half radius)))
  (+ (min (max qx qy) 0.0)
     (- (sqrt (+ (sqr (max qx 0)) (sqr (max qy 0)))) radius)))

(define (circle-sdf x y radius)
  (- (sqrt (+ (sqr x) (sqr y))) radius))

;; Colour (r g b a) at pixel (x y) with 4x4 supersampling on the edges.
(define (pixel x y)
  (define samples
    (for*/list ([sx (in-range 4)] [sy (in-range 4)])
      (define px (- (+ x 0.125 (* sx 0.25)) center))
      (define py (- (+ y 0.125 (* sy 0.25)) center))
      (cond
        [(> (rounded-sdf px py 120.0 54.0) 0.0) (list 0 0 0 0.0)]
        [(and (> (rounded-sdf px py 70.0 22.0) 0.0)
              (< (rounded-sdf px py 80.0 26.0) 0.0))
         (append white '(1.0))]
        [(or (< (circle-sdf px py 26.0) 0.0)
             (and (> (circle-sdf px py 40.0) 0.0)
                  (< (circle-sdf px py 34.0) 0.0)))
         (append white '(1.0))]
        [else (append accent '(1.0))])))
  (for/list ([pick (in-list (list first second third fourth))])
    (exact-round (/ (for/sum ([s (in-list samples)]) (pick s)) 16))))

(define (u8 v) (bytes v))
(define (u16 v) (integer->integer-bytes v 2 #f #f))
(define (s32 v) (integer->integer-bytes v 4 #t #f))

;; BGRA rows bottom-up as a DIB requires.
(define pixels
  (apply bytes-append
         (for*/list ([y (in-range (- size 1) -1 -1)] [x (in-range size)])
           (match-define (list r g b a) (pixel x y))
           (bytes b g r a))))

;; 1 bpp AND mask, each scan line padded to 32 bits; all zeros because the
;; alpha channel already carries transparency.
(define mask-row-bytes (* 4 (ceiling (/ size 32))))
(define mask (make-bytes (* mask-row-bytes size) 0))

(define image-size (+ 40 (bytes-length pixels) (bytes-length mask)))

(define header
  (bytes-append
   (u16 0) (u16 1) (u16 1)                       ; ICONDIR: one image
   (u8 0) (u8 0) (u8 0) (u8 0) (u16 1) (u16 32)   ; 256 px square, 32 bpp
   (s32 image-size) (s32 22)
   (s32 40) (s32 size) (s32 (* 2 size)) (u16 1) (u16 32)
   (s32 0) (s32 (bytes-length pixels))
   (s32 0) (s32 0) (s32 0) (s32 0)))               ; BITMAPINFOHEADER

(make-directory* (path-only out))
(call-with-output-file out #:exists 'truncate/replace
  (lambda (port) (write-bytes (bytes-append header pixels mask) port)))
(printf "wrote ~a (~a bytes)\n" out image-size)
