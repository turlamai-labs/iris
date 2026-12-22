#lang racket/base

;; Rectangles in physical pixels on the virtual desktop. (0,0) is the
;; top-left corner of the primary monitor; monitors to its left or above
;; it have negative coordinates. Every value Iris reports or accepts uses
;; this one coordinate space, so an agent never has to reason about
;; logical points versus device pixels.

(provide (struct-out rect)
         rect-right
         rect-bottom
         rect-empty?
         rect-contains-point?
         rect-intersect
         rect-union
         rect->jsexpr
         jsexpr->rect)

(require json)

(struct rect (x y width height) #:transparent)

(define (rect-right r) (+ (rect-x r) (rect-width r)))
(define (rect-bottom r) (+ (rect-y r) (rect-height r)))

(define (rect-empty? r)
  (or (<= (rect-width r) 0) (<= (rect-height r) 0)))

(define (rect-contains-point? r px py)
  (and (>= px (rect-x r)) (< px (rect-right r))
       (>= py (rect-y r)) (< py (rect-bottom r))))

;; The overlapping part of two rectangles, or #f when they do not overlap.
(define (rect-intersect a b)
  (define x0 (max (rect-x a) (rect-x b)))
  (define y0 (max (rect-y a) (rect-y b)))
  (define x1 (min (rect-right a) (rect-right b)))
  (define y1 (min (rect-bottom a) (rect-bottom b)))
  (and (< x0 x1) (< y0 y1) (rect x0 y0 (- x1 x0) (- y1 y0))))

;; The smallest rectangle covering every rectangle in the list.
;; Returns #f for an empty list.
(define (rect-union rs)
  (and (pair? rs)
       (let loop ([rest (cdr rs)]
                  [x0 (rect-x (car rs))]
                  [y0 (rect-y (car rs))]
                  [x1 (rect-right (car rs))]
                  [y1 (rect-bottom (car rs))])
         (if (null? rest)
             (rect x0 y0 (- x1 x0) (- y1 y0))
             (loop (cdr rest)
                   (min x0 (rect-x (car rest)))
                   (min y0 (rect-y (car rest)))
                   (max x1 (rect-right (car rest)))
                   (max y1 (rect-bottom (car rest))))))))

(define (rect->jsexpr r)
  (hasheq 'x (rect-x r)
          'y (rect-y r)
          'width (rect-width r)
          'height (rect-height r)))

;; Accepts {"x":..,"y":..,"width":..,"height":..}. Raises a structured
;; error naming the first missing or non-integer field.
(define (jsexpr->rect j [who 'region])
  (define (field name)
    (define v (and (hash? j) (hash-ref j name #f)))
    (unless (exact-integer? v)
      (raise-argument-error who "exact integer field" name v))
    v)
  (rect (field 'x) (field 'y) (field 'width) (field 'height)))
