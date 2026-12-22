#lang racket/base

;; Smallest critical flow of the host backend: a rectangle goes in and
;; either a written PNG or an Iris error code comes back. The real
;; capture only runs on Windows, the one platform with a backend.
(require rackunit
         racket/file
         rivet/backend
         "../app/backend.rkt")

(define windows? (eq? (system-type 'os) 'windows))

(let ([result (run-capture 0 0 0 16 "")])
  (check-false (record-ref result 'ok))
  (check-equal? (record-ref result 'error) (if windows? "invalid-region" "unsupported")))

(when windows?
  (define out (make-temporary-file "iris-smoke-~a.png"))
  (delete-file out)
  (define result (run-capture 0 0 16 16 (path->string out)))
  (check-true (record-ref result 'ok) (record-ref result 'error))
  (check-equal? (record-ref result 'width) 16)
  (check-equal? (record-ref result 'height) 16)
  (check-pred file-exists? out)
  (delete-file out))
