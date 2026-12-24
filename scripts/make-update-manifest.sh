#!/usr/bin/env bash
# Build update-manifest.json for a release and sign it — the family
# signed-wrapper format every rivet/distribution client verifies (see
# racket/iris/update.rkt).
#
#   scripts/make-update-manifest.sh <tag> <dist-dir> [key-path]
#
#   <tag>       release tag, e.g. v0.1.0 (must match VERSION)
#   <dist-dir>  directory holding the release artifacts the pipeline built:
#                 iris-<ver>-windows-x64.zip   (portable payload)
#                 iris-<ver>-windows-x64.msi   (the installer the host runs)
#   <key-path>  Ed25519 private key: PKCS#8 DER (base64-decoded
#               UPDATE_ED25519_PRIVATE_KEY_B64, what CI passes) or PEM.
#               Env fallbacks: UPDATE_KEY_PATH, then the keys vault.
#
# Signing, hashing, schema validation and the wrapper format live in
# `raco rivet sign-manifest`; this wrapper owns Iris's two artifacts, its
# identity, and the trust-root guard that refuses a key installed clients
# do not trust. macOS joins the feed with its zip when that host ships.
set -euo pipefail

TAG="${1:?usage: make-update-manifest.sh <tag> <dist-dir> [key-path]}"
DIST="${2:?usage: make-update-manifest.sh <tag> <dist-dir> [key-path]}"
KEY="${3:-${UPDATE_KEY_PATH:-}}"
# pwd -W (Git Bash) yields a Windows path Racket can open; elsewhere pwd.
native_pwd() { local w; w="$(pwd -W 2>/dev/null)" && [[ "$w" == *[A-Za-z]:* ]] && echo "$w" || pwd; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && native_pwd)"
DIST="$(cd "$DIST" && native_pwd)"
KEY="$(cd "$(dirname "$KEY")" && native_pwd)/$(basename "$KEY")"
cd "$ROOT"

VERSION="${TAG#v}"
[[ "$VERSION" == "$(tr -d '[:space:]' < VERSION)" ]] || {
  echo "error: tag $TAG does not match VERSION" >&2
  exit 1
}
for suffix in zip msi; do
  [[ -s "$DIST/iris-$VERSION-windows-x64.$suffix" ]] || {
    echo "error: missing release artifact iris-$VERSION-windows-x64.$suffix in $DIST" >&2
    exit 1
  }
done

# Trust-root guard first, before any raco dependency: the signing key must
# be the pair of the public key embedded in the updater. Fails when the
# key is absent, so an unsigned feed can never be produced.
if [[ -z "$KEY" ]]; then
  VAULT="${KEYS_VAULT:-$HOME/Sync/Keys/keys}"
  [[ -x "$VAULT" ]] || { echo "error: no signing key (pass a key path or set UPDATE_KEY_PATH)" >&2; exit 1; }
  KEY="$(mktemp "${TMPDIR:-/tmp}/iris-key-XXXXXX")"
  trap 'rm -f "$KEY"' EXIT
  "$VAULT" get iris UPDATE_ED25519_PRIVATE_KEY_B64 | base64 -d > "$KEY"
fi
KEY_B64="$(base64 -w0 < "$KEY" 2>/dev/null || base64 < "$KEY" | tr -d '\n')"
if head -c 30 "$KEY" | grep -q "BEGIN"; then
  # PEM input needs OpenSSL 3 (macOS ships LibreSSL, which cannot do Ed25519)
  OPENSSL_BIN="${OPENSSL_BIN:-openssl}"
  "$OPENSSL_BIN" version | grep -q "OpenSSL 3" || {
    echo "error: OpenSSL 3.x required for PEM keys (or pass DER)" >&2; exit 1; }
  KEY_DER="$(mktemp "${TMPDIR:-/tmp}/iris-key-XXXXXX.der")"
  trap 'rm -f "$KEY" "$KEY_DER"' EXIT
  "$OPENSSL_BIN" pkey -in "$KEY" -outform DER -out "$KEY_DER"
else
  KEY_DER="$KEY"
fi
UPDATE_ED25519_PRIVATE_KEY_B64="$(base64 -w0 < "$KEY_DER" 2>/dev/null || base64 < "$KEY_DER" | tr -d '\n')" \
  racket scripts/check-update-signing-key.rkt

APP_ID="$(sed -nE 's/.*\(identifier \. "([^"]+)"\).*/\1/p' rivet.rktd | head -n1)"
BUILD="$(sed -nE 's/.*\(build \. ([0-9]+)\).*/\1/p' rivet.rktd | head -n1)"
KEY_ID="$(sed -n 's/^(define update-key-id "\([^"]*\)".*/\1/p' racket/iris/update.rkt)"
[[ -n "$APP_ID" && -n "$BUILD" && -n "$KEY_ID" ]] || {
  echo "error: could not read application id/build/key id" >&2
  exit 1
}
BASE_URL="${RELEASE_ASSET_BASE_URL:-https://github.com/turlamai-labs/iris/releases/download/$TAG}"

# Artifact specs are <platform>:<arch>:<installer>:<file>; keep the file
# relative to the repo root so a Windows drive colon cannot be mistaken
# for the optional :<component> field.
REL_ZIP="$(realpath --relative-to="$ROOT" "$DIST/iris-$VERSION-windows-x64.zip")"
REL_MSI="$(realpath --relative-to="$ROOT" "$DIST/iris-$VERSION-windows-x64.msi")"
raco rivet check-release-version "$TAG"
raco rivet sign-manifest \
  --application-id "$APP_ID" \
  --version "$VERSION" \
  --build "$BUILD" \
  --channel stable \
  --base-url "$BASE_URL" \
  --key-id "$KEY_ID" \
  --private-key "$KEY_DER" \
  --output "$DIST/update-manifest.json" \
  --artifact "windows:x64:zip:$REL_ZIP" \
  --artifact "windows:x64:msi:$REL_MSI" \
  --rollback-allowed

echo "manifest: $DIST/update-manifest.json (2 artifacts, application $APP_ID, key-id $KEY_ID)"
