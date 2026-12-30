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
    implementation("com.github.umirtech:KeyPDFium:1.3.0")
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

Public API: `NativePdfium`, `PdfWord`, `PdfLink`, `NativePdfEditor` (pages,
text, objects, annotations, forms, save-as-copy), `NativePdfSignatures` and
`PdfSignatureVerifier` (CMS/PKCS#7 and legacy PKCS#1 verification with
ByteRange checks). Encrypted documents can be opened with UTF-8 password bytes
via `NativePdfium.openWithPasswordBytes`, inspected with
`NativePdfEditor.documentSecurity`, and saved while preserving encryption by
default or with `removeSecurity = true` for an explicit decrypted copy.
`PdfSystemFontCatalog` and `PdfFontMatcher` provide offline system-font metadata,
coverage checks, metric/name ranking, plus native outline similarity and
mixed-run text replacement (`NativePdfEditor.replaceTextWithFallback`) that
keeps the original font for covered characters and embeds a subset of the
fallback font for missing glyphs. Vector shapes expose `listShapes`,
`updateShapeStyle` (solid fill/stroke), and `addVectorShape` (rectangle,
ellipse, line) alongside translate/remove page-object APIs, plus image object
listing. `addShapedText` and `replaceTextWithShaped` use HarfBuzz to shape
complex scripts and embed glyphs through PDFium CID fonts with generated
ToUnicode maps. `PdfFontFingerprinter` and `PdfFontFingerprintPack` build and
match compact offline glyph-outline fingerprints with metadata, license fields,
whole-font aggregate digests, and anchor outline masks. Packs use the signed
KFP2 format: Ed25519 signatures over the payload, verified with
`PdfFontFingerprintPack.verify` against trusted public keys
(`PdfFontPackCrypto` provides key generation/signing helpers for tooling).
No TTF files are stored in packs. The Python generator under
`tools/font-pack-generator/` builds licensed packs from font folders using
fontTools and cryptography; the current KeyPDF release pack key id is
`03fd905901dbdc13`.

## Fork patches

PDFium stays pinned in `native/sources.lock`; KeyPDFium's PDFium changes live
as patch files under `native/patches/pdfium/` and are applied by
`native/build-native.sh`. See `docs/EDITING-ARCHITECTURE.md`.

## Licensing

KeyPDFium's own code is Apache-2.0; see `LICENSE`. Third-party components and
verbatim license texts are listed in `THIRD_PARTY_NOTICES.md` and `LICENSES/`,
and included in the AAR's `META-INF/`.
