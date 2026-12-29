#!/usr/bin/env bash
# Downloads the prebuilt libkeypdfium.so bundle for all four Android ABIs from
# the GitHub Release named in native/native-libs.lock and installs it under
# src/main/jniLibs/. JitPack runs this before publishing the AAR; it never
# fetches or builds PDFium source.
#
# Override KEYPDFIUM_NATIVE_LIBS_BASE_URL to test against a local mirror.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOCK="$ROOT/native/native-libs.lock"
JNI_DIR="$ROOT/src/main/jniLibs"
REPO="${KEYPDFIUM_NATIVE_REPO:-umirtech/KeyPDFium}"
ABIS=(arm64-v8a armeabi-v7a x86 x86_64)

[ -f "$LOCK" ] || {
    echo "Missing $LOCK" >&2
    exit 1
}

TAG="$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$LOCK" | head -n1 | tr -d '[:space:]')"
if [ -z "$TAG" ]; then
    echo "Missing release tag in $LOCK" >&2
    exit 1
fi

BASE_URL="${KEYPDFIUM_NATIVE_LIBS_BASE_URL:-https://github.com/$REPO/releases/download/$TAG}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/keypdfium-native.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

download() {
    local name="$1"
    echo "[download] $BASE_URL/$name"
    # Keep flags compatible with older curl versions (such as the one in
    # JitPack's build image, which lacks --retry-connrefused).
    curl --fail --location --silent --show-error \
        --retry 5 --retry-delay 5 \
        "$BASE_URL/$name" -o "$TMP/$name"
}

download native-libs.zip
download native-libs.sha256

echo "[verify] SHA-256"
(cd "$TMP" && sha256sum -c native-libs.sha256)

ZIP="$TMP/native-libs.zip"
if ! unzip -tq "$ZIP" >/dev/null; then
    echo "ERROR: native-libs.zip is corrupt" >&2
    exit 1
fi

entries="$(unzip -Z1 "$ZIP" | LC_ALL=C sort)"
expected="$(for abi in "${ABIS[@]}"; do printf '%s/libkeypdfium.so\n' "$abi"; done | LC_ALL=C sort)"
if [ "$entries" != "$expected" ]; then
    echo "ERROR: unexpected native-libs.zip contents" >&2
    echo "Expected:" >&2
    printf '%s\n' "$expected" >&2
    echo "Found:" >&2
    printf '%s\n' "$entries" >&2
    exit 1
fi

rm -rf "$JNI_DIR"
mkdir -p "$JNI_DIR"
unzip -q "$ZIP" -d "$JNI_DIR"

for abi in "${ABIS[@]}"; do
    so="$JNI_DIR/$abi/libkeypdfium.so"
    if [ ! -s "$so" ]; then
        echo "ERROR: missing $so after unpack" >&2
        exit 1
    fi
done

echo "Installed prebuilt keypdfium libraries for: ${ABIS[*]}"
