#lang racket/base
;; Drives the MCP server through in-process pipes the way an agent client
;; would: initialize, notifications/initialized, tools/list, then
;; tools/call for a success and a failure path. Uses the real platform
;; adapter, so it needs a desktop session (IRIS_DESKTOP_TESTS=1 in CI).
;;
;; Usage: racket scripts/mcp-smoke.rkt
(require json
         racket/path
         racket/port
         racket/system
         "../racket/iris/platform/current.rkt"
         "../racket/mcp.rkt")

(define-values (in-r in-w) (make-pipe))     ; what we feed the server
(define-values (out-r out-w) (make-pipe))  ; what the server writes
(define server
  (thread (lambda ()
            (serve-iris (current-adapter) #:in in-r #:out out-w #:log (current-error-port))
            (close-output-port out-w))))

(define counter 0)
(define (send! j)
  (write-json j in-w)
  (newline in-w)
  (flush-output in-w))

(define (read-line-or-die what)
  (define line (read-line out-r))
  (unless line (error "mcp-smoke: server closed before replying to ~a" what))
  line)

(define (request method params)
  (set! counter (add1 counter))
  (send! (hasheq 'jsonrpc "2.0" 'id counter 'method method 'params params))
  (string->jsexpr (read-line-or-die method)))

(send! (hasheq 'jsonrpc "2.0" 'id 0 'method "initialize"
               'params (hasheq 'protocolVersion "2024-11-05"
                               'capabilities (hasheq)
                               'clientInfo (hasheq 'name "mcp-smoke" 'version "0"))))
(unless (hash-ref (string->jsexpr (read-line-or-die "initialize")) 'result #f)
  (error "mcp-smoke: initialize failed"))
(send! (hasheq 'jsonrpc "2.0" 'method "notifications/initialized"))

(define listed (request "tools/list" (hasheq)))
(define names (map (lambda (t) (hash-ref t 'name)) (hash-ref (hash-ref listed 'result) 'tools)))
;; The tools are the operation table, in table order.
(unless (equal? names '("iris_monitors" "iris_windows" "iris_capture" "iris_annotate" "iris_color"))
  (error "mcp-smoke: unexpected tool list ~a" names))

(define monitors (request "tools/call" (hasheq 'name "iris_monitors" 'arguments (hasheq))))
(define text (hash-ref (car (hash-ref (hash-ref monitors 'result) 'content)) 'text))
(define payload (string->jsexpr text))
(unless (and (hash-ref payload 'ok) (pair? (hash-ref payload 'monitors)))
  (error "mcp-smoke: iris_monitors returned ~a" text))

(define bad (request "tools/call" (hasheq 'name "iris_capture"
                                          'arguments (hasheq 'title "no-such-window-xyz"))))
(unless (hash-ref (hash-ref bad 'result) 'isError #f)
  (error "mcp-smoke: unknown title must be an error result"))

(close-output-port in-w)
(unless (sync/timeout 10 server) (error "mcp-smoke: server did not exit on EOF"))
(printf "mcp-smoke: ok — tools ~a, ~a monitors\n" names (length (hash-ref payload 'monitors)))
