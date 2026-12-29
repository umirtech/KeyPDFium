#!/usr/bin/env bash
# Builds libkeypdfium.so per ABI from upstream Chromium PDFium source.
# One ABI at a time, sequentially (never parallel). Usage:
#   native/build-native.sh [abi...]
# Default: all four ABIs in order (arm64-v8a, armeabi-v7a, x86, x86_64).
#
# Pipeline per ABI:
#   1. GN generates an Android build from third_party/pdfium (root target
#      //:pdfium, complete static library) using the installed NDK toolchain.
#   2. ninja builds obj/libpdfium.a.
#   3. NDK clang++ compiles our JNI bridge keypdfium.cpp, statically links
#      libpdfium.a + static libc++, strips, and writes the result to
#      src/main/jniLibs/<abi>/libkeypdfium.so (16 KB aligned).
#
# Third-party sources are fetched into third_party/ at the exact revisions in
# native/sources.lock by native/fetch-sources.sh. On Linux x86_64 runners,
# native/fetch-tools.sh downloads Chromium's prebuilt GN binary pinned in
# native/tools.lock; other hosts build that pinned GN revision from source.
# NASM comes from the host package manager. No prebuilt third-party .so is
# checked in or downloaded.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"

local_prop() {
    [ -f "$ROOT/local.properties" ] || return 0
    sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$ROOT/local.properties" | tail -n1
}

find_prebuilt() {
    local d name
    for d in "$1/toolchains/llvm/prebuilt"/*; do
        [ -x "$d/bin/clang++" ] || continue
        name="$(basename "$d")"
        echo "$name"
        return 0
    done
    return 1
}

# Resolve Android SDK + NDK dynamically (env, local.properties, common paths).
SDK_BASE="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$(local_prop sdk.dir)}}"
if [ -z "${SDK_BASE:-}" ] || [ ! -d "$SDK_BASE" ]; then
    if [ -d /opt/android-sdk ]; then SDK_BASE=/opt/android-sdk
    elif [ -d /tmp/android-sdk ]; then SDK_BASE=/tmp/android-sdk
    elif [ -d "$HOME/android-sdk" ]; then SDK_BASE="$HOME/android-sdk"
    else SDK_BASE=""; fi
fi
# Prefer the pinned NDK installed under the SDK. GitHub runners export an
# older preinstalled NDK through ANDROID_NDK_HOME, which must not win over the
# version this project builds against.
PINNED_NDK_VERSION="${NDK_VERSION:-30.0.16248370}"
NDK=""
NDK_VER=""
if [ -n "$SDK_BASE" ] && [ -d "$SDK_BASE/ndk/$PINNED_NDK_VERSION/toolchains/llvm/prebuilt" ]; then
    NDK="$SDK_BASE/ndk/$PINNED_NDK_VERSION"
    NDK_VER="$PINNED_NDK_VERSION"
elif [ -n "$SDK_BASE" ] && [ -n "${NDK_VERSION:-}" ]; then
    echo "Requested NDK $NDK_VERSION not found under $SDK_BASE/ndk" >&2
    exit 1
fi
if [ -z "$NDK" ]; then
    NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
    if [ -z "$NDK" ] || [ ! -d "$NDK/toolchains/llvm/prebuilt" ]; then
        NDK=""
    fi
fi
if [ -z "$NDK" ] && [ -n "$SDK_BASE" ] && [ -d "$SDK_BASE/ndk" ]; then
    ndk_dirs=()
    while IFS= read -r line; do
        [ -n "$line" ] && ndk_dirs+=("$line")
    done < <(ls -1 "$SDK_BASE/ndk" 2>/dev/null | sort -V)
    if [ "${#ndk_dirs[@]}" -gt 0 ]; then
        NDK_VER="${ndk_dirs[${#ndk_dirs[@]}-1]}"
        NDK="$SDK_BASE/ndk/$NDK_VER"
    fi
fi
if [ -z "$NDK" ] || [ ! -d "$NDK/toolchains/llvm/prebuilt" ]; then
    echo "No Android NDK found. Install NDK $PINNED_NDK_VERSION via SDK Manager," >&2
    echo "or set ANDROID_NDK_HOME / ANDROID_HOME to your SDK/NDK." >&2
    exit 1
fi
[ -n "$NDK_VER" ] || NDK_VER="$(basename "$NDK")"
if [ -z "${SDK_BASE:-}" ] || [ ! -d "$SDK_BASE" ]; then
    SDK_BASE="$(cd "$NDK/../.." && pwd)"
fi
PREBUILT="$(find_prebuilt "$NDK" || true)"
if [ -z "$PREBUILT" ]; then
    echo "No usable NDK clang++ found under $NDK/toolchains/llvm/prebuilt" >&2
    exit 1
fi
TC="$NDK/toolchains/llvm/prebuilt/$PREBUILT/bin"
CLANG_VERSION="$("$TC/clang++" -dumpversion | cut -d. -f1)"
echo "NDK=$NDK_VER ($PREBUILT, clang $CLANG_VERSION, SDK=$SDK_BASE)"

PDFIUM="$ROOT/third_party/pdfium"
BUILD_ROOT="$ROOT/out"
JNI_OUT="$ROOT/src/main/jniLibs"
CPP_DIR="$ROOT/src/main/cpp"
PATCH_DIR="$ROOT/native/patches/pdfium"
GN="$BUILD_ROOT/gn/gn"
NASM_BIN=""

# --- Vendor layout check + generated shims (ignored by git) ---------------

require_host_tools() {
    local tool
    for tool in python3 ninja curl unzip sha256sum git; do
        if ! command -v "$tool" >/dev/null 2>&1; then
            echo "Missing required host build tool '$tool' (needed to build PDFium from source)." >&2
            echo "Install the host build tools (including ninja and nasm) or provide prebuilt libkeypdfium.so files in src/main/jniLibs/." >&2
            exit 1
        fi
    done
}

ensure_tools() {
    "$ROOT/native/fetch-tools.sh"
    NASM_BIN="$(command -v nasm || true)"
    if [ -z "$NASM_BIN" ]; then
        echo "Missing required host assembler 'nasm'. Install it from the package manager (for example apt-get install nasm or pkg install nasm)." >&2
        exit 1
    fi
    echo "Tools: $("$GN" --version), $("$NASM_BIN" -v | head -n1) ($NASM_BIN)"
}

ensure_sources() {
    "$ROOT/native/fetch-sources.sh"
}

apply_pdfium_patches() {
    [ -d "$PATCH_DIR" ] || return 0
    shopt -s nullglob
    local patches=("$PATCH_DIR"/*.patch)
    shopt -u nullglob
    if [ "${#patches[@]}" -eq 0 ]; then
        return 0
    fi
    for patch in "${patches[@]}"; do
        if git -C "$PDFIUM" apply --reverse --check "$patch" >/dev/null 2>&1; then
            continue
        fi
        echo "Applying PDFium fork patch: $(basename "$patch")"
        git -C "$PDFIUM" apply "$patch"
    done
}

setup_pdfium_layout() {
    ln -sfn ../chromium-build "$PDFIUM/build"
    mkdir -p "$PDFIUM/third_party/freetype" "$PDFIUM/third_party/fast_float" \
        "$PDFIUM/third_party/dragonbox" "$PDFIUM/third_party/harfbuzz" \
        "$PDFIUM/third_party/highway" \
        "$PDFIUM/third_party/test_fonts" "$PDFIUM/third_party/catapult/tracing"
    ln -sfn ../../abseil-cpp "$PDFIUM/third_party/abseil-cpp"
    ln -sfn ../../brotli "$PDFIUM/third_party/brotli"
    ln -sfn ../../icu "$PDFIUM/third_party/icu"
    ln -sfn ../../libjpeg-turbo "$PDFIUM/third_party/libjpeg_turbo"
    ln -sfn ../../libpng "$PDFIUM/third_party/libpng"
    ln -sfn ../../libyuv "$PDFIUM/third_party/libyuv"
    ln -sfn ../../zlib "$PDFIUM/third_party/zlib"
    ln -sfn ../../../dragonbox "$PDFIUM/third_party/dragonbox/src"
    ln -sfn ../../../fast_float "$PDFIUM/third_party/fast_float/src"
    ln -sfn ../../../freetype2 "$PDFIUM/third_party/freetype/src"
    ln -sfn ../../../harfbuzz "$PDFIUM/third_party/harfbuzz/src"
    ln -sfn ../../../highway "$PDFIUM/third_party/highway/src"
    ln -sfn ../../../cpu_features "$PDFIUM/third_party/cpu_features/src"
    rm -f "$PDFIUM/third_party/fp16/src"

    # Chromium's M159 BUILD.gn templates add an unused libc++ modules
    # dependency to every Clang target. This project links the NDK's libc++
    # (use_custom_libcxx=false), so provide an empty target instead of
    # fetching Chromium's separate //buildtools checkout.
    rm -rf "$PDFIUM/buildtools"
    mkdir -p "$PDFIUM/buildtools/third_party/libc++"
    cat > "$PDFIUM/buildtools/third_party/libc++/BUILD.gn" <<'GN'
# Generated by native/build-native.sh for use_custom_libcxx=false builds.
group("all_modules") {}
GN

    # SIMDUTF is only used by PDFium's embedder test harness, not libpdfium.
    # Provide an empty target so GN can parse the test-only build files
    # without fetching another third-party checkout.
    rm -rf "$PDFIUM/third_party/simdutf"
    mkdir -p "$PDFIUM/third_party/simdutf"
    cat > "$PDFIUM/third_party/simdutf/BUILD.gn" <<'GN'
# Generated by native/build-native.sh for builds without PDFium tests.
group("simdutf") {}
GN

    # PDFium's x86/x86_64 libjpeg-turbo build expects a Chromium
    # //third_party/nasm target, which would compile NASM through Chromium's
    # Linux host toolchain. Generate an equivalent interface shim instead;
    # ensure_tools() provides the host NASM executable from the system package
    # manager.
    rm -rf "$PDFIUM/third_party/nasm"
    mkdir -p "$PDFIUM/third_party/nasm"
    cat > "$PDFIUM/third_party/nasm/nasm_assemble.gni" <<'GNI'
# Generated by native/build-native.sh. Provides the same nasm_assemble()
# interface as Chromium's //third_party/nasm/nasm_assemble.gni, but invokes
# the host NASM executable installed by the package manager.

declare_args() {
  pdfium_nasm_path = ""
}

assert(pdfium_nasm_path != "",
       "Set pdfium_nasm_path to the host NASM executable")

if ((is_mac || is_ios) && (current_cpu == "x86" || current_cpu == "x64")) {
  if (current_cpu == "x86") {
    _nasm_flags = [ "-fmacho32" ]
  } else {
    _nasm_flags = [ "-fmacho64" ]
  }
} else if (is_posix || is_fuchsia) {
  if (current_cpu == "x86") {
    _nasm_flags = [ "-felf32" ]
  } else if (current_cpu == "x64") {
    _nasm_flags = [
      "-DPIC",
      "-felf64",
    ]
  }
} else if (is_win) {
  if (current_cpu == "x86") {
    _nasm_flags = [
      "-DPREFIX",
      "-fwin32",
    ]
  } else if (current_cpu == "x64") {
    _nasm_flags = [ "-fwin64" ]
  }
}

template("nasm_assemble") {
  assert(defined(invoker.sources), "Need sources defined for $target_name")
  assert(current_cpu == "x86" || current_cpu == "x64")

  action_name = "${target_name}_action"
  source_set_name = target_name

  action_foreach(action_name) {
    visibility = [ ":$source_set_name" ]

    forward_variables_from(invoker,
                           [
                             "sources",
                             "inputs",
                             "deps",
                           ])

    if (!defined(inputs)) {
      inputs = []
    }
    inputs += [ pdfium_nasm_path ]

    if (!defined(deps)) {
      deps = []
    }

    script = "//build/gn_run_binary.py"
    args = [ pdfium_nasm_path ] + _nasm_flags

    if (defined(invoker.nasm_flags)) {
      args += invoker.nasm_flags
    }

    if (defined(invoker.include_dirs)) {
      foreach(include, invoker.include_dirs) {
        args += [ "-I" + rebase_path(include, root_build_dir) + "/" ]
      }
    }

    args += [
      "-I./",
      "-I" + rebase_path("//", root_build_dir),
      "-I" + rebase_path(root_gen_dir, root_build_dir) + "/",
    ]

    if (defined(invoker.defines)) {
      foreach(def, invoker.defines) {
        args += [ "-D$def" ]
      }
    }

    outputs = [ "$target_out_dir/$source_set_name/{{source_name_part}}.o" ]
    args += [
      "-MD",
      rebase_path(outputs[0] + ".d", root_build_dir),
      "-o",
      rebase_path(outputs[0], root_build_dir),
      "{{source}}",
    ]

    depfile = outputs[0] + ".d"
  }

  static_library(source_set_name) {
    if (defined(invoker.visibility)) {
      visibility = invoker.visibility
    }

    if (defined(invoker.all_dependent_configs)) {
      all_dependent_configs = invoker.all_dependent_configs
    }

    sources = get_target_outputs(":$action_name")
    public = []
    deps = [ ":$action_name" ]
  }
}
GNI

    local gclient="$ROOT/third_party/chromium-build/config/gclient_args.gni"
    mkdir -p "$(dirname "$gclient")"
    cat > "$gclient" <<'EOF'
# Generated for standalone PDFium build (no gclient sync).
android_ndk_version = "2@30.0.16248370"
build_with_chromium = false
checkout_android = false
checkout_android_prebuilts_build_tools = false
checkout_arm = false
checkout_arm64 = false
checkout_clang_coverage_tools = false
checkout_fuchsia = false
checkout_ios = false
checkout_libpng = true
checkout_linux = true
checkout_mac = false
checkout_mips = false
checkout_mips64 = false
checkout_nacl = false
checkout_rust = false
checkout_skia = false
checkout_src_internal = false
checkout_win = false
checkout_x64 = true
checkout_x86 = true
EOF

    # Chromium's Android config hardcodes the NDK at
    # //third_party/android_toolchain/ndk and expects a Linux x86_64 host
    # prebuilt directory. Point that path at the installed NDK while supporting
    # hosts whose NDK prebuilt directory has a different name (for example
    # Termux on Android arm64).
    local ndk_link="$PDFIUM/third_party/android_toolchain/ndk"
    local ndk_toolchain="$ndk_link/toolchains/llvm/prebuilt/linux-x86_64"
    rm -rf "$PDFIUM/third_party/android_toolchain"
    mkdir -p "$(dirname "$ndk_toolchain")"
    ln -sfn "$NDK/toolchains/llvm/prebuilt/$PREBUILT" "$ndk_toolchain"

    # Chromium M159's build config assumes Clang 24 features, while NDK r30
    # ships Clang 21. Drop the unsupported -fdiagnostics-show-inlining-chain,
    # -fno-lifetime-dse, and -fsanitize-ignore-for-ubsan-feature flags from the
    # ignored build-config checkout while keeping the rest of its hardening.
    python3 - "$ROOT/third_party/chromium-build" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])

compiler = root / "config/compiler/BUILD.gn"
text = compiler.read_text()
marker = "native/build-native.sh: unsupported by NDK Clang 21"
if marker not in text:
    for flag in (
        'cflags += [ "-fdiagnostics-show-inlining-chain" ]',
        'cflags += [ "-fno-lifetime-dse" ]',
    ):
        text = text.replace(flag, "# " + marker + "\n      # " + flag)
    compiler.write_text(text)

sanitizers = root / "config/sanitizers/sanitizers.gni"
text = sanitizers.read_text()
needle = '        "-fsanitize-ignore-for-ubsan-feature=${invoker.sanitizer}",\n'
if needle in text:
    text = text.replace(
        needle,
        "        # " + marker + ": unsupported flag\n",
    )
    sanitizers.write_text(text)
PY

    local fonts_build="$PDFIUM/third_party/test_fonts/BUILD.gn"
    if [ ! -f "$fonts_build" ]; then
        printf 'group("test_fonts") {}\n' > "$fonts_build"
    fi
    local catapult_build="$PDFIUM/third_party/catapult/tracing/BUILD.gn"
    if [ ! -f "$catapult_build" ]; then
        printf 'group("convert_chart_json") {}\n' > "$catapult_build"
    fi
}

gn_args_for() {
    local gn_cpu="$1"
    cat <<EOF
target_os = "android"
target_cpu = "$gn_cpu"
is_debug = false
is_component_build = false
symbol_level = 0
dcheck_always_on = false
is_clang = true
use_custom_libcxx = false
use_custom_libcxx_for_host = false
use_sysroot = false
treat_warnings_as_errors = false
enable_rust = false
clang_use_chrome_plugins = false
clang_base_path = "$NDK/toolchains/llvm/prebuilt/$PREBUILT"
android_sdk_root = "$SDK_BASE"
default_min_sdk_version = 25
pdf_enable_v8 = false
pdf_enable_xfa = false
pdf_enable_freetype = true
pdf_bundle_freetype = true
pdf_enable_brotli = true
pdf_enable_fontations = false
pdf_enable_rust_bmp = false
pdf_enable_rust_jpeg = false
pdf_enable_rust_png = false
pdf_use_agg = true
pdf_use_libyuv = true
pdf_use_skia = false
pdf_use_partition_alloc = false
pdf_is_complete_lib = true
pdf_is_standalone = false
use_siso = false
use_thin_lto = false
use_ml_inliner = false
clang_version = "$CLANG_VERSION"
EOF
    # NASM is only referenced by libjpeg-turbo's x86/x86_64 SIMD targets.
    if [ "$gn_cpu" = "x86" ] || [ "$gn_cpu" = "x64" ]; then
        echo "pdfium_nasm_path = \"$NASM_BIN\""
    fi
}

build_pdfium() {
    local abi="$1" gn_cpu="$2"
    local build_dir="$BUILD_ROOT/pdfium-$abi"
    mkdir -p "$build_dir"
    gn_args_for "$gn_cpu" > "$build_dir/args.gn"
    echo "=== [$abi] GN gen (target_cpu=$gn_cpu) ==="
    "$GN" gen "$build_dir" --root="$PDFIUM" --root-target=//:pdfium \
        --script-executable="$(command -v python3)"
    echo "=== [$abi] ninja //:pdfium ==="
    ninja -C "$build_dir" pdfium
}

link_bridge() {
    local abi="$1" triple="$2"
    local build_dir="$BUILD_ROOT/pdfium-$abi"
    local lib="$build_dir/obj/libpdfium.a"
    if [ ! -f "$lib" ]; then
        echo "Missing $lib (pdfium build failed?)"
        exit 1
    fi
    local out_dir="$JNI_OUT/$abi"
    mkdir -p "$out_dir"
    local out="$out_dir/libkeypdfium.so"
    local cc="$TC/${triple}25-clang++"
    local pdfium_rev
    pdfium_rev="$(git -C "$PDFIUM" rev-parse --short=12 HEAD)"
    local sources=("$CPP_DIR"/*.cpp)
    echo "=== [$abi] compiling bridge + linking libpdfium.a ($(du -h "$lib" | cut -f1)) ==="
    "$cc" -shared -fPIC -O2 -DANDROID -std=c++17 \
        -DKEYPDFIUM_PDFIUM_REVISION="\"$pdfium_rev\"" \
        -fvisibility=hidden -fvisibility-inlines-hidden \
        -ffunction-sections -fdata-sections \
        -I"$PDFIUM/public" \
        -I"$PDFIUM/third_party/harfbuzz/src/src" \
        -I"$CPP_DIR" \
        "${sources[@]}" \
        "$lib" \
        -Wl,--exclude-libs,ALL \
        -Wl,--gc-sections \
        -Wl,-z,max-page-size=16384 \
        -Wl,-z,common-page-size=16384 \
        -static-libstdc++ \
        -ljnigraphics -llog -ldl -lm \
        -o "$out"
    "$TC/llvm-strip" --strip-unneeded "$out"

    echo "--- [$abi] verify ---"
    "$TC/llvm-readelf" -h "$out" | grep -E 'Machine|Class'
    "$TC/llvm-readelf" -l "$out" | awk '/LOAD/ {print $0}' | head -4
    if "$TC/llvm-readelf" -l "$out" | awk '/LOAD/ {print $NF}' | grep -qv '^0x4000$'; then
        echo "ERROR: [$abi] non-16KB LOAD alignment"; exit 1
    fi
    "$TC/llvm-readelf" -d "$out" | grep -E 'NEEDED'
    if "$TC/llvm-readelf" -d "$out" | grep -E 'NEEDED.*(c\+\+_shared|modpdfium|libpdfium)'; then
        echo "ERROR: [$abi] linked against forbidden shared runtime"; exit 1
    fi
    local jni_count editor_count signature_count
    jni_count=$("$TC/llvm-nm" -D --defined-only "$out" | grep -c 'Java_com_umirtech_keypdfium_NativePdfium_')
    editor_count=$("$TC/llvm-nm" -D --defined-only "$out" | grep -c 'Java_com_umirtech_keypdfium_NativePdfEditor_')
    signature_count=$("$TC/llvm-nm" -D --defined-only "$out" | grep -c 'Java_com_umirtech_keypdfium_NativePdfSignatures_')
    echo "[$abi] JNI symbols: NativePdfium=$jni_count NativePdfEditor=$editor_count NativePdfSignatures=$signature_count"
    if [ "$jni_count" -lt 9 ]; then
        echo "ERROR: [$abi] expected 9+ NativePdfium JNI exports"; exit 1
    fi
    if [ "$editor_count" -lt 3 ]; then
        echo "ERROR: [$abi] expected 3+ NativePdfEditor JNI exports"; exit 1
    fi
    if [ "$signature_count" -lt 1 ]; then
        echo "ERROR: [$abi] expected 1+ NativePdfSignatures JNI exports"; exit 1
    fi
    echo "=== [$abi] OK: $out ($(du -h "$out" | cut -f1)) ==="
}

require_host_tools
ensure_tools
ensure_sources
apply_pdfium_patches
setup_pdfium_layout

ABIS="${*:-arm64-v8a armeabi-v7a x86 x86_64}"
for abi in $ABIS; do
    case "$abi" in
        arm64-v8a)
            build_pdfium "$abi" arm64
            link_bridge "$abi" aarch64-linux-android
            ;;
        armeabi-v7a)
            build_pdfium "$abi" arm
            link_bridge "$abi" armv7a-linux-androideabi
            ;;
        x86)
            build_pdfium "$abi" x86
            link_bridge "$abi" i686-linux-android
            ;;
        x86_64)
            build_pdfium "$abi" x64
            link_bridge "$abi" x86_64-linux-android
            ;;
        *) echo "unknown ABI: $abi"; exit 1 ;;
    esac
done
echo "ALL DONE"
