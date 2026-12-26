#lang racket/base

;; Smallest critical flow of the host backend: a rectangle goes in and
;; either a written PNG or an Iris error code comes back. The real
;; capture only runs on Windows, the one platform with a backend.
(require rackunit
         racket/file
         rivet/backend
         "../app/backend.rkt")

(define windows? (eq? (system-type 'os) 'windows))

(let ([result (run-capture 0 0 0 16 "" "")])
  (check-false (record-ref result 'ok))
  (check-equal? (record-ref result 'error) (if windows? "invalid-region" "unsupported")))

(when windows?
  (define out (make-temporary-file "iris-smoke-~a.png"))
  (delete-file out)
  (define result (run-capture 0 0 16 16 (path->string out) ""))
  (check-true (record-ref result 'ok) (record-ref result 'error))
  (check-equal? (record-ref result 'width) 16)
  (check-equal? (record-ref result 'height) 16)
  (check-pred file-exists? out)
  (delete-file out)

  ;; Shapes travel as the engine's JSON and are rejected before any capture.
  (define shapes (path->string (make-temporary-file "iris-smoke-shapes-~a.png")))
  (delete-file shapes)
  (define drawn (run-capture 0 0 16 16 shapes
                             "[{\"type\":\"rect\",\"x\":0,\"y\":0,\"width\":16,\"height\":16,\"stroke\":2}]"))
  (check-true (record-ref drawn 'ok) (record-ref drawn 'error))
  (check-pred file-exists? shapes)
  (delete-file shapes)
  (define bad (run-capture 0 0 16 16 "" "[{\"type\":\"blob\"}]"))
  (check-false (record-ref bad 'ok))
  (check-equal? (record-ref bad 'error) "invalid-argument")

  ;; One pixel comes back as "#RRGGBB".
  (define c (read-color 10 10))
  (check-true (record-ref c 'ok) (record-ref c 'error))
  (check-pred (lambda (hex) (regexp-match? #px"(?i:^#[0-9a-f]{6}$)" hex)) (record-ref c 'hex)))
