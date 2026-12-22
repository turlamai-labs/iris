#lang racket/base
;; Rectangle arithmetic the capture planner relies on. Pure, no platform.
(require rackunit
         (file "../iris/geometry.rkt"))

(define a (rect 0 0 10 10))
(define b (rect 5 5 10 10))

(check-equal? (rect-right a) 10)
(check-equal? (rect-bottom a) 10)
(check-false (rect-empty? a))
(check-true (rect-empty? (rect 0 0 0 5)))
(check-true (rect-contains-point? a 0 0))
(check-false (rect-contains-point? a 10 0))      ; right edge is exclusive

(check-equal? (rect-intersect a b) (rect 5 5 5 5))
(check-false (rect-intersect a (rect 10 0 5 5)))  ; touching is not overlapping

;; Monitors may sit at negative coordinates (left of / above the primary).
(check-equal? (rect-union (list (rect -1920 -200 1920 1200) a))
              (rect -1920 -200 1930 1200))
(check-false (rect-union '()))

(check-equal? (rect->jsexpr a) (hasheq 'x 0 'y 0 'width 10 'height 10))
(check-equal? (jsexpr->rect (hasheq 'x 1 'y 2 'width 3 'height 4)) (rect 1 2 3 4))
(check-exn exn:fail:contract? (lambda () (jsexpr->rect (hasheq 'x 1 'y 2 'width 3))))
