#lang racket/base

;; Iris MCP server: the same operation table as the CLI, exposed over stdio
;; JSON-RPC for agents (MCP stdio transport via the family's mcp-stdio).
;; One tool per operation; every result is the operation's JSON object as
;; text. Capture results include the PNG path, never the pixels.
;;
;;   racket racket/mcp.rkt
;;
;; Both faces are open to the local user session only (stdio). Listing
;; windows reveals titles and capturing returns screen pixels, so agents
;; must treat every result as sensitive data.

(require (prefix-in mcp: mcp-stdio)
         json
         "iris/ops.rkt"
         "iris/platform.rkt"
         "iris/platform/current.rkt"
         "iris/version.rkt")

(provide iris-tools
         serve-iris)

;; An adapter, or a thunk that produces one. The server accepts a thunk so it
;; can start on a platform without a backend and answer `unsupported` per call
;; instead of refusing to start.
(define (adapter-ref adp)
  (with-handlers ([exn:fail:iris? raise]
                  [exn:fail?
                   (lambda (e)
                     (raise-iris 'platform-failed (exn-message e)))])
    (if (procedure? adp) (adp) adp)))

;; Tools are prefixed so an agent running several family servers sees
;; which product each tool belongs to.
(define (iris-tools adp)
  (for/list ([o (in-list (operations #f))])
    (mcp:tool (format "iris_~a" (op-name o))
              (op-summary o)
              (op-input-schema o)
              (lambda (args)
                (with-handlers ([exn:fail:iris?
                                 (lambda (e)
                                   (mcp:text-result (jsexpr->string (error-object e))
                                                    #:error? #t))])
                  (as-text (hash-set (run-op (adapter-ref adp) (op-name o) args) 'ok #true)))))))

(define (as-text j)
  (hasheq 'content (list (hasheq 'type "text" 'text (jsexpr->string j)))))

(define (error-object e)
  (hasheq 'ok #f
          'code (symbol->string (iris-error-code e))
          'error (iris-error-message e)
          'details (iris-error-details e)))

;; Runs to EOF on `in`. Ports are injectable so the protocol can be
;; exercised with in-process pipes instead of OS pipe timing.
(define (serve-iris adp
                    #:in [in (current-input-port)]
                    #:out [out (current-output-port)]
                    #:log [log (current-error-port)])
  (mcp:serve #:name "iris"
             #:version iris-version
             #:tools (iris-tools adp)
             #:in in
             #:out out
             #:log log))

(module+ main
  (serve-iris (current-adapter)))
