#lang racket/base

;; Iris CLI: the agent and script entry point. Every command prints one
;; JSON object on stdout and reports the outcome through its exit code.
;; It holds no logic; each command resolves the capture adapter, calls one
;; operation from iris/ops.rkt and prints the result.
;;
;;   iris monitors
;;   iris windows [--title SUBSTRING]
;;   iris capture [--window ID | --title SUBSTRING | --monitor ID | --region X,Y,W,H]
;;                [--out FILE] [--shapes JSON|@FILE]
;;   iris annotate --path FILE --shapes JSON|@FILE [--out FILE]
;;   iris color --at X,Y
;;   iris operations [--schema]
;;
;; Exit codes: 0 ok; 2 usage or invalid argument; 3 target not found,
;; ambiguous or not capturable; 4 capture or output failed; 5 platform
;; not supported.

(module+ main
  (require racket/cmdline
           json
           racket/file
           racket/format
           racket/list
           racket/string
           "iris/ops.rkt"
           "iris/platform.rkt"
           "iris/platform/current.rkt"
           "iris/version.rkt")

  (define exit-codes
    '#hash((invalid-argument . 2)
           (unknown-operation . 2)
           (target-not-found . 3)
           (ambiguous-target . 3)
           (window-minimized . 3)
           (invalid-region . 3)
           (capture-failed . 4)
           (output-failed . 4)
           (platform-failed . 4)
           (internal . 4)
           (unsupported . 5)))

  (define (emit j)
    (write-json j)
    (newline))

  ;; Usage problems also answer with one JSON object so an agent never has
  ;; to parse the help text; the help itself goes to stderr.
  (define (fail-usage message [code 'invalid-argument])
    (eprintf "iris: ~a\n\n~a" message (usage-text))
    (emit (hasheq 'ok #f
                  'code (symbol->string code)
                  'error message
                  'details (hasheq 'usage "run `iris help` or see docs/OPERATIONS.md")))
    (exit 2))

  (define (usage-text)
    (string-append
     (format "Iris ~a — screen capture with exact geometry\n" iris-version)
     "\n"
     "Usage:\n"
     "  iris monitors                  list displays (bounds in physical pixels)\n"
     "  iris windows [--title S]       list top-level windows, optionally filtered\n"
     "  iris capture [target] [--out FILE] [--shapes JSON|@FILE]\n"
     "      target: --window ID | --title S | --monitor ID | --region X,Y,W,H\n"
     "      no target captures the whole desktop; --shapes draws onto the result\n"
     "  iris annotate --path FILE --shapes JSON|@FILE [--out FILE]\n"
     "  iris color --at X,Y               one pixel as #RRGGBB\n"
     "  iris operations [--schema]     list operations; --schema adds input schemas\n"
     "  iris version\n"))

  (define (adapter-or-fail)
    (with-handlers ([exn:fail:iris? fail-op])
      (with-handlers ([exn:fail?
                       (lambda (e)
                         (fail-op (exn:fail:iris (exn-message e)
                                                  (current-continuation-marks)
                                                  'platform-failed
                                                  'null)))])
        (current-adapter))))

  (define (fail-op e)
    (emit (hasheq 'ok #f
                  'code (symbol->string (iris-error-code e))
                  'error (iris-error-message e)
                  'details (iris-error-details e)))
    (exit (hash-ref exit-codes (iris-error-code e) 4)))

  (define (run name input)
    ;; Unexpected engine errors still leave a JSON object on stdout so an
    ;; agent never has to parse a Racket stack trace.
    (with-handlers ([exn:fail:iris? fail-op]
                    [exn:fail?
                     (lambda (e)
                       (fail-op (exn:fail:iris (exn-message e)
                                               (current-continuation-marks)
                                               'internal 'null)))])
      (define adp (adapter-or-fail))
      (emit (hash-set (run-op adp name input) 'ok #true))))

  (define (parse-region s)
    (define parts (string-split s ","))
    (define nums (map (lambda (p) (string->number (string-trim p))) parts))
    (unless (and (= 4 (length nums)) (andmap exact-integer? nums))
      (fail-usage (format "--region expects X,Y,W,H in physical pixels, got ~s" s)))
    (hasheq 'x (list-ref nums 0) 'y (list-ref nums 1)
            'width (list-ref nums 2) 'height (list-ref nums 3)))

  (define (parse-point s)
    (define parts (string-split s ","))
    (define nums (map (lambda (p) (string->number (string-trim p))) parts))
    (unless (and (= 2 (length nums)) (andmap exact-integer? nums))
      (fail-usage (format "--at expects X,Y in physical pixels, got ~s" s)))
    (list->vector nums))

  ;; --shapes takes a JSON array, or @FILE holding one.
  (define (parse-shapes s)
    (define text
      (if (string-prefix? s "@")
          (with-handlers ([exn:fail? (lambda (e)
                                       (fail-usage (format "cannot read ~a: ~a" s (exn-message e))))])
            (file->string (substring s 1)))
          s))
    (with-handlers ([exn:fail? (lambda (e)
                                 (fail-usage (format "--shapes is not JSON: ~a" (exn-message e))))])
      (define j (read-json (open-input-string text)))
      (unless (list? j) (fail-usage "--shapes must be a JSON array of shape objects"))
      j))

  (define argv (vector->list (current-command-line-arguments)))
  (when (zero? (length argv))
    (fail-usage "missing command"))

  (define command (list-ref argv 0))
  (define rest (list-tail argv 1))

  (define (collect-options allowed)
    ;; allowed: list of (flag key). Returns (hasheq key value ...) and
    ;; rejects anything else.
    (define out (make-hasheq))
    (let loop ([args rest])
      (cond
        [(null? args) out]
        [(assoc (car args) allowed)
         (define entry (assoc (car args) allowed))
         (unless (and (pair? (cdr args)) (not (string-prefix? (cadr args) "--")))
           (fail-usage (format "~a needs a value" (car args))))
         (hash-set! out (cadr entry) (cadr args))
         (loop (cddr args))]
        [else (fail-usage (format "unknown option ~s for ~a" (car args) command))])))

  (define targets
    '(("--window" window number) ("--title" title string) ("--monitor" monitor monitor) ("--region" region rect)))

  (define (coerce kind v)
    (case kind
      [(number) (define n (string->number v))
       (unless (exact-integer? n) (fail-usage (format "--window expects an integer id, got ~s" v)))
       n]
      [(string) v]
      ;; A digits-only --monitor value is an index into the monitors list;
      ;; anything else is a monitor id such as \\.\DISPLAY2.
      [(monitor) (if (regexp-match? #px"^\\d+$" v) (string->number v) v)]
      [(rect) (parse-region v)]
      [(shapes) (parse-shapes v)]
      [(point) (parse-point v)]))

  (case (string->symbol command)
    [(monitors)
      (unless (null? rest) (fail-usage "monitors takes no options"))
      (run 'monitors (hasheq))]
    [(windows)
      (define opts (collect-options '(("--title" title string))))
      (run 'windows opts)]
    [(capture)
      (define opts (collect-options (append targets
                                           (list (list "--out" 'out 'string)
                                                 (list "--shapes" 'shapes 'shapes)))))
      (define given (for/list ([t (in-list targets)] #:when (hash-has-key? opts (cadr t))) (car t)))
      (when (> (length given) 1)
        (fail-usage (format "choose one target, not ~a" (string-join given " and "))))
      (for ([t (in-list targets)]
            #:when (hash-has-key? opts (cadr t)))
        (hash-set! opts (cadr t) (coerce (caddr t) (hash-ref opts (cadr t)))))
      (when (hash-has-key? opts 'shapes)
        (hash-set! opts 'shapes (parse-shapes (hash-ref opts 'shapes))))
      (run 'capture opts)]
    [(annotate)
      (define opts (collect-options '(("--path" path string)
                                     ("--shapes" shapes shapes)
                                     ("--out" out string))))
      (unless (hash-has-key? opts 'path) (fail-usage "annotate needs --path FILE"))
      (unless (hash-has-key? opts 'shapes) (fail-usage "annotate needs --shapes JSON"))
      (hash-set! opts 'shapes (parse-shapes (hash-ref opts 'shapes)))
      (run 'annotate opts)]
    [(color)
      (define opts (collect-options '(("--at" at point))))
      (unless (hash-has-key? opts 'at) (fail-usage "color needs --at X,Y"))
      (define p (parse-point (hash-ref opts 'at)))
      (run 'color (hasheq 'x (vector-ref p 0) 'y (vector-ref p 1)))]
    [(operations)
      (unless (or (null? rest) (equal? rest '("--schema")))
        (fail-usage "operations takes no options except --schema"))
     ;; The table is static; listing it never touches the platform backend.
     (define with-schema? (member "--schema" rest))
     (define rows
       (for/list ([o (in-list (operations #f))])
         (define row
           (hasheq 'name (symbol->string (op-name o))
                   'summary (op-summary o)
                   'permission (symbol->string (op-permission o))))
         (if with-schema? (hash-set row 'input (op-input-schema o)) row)))
     (emit (hasheq 'ok #true
                   'platform (symbol->string (system-type 'os))
                   'operations rows))]
    [(version)
      (emit (hasheq 'ok #true 'version iris-version 'platform (symbol->string (system-type 'os))))]
    [(help --help -h) (display (usage-text))]
    [else (fail-usage (format "unknown command ~s" command) 'unknown-operation)]))
