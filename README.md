# KeyPDFium

Android library packaging Chromium PDFium and the KeyPDFium JNI bridge as an
AAR.

- **Dependency:** `com.github.umirtech:KeyPDFium:<version>`
- **Package:** `com.umirtech.keypdfium`
- **Native library:** `libkeypdfium.so`
- **ABIs:** `arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`
- **minSdk:** 25
- **License:** Apache-2.0

## Usage

```kotlin
repositories {
    maven { url = uri("https://jitpack.io") }
}

dependencies {
    implementation("com.github.umirtech:KeyPDFium:1.0.0")
}
```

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

Call the API off the main thread; PDFium calls are serialized behind a global
native lock.

Public API: `NativePdfium`, `NativePdfium.OpenResult`, `PdfWord`, `PdfLink`.

## Licensing

KeyPDFium's own code is Apache-2.0; see `LICENSE`. Third-party components and
verbatim license texts are listed in `THIRD_PARTY_NOTICES.md` and `LICENSES/`,
and included in the AAR's `META-INF/`.
