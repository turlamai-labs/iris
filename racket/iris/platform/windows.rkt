#lang racket/base

;; Windows capture adapter over the Win32 API through Racket FFI. No C
;; toolchain is needed: user32, gdi32, shcore and dwmapi are system
;; libraries. All coordinates are physical pixels on the virtual desktop
;; because the calling thread is made per-monitor DPI aware first.

(provide make-windows-adapter)

(require ffi/unsafe
         racket/format
         racket/list
         racket/string
         "../geometry.rkt"
         "../platform.rkt")

(define user32 (ffi-lib "user32"))
(define gdi32 (ffi-lib "gdi32"))
(define kernel32 (ffi-lib "kernel32"))
(define dwmapi (ffi-lib "dwmapi"))
;; Windows 8.1+; absent on Windows 7, where scale stays 1.
(define shcore
  (with-handlers ([exn:fail? (lambda (_) #f)])
    (ffi-lib "shcore")))

(define SRCCOPY+CAPTUREBLT #x00CC0020)
(define PW_RENDERFULLCONTENT 2)
(define DWMWA_EXTENDED_FRAME_BOUNDS 9)
(define DWMWA_CLOAKED 14)
(define MONITORINFOEXW-SIZE 104)   ; 40 + 32 WCHAR
(define MONITOR-PRIMARY 1)
(define PROCESS-QUERY-LIMITED-INFORMATION #x1000)
;; DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
(define PER-MONITOR-AWARE-V2 -4)

;; ---- foreign functions -----------------------------------------------------

(define (win-obj lib name type)
  (get-ffi-obj name lib type
               (lambda () (raise-iris
                           'unsupported
                           (format "~a is missing from this Windows build" name)))))

(define GetDC             (win-obj user32 'GetDC (_fun _pointer -> _pointer)))
(define ReleaseDC         (win-obj user32 'ReleaseDC (_fun _pointer _pointer -> _int)))
(define EnumDisplayMonitors
  (win-obj user32 'EnumDisplayMonitors
           (_fun _pointer _pointer (_fun _pointer _pointer _pointer _pointer -> _int)
                 _pointer -> _int)))
(define GetMonitorInfoW   (win-obj user32 'GetMonitorInfoW (_fun _pointer _pointer -> _bool)))
(define EnumWindows
  (win-obj user32 'EnumWindows
           (_fun (_fun _pointer _pointer -> _int) _pointer -> _int)))
(define IsWindowVisible  (win-obj user32 'IsWindowVisible (_fun _pointer -> _bool)))
(define IsIconic         (win-obj user32 'IsIconic (_fun _pointer -> _bool)))
(define GetWindowTextLengthW (win-obj user32 'GetWindowTextLengthW (_fun _pointer -> _int)))
(define GetWindowTextW   (win-obj user32 'GetWindowTextW (_fun _pointer _pointer _int -> _int)))
(define GetWindowThreadProcessId
  (win-obj user32 'GetWindowThreadProcessId (_fun _pointer _pointer -> _uint32)))
(define GetWindowRect    (win-obj user32 'GetWindowRect (_fun _pointer _pointer -> _bool)))
(define CreateCompatibleDC (win-obj gdi32 'CreateCompatibleDC (_fun _pointer -> _pointer)))
(define CreateCompatibleBitmap
  (win-obj gdi32 'CreateCompatibleBitmap (_fun _pointer _int _int -> _pointer)))
(define SelectObject     (win-obj gdi32 'SelectObject (_fun _pointer _pointer -> _pointer)))
(define DeleteObject     (win-obj gdi32 'DeleteObject (_fun _pointer -> _bool)))
(define DeleteDC         (win-obj gdi32 'DeleteDC (_fun _pointer -> _bool)))
(define BitBlt           (win-obj gdi32 'BitBlt
                                  (_fun _pointer _int _int _int _int _pointer _int _int _uint32
                                        -> _bool)))
(define GetDIBits        (win-obj gdi32 'GetDIBits
                                  (_fun _pointer _pointer _uint _uint _pointer _pointer _uint
                                        -> _int)))
(define PrintWindow      (win-obj user32 'PrintWindow (_fun _pointer _pointer _uint -> _bool)))
(define GetLastError      (win-obj kernel32 'GetLastError (_fun -> _uint32)))
(define OpenProcess      (win-obj kernel32 'OpenProcess (_fun _uint32 _int _uint32 -> _pointer)))
(define CloseHandle      (win-obj kernel32 'CloseHandle (_fun _pointer -> _bool)))
(define QueryFullProcessImageNameW
  (win-obj kernel32 'QueryFullProcessImageNameW
           (_fun _pointer _uint32 _pointer _pointer -> _bool)))

;; ---- helpers ---------------------------------------------------------------

(define (wide->string bs)
  ;; Decode a UTF-16LE byte string, stopping at the first NUL.
  (define n (bytes-length bs))
  (define out '())
  (let loop ([i 0])
    (when (<= (+ 2 i) n)
      (define u (bitwise-ior (bytes-ref bs i) (arithmetic-shift (bytes-ref bs (+ i 1)) 8)))
      (unless (zero? u)
        (cond
          [(and (>= u #xD800) (<= u #xDBFF) (<= (+ 4 i) n))   ; high surrogate
           (define lo (bitwise-ior (bytes-ref bs (+ i 2))
                                   (arithmetic-shift (bytes-ref bs (+ i 3)) 8)))
           (set! out (cons (integer->char (+ #x10000 (* (- u #xD800) #x400) (- lo #xDC00))) out))
           (loop (+ i 4))]
          [else (set! out (cons (integer->char u) out)) (loop (+ i 2))]))))
  (list->string (reverse out)))

;; RECT read as four int32 values starting at element index `pos`.
(define (rect-from-lprc ptr [pos 0])
  (define (at i) (ptr-ref ptr _int32 (+ pos i)))
  (rect (at 0) (at 1) (- (at 2) (at 0)) (- (at 3) (at 1))))

(define (window-title hwnd)
  (define len (GetWindowTextLengthW hwnd))
  (if (<= len 0)
      ""
      (let ([buf (make-bytes (* 2 (add1 len)))])
        (GetWindowTextW hwnd buf (add1 len))
        (wide->string buf))))

(define (process-name pid)
  (define h (OpenProcess PROCESS-QUERY-LIMITED-INFORMATION 0 pid))
  (if (ptr-equal? h #f)
      #f
      (dynamic-wind
        void
        (lambda ()
          (define size-box (malloc _uint32))
          (ptr-set! size-box _uint32 0 1024)
          (define buf (make-bytes 2048))
          (if (QueryFullProcessImageNameW h 0 buf size-box)
              (wide->string buf)
              #f))
        (lambda () (CloseHandle h)))))

(define (basename path)
  (and path
       (let ([parts (string-split path "\\")])
         (if (null? parts) path (last parts)))))

(define (dwm-rect hwnd)
  ;; DWM's extended-frame bounds are the window as the user sees it,
  ;; without the invisible resize borders GetWindowRect includes.
  (with-handlers ([exn:fail? (lambda (_) #f)])
    (define buf (malloc 16))
    (if (zero? (DwmGetWindowAttribute hwnd DWMWA_EXTENDED_FRAME_BOUNDS buf 16))
        (rect-from-lprc buf)
        #f)))

(define DwmGetWindowAttribute
  (win-obj dwmapi 'DwmGetWindowAttribute (_fun _pointer _uint32 _pointer _uint32 -> _int)))

(define (cloaked? hwnd)
  (with-handlers ([exn:fail? (lambda (_) #f)])
    (define buf (malloc 4))
    (and (zero? (DwmGetWindowAttribute hwnd DWMWA_CLOAKED buf 4))
         (not (zero? (ptr-ref buf _uint32))))))

;; ---- DPI awareness ---------------------------------------------------------

;; Must run before the first monitor or capture call: without it Windows
;; reports scaled coordinates for displays whose scale differs from the
;; system DPI. racket.exe declares system-DPI awareness in its manifest, so
;; the process-level call is refused; the thread-level context still works
;; and is what the engine relies on.
(define dpi-awareness-set? #f)

;; Windows 10 1703+; absent on Windows 7 and 8, where nothing is per-monitor
;; aware and the coordinates keep their system-DPI meaning.
(define (optional-obj name type)
  (get-ffi-obj name user32 type (lambda () #f)))
(define GetAwarenessFromDpiAwarenessContext
  (optional-obj 'GetAwarenessFromDpiAwarenessContext (_fun _pointer -> _int)))
(define GetThreadDpiAwarenessContext
  (optional-obj 'GetThreadDpiAwarenessContext (_fun -> _pointer)))
(define SetThreadDpiAwarenessContext
  (optional-obj 'SetThreadDpiAwarenessContext (_fun _pointer -> _pointer)))

(define (ensure-dpi-awareness!)
  (unless dpi-awareness-set?
    (set! dpi-awareness-set? #t)
    (when SetThreadDpiAwarenessContext
      (unless (= 2 (GetAwarenessFromDpiAwarenessContext (GetThreadDpiAwarenessContext)))
        (SetThreadDpiAwarenessContext (cast PER-MONITOR-AWARE-V2 _int64 _pointer))))))

(define (monitor-dpi hmon)
  (or (with-handlers ([exn:fail? (lambda (_) #f)])
        (define GetDpiForMonitor
          (get-ffi-obj 'GetDpiForMonitor shcore
                       (_fun _pointer _int _pointer _pointer -> _int)))
        (define dx-box (malloc _uint32))
        (define dy-box (malloc _uint32))
        (define r (GetDpiForMonitor hmon 0 dx-box dy-box))
        (define dx (ptr-ref dx-box _uint32))
        (and (zero? r) (> dx 0) dx))
      96))

;; ---- monitors --------------------------------------------------------------

;; MONITORINFOEXW read straight from the byte string: cbSize at byte 0,
;; rcMonitor at 4, rcWork at 20, dwFlags at 36, szDevice at 40.
(define (monitor-info hmon)
  (define buf (make-bytes MONITORINFOEXW-SIZE))
  (ptr-set! buf _uint32 0 MONITORINFOEXW-SIZE)
  (unless (GetMonitorInfoW hmon buf)
    (raise-iris 'platform-failed "GetMonitorInfoW failed"))
  (define primary? (= MONITOR-PRIMARY (ptr-ref buf _uint32 9)))
  (define name (wide->string (subbytes buf 40 MONITORINFOEXW-SIZE)))
  (monitor name
          name
          (rect-from-lprc buf 1)
          (rect-from-lprc buf 5)
          (/ (monitor-dpi hmon) 96.0)
          primary?))

(define (list-monitors)
  (ensure-dpi-awareness!)
  (define handles '())
  (EnumDisplayMonitors
   #f #f
   (lambda (hmon _hdc _lprc _lparam)
     (set! handles (cons hmon handles))
     1)
   #f)
  ;; EnumDisplayMonitors visits in an unspecified order; report the
  ;; primary monitor first so index 0 is predictable for agents.
  (define monitors (map monitor-info (reverse handles)))
  ;; Primary first; the rest by device name, so index 0 is predictable.
  (sort monitors
        (lambda (a b)
          (if (eq? (monitor-primary? a) (monitor-primary? b))
              (string<? (monitor-id a) (monitor-id b))
              (monitor-primary? a)))))

;; ---- windows ---------------------------------------------------------------

(define (hwnd->window-info hwnd)
  (define r (or (dwm-rect hwnd)
                (let ([buf (malloc 16)])
                  (unless (GetWindowRect hwnd buf)
                    (raise-iris 'platform-failed "GetWindowRect failed"))
                  (rect-from-lprc buf))))
  (define pid-box (malloc _uint32))
  (GetWindowThreadProcessId hwnd pid-box)
  (define pid (ptr-ref pid-box _uint32))
  (window-info (cast hwnd _pointer _int64)
               (window-title hwnd)
               pid
               (basename (process-name pid))
               r
               (IsIconic hwnd)))

(define (list-windows)
  (ensure-dpi-awareness!)
  (define self (current-process-id))
  (define acc '())
  (EnumWindows
   (lambda (hwnd _lparam)
     (when (and (IsWindowVisible hwnd)
                (not (cloaked? hwnd))
                (> (GetWindowTextLengthW hwnd) 0))
       (define w (hwnd->window-info hwnd))
       (unless (= (window-info-pid w) self)
         (set! acc (cons w acc))))
     1)
   #f)
  (reverse acc))

(define (current-process-id)
  (define GetCurrentProcessId (get-ffi-obj 'GetCurrentProcessId kernel32 (_fun -> _uint32)))
  (GetCurrentProcessId))

;; ---- capture ----------------------------------------------------------------

;; Deselect the bitmap before reading it: GetDIBits refuses selected bitmaps.
(define (bitmap->image hbitmap w h)
  (define header (make-bytes 40))
  (ptr-set! header _uint32 0 40)                 ; biSize
  (ptr-set! header _int32 1 w)                   ; biWidth
  (ptr-set! header _int32 2 (- h))               ; negative biHeight: top-down rows
  (ptr-set! header _uint16 6 1)                   ; biPlanes
  (ptr-set! header _uint16 7 32)                 ; biBitCount
  (define pixels (make-bytes (* 4 w h)))
  (define dc (GetDC #f))
  (define got (GetDIBits dc hbitmap 0 h pixels header 0))
  (ReleaseDC #f dc)
  (unless (= got h)
    (raise-iris 'capture-failed (format "GetDIBits returned ~a of ~a rows" got h)))
  (image w h pixels))

(define (screen-dc)
  (define dc (GetDC #f))
  (when (zero? (cast dc _pointer _int64))
    (raise-iris 'platform-failed "GetDC(screen) failed"))
  dc)

;; Copy a rectangle of the composed desktop into a fresh bitmap and read
;; its pixels. Used for monitor, region and desktop targets, and as the
;; fallback when PrintWindow returns nothing useful.
(define (capture-rect r)
  (ensure-dpi-awareness!)
  (define w (rect-width r))
  (define h (rect-height r))
  (when (or (<= w 0) (<= h 0))
    (raise-iris 'invalid-region "region has no area"))
  (define dc (screen-dc))
  (define mem (CreateCompatibleDC dc))
  (define bmp (CreateCompatibleBitmap dc w h))
  (dynamic-wind
      void
      (lambda ()
        (define old (SelectObject mem bmp))
        (define ok? (BitBlt mem 0 0 w h dc (rect-x r) (rect-y r) SRCCOPY+CAPTUREBLT))
        (SelectObject mem old)
        (unless ok?
          (raise-iris 'capture-failed (format "BitBlt failed (error ~a)" (GetLastError))))
        (bitmap->image bmp w h))
      (lambda ()
        (DeleteObject bmp)
        (DeleteDC mem)
        (ReleaseDC #f dc))))

;; Sample a sparse grid; all-zero means PrintWindow drew nothing (common
;; with hardware-accelerated windows), not that the window is black.
(define (image-all-black? img)
  (define w (image-width img))
  (define h (image-height img))
  (define px (image-pixels img))
  (define (dark? i) (= 0 (+ (bytes-ref px i) (bytes-ref px (+ i 1)) (bytes-ref px (+ i 2)))))
  (for/and ([ix (in-range 8)])
    (for/and ([iy (in-range 8)])
      (dark? (* 4 (+ (* (quotient (* h iy) 8) w) (quotient (* w ix) 8)))))))

;; PrintWindow renders a window even when other windows cover it. When
;; it fails or draws nothing, fall back to copying the window's rectangle
;; from the screen, which only works while the window is unobstructed.
(define (capture-window winfo)
  (ensure-dpi-awareness!)
  (when (window-info-minimized? winfo)
    (raise-iris 'window-minimized "the window is minimized; restore it before capturing"))
  (define hwnd (cast (window-info-id winfo) _int64 _pointer))
  (define r (window-info-rect winfo))
  (define w (rect-width r))
  (define h (rect-height r))
  (define dc (screen-dc))
  (define mem (CreateCompatibleDC dc))
  (define bmp (CreateCompatibleBitmap dc w h))
  (define printed
    (dynamic-wind
        void
        (lambda ()
          (define old (SelectObject mem bmp))
          (define ok? (PrintWindow hwnd mem PW_RENDERFULLCONTENT))
          (SelectObject mem old)
          (and ok? bmp))
        (lambda ()
          (DeleteDC mem)
          (ReleaseDC #f dc))))
  (define printed-image (and printed (bitmap->image printed w h)))
  (when printed (DeleteObject printed))
  (cond
    [(and printed-image (not (image-all-black? printed-image)))
     (values printed-image 'print-window)]
    [else
     (values (capture-rect r) 'screen)]))

;; ---- adapter ---------------------------------------------------------------

;; Text shapes are drawn in this face: it ships with every Windows
;; install since 8 and covers Latin and CJK.
(define text-font-face "Microsoft YaHei UI")

(define (make-windows-adapter)
  (adapter 'windows list-monitors list-windows capture-rect capture-window text-font-face))
