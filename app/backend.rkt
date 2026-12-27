#lang racket/base

;; Iris desktop host backend. The host owns the gesture (hotkey, drag,
;; toolbar); this backend only turns a confirmed rectangle into a PNG
;; through the same operation table the CLI and MCP use. Coordinates are
;; physical pixels on the virtual desktop, exactly as `iris_capture` takes
;; them.

(require json
         rivet/backend
         (file "../racket/iris/platform.rkt")
         (file "../racket/iris/ops.rkt")
         (file "../racket/iris/platform/current.rkt")
         (file "../racket/iris/update.rkt")
         (file "../racket/iris/version.rkt"))

(provide start
         run-capture   ; also called directly by the smoke test
         read-color)

;; Update check result. `status` is one of up-to-date | available |
;; unavailable | failed: the host must word "no update" and "cannot verify
;; right now" differently. Optional slots travel as void on the wire.
(define-record UpdateCheck ([status : String]
                           [error : (Optional String)]
                           [currentVersion : String]
                           [availableVersion : (Optional String)]
                           [build : (Optional Int64)]
                           [publishedAt : (Optional String)]
                           [installer : (Optional String)]
                           [sizeBytes : (Optional Int64)]))

;; Polled by the host while a download runs.
;; phase: idle | checking | downloading | downloaded | error.
(define-record UpdateState ([phase : String]
                           [percent : Int64]
                           [message : (Optional String)]
                           [downloadedPath : (Optional String)]
                           [availableVersion : (Optional String)]))

;; What the host gets back. `error` is empty on success; otherwise it is the
;; Iris error code (`invalid-region`, `capture-failed`, ...) so the host can
;; show the same wording as the CLI. `scale-percent` is 150 for a 150 %
;; monitor (RVT1 has no float type).
(define-record CaptureResult ([ok : Bool]
                              [path : String]
                              [x : Int64]
                              [y : Int64]
                              [width : Int64]
                              [height : Int64]
                              [monitor : String]
                              [scale-percent : Int64]
                              [method : String]
                              [error : String]))

;; One pixel read for the color picker. `hex` is "#RRGGBB".
(define-record ColorResult ([ok : Bool]
                            [hex : String]
                            [x : Int64]
                            [y : Int64]
                            [error : String]))

;; `shapes` is the JSON array the engine's `capture` operation documents
;; (RVT1 carries no nested arrays), in image-local physical pixels; "" for
;; none. The shapes are drawn before the PNG is written, so the host never
;; edits pixels itself.
(define-rpc (capture-region [x Int64] [y Int64]
                            [width Int64] [height Int64]
                            [out String] [shapes String] : CaptureResult)
  (run-capture x y width height out shapes))

(define-rpc (color-at [x Int64] [y Int64] : ColorResult)
  (read-color x y))

;; A point outside every display or a platform failure comes back as the
;; same error-code result a capture failure uses.
(define (read-color x y)
  (with-handlers ([exn:fail:iris?
                   (lambda (e) (ColorResult #f "" x y (symbol->string (iris-error-code e))))]
                  [exn:fail?
                   (lambda (e) (ColorResult #f "" x y (format "platform-failed: ~a" (exn-message e))))])
    (define r (run-op (current-adapter) 'color (hasheq 'x x 'y y)))
    (ColorResult #t (hash-ref r 'hex) x y "")))

(define (failure code)
  (CaptureResult #f "" 0 0 0 0 "" 0 "" code))

(define (parse-shapes-json text)
  (cond
    [(string=? text "") '()]
    [else
     (define j (with-handlers ([exn:fail?
                                (lambda (e)
                                  (raise-iris 'invalid-argument
                                              (format "shapes is not JSON: ~a" (exn-message e))))])
                 (read-json (open-input-string text))))
     (unless (list? j) (raise-iris 'invalid-argument "shapes must be a JSON array"))
     j]))

;; ---------- update (engine routes; the host's button/banner follows the
;; ---------- design prototype) --------------------------------------------

(define (optional-string v) (if (and v (string? v)) v (void)))

(define-rpc (update-check : UpdateCheck)
  (define r (update-check-result iris-version))
  (define c (current-candidate))
  (define artifact (and c (hash-ref c 'artifact)))
  (define reason
    (and (memq (car r) '(failed unavailable)) (cadr r)))
  (UpdateCheck (symbol->string (car r))
               (optional-string reason)
               iris-version
               (optional-string (hash-ref (update-state-snapshot) 'availableVersion #f))
               (if c (hash-ref c 'build) (void))
               (optional-string (and c (hash-ref c 'publishedAt #f)))
               (optional-string
                (and artifact (symbol->string (hash-ref artifact 'installer))))
               (if artifact (hash-ref artifact 'size) (void))))

(define-rpc (update-download : Void)
  ;; A pre-spawn refusal (no candidate, already running) is reported the
  ;; same way as a worker failure: through the state, never as an RPC error.
  (with-handlers ([exn:fail? (lambda (e) (set-update-error! (exn-message e)))])
    (start-download!)))

(define-rpc (update-state : UpdateState)
  (define s (update-state-snapshot))
  (UpdateState (hash-ref s 'phase)
               (hash-ref s 'percent)
               (optional-string (hash-ref s 'message #f))
               (optional-string (hash-ref s 'downloadedPath #f))
               (optional-string (hash-ref s 'availableVersion #f))))

;; A failed capture must never escape as a raw exception: the host shows
;; the code, so everything is folded into a result.
(define (run-capture x y width height out shapes)
  (define input (hasheq 'region (hasheq 'x x 'y y 'width width 'height height)))
  (define input*
    (hash-set (if (string=? out "") input (hash-set input 'out out))
              'shapes (parse-shapes-json shapes)))
  (with-handlers ([exn:fail:iris?
                   (lambda (e) (failure (symbol->string (iris-error-code e))))]
                  [exn:fail?
                   (lambda (e) (failure (format "capture-failed: ~a" (exn-message e))))])
    (define r (run-op (current-adapter) 'capture input*))
    (define scale (or (hash-ref r 'scale #f) 1.0))
    (CaptureResult #t
                  (hash-ref r 'path)
                  (hash-ref (hash-ref r 'bounds) 'x)
                  (hash-ref (hash-ref r 'bounds) 'y)
                  (hash-ref (hash-ref r 'bounds) 'width)
                  (hash-ref (hash-ref r 'bounds) 'height)
                  (if (hash? (hash-ref r 'monitor)) (hash-ref (hash-ref r 'monitor) 'id) "")
                  (inexact->exact (round (* 100 scale)))
                  (hash-ref r 'method)
                  "")))

(define (start in-fd out-fd)
  (serve-fds in-fd out-fd))
