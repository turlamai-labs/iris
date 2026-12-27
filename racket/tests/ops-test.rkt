#lang racket/base
;; The operation table against a fake adapter: two monitors (one at
;; negative coordinates, different scales), two windows, and a capture
;; that paints a solid colour. Proves the CLI/MCP contract without a
;; desktop session. Real-desktop behaviour is covered by scripts/mcp-smoke.rkt
;; and the IRIS_DESKTOP_TESTS CI leg.
(require rackunit
         json
         racket/class
         racket/draw
         racket/file
         racket/path
         racket/string
         (file "../iris/ops.rkt")
         (file "../iris/platform.rkt")
         (file "../iris/png.rkt")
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
           (lambda (w) (values (fake-capture (window-info-rect w)) 'print-window))
           "Microsoft YaHei UI"))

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
(define ignored
  (run 'capture (hasheq 'title "editor")))
(check-equal? (car captured) (rect 100 100 800 600))

(set! captured '())
(define in-dir (run 'capture (hasheq 'monitor 1 'out (path->string tmp))))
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
(define desktop
  (run 'capture (hasheq)))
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
           (lambda (w) (values (fake-capture (window-info-rect w)) 'print-window))
           "Microsoft YaHei UI"))
(check-equal? (code-of (lambda () (run-op exploding 'monitors (hasheq)))) "platform-failed")

;; ---- shapes ride along with a capture ---------------------------------------------

;; The fake adapter paints every pixel (B=1 G=2 R=3); a 4 px red rectangle
;; border drawn on top must show at the border and nowhere inside.
(set! captured '())
(define shapes (list (hasheq 'type "rect" 'x 0 'y 0 'width 40 'height 30 'color "#FF0000" 'stroke 2)))
(define annotated
  (run 'capture (hasheq 'region (hasheq 'x 0 'y 0 'width 40 'height 30)
                        'out (path->string (tmp-path "s.png"))
                        'shapes shapes)))
(check-equal? (hash-ref annotated 'shapes) 1)
(define bmp (make-bitmap 40 30 #f))
(send bmp load-file (path->string (tmp-path "s.png")) 'png)
(define argb (make-bytes (* 4 40 30)))
(send bmp get-argb-pixels 0 0 40 30 argb)
(define (at x y) (bytes->list (subbytes argb (* 4 (+ (* y 40) x)) (+ 4 (* 4 (+ (* y 40) x))))))
(check-equal? (at 0 0) '(255 255 0 0))
(check-equal? (at 39 29) '(255 255 0 0))
(check-equal? (at 20 15) '(255 3 2 1))

;; Bad shapes are rejected before anything is captured.
(set! captured '())
(check-equal? (code-of (lambda () (run 'capture (hasheq 'shapes "nope")))) "invalid-argument")
(check-equal? (code-of (lambda () (run 'capture (hasheq 'shapes (list (hasheq 'type "blob" 'x 0 'y 0))))))
              "invalid-argument")
(check-equal? (code-of (lambda ()
                         (run 'capture (hasheq 'shapes (list (hasheq 'type "rect" 'x 0 'y 0 'width 4 'height 4
                                                                    'color "red"))))))
              "invalid-argument")
(check-equal? captured '())

;; ---- annotate: an existing PNG in, a new PNG out -----------------------------------

(define plain (path->string (tmp-path "plain.png")))
(write-png! (fake-capture (rect 0 0 40 30)) plain)
(define ann (run 'annotate (hasheq 'path plain
                                   'shapes (list (hasheq 'type "arrow" 'x 2 'y 2 'x2 38 'y2 28 'stroke 2)
                                                 (hasheq 'type "text" 'x 3 'y 3 'text "注意" 'size 12)
                                                 (hasheq 'type "mosaic" 'x 20 'y 20 'width 16 'height 8 'block 4)))))
(check-equal? (hash-ref ann 'shapes) 3)
(check-true (file-exists? (hash-ref ann 'path)))
(check-true (string-suffix? (hash-ref ann 'path) "plain-annotated.png"))
(check-false (equal? (file->bytes plain) (file->bytes (hash-ref ann 'path))))
(check-equal? (code-of (lambda () (run 'annotate (hasheq 'path "no-such.png" 'shapes '())))) "target-not-found")
(check-equal? (code-of (lambda () (run 'annotate (hasheq 'path (path->string tmp) 'shapes '()))))
              "invalid-argument")
(check-equal? (code-of (lambda () (run 'annotate (hasheq 'path plain)))) "invalid-argument")

;; Every freehand and marker kind renders, and `measures` reads back the
;; geometry without looking at the picture. Strokes and markers go to
;; separate files so the pixel probes below do not land on a later shape.
(define (annotate-to name shapes)
  (run 'annotate (hasheq 'path plain 'shapes shapes 'out (path->string (tmp-path name)))))
(define strokes
  (annotate-to "strokes.png"
               (list (hasheq 'type "line" 'x 1 'y 1 'x2 38 'y2 1 'stroke 2)
                     (hasheq 'type "pencil" 'x 0 'y 0 'points '((5 10) (10 13) (15 10)))
                     (hasheq 'type "highlighter" 'x 0 'y 0 'points '((4 24) (36 24)) 'color "#FFB020"))))
(define markers
  (annotate-to "markers.png"
               (list (hasheq 'type "measure" 'x 0 'y 0 'x2 30 'y2 40 'stroke 1)
                     (hasheq 'type "number" 'x 10 'y 25)
                     (hasheq 'type "number" 'x 30 'y 25 'n 7))))
(check-equal? (hash-ref strokes 'shapes) 3)
(check-equal? (hash-ref markers 'shapes) 3)
(check-equal? (hash-ref markers 'measures)
              (list (hasheq 'x 0 'y 0 'x2 30 'y2 40 'dx 30 'dy 40 'length 50)))
(check-equal? (hash-ref strokes 'measures) '())
;; The default output name is <path>-annotated.png; `out` picks another.
(check-true (string-suffix? (hash-ref markers 'path) "markers.png"))
(define (bmp-at path x y)
  (define bm (make-bitmap 1 1 #f))
  (send bm load-file path 'png)
  (define buf (make-bytes 4))
  (send bm get-argb-pixels x y 1 1 buf)
  (bytes->list buf))
;; Line at (20, 1) and pencil at (10, 13) are red; the highlighter at
;; (20, 24) is a blend of the backdrop and yellow, not pure yellow; the
;; unlabelled marker at (10, 25) is a red disc.
(check-equal? (bmp-at (hash-ref strokes 'path) 20 1) '(255 240 67 58))
(check-equal? (bmp-at (hash-ref strokes 'path) 10 13) '(255 240 67 58))
(define hl (bmp-at (hash-ref strokes 'path) 20 24))
(check-false (equal? hl '(255 255 176 32)))
(check-true (> (list-ref hl 1) (list-ref hl 2)))
(check-equal? (bmp-at (hash-ref markers 'path) 19 25) '(255 240 67 58))

;; Freehand and endpoint shapes are validated before anything is drawn.
(for ([bad (list (hasheq 'type "pencil" 'x 0 'y 0 'points '((5 5)))
                 (hasheq 'type "pencil" 'x 0 'y 0 'points '((5 5) "x"))
                 (hasheq 'type "highlighter" 'x 0 'y 0)
                 (hasheq 'type "measure" 'x 0 'y 0 'x2 10)
                 (hasheq 'type "number" 'x 0 'y 0 'n 0))])
  (check-equal? (code-of (lambda () (run 'annotate (hasheq 'path plain 'shapes (list bad)))))
                "invalid-argument"))

;; ---- color: one pixel of the fake desktop ---------------------------------------

(set! captured '())
(define c
  (run 'color (hasheq 'x 10 'y 20)))
(check-equal? (car captured) (rect 10 20 1 1))
(check-equal? (hash-ref c 'hex) "#030201")
(check-equal? (hash-ref c 'rgb) '(3 2 1))
(check-equal? (hash-ref (hash-ref c 'monitor) 'id) "DISPLAY1")
(check-equal? (code-of (lambda () (run 'color (hasheq 'x 99999 'y 0)))) "invalid-region")
(check-equal? (code-of (lambda () (run 'color (hasheq 'x 1.5 'y 0)))) "invalid-argument")

;; Every operation is documented with a schema and a permission, and the
;; schema must survive the MCP server's write-json (symbols are not JSON).
(for ([o (in-list (operations adp))])
  (check-true (hash? (op-input-schema o)))
  (check-not-false (member (op-permission o) '(observe capture edit)))
  (define out (open-output-string))
  (write-json (op-input-schema o) out)
  (check-true (string? (get-output-string out))))
