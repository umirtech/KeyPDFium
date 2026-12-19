#!/usr/bin/env bash
# Fetches the exact third-party source revisions pinned in native/sources.lock.
#
# Usage:
#   native/fetch-sources.sh
#   native/fetch-sources.sh third_party/pdfium third_party/icu
set -euo pipefail
export GIT_TERMINAL_PROMPT=0

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOCK="$ROOT/native/sources.lock"
DEST_ROOT="$ROOT/third_party"

[ -f "$LOCK" ] || {
    echo "Missing $LOCK" >&2
    exit 1
}

filter=("$@")
want() {
    [ "${#filter[@]}" -eq 0 ] && return 0
    local p
    for p in "${filter[@]}"; do
        [ "$p" = "$1" ] && return 0
    done
    return 1
}

fetch_one() {
    local path="$1" url="$2" commit="$3"
    local dest="$ROOT/$path"
    local current=""

    if [ -d "$dest/.git" ]; then
        current="$(git -C "$dest" rev-parse HEAD 2>/dev/null || true)"
    elif [ -e "$dest" ] && [ -n "$(ls -A "$dest" 2>/dev/null)" ]; then
        echo "ERROR: $dest exists but is not a git checkout" >&2
        exit 1
    fi

    if [ "$current" = "$commit" ]; then
        echo "[skip] $path @ ${commit:0:12}"
        return 0
    fi

    if [ ! -d "$dest/.git" ]; then
        mkdir -p "$(dirname "$dest")"
        rm -rf "$dest"
        git init -q "$dest"
    fi

    if git -C "$dest" remote get-url origin >/dev/null 2>&1; then
        git -C "$dest" remote set-url origin "$url"
    else
        git -C "$dest" remote add origin "$url"
    fi

    echo "[fetch] $path @ ${commit:0:12}"
    if ! git -C "$dest" fetch --depth 1 origin "$commit"; then
        echo "[fetch] shallow fetch failed; retrying full fetch" >&2
        git -C "$dest" fetch origin
    fi
    git -C "$dest" checkout -q --detach "$commit"

    local got
    got="$(git -C "$dest" rev-parse HEAD)"
    if [ "$got" != "$commit" ]; then
        echo "ERROR: $path expected $commit, got $got" >&2
        exit 1
    fi
}

while IFS='|' read -r path url commit; do
    case "$path" in
        ""|\#*) continue ;;
    esac
    if [ -z "$url" ] || [ -z "$commit" ]; then
        echo "Malformed sources.lock line: $path|$url|$commit" >&2
        exit 1
    fi
    want "$path" || continue
    fetch_one "$path" "$url" "$commit"
done < "$LOCK"

echo "Sources are pinned under $DEST_ROOT"
