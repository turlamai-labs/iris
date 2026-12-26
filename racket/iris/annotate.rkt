#lang racket/base

;; Shapes drawn onto a capture. Coordinates are physical pixels with the
;; image's top-left corner as the origin, so the host maps its
;; selection-local coordinates one to one and an agent can address a PNG it
;; has just captured. Rendering uses racket/draw (the same library png.rkt
;; encodes with), so the engine needs no extra dependency and the text face
;; comes from the platform adapter, which knows a font with CJK coverage.

(provide parse-shapes
         shape-count
         measure-results
         annotate-image!
         read-png-image)

(require racket/class
         racket/draw
         racket/format
         racket/string
         "geometry.rkt"
         "platform.rkt"
         "png.rkt")

;; One validated shape. Fields that a kind does not use stay at their
;; defaults; `color` is always "#RRGGBB" in upper case. `points` is a list
;; of (x y) pairs for freehand kinds; `n` is a number marker's label, #f
;; meaning "number it in document order".
(struct shape (kind x y width height x2 y2 text color stroke size block points n)
  #:transparent)

(define default-color "#F0433A")
(define default-stroke 3)
(define default-highlighter-stroke 16)
(define default-text-size 20)
(define default-block 8)

(define kinds '(rect ellipse arrow line pencil highlighter mosaic text number measure))
(define (kind-names) (map symbol->string kinds))

(define (int-field j key who [default #f] [min-value 0])
  (define v (hash-ref j key default))
  (unless (exact-integer? v)
    (raise-iris 'invalid-argument (format "~a must be an integer" who)))
  (unless (>= v min-value)
    (raise-iris 'invalid-argument (format "~a must be at least ~a" who min-value)))
  v)

(define (color-field j key who)
  (define v (hash-ref j key default-color))
  (unless (and (string? v) (regexp-match? #px"^#[0-9a-fA-F]{6}$" v))
    (raise-iris 'invalid-argument (format "~a must be \"#RRGGBB\"" who)))
  (string-upcase v))

;; racket/draw does not parse "#RRGGBB" strings (it silently draws black),
;; so the hex value is decoded into a color% object.
(define (hex->color s)
  (define (part i) (string->number (substring s i (+ i 2)) 16))
  (make-object color% (part 1) (part 3) (part 5)))

(define (text-field j)
  (define v (hash-ref j 'text #f))
  (unless (and (string? v) (not (string=? "" v)))
    (raise-iris 'invalid-argument "shapes[i].text must be a non-empty string for text shapes"))
  v)

;; `points` is an array of [x, y] integer pairs; freehand kinds need at
;; least two so there is something to draw.
(define (points-field j who)
  (define v (hash-ref j 'points #f))
  (unless (list? v)
    (raise-iris 'invalid-argument (format "~a.points must be an array of [x, y] pairs" who)))
  (for/list ([p (in-list v)] [i (in-naturals)])
    (unless (and (list? p) (= 2 (length p))
                 (andmap exact-integer? p) (andmap (lambda (n) (>= n 0)) p))
      (raise-iris 'invalid-argument
                  (format "~a.points[~a] must be [x, y] with non-negative integers" who i)))
    (list (car p) (cadr p))))

(define (pair-field j key who)
  (define v (hash-ref j key #f))
  (unless (and (exact-integer? v) (>= v 1))
    (raise-iris 'invalid-argument (format "~a.~a must be an integer of at least 1" who key)))
  v)

;; `kinds` are the shapes a kind needs and nothing else.
(define (parse-shape j index)
  (unless (and (hash? j) (hash-eq? j))
    (raise-iris 'invalid-argument (format "shapes[~a] must be a JSON object" index)))
  (define kind (hash-ref j 'type #f))
  (define who (format "shapes[~a]" index))
  (unless (or (symbol? kind) (string? kind))
    (raise-iris 'invalid-argument (format "~a.type must be one of ~a" who (kind-names))))
  (define kind-symbol (if (symbol? kind) kind (string->symbol kind)))
  (unless (member kind-symbol kinds)
    (raise-iris 'invalid-argument
                (format "~a.type must be one of ~a, got ~s" who (kind-names) kind)
                (hasheq 'kinds (kind-names))))
  (define stroke-default (if (eq? kind-symbol 'highlighter) default-highlighter-stroke default-stroke))
  (define (opt-int key fallback)
    ;; A kind that does not use the field may leave it out; when present it
    ;; must be a positive integer.
    (if (hash-has-key? j key) (int-field j key (format "~a.~a" who key) 0 1) fallback))
  (define common
    (shape kind-symbol
           (int-field j 'x (format "~a.x" who))
           (int-field j 'y (format "~a.y" who))
           (opt-int 'width 0)
           (opt-int 'height 0)
           (int-field j 'x2 (format "~a.x2" who) 0)
           (int-field j 'y2 (format "~a.y2" who) 0)
           ""
           (color-field j 'color (format "~a.color" who))
           (int-field j 'stroke (format "~a.stroke" who) stroke-default 1)
           (int-field j 'size (format "~a.size" who) default-text-size 4)
           (int-field j 'block (format "~a.block" who) default-block 2)
           '()
           #f))
  (define (require-endpoints)
    (unless (hash-has-key? j 'x2) (raise-iris 'invalid-argument (format "~a.x2 is required for ~a" who kind-symbol)))
    (unless (hash-has-key? j 'y2) (raise-iris 'invalid-argument (format "~a.y2 is required for ~a" who kind-symbol))))
  (define (with-points)
    (define pts (points-field j who))
    (unless (>= (length pts) 2)
      (raise-iris 'invalid-argument (format "~a.points needs at least two points for ~a" who kind-symbol)))
    (struct-copy shape common [points pts]))
  (case kind-symbol
    [(rect ellipse mosaic) common]
    [(arrow line measure) (require-endpoints) common]
    [(text) (struct-copy shape common [text (text-field j)])]
    [(pencil highlighter) (with-points)]
    [(number) (struct-copy shape common
                           [n (and (hash-has-key? j 'n) (pair-field j 'n who))])]))

;; `j` is the `shapes` array as parsed JSON. Returns a list of shapes.
(define (parse-shapes j [who 'shapes])
  (unless (list? j)
    (raise-iris 'invalid-argument (format "~a must be an array of shape objects" who)))
  (for/list ([s (in-list j)] [index (in-naturals)]) (parse-shape s index)))

(define (shape-count shapes) (length shapes))

;; Geometry of every `measure` shape, for callers that read a layout
;; without looking at the picture: dx, dy and the straight-line length in
;; physical pixels.
(define (measure-results shapes)
  (for/list ([s (in-list shapes)] #:when (eq? (shape-kind s) 'measure))
    (define dx (- (shape-x2 s) (shape-x s)))
    (define dy (- (shape-y2 s) (shape-y s)))
    (hasheq 'x (shape-x s) 'y (shape-y s) 'x2 (shape-x2 s) 'y2 (shape-y2 s)
            'dx dx 'dy dy
            'length (inexact->exact (round (sqrt (+ (* dx dx) (* dy dy))))))))

;; ---- rendering ----------------------------------------------------------------

(define (clip-rect s w h)
  ;; The part of a shape's rectangle that lies inside the image, or #f.
  (rect-intersect (rect (shape-x s) (shape-y s) (shape-width s) (shape-height s))
                  (rect 0 0 w h)))

(define (set-ink! dc color stroke)
  (send dc set-pen (make-pen #:color (hex->color color) #:width stroke #:cap 'round #:join 'round))
  (send dc set-brush (make-brush #:style 'transparent)))

;; Pixelate a rectangle: every block-by-block cell becomes its average
;; colour. Reads and writes only that rectangle of the bitmap.
(define (pixelate! bm x y w h block)
  (define buf (make-bytes (* 4 w h)))
  (send bm get-argb-pixels x y w h buf)
  (define (idx bx by) (* 4 (+ (* by w) bx)))
  (for ([by (in-range 0 h block)])
    (for ([bx (in-range 0 w block)])
      (define bw (min block (- w bx)))
      (define bh (min block (- h by)))
      (define r 0) (define g 0) (define b 0)
      (for ([yy (in-range bh)])
        (for ([xx (in-range bw)])
          (define i (idx (+ bx xx) (+ by yy)))
          (set! r (+ r (bytes-ref buf (+ i 1))))
          (set! g (+ g (bytes-ref buf (+ i 2))))
          (set! b (+ b (bytes-ref buf (+ i 3))))))
      (define n (* bw bh))
      (define rr (quotient (+ r (quotient n 2)) n))
      (define gg (quotient (+ g (quotient n 2)) n))
      (define bb (quotient (+ b (quotient n 2)) n))
      (for ([yy (in-range bh)])
        (for ([xx (in-range bw)])
          (define i (idx (+ bx xx) (+ by yy)))
          (bytes-set! buf (+ i 1) rr)
          (bytes-set! buf (+ i 2) gg)
          (bytes-set! buf (+ i 3) bb)))))
  (send bm set-argb-pixels x y w h buf))

;; Arrow: a thick line from (x, y) to (x2, y2) with a filled triangular
;; head whose length scales with the stroke, so it stays readable on
;; high-DPI captures.
(define (draw-arrow! dc s)
  (define stroke (shape-stroke s))
  (define head (max 12.0 (* 4.0 stroke)))
  (define dx (- (shape-x2 s) (shape-x s)))
  (define dy (- (shape-y2 s) (shape-y s)))
  (define len (sqrt (+ (* dx dx) (* dy dy))))
  (define ux (/ dx len))
  (define uy (/ dy len))
  (define tip-x (shape-x2 s))
  (define tip-y (shape-y2 s))
  (define base-x (- tip-x (* ux head)))
  (define base-y (- tip-y (* uy head)))
  (define half (* 0.5 head))
  (define left (make-object point% (- base-x (* uy half)) (+ base-y (* ux half))))
  (define right (make-object point% (+ base-x (* uy half)) (- base-y (* ux half))))
  (send dc set-pen (make-pen #:color (hex->color (shape-color s)) #:width stroke #:cap 'round))
  (send dc draw-line (shape-x s) (shape-y s) base-x base-y)
  (send dc set-brush (make-brush #:color (hex->color (shape-color s))))
  (send dc draw-polygon
        (list left (make-object point% tip-x tip-y) right)
        0 0 'winding))

;; Pencil and highlighter: a round-capped polyline through `points`. The
;; highlighter is wide and translucent so the text underneath stays
;; readable; racket/draw applies `set-alpha` to pens as well as brushes.
(define (draw-polyline! dc s [alpha 1.0])
  (define pts (shape-points s))
  (set-ink! dc (shape-color s) (shape-stroke s))
  (send dc set-alpha alpha)
  (for ([a (in-list pts)] [b (in-list (cdr pts))])
    (send dc draw-line (car a) (cadr a) (car b) (cadr b)))
  (send dc set-alpha 1.0))

;; Number marker: a filled disc with a white ring and the label centred.
;; Unlabelled markers are numbered in document order.
(define (draw-number! dc s n font-face)
  (define r (max 12.0 (* 3.0 (shape-stroke s))))
  (send dc set-pen (make-pen #:color "white" #:width 2))
  (send dc set-brush (make-brush #:color (hex->color (shape-color s))))
  (send dc draw-ellipse (- (shape-x s) r) (- (shape-y s) r) (* 2 r) (* 2 r))
  (send dc set-font (make-font #:size (exact->inexact (max 11 (* 1.5 (shape-stroke s))))
                               #:weight 'bold
                               #:face font-face
                               #:smoothing 'smoothed))
  (define label (number->string n))
  (define-values (tw th _1 _2) (send dc get-text-extent label))
  (send dc set-text-foreground "white")
  (send dc draw-text label
        (- (shape-x s) (/ tw 2))
        (- (shape-y s) (/ th 2))))

;; Measure: a dashed line between two points with a label giving dx, dy
;; and the straight-line distance, in a monospace face so the digits line
;; up with what the host's loupe shows.
(define (draw-measure! dc s)
  (define dx (- (shape-x2 s) (shape-x s)))
  (define dy (- (shape-y2 s) (shape-y s)))
  (define label (format "~a × ~a · ~a px"
                        (abs dx) (abs dy)
                        (inexact->exact (round (sqrt (+ (* dx dx) (* dy dy)))))))
  (define color (hex->color (shape-color s)))
  (send dc set-pen (make-pen #:color color #:width (shape-stroke s) #:style 'long-dash #:cap 'round))
  (send dc set-brush (make-brush #:style 'transparent))
  (send dc draw-line (shape-x s) (shape-y s) (shape-x2 s) (shape-y2 s))
  (send dc set-font (make-font #:size 12 #:family 'modern #:smoothing 'smoothed))
  (define-values (tw th _1 _2) (send dc get-text-extent label))
  (define bx (- (/ (+ (shape-x s) (shape-x2 s)) 2) (/ tw 2) 5))
  (define by (- (/ (+ (shape-y s) (shape-y2 s)) 2) (/ th 2) 3))
  (send dc set-pen (make-pen #:color color #:width 1))
  (send dc set-brush (make-brush #:color (make-object color% 255 255 255 0.92)))
  (send dc draw-rounded-rectangle bx by (+ tw 10) (+ th 6) 4)
  (send dc set-text-foreground color)
  (send dc draw-text label (+ bx 5) (+ by 3)))

(define (draw-text! dc s font-face)
  (define font (make-font #:size (exact->inexact (shape-size s))
                          #:face font-face
                          #:smoothing 'smoothed))
  (send dc set-font font)
  ;; A one-pixel dark shadow keeps the text readable over any background.
  (send dc set-text-foreground "#000000")
  (send dc draw-text (shape-text s) (+ (shape-x s) 1) (+ (shape-y s) 1))
  (send dc set-text-foreground (hex->color (shape-color s)))
  (send dc draw-text (shape-text s) (shape-x s) (shape-y s)))

;; Draws every shape, in order, onto `img` and returns the new image.
;; The input is left untouched.
(define (annotate-image! img shapes font-face)
  (define w (image-width img))
  (define h (image-height img))
  (define argb (bgra->argb! (image-pixels img) (make-bytes (* 4 w h))))
  (define bm (make-bitmap w h #f))
  (send bm set-argb-pixels 0 0 w h argb)
  (define dc (make-object bitmap-dc% bm))
  (define counter 0)
  (for ([s (in-list shapes)])
    ;; Rectangular kinds are skipped when entirely off the image; the
    ;; drawing context clips everything else on its own.
    (define boxed (member (shape-kind s) '(rect ellipse mosaic)))
    (define inside (and boxed (clip-rect s w h)))
    (when (or (not boxed) inside)
      (case (shape-kind s)
        [(mosaic) (pixelate! bm (rect-x inside) (rect-y inside)
                             (rect-width inside) (rect-height inside)
                             (shape-block s))]
        [(rect)
         (set-ink! dc (shape-color s) (shape-stroke s))
         (send dc draw-rectangle (shape-x s) (shape-y s) (shape-width s) (shape-height s))]
        [(ellipse)
         (set-ink! dc (shape-color s) (shape-stroke s))
         (send dc draw-ellipse (shape-x s) (shape-y s) (shape-width s) (shape-height s))]
        [(arrow) (draw-arrow! dc s)]
        [(line)
         (set-ink! dc (shape-color s) (shape-stroke s))
         (send dc draw-line (shape-x s) (shape-y s) (shape-x2 s) (shape-y2 s))]
        [(pencil) (draw-polyline! dc s)]
        [(highlighter) (draw-polyline! dc s 0.38)]
        [(number) (set! counter (add1 counter))
                  (draw-number! dc s (or (shape-n s) counter) font-face)]
        [(measure) (draw-measure! dc s)]
        [(text) (draw-text! dc s font-face)])))
  (send dc get-argb-pixels 0 0 w h argb)
  (image w h (argb->bgra! argb (make-bytes (* 4 w h)))))

;; The inverse of png.rkt's swap: A R G B bytes back to B G R A.
(define (argb->bgra! src dst)
  (for ([i (in-range 0 (bytes-length src) 4)])
    (bytes-set! dst i (bytes-ref src (+ i 3)))
    (bytes-set! dst (+ i 1) (bytes-ref src (+ i 2)))
    (bytes-set! dst (+ i 2) (bytes-ref src (+ i 1)))
    (bytes-set! dst (+ i 3) 255))
  dst)

;; Loads a PNG Iris (or anything else) wrote, as an `image`.
(define (read-png-image path)
  (when (and (string? path) (directory-exists? path))
    (raise-iris 'invalid-argument (format "~a is a directory, not a PNG file" path)))
  (unless (and (string? path) (file-exists? path))
    (raise-iris 'target-not-found (format "no image file at ~s" path)))
  (define header (with-handlers ([exn:fail:filesystem? (lambda (_) #"")])
                   (call-with-input-file path (lambda (in) (read-bytes 8 in)))))
  (unless (equal? header #"\211PNG\r\n\032\n")
    (raise-iris 'invalid-argument (format "not a PNG file: ~a" path)))
  (define bm (make-bitmap 1 1 #f))
  (define loaded
    (with-handlers ([exn:fail? (lambda (_) #f)]) (send bm load-file path 'png)))
  (unless (and loaded (> (send bm get-width) 0))
    (raise-iris 'invalid-argument (format "could not decode the PNG: ~a" path)))
  (define w (send bm get-width))
  (define h (send bm get-height))
  (define argb (make-bytes (* 4 w h)))
  (send bm get-argb-pixels 0 0 w h argb)
  (image w h (argb->bgra! argb (make-bytes (* 4 w h)))))
