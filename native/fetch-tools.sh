#!/usr/bin/env bash
# Installs the pinned host GN binary. Linux x86_64 runners use Chromium's
# official prebuilt GN package; other platforms fall back to building the same
# pinned GN revision from source.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOCK="$ROOT/native/tools.lock"
BUILD_ROOT="$ROOT/out"
GN="$BUILD_ROOT/gn/gn"
STAMP="$BUILD_ROOT/gn/.revision"

[ -f "$LOCK" ] || {
    echo "Missing $LOCK" >&2
    exit 1
}

tool=""
src_url=""
src_rev=""
prebuilt_url=""
prebuilt_sha=""
while IFS='|' read -r name source_url source_rev pre_url pre_sha; do
    case "$name" in
        ""|\#*) continue ;;
    esac
    if [ "$name" != "gn" ]; then
        echo "Unsupported host tool in $LOCK: $name" >&2
        exit 1
    fi
    tool="$name"
    src_url="$source_url"
    src_rev="$source_rev"
    prebuilt_url="$pre_url"
    prebuilt_sha="$pre_sha"
done < "$LOCK"

if [ "$tool" != "gn" ] || [ -z "$src_url" ] ||
   [[ ! "$src_rev" =~ ^[0-9a-f]{40}$ ]] || [ -z "$prebuilt_url" ] ||
   [[ ! "$prebuilt_sha" =~ ^[0-9a-f]{64}$ ]]; then
    echo "Malformed GN entry in $LOCK" >&2
    exit 1
fi

if [ -x "$GN" ] && [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$src_rev" ] &&
   "$GN" --version >/dev/null 2>&1; then
    echo "[skip] gn @ ${src_rev:0:12} ($("$GN" --version))"
    exit 0
fi

TMP="$(mktemp -d "${TMPDIR:-/tmp}/keypdfium-tools.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$BUILD_ROOT/gn"

if [ "$(uname -s)" = "Linux" ] && [ "$(uname -m)" = "x86_64" ] &&
   [ -n "$prebuilt_url" ] && [ -n "$prebuilt_sha" ]; then
    echo "[download] prebuilt gn @ ${src_rev:0:12}"
    curl --fail --location --silent --show-error \
        --retry 5 --retry-delay 5 --retry-connrefused \
        "$prebuilt_url" -o "$TMP/gn.zip"
    echo "$prebuilt_sha  $TMP/gn.zip" | sha256sum -c -
    unzip -p "$TMP/gn.zip" gn > "$TMP/gn"
    chmod 755 "$TMP/gn"
    mv "$TMP/gn" "$GN"
else
    GN_SRC="$ROOT/third_party/gn"
    echo "[fetch] gn source @ ${src_rev:0:12} (full history and tags)"
    if [ ! -d "$GN_SRC/.git" ]; then
        mkdir -p "$(dirname "$GN_SRC")"
        rm -rf "$GN_SRC"
        git init -q "$GN_SRC"
    fi
    if git -C "$GN_SRC" remote get-url origin >/dev/null 2>&1; then
        git -C "$GN_SRC" remote set-url origin "$src_url"
    else
        git -C "$GN_SRC" remote add origin "$src_url"
    fi
    if [ "$(git -C "$GN_SRC" rev-parse HEAD 2>/dev/null || true)" != "$src_rev" ]; then
        if ! git -C "$GN_SRC" fetch --tags origin "$src_rev"; then
            git -C "$GN_SRC" fetch --tags origin
        fi
        if [ "$(git -C "$GN_SRC" rev-parse --is-shallow-repository 2>/dev/null || echo false)" = true ]; then
            git -C "$GN_SRC" fetch --unshallow --tags origin "$src_rev"
        fi
        git -C "$GN_SRC" checkout -q --detach "$src_rev"
    fi
    if [ "$(git -C "$GN_SRC" rev-parse HEAD)" != "$src_rev" ]; then
        echo "ERROR: gn expected $src_rev" >&2
        exit 1
    fi

    echo "[build] gn source @ ${src_rev:0:12}"
    host_platform=linux
    if [ "$(uname -s)" = "Darwin" ]; then host_platform=darwin; fi
    host_cxx="${CXX:-}"
    if [ -z "$host_cxx" ]; then
        for candidate in clang++ g++ c++; do
            if command -v "$candidate" >/dev/null 2>&1; then
                host_cxx="$candidate"
                break
            fi
        done
    fi
    if [ -z "$host_cxx" ]; then
        echo "No host C++ compiler (clang++, g++ or c++) found for building gn" >&2
        exit 1
    fi
    host_flags=(--platform="$host_platform" --host="$host_platform" --out-path="$BUILD_ROOT/gn" --allow-warnings)
    # Termux clang++ defaults to linking libc++_shared, which gn's build
    # template does not expect.
    if [ "${TERMUX_VERSION:-}" != "" ] || [ -d /data/data/com.termux ]; then
        host_flags+=(--no-static-libstdc++)
    fi
    (cd "$GN_SRC" && CXX="$host_cxx" LD="${LD:-$host_cxx}" python3 build/gen.py "${host_flags[@]}")
    ninja -C "$BUILD_ROOT/gn" gn
fi

[ -x "$GN" ] || {
    echo "ERROR: GN was not installed at $GN" >&2
    exit 1
}
echo "$src_rev" > "$STAMP"
echo "[ready] gn @ ${src_rev:0:12} ($("$GN" --version))"
