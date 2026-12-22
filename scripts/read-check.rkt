#lang racket/base
;; Reads every top-level form of each file given on the command line so
;; the Racket reader reports the first parenthesis or syntax error with
;; its position. The #lang line is skipped because `read` cannot parse it.
;; Usage: racket scripts/read-check.rkt file.rkt ...
(require racket/file racket/port racket/string racket/list)
(for ([file (in-list (vector->list (current-command-line-arguments)))])
  (with-handlers ([exn:fail? (lambda (e) (eprintf "~a: ~a\n" file (exn-message e)) (exit 1))])
    (define body (string-join (rest (string-split (file->string file) "\n")) "\n"))
    (call-with-input-string body
      (lambda (in)
        (let loop ()
          (unless (eof-object? (read in)) (loop)))))
    (printf "ok ~a\n" file)))
