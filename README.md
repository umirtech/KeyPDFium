# KeyPDFium

Android library that packages Chromium PDFium and the KeyPDFium JNI bridge as
an AAR. Native libraries for all four Android ABIs are built by GitHub Actions
and published as release assets; JitPack verifies and packages them into the
AAR without building PDFium source.

- **Group / artifact:** `com.github.umirtech:KeyPDFium`
- **Kotlin package:** `com.umirtech.keypdfium`
- **Native library:** `libkeypdfium.so`
- **ABIs:** `arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`
- **minSdk:** 25
- **Own code license:** Apache-2.0

## Usage

```kotlin
repositories {
    maven { url = uri("https://jitpack.io") }
}

dependencies {
    implementation("com.github.umirtech:KeyPDFium:<version>")
}
```

Version tags use the form `v<major>.<minor>.<patch>` (matching the other
Umirtech libraries). The leading `v` is stripped for the published version,
so the tag `v<major>.<minor>.<patch>` is consumed as
`<major>.<minor>.<patch>`. Verify the published version on JitPack after the
first release build.

```kotlin
if (NativePdfium.init()) {
    val opened = NativePdfium.open(pdfBytes, password)
    if (opened.handle != 0L) {
        try {
            val pages = NativePdfium.pageCount(opened.handle)
            val words = NativePdfium.pageWords(opened.handle, 0)
            val links = NativePdfium.pageLinks(opened.handle, 0)
        } finally {
            NativePdfium.close(opened.handle)
        }
    }
}
```

PDFium has a single global native lock. Call the API off the main thread
(for example on `Dispatchers.IO`).

Public API types: `NativePdfium`, `NativePdfium.OpenResult`, `PdfWord`, and
`PdfLink`.

## Build native libraries from source

Third-party sources are not stored in this repository and there are no Git
submodules. Their exact revisions are pinned in `native/sources.lock`; host
GN is pinned in `native/tools.lock`.

```bash
native/fetch-sources.sh
native/build-native.sh arm64-v8a
```

Without arguments, `native/build-native.sh` builds all four ABIs sequentially.
Each ABI writes `src/main/jniLibs/<abi>/libkeypdfium.so` (ignored by Git).
Requirements: JDK 21, Android SDK with the NDK version pinned in
`native/build-native.sh` and `.github/workflows/native-libs.yml`, Python 3,
Ninja, NASM, curl, unzip, git, and a host C/C++ compiler.

`native/build-native.sh` runs `native/fetch-tools.sh` automatically. On Linux
x86_64, `native/fetch-tools.sh` downloads and SHA-256 verifies the official
prebuilt GN binary pinned in `native/tools.lock`; on other hosts it builds
that same pinned GN revision from source. NASM is provided by the host package
manager and is never built by the project scripts or CI.

## Package locally

```bash
native/fetch-native-libs.sh   # downloads + verifies the native-libs release
VERSION=v<major>.<minor>.<patch> ./gradlew publishToMavenLocal
# or: ./gradlew publishToMavenLocal -Pversion=v<major>.<minor>.<patch>
```

The leading `v` is stripped, so output is written to
`~/.m2/repository/com/github/umirtech/KeyPDFium/<major>.<minor>.<patch>/`.

## Release flow

Workflows run only when a tag is pushed; normal branch pushes, pull requests,
and manual runs never trigger them. A `v*` tag runs **Validate** and
**Library Release**; a `native-v*` tag runs **Validate** and **Native
Libraries**.

1. Update `native/sources.lock` when changing native sources, bump the tag in
   `native/native-libs.lock` (for example `native-v<N>`), and commit/push the
   commit without a tag. Pushing this commit runs no workflow.
2. Push the matching `native-v<N>` tag. It builds all four ABIs, verifies
   16 KB alignment and JNI exports, and creates a GitHub Release with
   `native-libs.zip` and `native-libs.sha256`. After the release is published,
   the workflow deletes its temporary ABI workflow artifacts to save GitHub
   Actions storage. These `native-v<N>` tags are internal native-bundle
   identifiers, not library versions.
3. Push a library tag such as `v<major>.<minor>.<patch>` (must not start with
   `native-v`). The **Library Release** workflow strips the leading `v`,
   fetches the pinned native bundle, and builds/verifies the AAR as version
   `<major>.<minor>.<patch>`. Then request `<major>.<minor>.<patch>` on JitPack
   (JitPack maps it to the `v<major>.<minor>.<patch>` tag); it downloads
   `native-libs.zip`, verifies its SHA-256, and publishes the AAR with
   `VERSION=v<major>.<minor>.<patch>` stripped to `<major>.<minor>.<patch>`.

Consumers depend on `com.github.umirtech:KeyPDFium:<version>` for tag
`v<version>`.

## Licensing

KeyPDFium's own code is Apache-2.0; see `LICENSE`. Third-party components and
verbatim license texts are listed in `THIRD_PARTY_NOTICES.md` and `LICENSES/`.
The AAR includes consumer-visible copies in `META-INF/` (inside `classes.jar`):
`LICENSE-KeyPDFium.txt`, `NOTICE-KeyPDFium.txt`,
`THIRD_PARTY_NOTICES-KeyPDFium.md`, and `META-INF/licenses/`.
