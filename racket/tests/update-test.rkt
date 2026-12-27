#lang racket/base

;; Update tests on the rivet/distribution engine (transport: Waybill):
;; the offline trust chain — craft a manifest, sign it with a throwaway
;; Ed25519 key, verify and select updates the way the live checker does —
;; then the background download path against a local TCP server, the
;; rollout bucket's one-key whitelist, and the failed-check contract
;; against an unreachable feed. The manifest fetch itself only accepts
;; HTTPS, so its network half is exercised by the release pipeline.

(require crypto
         crypto/all
         rackunit
         rivet/distribution
         racket/file
         racket/path
         racket/string
         racket/tcp
         (prefix-in paths: "../iris/paths.rkt")
         (prefix-in u: "../iris/update.rkt"))

(use-all-factories!)

;; Every state-file touch lands in a throwaway data dir, never the user's.
(define test-data-dir (make-temporary-file "iris-updater-home-~a" 'directory))

;; ---- platform identity ------------------------------------------------------

(test-case "platform symbols match rivet release manifests"
  (case (system-type 'os)
    [(macosx) (check-equal? (u:platform-symbol) 'macos)]
    [(windows) (check-equal? (u:platform-symbol) 'windows)]
    [else (check-equal? (u:platform-symbol) 'linux)])
  (check-not-false (memq (u:architecture-symbol) '(arm64 x64))))

;; ---- embedded release identity ----------------------------------------------

(test-case "embedded identity is coherent and the key is configured"
  (check-equal? u:app-identifier "site.jrtx.iris")
  (check-equal? u:update-key-id "iris-2026-12")
  (check-true (u:update-configured?))
  (check-true (pk-key? (u:embedded-public-key)))
  (check-equal? (u:manifest-url)
                "https://dl.jrtx.site/turlamai-labs/iris/releases/latest/download/update-manifest.json")
  (check-equal? u:github-update-base-url
                "https://github.com/turlamai-labs/iris/releases/latest/download")
  ;; Release assets named by the signed manifest are fetched from the host
  ;; that served the manifest; any other URL is left untouched.
  (define gh-asset
    "https://github.com/turlamai-labs/iris/releases/download/v1.2.0/iris-1.2.0-windows-x64.msi")
  (check-equal? (u:artifact-url-on "https://dl.jrtx.site/turlamai-labs/iris/releases" gh-asset)
                "https://dl.jrtx.site/turlamai-labs/iris/releases/download/v1.2.0/iris-1.2.0-windows-x64.msi")
  (check-equal? (u:artifact-url-on "https://github.com/turlamai-labs/iris/releases" gh-asset) gh-asset)
  (check-equal? (u:artifact-url-on "https://dl.jrtx.site/turlamai-labs/iris/releases"
                                   "https://example.test/other.zip")
                "https://example.test/other.zip")
  (check-equal? (u:artifact-url-on #f gh-asset) gh-asset)
  (check-equal?
   (parameterize ([u:current-update-base-url "https://feed.test/iris/"])
     (u:manifest-url))
   "https://feed.test/iris/update-manifest.json"))

(test-case "IRIS_UPDATE_MANIFEST overrides the feed url"
  (putenv "IRIS_UPDATE_MANIFEST" "https://feed.test/iris/signed.json")
  (check-equal? (u:manifest-url) "https://feed.test/iris/signed.json")
  (putenv "IRIS_UPDATE_MANIFEST" "")
  (check-false (string-contains? (u:manifest-url) "signed.json")))

;; ---- data dir ------------------------------------------------------------------

(test-case "data dir resolves parameter, env, then the cache dir"
  (check-equal? (parameterize ([paths:current-data-dir test-data-dir])
                 (paths:data-dir))
                test-data-dir)
  (putenv "IRIS_DATA_DIR" (path->string test-data-dir))
  (check-equal? (paths:data-dir) (simple-form-path test-data-dir))
  (putenv "IRIS_DATA_DIR" "")
  (check-not-false (path->directory-path (paths:data-dir))))

;; ---- rollout bucket ------------------------------------------------------------

(test-case "rollout bucket is sticky and persists to updater-state.json"
  (parameterize ([paths:current-data-dir test-data-dir])
    (define bucket0 (u:rollout-bucket))
    (check-true (exact-integer? bucket0))
    (check-true (<= 0 bucket0 99))
    (check-equal? (u:rollout-bucket) bucket0)
    (define doc
      (with-input-from-file (build-path test-data-dir "updater-state.json") read))
    (check-equal? (hash-ref doc 'rollout-bucket) bucket0)))

(test-case "updater-state whitelist: one integer key, nothing else"
  (parameterize ([paths:current-data-dir test-data-dir])
    (define path (build-path test-data-dir "updater-state.json"))
    (with-output-to-file path #:exists 'truncate
      (lambda () (write (hasheq 'evil "x"))))
    (define bucket (u:rollout-bucket))
    (check-true (exact-integer? bucket))
    (define doc (with-input-from-file path read))
    (check-false (hash-has-key? doc 'evil))
    (check-equal? (hash-ref doc 'rollout-bucket) bucket)))

;; ---- offline trust chain (throwaway keypair, same DER shapes the
;; ---- release pipeline uses) -------------------------------------------------------

(define priv (generate-private-key 'eddsa '((curve ed25519))))
(define pub (datum->pk-key (pk-key->datum priv 'rkt-public) 'rkt-public))

(define payload (make-bytes 300000 42))
(define payload-file (make-temporary-file "iris-payload-~a.msi"))
(call-with-output-file payload-file #:exists 'truncate
  (lambda (out) (write-bytes payload out)))
(define payload-sha256 (string-downcase (sha256-file/hex payload-file)))

;; A manifest whose single artifact points at artifact-url but carries the
;; local payload's signed size + digest.
(define (test-manifest artifact-url #:platform [platform #f] #:sha256 [sha256 #f])
  (update-manifest
   u:app-identifier "9.9.9" 7 'stable
   "2026-12-01T00:00:00Z" "0.0.0" #f #t 100
   (list (update-artifact (or platform (u:platform-symbol))
                          (u:architecture-symbol)
                          artifact-url
                          (or sha256 payload-sha256)
                          (bytes-length payload)
                          'msi '()
                          ;; rivet #271: component #f = the plain whole-app artifact.
                          #f))))

(define (signed-bytes)
  (define wrapped (open-output-bytes))
  (write-signed-manifest (test-manifest "https://dl.example/iris-9.9.9.msi")
                         priv "iris-test" wrapped)
  (get-output-bytes wrapped))

(test-case "signed manifest verifies; a wrong key-id or a plain feed fails closed"
  (define verified
    (verify-signed-manifest (open-input-bytes (signed-bytes))
                            pub #:key-id "iris-test"))
  (check-equal? (update-manifest-version verified) "9.9.9")
  (check-exn exn:fail?
             (lambda ()
               (verify-signed-manifest (open-input-bytes (signed-bytes))
                                       pub #:key-id "some-other-key")))
  ;; a pre-signed plain {version, assets} document is rejected before parsing
  (check-exn exn:fail?
             (lambda ()
               (verify-signed-manifest
                (open-input-bytes #"{\"version\":\"9.9.9\",\"assets\":{}}")
                (u:embedded-public-key)))))

(test-case "select-update picks this platform's artifact and gates versions"
  (define (config-for version)
    (updater-config u:app-identifier version 'stable
                    (u:platform-symbol) (u:architecture-symbol)
                    pub "iris-test" 42 (* 800 1024 1024)
                    ;; rivet #271: component #f = the plain whole-app artifact.
                    #f))
  (define verified
    (verify-signed-manifest (open-input-bytes (signed-bytes))
                            pub #:key-id "iris-test"))
  (define candidate (select-update (config-for "0.0.1") verified))
  (check-true (update-candidate? candidate))
  (check-equal? (update-artifact-installer (update-candidate-artifact candidate)) 'msi)
  (check-equal? (update-artifact-sha256 (update-candidate-artifact candidate))
                payload-sha256)
  (check-false (select-update (config-for "9.9.9") verified))
  (check-false (select-update (config-for "10.0.0") verified))
  ;; destination layout: <data-dir>/updates/Iris-<version>.msi
  (check-equal? (u:destination-path test-data-dir candidate)
                (build-path test-data-dir "updates" "Iris-9.9.9.msi"))
  ;; a feed carrying only another platform's artifact selects nothing
  (define other
    (let ()
      (define wrapped (open-output-bytes))
      (write-signed-manifest
       (test-manifest "https://dl.example/other.msi"
                      #:platform (if (eq? (u:platform-symbol) 'macos) 'windows 'macos))
       priv "iris-test" wrapped)
      (verify-signed-manifest (open-input-bytes (get-output-bytes wrapped))
                              pub #:key-id "iris-test")))
  (check-false (select-update (config-for "0.0.1") other)))

;; ---- download leg ------------------------------------------------------------------
;;
;; Waybill only speaks HTTPS, so the happy path (fetch, verify, stage) is
;; exercised by the release pipeline's upgrade qualification against the
;; real signed feed. Offline, the leg pins its fail-closed contracts: a
;; non-HTTPS artifact URL never reaches the socket, a worker failure is
;; reported through the state rather than raised, and nothing is staged.

(define (wait-for-terminal-phase!)
  (define deadline (+ (current-seconds) 60))
  (let loop ()
    (define phase (hash-ref (u:update-state-snapshot) 'phase))
    (cond
      [(member phase '("downloaded" "error")) phase]
      [(> (current-seconds) deadline) (error 'wait-for-terminal-phase! "timed out")]
      [else (sleep 0.05) (loop)])))

(test-case "download refuses a non-HTTPS artifact url and reports through the state"
  (define config
    (updater-config u:app-identifier "0.0.1" 'stable
                    (u:platform-symbol) (u:architecture-symbol)
                    pub "iris-test" 0 (* 800 1024 1024)
                    ;; rivet #271: component #f = the plain whole-app artifact.
                    #f))
  (parameterize ([paths:current-data-dir test-data-dir])
    (define candidate
      (select-update config (test-manifest "http://127.0.0.1:9/iris.msi")))
    (check-true (update-candidate? candidate))
    (u:reset-update-state!)
    (u:set-candidate! candidate)
    ;; the candidate reaches the RPC layer in the documented hasheq shape
    (define as-hash (u:current-candidate))
    (check-equal? (hash-ref as-hash 'version) "9.9.9")
    (check-equal? (hash-ref (hash-ref as-hash 'artifact) 'installer) 'msi)
    (check-equal? (hash-ref (hash-ref as-hash 'artifact) 'size) (bytes-length payload))

    (u:start-download!)
    (check-equal? (wait-for-terminal-phase!) "error")
    (check-true (non-empty-string? (hash-ref (u:update-state-snapshot) 'message)))
    (check-false (hash-ref (u:update-state-snapshot) 'downloadedPath))
    (check-false (file-exists? (u:destination-path test-data-dir candidate)))
    ;; a second start after the failure is accepted again (the worker is gone)
    (check-not-false (u:start-download!))))


;; ---- failed check contract -------------------------------------------------------

(test-case "check against an unreachable feed reports the failed contract"
  (parameterize ([u:current-update-base-url "https://127.0.0.1:9/iris"]
                 [paths:current-data-dir test-data-dir])
    (define result (u:update-check-result "0.0.1"))
    (check-equal? (car result) 'failed)
    (check-true (string? (cadr result)))
    (check-equal? (hash-ref (u:update-state-snapshot) 'phase) "error")
    ;; a failed check leaves no candidate behind
    (check-false (u:current-candidate))
    (check-exn exn:fail? u:start-download!)))

(delete-file payload-file)
(delete-directory/files test-data-dir)
