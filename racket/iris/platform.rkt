#lang racket/base

;; The platform-neutral contract every capture adapter fulfils, plus the
;; image type the Core writes to disk. The Core (ops.rkt) only talks to
;; these structs, never to a platform API; the Windows and macOS adapters
;; each implement them with their own system frameworks.

(provide (struct-out monitor)
         (struct-out window-info)
         (struct-out image)
         (struct-out adapter)
         (struct-out exn:fail:iris)
         exn:fail:iris?
         raise-iris
         iris-error-code
         iris-error-message
         iris-error-details)

(require "geometry.rkt")

;; One physical display. `scale` is the monitor's DPI scale (1.5 means
;; 150 %): logical points times scale equal physical pixels.
(struct monitor (id name rect work-rect scale primary?) #:transparent)

;; One capturable top-level window. `id` is opaque to callers; it is only
;; meaningful to the adapter that produced it. `app` is the owning
;; process's executable name for display.
(struct window-info (id title pid app rect minimized?) #:transparent)

;; Captured pixels: width × height, 32 bits per pixel, rows top to bottom,
;; byte order B G R A. The alpha byte is not meaningful (screen captures
;; carry none) and is written as fully opaque.
(struct image (width height pixels) #:transparent)

;; Everything a platform must provide. All procedures take and return the
;; structs above; coordinates are physical pixels on the virtual desktop.
;;   list-monitors : -> (listof monitor?)
;;   list-windows  : -> (listof window?)
;;   capture-rect  : rect? -> image?
;;   capture-window: window-info? -> (values image? symbol?)   ; method
;; `font-face` names a system font with CJK coverage; text shapes are
;; rendered in it (annotate.rkt). Every procedure may raise
;; exn:fail:iris with a code from the table below; platform errors are
;; wrapped there, not leaked as raw FFI errors.
(struct adapter (id list-monitors list-windows capture-rect capture-window font-face)
  #:transparent)

;; Structured failure: `code` is a stable machine-readable string that the
;; CLI maps to an exit code and the MCP server reports verbatim; `details`
;; is a JSON value carrying machine-readable context such as candidate
;; windows when a title matches several.
(struct exn:fail:iris exn:fail (code details) #:transparent
  #:extra-constructor-name make-exn:fail:iris)

(define (raise-iris code message [details 'null])
  (raise (exn:fail:iris message (current-continuation-marks) code details)))

(define (iris-error-code e) (exn:fail:iris-code e))
(define (iris-error-message e) (exn-message e))
(define (iris-error-details e) (exn:fail:iris-details e))
