#lang racket/base

;; Iris online update support, built on rivet/distribution — the family
;; pattern (threadly/autarx): the backend fetches the Ed25519-signed
;; manifest, verifies it against the embedded public key before parsing,
;; selects the artifact for this platform and downloads it under the signed
;; size + SHA-256. Transport is Waybill's (rivet delegates HTTPS, timeouts
;; and digest verification to it); nothing here opens a socket or hashes a
;; file by hand. The Windows host owns installation (msiexec / zip swap)
;; and the user's consent.
;;
;; Shape: `update-check-result` runs synchronously on the caller's thread
;; (the host shows a spinner); `start-download!` spawns a worker and the host
;; polls `update-state-snapshot` (RVT1 events are thread-local, so a
;; background thread cannot emit them). A failed check is a result, never a
;; raised exception, so the host can tell "no update" from "cannot verify
;; right now".
;;
;; Note on crypto factories: rivet/distribution pins its provider set at
;; module load; this module must not require crypto/all — factory FFIs
;; load at import time and the gmp factory kills embedded runtimes on hosts
;; without libgmp. Plain `crypto` here is only for the rollout bucket.

(require crypto
         net/base64
         rivet/distribution
         racket/file
         racket/list
         racket/path
         racket/string
         "paths.rkt"
         "version.rkt")

(provide app-identifier
         app-channel
         app-display-name
         update-key-id
         update-public-key-b64
         artifact-url-on
         default-update-base-url
         github-update-base-url
         current-update-base-url
         maximum-download-bytes
         platform-symbol
         architecture-symbol
         manifest-url
         update-configured?
         embedded-public-key
         rollout-bucket
         update-check-result
         update-state-snapshot
         reset-update-state!
         set-update-error!
         current-candidate
         set-candidate!
         destination-path
         download-with-progress!
         start-download!)

;; Release identity duplicated from rivet.rktd (the version is NOT: it is
;; single-sourced in version.rkt and passed in by the caller).
(define app-identifier "site.jrtx.iris")
(define app-channel 'stable)
(define app-display-name "Iris")

(define update-key-id "iris-2026-12")

;; SubjectPublicKeyInfo DER, base64 — the public half of the keypair the
;; release pipeline signs the feed with (scripts/update-keys.sh; the
;; private half lives in the keys vault and the CI secret
;; UPDATE_ED25519_PRIVATE_KEY_B64, never in the repository). Rotation:
;; ship a build that trusts the next key before releases stop being signed
;; with this one.
(define update-public-key-b64
  "MCowBQYDK2VwAyEAmc1JEFXOirOJIL55a2pRWaGp91U7Y4dBi/IPx/SssRA=")

;; The moving "latest" release asset. dl.jrtx.site is the Cloudflare worker
;; in front of the GitHub release: the same signed manifest and artifacts,
;; reachable from mainland China. The edge is tried first and GitHub is the
;; fallback; trust does not change, because the manifest signature and the
;; artifact SHA-256 are verified whichever host delivered the bytes. Tests
;; point the base elsewhere so no test touches the network.
(define github-release-base "https://github.com/turlamai-labs/iris/releases")
(define edge-release-base "https://dl.jrtx.site/turlamai-labs/iris/releases")
(define default-update-base-url
  (string-append edge-release-base "/latest/download"))
(define github-update-base-url
  (string-append github-release-base "/latest/download"))
(define current-update-base-url (make-parameter #f))

;; The artifact URL named by the signed manifest, served by BASE (the edge or
;; the GitHub release base) when it is a release asset of this repository.
;; Any other URL is kept as it is, so the feed is never rewritten for a host
;; it does not name.
(define (artifact-url-on base url)
  (define prefix (string-append github-release-base "/download/"))
  (if (and base (string? url) (string-prefix? url prefix))
      (string-append base "/download/" (substring url (string-length prefix)))
      url))

;; The same candidate with its artifact fetched from the host that served
;; the manifest. Size and SHA-256 still come from the signed manifest.
(define (candidate-on-base candidate base)
  (define artifact (update-candidate-artifact candidate))
  (update-candidate
   (update-candidate-manifest candidate)
   (struct-copy update-artifact artifact
                [url (artifact-url-on base (update-artifact-url artifact))])))

;; $IRIS_UPDATE_MANIFEST overrides the whole feed URL (test seam; must be
;; https because fetch-update-manifest refuses anything else).
(define (manifest-url)
  (or (let ([override (getenv "IRIS_UPDATE_MANIFEST")])
        (and override (non-empty-string? override) override))
      (string-append
       (string-trim (or (current-update-base-url) default-update-base-url)
                    "/" #:right? #t)
       "/update-manifest.json")))

(define maximum-download-bytes (* 800 1024 1024))

(define (update-configured?)
  (= 44 (bytes-length (base64-string->bytes update-public-key-b64))))

(define (embedded-public-key)
  (datum->pk-key (base64-string->bytes update-public-key-b64)
                 'SubjectPublicKeyInfo))

;; ---------- platform identity ---------------------------------------------

;; rivet release tooling emits these exact symbols into update manifests.
;; Iris ships Windows today and macOS later; Linux has no artifact, so the
;; selector simply finds nothing there.
(define (platform-symbol)
  (case (system-type 'os)
    [(macosx) 'macos]
    [(windows) 'windows]
    [else 'linux]))

(define (architecture-symbol)
  (case (system-type 'arch)
    [(aarch64 arm64) 'arm64]
    [else 'x64]))

;; ---------- updater state (rollout bucket) ---------------------------------

;; Exactly one integer key may exist in updater-state.json — the one-key
;; whitelist keeps a corrupt or hand-edited file from growing product
;; data into the updater store.
;; make-parent-directory* only created the first missing level on the
;; Windows hosts this ran on (path-only walks did not terminate for
;; directory paths), so each level is created explicitly; a lost race
;; (another thread created the level first) is not an error.
(define (parent-directory dir)
  (define parts (explode-path dir))
  (and (>= (length parts) 2)
       (apply build-path (drop-right parts 1))))

(define (ensure-directory* dir)
  (unless (directory-exists? dir)
    (define parent (parent-directory dir))
    (when parent (ensure-directory* parent))
    (with-handlers ([exn:fail:filesystem? (lambda (_) (void))])
      (unless (directory-exists? dir)
        (make-directory dir)))))

(define (updater-state-path)
  (build-path (data-dir) "updater-state.json"))

(define (read-updater-state)
  (define path (updater-state-path))
  (if (file-exists? path)
      (with-handlers ([exn:fail? (lambda (_) (hasheq))])
        (define doc (with-input-from-file path read))
        (if (hash? doc) doc (hasheq)))
      (hasheq)))

(define (write-updater-state! doc)
  (define value (hash-ref doc 'rollout-bucket #f))
  (define clean
    (if (and value (exact-integer? value) (<= 0 value 99))
        (hasheq 'rollout-bucket value)
        (hasheq)))
  (define path (updater-state-path))
  (with-handlers ([exn:fail:filesystem? (lambda (_) (void))])
    (ensure-directory* (parent-directory path))
    (call-with-output-file path
      #:exists 'truncate/replace
      (lambda (out) (write clean out)))))

;; Stable random 0..99 assigned on first check so staged rollouts are
;; sticky per installation. crypto-random-bytes, not `random`: the
;; racket/base PRNG has a fixed seed and would put every install in the
;; same bucket.
(define (rollout-bucket)
  (define existing (hash-ref (read-updater-state) 'rollout-bucket #f))
  (if (and existing (exact-integer? existing) (<= 0 existing 99))
      existing
      (let ([bucket
             (modulo (integer-bytes->integer (crypto-random-bytes 4) #t #t)
                     100)])
        (write-updater-state! (hasheq 'rollout-bucket bucket))
        bucket)))

;; ---------- shared update state (polled by the host) -----------------------

;; phase: idle | checking | downloading | downloaded | error
(define update-state
  (box (hasheq 'phase "idle"
               'percent 0
               'message #f
               'downloadedPath #f
               'availableVersion #f)))
(define candidate-box (box #f))
(define worker-thread-box (box #f))

(define (state-set! key value)
  (set-box! update-state (hash-set (unbox update-state) key value)))

(define (update-state-snapshot) (unbox update-state))

(define (reset-update-state!)
  (set-box! candidate-box #f)
  (set-box! update-state
            (hasheq 'phase "idle"
                    'percent 0
                    'message #f
                    'downloadedPath #f
                    'availableVersion #f)))

;; A failed check/download reports through the state (single failure channel
;; for the host) instead of raising on a serve thread.
(define (set-update-error! message)
  (state-set! 'phase "error")
  (state-set! 'message message))

;; ---------- check ----------------------------------------------------------

;; → '(up-to-date) | (list 'available version) | (list 'unavailable reason)
;;   | (list 'failed reason)
(define (update-check-result current-version)
  (cond
    [(not (update-configured?))
     (list 'unavailable "developer build (no update key configured)")]
    [else
     (with-handlers
         ([exn:fail?
           (lambda (e)
             (set-update-error! (exn-message e))
             (list 'failed (exn-message e)))])
       (reset-update-state!)
       (state-set! 'phase "checking")
       ;; One attempt with a test seam or override set; otherwise the edge
       ;; first and GitHub when the edge cannot be reached or answers
       ;; something that does not verify.
       (define (fetch url)
         (fetch-update-manifest url (embedded-public-key) #:key-id update-key-id))
       (define-values (manifest served-by)
         (cond
           [(or (let ([override (getenv "IRIS_UPDATE_MANIFEST")])
                  (and override (non-empty-string? override)))
                (current-update-base-url))
            (values (fetch (manifest-url)) #f)]
           [else
            (with-handlers
                ([exn:fail?
                  (lambda (_)
                    (values (fetch (string-append github-update-base-url
                                                  "/update-manifest.json"))
                            github-release-base))])
              (values (fetch (manifest-url)) edge-release-base))]))
       (define candidate
         (select-update (updater-config app-identifier
                                        current-version
                                        app-channel
                                        (platform-symbol)
                                        (architecture-symbol)
                                        (embedded-public-key)
                                        update-key-id
                                        (rollout-bucket)
                                        maximum-download-bytes
                                        ;; rivet #271: component #f = the
                                        ;; plain whole-app artifact.
                                        #f)
                        manifest))
       (cond
         [candidate
          (set-box! candidate-box (if served-by
                                    (candidate-on-base candidate served-by)
                                    candidate))
          (define latest
            (update-manifest-version (update-candidate-manifest candidate)))
          (state-set! 'phase "idle")
          (state-set! 'availableVersion latest)
          (list 'available latest)]
         [else
          (state-set! 'phase "idle")
          (state-set! 'availableVersion #f)
          (list 'up-to-date)]))]))

;; The candidate stashed by the last successful check: #f or a hasheq with
;; 'version / 'build / 'publishedAt / 'artifact{platform architecture url
;; installer size sha256}. The RPC layer maps it onto UpdateCheck.
(define (current-candidate)
  (define c (unbox candidate-box))
  (and c
       (let ([manifest (update-candidate-manifest c)]
             [artifact (update-candidate-artifact c)])
         (hasheq 'version (update-manifest-version manifest)
                 'build (update-manifest-build manifest)
                 'publishedAt (update-manifest-published-at manifest)
                 'artifact (hasheq 'platform (update-artifact-platform artifact)
                                   'architecture (update-artifact-architecture artifact)
                                   'url (update-artifact-url artifact)
                                   'installer (update-artifact-installer artifact)
                                   'size (update-artifact-size artifact)
                                   'sha256 (update-artifact-sha256 artifact))))))

;; Test seam: install a candidate without a network check so the download
;; can be driven against a local server.
(define (set-candidate! candidate) (set-box! candidate-box candidate))

;; ---------- download --------------------------------------------------------

(define (destination-path data-dir candidate)
  (define artifact (update-candidate-artifact candidate))
  (define version (update-manifest-version (update-candidate-manifest candidate)))
  (build-path data-dir
              "updates"
              (string-append app-display-name "-" version
                             (case (update-artifact-installer artifact)
                               [(zip) ".zip"]
                               [(msi) ".msi"]
                               [(pkg) ".pkg"]
                               [(dmg) ".dmg"]
                               [(appimage) ".AppImage"]
                               [else ".bin"]))))

;; rivet's download-update owns the artifact path: redirect-following
;; fetch over Waybill, signed-size cap, SHA-256 + size verification against
;; the signed manifest, partial-file cleanup on any failure, atomic rename,
;; and its own stall/total deadlines. This wrapper only maps byte progress
;; onto the integer percent the host polls.
(define (download-with-progress! current-version candidate destination)
  (define total (update-artifact-size (update-candidate-artifact candidate)))
  (download-update
   (updater-config app-identifier
                   current-version
                   app-channel
                   (platform-symbol)
                   (architecture-symbol)
                   (embedded-public-key)
                   update-key-id
                   (rollout-bucket)
                   maximum-download-bytes
                   #f)
   candidate
   destination
   #:on-progress (lambda (done)
                  (state-set! 'percent
                              (if (> total 0)
                                  (min 100 (quotient (* done 100) total))
                                  0)))
   #:stall-timeout-seconds 120
   #:total-timeout-seconds (* 30 60)))

;; Spawns the worker and returns immediately; the host follows progress via
;; update-state-snapshot. Raises before spawning when there is nothing to
;; download (the RPC layer maps that onto the error phase); the worker
;; itself never raises.
(define (start-download!)
  (define running (unbox worker-thread-box))
  (when (and running (thread-running? running))
    (error 'start-download! "an update download is already running"))
  (define candidate (unbox candidate-box))
  (unless candidate
    (error 'start-download! "no update is available; run a check first"))
  (state-set! 'phase "downloading")
  (state-set! 'percent 0)
  (state-set! 'message #f)
  (state-set! 'downloadedPath #f)
  (define destination (destination-path (ensure-data-dir!) candidate))
  (define worker
    (thread
     (lambda ()
       (with-handlers ([exn:fail?
                        (lambda (e) (set-update-error! (exn-message e)))])
         (define path (download-with-progress! iris-version candidate destination))
         (state-set! 'phase "downloaded")
         (state-set! 'percent 100)
         (state-set! 'downloadedPath (path->string path))))))
  (set-box! worker-thread-box worker)
  (void))
