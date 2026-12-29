# Third-Party Notices

KeyPDFium's own code is licensed under Apache-2.0; see `LICENSE`.

The files in `LICENSES/` are verbatim copies of third-party license texts.
`Apache-2.0.txt` is shared by the Apache-2.0 components. If a component's
upstream license differs from the summary below, the upstream text in
`LICENSES/` controls.

PDFium and the libraries in the first table are compiled into
`libkeypdfium.so`. The second table lists sources and build tools that are
not part of the AAR's runtime payload.

## Shipped in the AAR

| Component | Version / revision | License | License text |
|---|---|---|---|
| PDFium core (including built-in CMap and Foxit font resources) | chromium/8154 (0e1e2a6f7b72) | BSD-3-Clause / Apache-2.0 | `LICENSES/PDFium.txt` |
| FreeType | 2.14.3 | FTL | `LICENSES/FreeType.txt` |
| Anti-Grain Geometry (AGG) | 2.3 | AGG License | `LICENSES/AGG.txt` |
| Little CMS (lcms2) | 2.19.1 | MIT | `LICENSES/lcms2.txt` |
| OpenJPEG | 2.5.4 | BSD-2-Clause | `LICENSES/OpenJPEG.txt` |
| libjpeg-turbo | 3.1.0 | IJG / BSD-3-Clause / zlib | `LICENSES/libjpeg-turbo.txt` |
| zlib (Chromium fork) | 1.3.2.1-motley | Zlib | `LICENSES/zlib.txt` |
| ICU (International Components for Unicode) | 78.2 | Unicode-3.0 | `LICENSES/ICU.txt` |
| Abseil C++ | 56722f9eb6f4 | Apache-2.0 | `LICENSES/Apache-2.0.txt` |
| fast_float | 8.3.2 | MIT | `LICENSES/fast_float-MIT.txt` |
| Brotli | 1.2.0 | MIT | `LICENSES/Brotli.txt` |
| libyuv | 1974 (1e2e3a359936) | BSD-3-Clause | `LICENSES/libyuv.txt`, `LICENSES/libyuv-PATENTS.txt` |
| HarfBuzz | 14.5.0 (ff36703b9501) | MIT-Modern-Variant | `LICENSES/HarfBuzz.txt` |
| Highway | 1.4.0 (2607d3b5b011) | Apache-2.0 / BSD-3-Clause / CC0-1.0 | `LICENSES/Highway.txt` |
| Dragonbox | 1.1.3 (beeeef91cf6f) | Apache-2.0-with-LLVM-Exception / BSL-1.0 | `LICENSES/Dragonbox-Apache2-LLVM.txt`, `LICENSES/Dragonbox-Boost.txt` |
| cpu_features | 0.11.0 (81d13c49649f) | Apache-2.0 / BSD-3-Clause | `LICENSES/cpu_features.txt` |

## Source/build-only components

These components are present in the fetched source/build tree or are used to
build the native library but are not part of the AAR's runtime payload.

| Component | Revision | License | License text |
|---|---|---|---|
| libpng | 1.6.58 (0179a807421c) | Libpng-2.0 | `LICENSES/libpng.txt` |
| Chromium build scripts | 0c62137b8623 | BSD-3-Clause | `LICENSES/Chromium.txt` |
| libtiff (PDFium-bundled, XFA builds) | 4.7.2 (PDFium chromium/8154) | libtiff | `LICENSES/libtiff.txt` |
| Noto Sans CJK (PDFium test fixture) | Noto Sans CJK V2.001 | OFL-1.1 | `LICENSES/NotoSansCJK-OFL.txt` |
| Noto Sans Bengali (PDFium test fixtures) | V2.003, V3.011 | OFL-1.1 | `LICENSES/NotoSansCJK-OFL.txt` |
| C++ Big Integer (PDFium-bundled, XFA builds) | 2010.04.30 (PDFium chromium/8154) | Public domain | `LICENSES/bigint-public-domain.txt` |

## Gradle runtime dependencies

These dependencies are declared by the library POM and are not bundled inside
the AAR.

| Component | Version | License | License text |
|---|---|---|---|
| Kotlin standard library | 2.2.10 | Apache-2.0 | `LICENSES/Apache-2.0.txt` |
| Bouncy Castle (bcprov-jdk18on, bcpkix-jdk18on, bcutil-jdk18on) | 1.87 | MIT | `LICENSES/BouncyCastle-MIT.txt` |
