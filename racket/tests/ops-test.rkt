#lang racket/base
;; The operation table against a fake adapter: two monitors (one at
;; negative coordinates, different scales), two windows, and a capture
;; that paints a solid colour. Proves the CLI/MCP contract without a
;; desktop session. Real-desktop behaviour is covered by scripts/mcp-smoke.rkt
;; and the IRIS_DESKTOP_TESTS CI leg.
(require rackunit
         json
         racket/file
         racket/path
         (file "../iris/ops.rkt")
         (file "../iris/platform.rkt")
         (file "../iris/geometry.rkt"))

(define primary (monitor "DISPLAY1" "DISPLAY1" (rect 0 0 1920 1200) (rect 0 0 1920 1128) 1.5 #t))
(define left (monitor "DISPLAY2" "DISPLAY2" (rect -2560 -200 2560 1440) (rect -2560 -200 2560 1440) 1.0 #f))
(define monitors (list primary left))

(define editor (window-info 101 "notes.md - Editor" 7 "editor.exe" (rect 100 100 800 600) #f))
(define terminal (window-info 202 "Terminal — bash" 8 "terminal.exe" (rect -2500 0 1200 800) #t))
(define windows (list editor terminal))

(define captured '())   ; reversed list of (cons rect colour)

;; Paints a solid colour so a test can tell which target was captured.
(define (fake-capture r)
  (set! captured (cons r captured))
  (define w (rect-width r))
  (define h (rect-height r))
  (define px (make-bytes (* 4 w h)))
  (for ([i (in-range 0 (bytes-length px) 4)])
    (bytes-set! px i 1) (bytes-set! px (+ i 1) 2) (bytes-set! px (+ i 2) 3) (bytes-set! px (+ i 3) 4))
  (image w h px))

(define adp
  (adapter 'fake
           (lambda () monitors)
           (lambda () windows)
           fake-capture
           (lambda (w) (values (fake-capture (window-info-rect w)) 'print-window))))

(define tmp (make-temporary-file "iris-test-~a"))
(delete-file tmp)
(make-directory tmp)
(define (tmp-path name) (build-path tmp name))

(define (run name input) (run-op adp name input))

;; ---- monitors and windows ----------------------------------------------------

(define listed (hash-ref (run 'monitors (hasheq)) 'monitors))
(check-equal? (length listed) 2)
(check-equal? (hash-ref (car listed) 'scale) 1.5)

(define all-windows (hash-ref (run 'windows (hasheq)) 'windows))
(check-equal? (length all-windows) 2)
(check-equal? (hash-ref (car all-windows) 'app) "editor.exe")
(check-true (hash-ref (cadr all-windows) 'minimized))
;; Substring match is case-insensitive.
(define hits (hash-ref (run 'windows (hasheq 'title "TERMINAL")) 'windows))
(check-equal? (map (lambda (w) (hash-ref w 'id)) hits) '(202))

;; ---- capture: targets resolve to the right rectangle ---------------------------

(set! captured '())
(define r1 (run 'capture (hasheq 'window 101 'out (path->string (tmp-path "a.png")))))
(check-equal? (car captured) (rect 100 100 800 600))
(check-equal? (hash-ref r1 'method) "print-window")
(check-equal? (hash-ref r1 'width) 800)
(check-true (file-exists? (tmp-path "a.png")))
(check-equal? (subbytes (file->bytes (tmp-path "a.png")) 0 8) #"\211PNG\r\n\032\n")

(set! captured '())
(run 'capture (hasheq 'title "editor"))
(check-equal? (car captured) (rect 100 100 800 600))

(set! captured '())
(run 'capture (hasheq 'monitor 1 'out (path->string tmp)))
(check-equal? (car captured) (rect -2560 -200 2560 1440))
;; A directory for `out` yields a generated, timestamped file name.
(check-true (regexp-match? #px"capture-\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}-\\d{2}-\\d{3}\\.png$"
                     (hash-ref (run 'capture (hasheq 'monitor "DISPLAY2" 'out (path->string tmp))) 'path)))

(set! captured '())
(define region (run 'capture (hasheq 'region (hasheq 'x 10 'y 10 'width 50 'height 40))))
(check-equal? (car captured) (rect 10 10 50 40))
(check-equal? (hash-ref (hash-ref region 'source) 'kind) "region")
(check-false (hash-ref (hash-ref region 'source) 'clipped))

(set! captured '())
;; A region hanging off the desktop is clipped to it and says so.
(define clipped (run 'capture (hasheq 'region (hasheq 'x 1900 'y 0 'width 100 'height 10))))
(check-equal? (car captured) (rect 1900 0 20 10))
(check-true (hash-ref (hash-ref clipped 'source) 'clipped))

;; The default target is the whole desktop: the union of every monitor.
(set! captured '())
(define desktop (run 'capture (hasheq)))
(check-equal? (car captured) (rect -2560 -200 4480 1440))
(check-equal? (hash-ref (hash-ref desktop 'source) 'kind) "desktop")
;; The monitor is the one containing the rectangle's top-left corner.
(check-equal? (hash-ref (hash-ref desktop 'monitor) 'id) "DISPLAY2")
(check-equal? (hash-ref desktop 'scale) 1.0)

;; ---- capture: failures are structured, never raw exceptions ------------------

(define (code-of thunk)
  (define e (catch-exn thunk))
  (and e (symbol->string (iris-error-code e))))

(define (catch-exn thunk)
  (with-handlers ([exn:fail:iris? values]) (thunk) #f))

(check-equal? (code-of (lambda () (run 'capture (hasheq 'title "nope")))) "target-not-found")
(check-equal? (code-of (lambda () (run 'capture (hasheq 'window 999)))) "target-not-found")
(check-equal? (code-of (lambda () (run 'capture (hasheq 'monitor 5)))) "target-not-found")

;; Two windows share the letter "e": the error lists them so the agent can pick an id.
(define ambiguous (catch-exn (lambda () (run 'capture (hasheq 'title "e")))))
(check-equal? (symbol->string (iris-error-code ambiguous)) "ambiguous-target")
(check-equal? (length (hash-ref (iris-error-details ambiguous) 'candidates)) 2)

(check-equal? (code-of (lambda () (run 'capture (hasheq 'window 101 'title "x")))) "invalid-argument")
(check-equal? (code-of (lambda () (run 'capture (hasheq 'region (hasheq 'x 0 'y 0 'width 0 'height 5)))))
              "invalid-region")
(check-equal? (code-of (lambda () (run 'capture (hasheq 'region (hasheq 'x 99999 'y 0 'width 5 'height 5)))))
              "invalid-region")
(check-equal? (code-of (lambda () (run 'capture (hasheq 'title "   ")))) "invalid-argument")
(check-equal? (code-of (lambda () (run 'bogus (hasheq)))) "unknown-operation")
(check-equal? (code-of (lambda () (run 'monitors '()))) "invalid-argument")

;; Platform failures surface with a stable code instead of the raw error.
(define exploding
  (adapter 'exploding
           (lambda () (error 'boom "device lost"))
           (lambda () '())
           fake-capture
           (lambda (w) (values (fake-capture (window-info-rect w)) 'print-window))))
(check-equal? (code-of (lambda () (run-op exploding 'monitors (hasheq)))) "platform-failed")

;; Every operation is documented with a schema and a permission.
(for ([o (in-list (operations adp))])
  (check-true (hash? (op-input-schema o)))
  (check-not-false (member (op-permission o) '(observe capture))))
