#lang racket/base

;; Data locations for the desktop host and the updater. Resolution order:
;; current-data-dir (tests and tools inject a temp dir), then
;; $IRIS_DATA_DIR, then the per-user cache directory (Windows
;; %LOCALAPPDATA%\iris, macOS ~/Library/Caches/iris).

(require racket/file
         racket/path
         racket/string)

(provide current-data-dir
         data-dir
         ensure-data-dir!)

(define current-data-dir (make-parameter #f))

(define (data-dir)
  (or (current-data-dir)
      (let ([from-env (getenv "IRIS_DATA_DIR")])
        (if (and from-env (non-empty-string? from-env))
            (simple-form-path from-env)
            (build-path (find-system-path 'cache-dir) "iris")))))

(define (ensure-data-dir!)
  (define dir (data-dir))
  (unless (directory-exists? dir)
    (make-directory* dir))
  dir)
