#lang racket/base

;; The operation table: every use case Iris offers, written once. Each
;; row carries the name, a human summary, the JSON Schema of its input,
;; the permission it needs and the function that runs it. The CLI and the
;; MCP server are thin adapters over this table and hold no logic of their
;; own; a new use case is added here and appears in both at once.
;;
;; Coordinates in and out are physical pixels on the virtual desktop; see
;; geometry.rkt. The documented contract for agents is docs/OPERATIONS.md.

(provide (struct-out op)
         operations
         op-ref
         run-op
         default-output-path
         output-path)

(require json
         racket/date
         racket/file
         racket/format
         racket/list
         racket/path
         racket/string
         "annotate.rkt"
         "geometry.rkt"
         "platform.rkt"
         "png.rkt")

(struct op (name summary input-schema permission run) #:transparent)

(define (object-schema properties required)
  (hasheq 'type "object"
          'properties properties
          'required required
          'additionalProperties #f))

(define (str desc) (hasheq 'type "string" 'description desc))
(define (int desc) (hasheq 'type "integer" 'description desc))

;; ---- helpers ----------------------------------------------------------------

(define (guard-platform thunk)
  (with-handlers ([exn:fail:iris? raise]
                  [exn:fail?
                   (lambda (e)
                     (raise-iris 'platform-failed (exn-message e)))])
    (thunk)))

(define (string-contains-ci haystack needle)
  (string-contains? (string-downcase haystack) (string-downcase needle)))

(define (monitor->jsexpr m)
  (hasheq 'id (monitor-id m)
          'name (monitor-name m)
          'bounds (rect->jsexpr (monitor-rect m))
          'workArea (rect->jsexpr (monitor-work-rect m))
          'scale (monitor-scale m)
          'primary (monitor-primary? m)))

(define (window->jsexpr w)
  (hasheq 'id (window-info-id w)
          'title (window-info-title w)
          'pid (window-info-pid w)
          'app (or (window-info-app w) 'null)
          'bounds (rect->jsexpr (window-info-rect w))
          'minimized (window-info-minimized? w)))

(define (desktop-rect monitors)
  (or (rect-union (map monitor-rect monitors))
      (raise-iris 'platform-failed "no monitors found")))

(define (monitor-at monitors x y)
  (or (for/first ([m (in-list monitors)]
                  #:when (rect-contains-point? (monitor-rect m) x y))
        m)
      (and (pair? monitors) (car monitors))))

(define (only-one-of! input selectors)
  (define present
    (for/list ([k (in-list selectors)]
               #:when (hash-has-key? input k))
      k))
  (unless (<= (length present) 1)
    (raise-iris 'invalid-argument
                (format "choose only one target: ~a" (string-join (map symbol->string present) ", "))
                (hasheq 'given present))))

(define (require-string input key)
  (define v (hash-ref input key #f))
  (unless (and (string? v) (not (string=? "" (string-trim v))))
    (raise-iris 'invalid-argument (format "~a must be a non-empty string" key)))
  v)

;; ---- output path -------------------------------------------------------------

(define (timestamp)
  (define d (current-date))
  (format "~a-~a-~a_~a-~a-~a-~a"
          (date-year d)
          (~r (date-month d) #:min-width 2 #:pad-string "0")
          (~r (date-day d) #:min-width 2 #:pad-string "0")
          (~r (date-hour d) #:min-width 2 #:pad-string "0")
          (~r (date-minute d) #:min-width 2 #:pad-string "0")
          (~r (date-second d) #:min-width 2 #:pad-string "0")
          (~r (quotient (date*-nanosecond (current-date)) 1000000) #:min-width 3 #:pad-string "0")))

(define (default-output-path)
  (build-path (find-system-path 'temp-dir) "iris" (format "capture-~a.png" (timestamp))))

;; `out` is a file path, or a directory (existing, or any path without a
;; .png suffix) in which a timestamped name is generated.
(define (output-path out)
  (cond
    [(not out) (default-output-path)]
    [(not (string? out))
     (raise-iris 'invalid-argument "out must be a file path or a directory")]
    [(or (directory-exists? out) (not (string-suffix? (string-downcase out) ".png")))
     (build-path out (format "capture-~a.png" (timestamp)))]
    [else out]))

(define (ensure-parent! path)
  (define parent (path-only (path->complete-path path)))
  (with-handlers ([exn:fail:filesystem?
                   (lambda (e)
                     (raise-iris 'output-failed (format "cannot create output directory: ~a" (exn-message e))))])
    (make-directory* parent))
  (when (directory-exists? path)
    (raise-iris 'output-failed (format "output path is a directory: ~a" path))))

;; ---- operations ----------------------------------------------------------------

(define (op-monitors)
  (op 'monitors
      "List the displays of this machine with physical-pixel bounds, work area and scale."
      (object-schema (hasheq) '())
      'observe
      (lambda (adp _input)
        (define monitors (guard-platform (lambda () ((adapter-list-monitors adp)))))
        (hasheq 'monitors (map monitor->jsexpr monitors)))))

(define (op-windows)
  (op 'windows
      "List top-level windows with title, process and bounds. Optional `title` filters by case-insensitive substring."
      (object-schema (hasheq 'title (str "Case-insensitive substring of the window title"))
                     '())
      'observe
      (lambda (adp input)
        (define needle (hash-ref input 'title #f))
        (when (and needle (not (string? needle)))
          (raise-iris 'invalid-argument "title must be a string"))
        (define all (guard-platform (adapter-list-windows adp)))
        (define hits (if needle
                         (filter (lambda (w) (string-contains-ci (window-info-title w) needle)) all)
                         all))
        (hasheq 'windows (map window->jsexpr hits)))))

(define (resolve-monitor monitors spec)
  (cond
    [(exact-integer? spec)
     (unless (and (>= spec 0) (< spec (length monitors)))
       (raise-iris 'target-not-found (format "monitor index ~a is out of range" spec)))
     (list-ref monitors spec)]
    [(string? spec)
     (or (for/first ([m (in-list monitors)] #:when (equal? (monitor-id m) spec)) m)
         (raise-iris 'target-not-found (format "no monitor with id ~s" spec)
                     (hasheq 'monitors (map monitor-id monitors))))]
    [else (raise-iris 'invalid-argument "monitor must be an id string or an index")]))

(define (resolve-window windows input)
  (cond
    [(hash-has-key? input 'window)
     (define id (hash-ref input 'window))
     (unless (exact-integer? id)
       (raise-iris 'invalid-argument "window must be an integer id"))
     (or (for/first ([w (in-list windows)] #:when (= (window-info-id w) id)) w)
         (raise-iris 'target-not-found (format "no window with id ~a" id)))]
    [else
     (define needle (require-string input 'title))
     (define hits (filter (lambda (w) (string-contains-ci (window-info-title w) needle)) windows))
     (cond
       [(null? hits)
        (raise-iris 'target-not-found (format "no window whose title contains ~s" needle))]
       [(null? (cdr hits)) (car hits)]
       [else
        (raise-iris 'ambiguous-target
                    (format "~a windows match ~s; pass the window id" (length hits) needle)
                    (hasheq 'candidates (map window->jsexpr hits)))])]))

(define (capture-plan adp input)
  ;; -> values rect source-jsexpr thunk(method)
  (only-one-of! input '(window title monitor region))
  (cond
    [(or (hash-has-key? input 'window) (hash-has-key? input 'title))
     (define windows (guard-platform (adapter-list-windows adp)))
     (define w (resolve-window windows input))
     (values (window-info-rect w)
             (hasheq 'kind "window"
                     'window (window->jsexpr w))
             (lambda () ((adapter-capture-window adp) w)))]
    [else
     (define monitors (guard-platform (adapter-list-monitors adp)))
     (define desktop (desktop-rect monitors))
     (define requested
       (cond
         [(hash-has-key? input 'monitor)
          (monitor-rect (resolve-monitor monitors (hash-ref input 'monitor)))]
         [(hash-has-key? input 'region)
          (jsexpr->rect (hash-ref input 'region))]
         [else desktop]))
     (define actual (or (rect-intersect requested desktop)
                        (raise-iris 'invalid-region
                                    "the requested region lies outside every display"
                                    (hasheq 'desktop (rect->jsexpr desktop)))))
     (define clipped (not (equal? actual requested)))
     (define kind (cond [(hash-has-key? input 'monitor) "monitor"]
                        [(hash-has-key? input 'region) "region"]
                        [else "desktop"]))
     (define m (monitor-at monitors (rect-x actual) (rect-y actual)))
     (values actual
             (hasheq 'kind kind
                     'monitor (and m (monitor->jsexpr m))
                     'requested (rect->jsexpr requested)
                     'clipped clipped)
             (lambda () (values ((adapter-capture-rect adp) actual) 'screen)))]))

(define (op-capture)
  (op 'capture
      "Capture a window (by id or title), a monitor (by id or index), a region {x,y,width,height} in physical pixels, or the whole desktop, to a PNG. Returns the path and exact geometry. Optional `shapes` (rect, ellipse, arrow, line, pencil, highlighter, mosaic, text, number, measure; coordinates relative to the image) are drawn onto the result; `measures` returns the geometry of every measure shape."
      (object-schema
       (hasheq 'window (int "Window id from the windows operation")
               'title (str "Unique case-insensitive substring of a window title")
               'monitor (hasheq 'type '("string" "integer")
                                'description "Monitor id, or index into the monitors list")
               'region (hasheq 'type "object"
                               'properties (hasheq 'x (int "") 'y (int "") 'width (int "") 'height (int ""))
                               'required '("x" "y" "width" "height")
                               'description "Physical pixels on the virtual desktop")
               'out (str "PNG file path, or a directory for a generated name")
               'shapes (shapes-schema))
       '())
      'capture
      (lambda (adp input)
        (define started (current-inexact-milliseconds))
        (define out (output-path (hash-ref input 'out #f)))
        (define shapes (parse-shapes (hash-ref input 'shapes '())))
        (define-values (bounds source capture) (capture-plan adp input))
        (define-values (raw method) (guard-platform capture))
        (define img (if (null? shapes) raw (annotate-image! raw shapes (adapter-font-face adp))))
        (ensure-parent! out)
        (with-handlers ([exn:fail? (lambda (e)
                                     (raise-iris 'output-failed (exn-message e)))])
          (write-png! img out))
        (define monitors (guard-platform (adapter-list-monitors adp)))
        (define m (monitor-at monitors (rect-x bounds) (rect-y bounds)))
        (define elapsed (- (current-inexact-milliseconds) started))
        (hasheq 'path (path->string (simplify-path out))
                'width (image-width img)
                'height (image-height img)
                'bounds (rect->jsexpr bounds)
                'monitor (and m (monitor->jsexpr m))
                'scale (and m (monitor-scale m))
                'method (symbol->string method)
                'source source
                'shapes (shape-count shapes)
                'measures (measure-results shapes)
                'elapsedMs (inexact->exact (round elapsed))))))

;; The shape list shared by `capture` and `annotate`. Every shape has a
;; `type` and the fields that type uses; unknown fields are rejected so a
;; typo never draws nothing silently.
(define (shapes-schema)
  (hasheq 'type "array"
          'description "Shapes drawn in order; coordinates are physical pixels with the image's top-left corner as origin"
          'items
          (hasheq 'type "object"
                  'properties
                  (hasheq 'type (hasheq 'type "string"
                                        'enum (map symbol->string
                                                  '(rect ellipse arrow line pencil highlighter mosaic text number measure)))
                          'x (int "Left edge, or the start point of arrow, line, measure, or the top-left of text, or the centre of number")
                          'y (int "Top edge, or the start point of arrow, line, measure, or the top-left of text, or the centre of number")
                          'width (int "Width (rect, ellipse, mosaic)")
                          'height (int "Height (rect, ellipse, mosaic)")
                          'x2 (int "End x (arrow, line, measure)")
                          'y2 (int "End y (arrow, line, measure)")
                          'points (hasheq 'type "array"
                                          'description "Freehand path as [x, y] pairs, at least two (pencil, highlighter)"
                                          'items (hasheq 'type "array" 'items (int "") 'minItems 2 'maxItems 2))
                          'text (str "Text to draw (text)")
                          'n (int "Marker label; omitted means number the markers in order (number)")
                          'color (str "\"#RRGGBB\", default #F0433A")
                          'stroke (int "Line width in pixels, default 3 (highlighter 16)")
                          'size (int "Text size in pixels, default 20")
                          'block (int "Mosaic cell size in pixels, default 8"))
                  'required '("type" "x" "y")
                  'additionalProperties #f)))

(define (op-annotate)
  (op 'annotate
      "Draw shapes (rect, ellipse, arrow, line, pencil, highlighter, mosaic, text, number, measure) onto an existing PNG and write the result. Coordinates are physical pixels with the image's top-left corner as origin. `measures` returns the geometry of every measure shape."
      (object-schema
       (hasheq 'path (str "PNG file to annotate")
               'shapes (shapes-schema)
               'out (str "Output PNG path, or a directory for a generated name (default: <path>-annotated.png)"))
       '("path" "shapes"))
      'edit
      (lambda (adp input)
        (define started (current-inexact-milliseconds))
        (define in (require-string input 'path))
        (unless (hash-has-key? input 'shapes)
          (raise-iris 'invalid-argument "shapes is required (an array, possibly empty)"))
        (define shapes (parse-shapes (hash-ref input 'shapes)))
        (define out
          (if (hash-has-key? input 'out)
              (output-path (hash-ref input 'out))
              (regexp-replace #px"\\.[Pp][Nn][Gg]$" in "-annotated.png")))
        (define img (annotate-image! (read-png-image in) shapes (adapter-font-face adp)))
        (ensure-parent! out)
        (with-handlers ([exn:fail? (lambda (e)
                                     (raise-iris 'output-failed (exn-message e)))])
          (write-png! img out))
        (hasheq 'path (path->string (simplify-path out))
                'width (image-width img)
                'height (image-height img)
                'shapes (shape-count shapes)
                'measures (measure-results shapes)
                'elapsedMs (inexact->exact (round (- (current-inexact-milliseconds) started)))))))

(define (op-color)
  (op 'color
      "Read one physical pixel of the desktop at virtual-desktop coordinates and return it as #RRGGBB."
      (object-schema (hasheq 'x (int "Physical pixel column on the virtual desktop")
                             'y (int "Physical pixel row on the virtual desktop"))
                     '("x" "y"))
      'capture
      (lambda (adp input)
        (define x (hash-ref input 'x #f))
        (define y (hash-ref input 'y #f))
        (unless (and (exact-integer? x) (exact-integer? y))
          (raise-iris 'invalid-argument "x and y must be integers"))
        (define monitors (guard-platform (adapter-list-monitors adp)))
        (define desktop (desktop-rect monitors))
        (unless (rect-contains-point? desktop x y)
          (raise-iris 'invalid-region "the point lies outside every display"
                      (hasheq 'desktop (rect->jsexpr desktop))))
        (define img (guard-platform (lambda () ((adapter-capture-rect adp) (rect x y 1 1)))))
        (define px (image-pixels img))
        (define (hex2 v) (~r v #:base 16 #:min-width 2 #:pad-string "0"))
        (define m (monitor-at monitors x y))
        (hasheq 'hex (format "#~a~a~a" (hex2 (bytes-ref px 2)) (hex2 (bytes-ref px 1)) (hex2 (bytes-ref px 0)))
                'rgb (list (bytes-ref px 2) (bytes-ref px 1) (bytes-ref px 0))
                'x x
                'y y
                'monitor (and m (monitor->jsexpr m))
                'scale (and m (monitor-scale m))))))

(define (operations adp)
  (list (op-monitors) (op-windows) (op-capture) (op-annotate) (op-color)))

(define (op-ref adp name)
  (or (for/first ([o (in-list (operations adp))]
                  #:when (equal? (op-name o) (if (string? name) (string->symbol name) name)))
        o)
      (raise-iris 'unknown-operation (format "unknown operation ~a" name))))

;; Runs one operation; `input` is a JSON object (jsexpr with symbol keys).
(define (run-op adp name input)
  (unless (and (hash? input) (hash-eq? input))
    (raise-iris 'invalid-argument "input must be a JSON object"))
  ((op-run (op-ref adp name)) adp input))
