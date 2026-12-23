#lang racket/base

;; Verify a built update-manifest.json the way an installed Iris does:
;; parse the signed wrapper, check the Ed25519 signature against the
;; embedded public key and key id, and check that every artifact it
;; names exists next to the manifest with the signed size and SHA-256.
;; The release pipeline runs this on the staged feed before publishing.
;;
;;   racket scripts/verify-update-feed.rkt <dist-dir>/update-manifest.json

(require crypto
         crypto/all
         (prefix-in u: rivet/distribution)
         racket/file
         racket/path
         racket/string
         (file "../racket/iris/update.rkt"))

(use-all-factories!)

(define args (vector->list (current-command-line-arguments)))
(unless (= 1 (length args))
  (eprintf "usage: verify-update-feed.rkt <update-manifest.json>\n")
  (exit 2))

(define manifest-path (simplify-path (string->path (car args))))
(define manifest
  (with-handlers ([exn:fail? (lambda (e)
                               (eprintf "::error::~a\n" (exn-message e))
                               (exit 1))])
    (u:verify-signed-manifest (open-input-bytes (file->bytes manifest-path))
                            (embedded-public-key)
                            #:key-id update-key-id)))

(for ([artifact (in-list (u:update-manifest-artifacts manifest))])
  (define url (u:update-artifact-url artifact))
  (define name (file-name-from-path (car (string-split url "?"))))
  (define path (build-path (path-only manifest-path) name))
  (unless (file-exists? path)
    (eprintf "::error::feed names ~a but it is not staged next to the manifest\n" name)
    (exit 1))
  (define actual-sha256 (string-downcase (u:sha256-file/hex path)))
  (unless (string-ci=? actual-sha256 (u:update-artifact-sha256 artifact))
    (eprintf "::error::~a does not match the feed's SHA-256\n" name)
    (exit 1))
  (unless (= (file-size path) (u:update-artifact-size artifact))
    (eprintf "::error::~a does not match the feed's size\n" name)
    (exit 1)))

(printf "update feed OK: version ~a, ~a artifact(s), key-id ~a\n"
        (u:update-manifest-version manifest)
        (length (u:update-manifest-artifacts manifest))
        update-key-id)
