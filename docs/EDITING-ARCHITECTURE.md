# KeyPDFium Editing Architecture

This document records the implementation architecture and the robustness rules
derived from PDF editing ecosystem research. PdfCraft is used only as a
behavioral reference; no PdfCraft code, tests, strings, or assets are copied.

## Goals

- Keep KeyPDFium's existing read-only `NativePdfium` API compatible.
- Extend KeyPDFium with real PDF editing and signature verification.
- Save modifications as a new PDF copy by default; never overwrite originals.
- Keep all processing local and offline.
- Structure native code, Kotlin API, and KeyPDF UI into independently owned
  modules so subagents can work from shallow clones.

## Module boundaries

### KeyPDFium native (`src/main/cpp/`)

- `keypdfium.cpp`: existing read API and document handle table.
- `keypdfium_internal.h`: shared mutex, document table access, init helper.
- `keypdfium_edit.cpp`: edit session lifecycle and text-object spike APIs.
- Future modules:
  - `keypdfium_pages.cpp`
  - `keypdfium_objects.cpp`
  - `keypdfium_text.cpp`
  - `keypdfium_annotations.cpp`
  - `keypdfium_forms.cpp`
  - `keypdfium_save.cpp`
  - `keypdfium_signatures.cpp`

Every native module serializes PDFium access on `keypdfium::g_mutex` and
resolves document handles through `FindDoc()`.

### KeyPDFium Kotlin API (`src/main/java/com/umirtech/keypdfium/`)

- `NativePdfium.kt`: read API (stable).
- `NativePdfEditor.kt`: editing API.
- `PdfEditModels.kt`: data models shared by app layers.
- Future:
  - `edit/PageEditor.kt`
  - `edit/ObjectEditor.kt`
  - `edit/AnnotationEditor.kt`
  - `edit/FormEditor.kt`
  - `sign/NativePdfSignatures.kt`
  - `sign/PdfSignatureVerifier.kt`

### PDFium fork mechanism

- Upstream PDFium stays pinned in `native/sources.lock`.
- KeyPDFium-specific PDFium core changes live as patch files under
  `native/patches/pdfium/`.
- `native/build-native.sh` applies patches after source fetch and before the
  GN/Ninja build.
- Each patch file has a single feature ownership area to minimize conflicts.

### KeyPDF app

- `data/PdfEditRepository.kt` wraps KeyPDFium editing/saving/signature calls.
- `feature/edit/` holds separate screens for pages, text, annotations, forms,
  and signatures, with a shared `EditSessionViewModel`.

## Robustness rules

1. Copy-on-write editing: only regenerate modified pages.
   PDFium's `FPDFPage_GenerateContent()` has known history of altering colors or
   content on some pages, so regenerate per page and verify rendered output.

2. Existing-text safety:
   - map text objects/runs separately from Unicode strings;
   - preserve font, size, color, matrix, and render mode when possible;
   - use existing font glyphs where available;
   - only use fallback fonts for missing glyphs;
   - report unsupported characters instead of dropping them;
   - do not rewrite whole lines with a substitute font.

3. Form filling:
   - preserve field font, color, appearance style;
   - regenerate appearance streams only for edited fields;
   - test embedded/custom fonts and non-ASCII values.

4. Page operations:
   - copy page resources, fonts, CMaps, annotations, links, destinations,
     form fields, layers, and attachments correctly;
   - test merge/extract/reorder round trips with external validators.

5. Save integrity:
   - save a new copy by default;
   - write atomically if replacing a chosen destination;
   - support full and incremental save modes;
   - verify output with qpdf plus PDFium render/text extraction.

6. Signature verification:
   - validate `/ByteRange` strictly: four non-negative values, gap only for
     `/Contents`, ends at a revision boundary;
   - verify CMS/PKCS#7 or PKCS#1 digest and signer certificate;
   - distinguish cryptographic validity from coverage of the current revision;
   - analyze incremental updates after signing, including DocMDP permissions;
   - detect unsigned trailing bytes and malformed signature fields;
   - local trust store by default; no network requirement.

7. Fuzz and corpus testing:
   - include malformed PDFs, broken xrefs, odd fonts, encrypted files, and
     signatures with forged ByteRanges;
   - keep unsupported documents read-only with a clear reason.

## Parallel subagent workflow

Each subagent receives a shallow clone:

```sh
git clone --depth 1 --single-branch --filter=blob:none <repo> /tmp/<agent>
```

- `KeyPDF` and `KeyPDFium` clones are small.
- Do not have every agent checkout or build full PDFium.
- Native patch agents may use a sparse shallow clone of the PDFium fork and
  return patch files.
- The integration agent owns the full PDFium build workspace, applies patches,
  builds `arm64-v8a` first, then all four ABIs, and publishes test AARs.

Workstream ownership:
- API contract and JNI common layer
- Page operations
- Existing-text fork patches
- Annotations and forms
- Save/incremental/encryption
- Signature extraction and verification
- KeyPDF repository/ViewModel
- KeyPDF feature screens
- Fixture generation and external validation
- Integration build/release

Each subagent modifies only its owned files and returns a diff/commit; the
integration agent merges and verifies.

## Phase status

- Phase 0 (completed):
  - architecture and clean-room reference rules documented;
  - `native/patches/pdfium/` patch mechanism wired into `build-native.sh`;
  - shared native state extracted to `keypdfium_internal.h`;
  - `NativePdfEditor` spike API added: list text objects, replace text
    object text, regenerate page, and save a PDF copy to bytes;
  - all four ABIs build with `NativePdfium=10` and `NativePdfEditor=3`
    JNI exports, 16 KB aligned, system-only NEEDED libs;
  - native smoke test verified create, reopen, replace `"Hello World"` with
    `"Edited Text"`, save copy, reopen, and text extraction;
  - release AAR builds successfully.
- Phase 1 (completed, core page/object/save APIs):
  - document creation and page add/delete/move/rotate/import;
  - add text, rectangle, JPEG image objects; remove and translate objects;
  - save full/incremental copy to bytes;
  - 14 `NativePdfEditor` JNI exports on all four ABIs, 16 KB aligned;
  - native smoke test verified page operations, object creation, import, save,
    and reopen.
- Phase 1b (completed): annotation APIs:
  - list annotations with subtype/rect/contents;
  - create annotations with rect/color/contents and markup quad points;
  - create freehand ink annotations with stroke width;
  - remove annotations;
  - native smoke test verified create/save/reopen preserves annotations.
- Phase 1c (completed): form-field APIs with first PDFium fork patch
  (`0001-form-field-value-api.patch`):
  - list form fields with name/type/value/flags;
  - set form field values with widget appearance regeneration;
  - native smoke test opened PDFium's `text_form.pdf`, set `"Filled Value"`,
    saved, reopened, and read the value back;
  - form values also work through the zero-callback form-fill environment for
    headless editing.
- Phase 2a (completed): text-edit safety fork patch
  (`0002-text-object-encode-check.patch`):
  - `FPDFTextObj_CanEncodeText` validates every character against the text
    object's font before replacement;
  - `replaceTextObject` refuses missing glyphs instead of silently dropping
    characters;
  - text object listing now returns font base name and embedded status.
- Phase 2b: fallback-font embedding, reflow/multiline editing, complex scripts.
- Phase 3a (completed): signature metadata extraction
  (`NativePdfSignatures`):
  - exposes signature contents, ByteRange, SubFilter, reason, signing time,
    DocMDP permission, and `/Cert` X.509 certificates (fork patch
    `0003-signature-cert-api.patch`);
  - native extraction builds cleanly on all ABIs.
- Phase 3b (completed): CMS/PKCS#7 cryptographic verifier
  (`PdfSignatureVerifier`):
  - strict four-entry ByteRange check; the gap must be the signature hex
    contents, and ASN.1 header parsing tolerates PDF zero padding without
    corrupting signatures whose last byte is 0x00;
  - detached CMS signature verification with signer certificate extraction;
  - optional local trust-root path validation via PKIX;
  - reports cryptographic validity separately from whole-file coverage,
    unsigned trailing changes, and ending on a `%%EOF` revision boundary;
  - unit tests cover valid chains, wrong trust root, tampered bytes, trailing
    updates, malformed ByteRange, and empty/forged gaps.
- Phase 3c (completed): legacy PKCS#1 signature verification
  (`adbe.x509.rsa_sha1` and other `adbe.x509.*` subfilters) using `/Cert`
  certificates, key-size-aware zero padding handling, optional DER OCTET
  STRING wrapper support, SHA-1/256/384/512 RSA attempts, and local trust
  validation; covered by unit tests.
- Phase 4a (completed): page geometry API (`PdfPageGeometry`) exposes page
  box, rotation, and display dimensions for mapping between editor display
  coordinates and PDF user-space points (including rotated/cropped pages).
- Phase 4b (completed): KeyPDF editing UI integrated against KeyPDFium 1.1.0:
  page rotate/delete/move/add/import, text replacement and placement with
  glyph-encoding checks, markup and freehand ink, form filling, local
  signature verification, and save-as-copy via the system document picker.
- Phase 5a (completed): encrypted document editing support:
  - `NativePdfium.openWithPasswordBytes` accepts UTF-8 password bytes and wipes
    its native copy immediately after opening;
  - `NativePdfEditor.documentSecurity` exposes security revision, effective and
    user permissions, owner-unlock state, and whether editing is permitted;
  - `NativePdfEditor.saveCopyWithOptions(..., removeSecurity)` keeps original
    encryption and permissions by default and writes a decrypted copy only when
    explicitly requested (`FPDF_REMOVE_SECURITY`);
  - native spike verified R4/AES-128 and R6/AES-256 full save keeps encryption
    and permissions, owner unlock reports full permissions, and removeSecurity
    emits a readable unencrypted copy with the same page count;
  - KeyPDF gates restricted documents behind an owner-password prompt and offers
    "Keep password protection" by default or an explicit "Save without password".
- Phase 2b (completed for existing-text fallback): font metadata, matching,
  and mixed-run fallback embedding:
  - `NativePdfEditor.listTextObjects` exposes family, flags, weight, italic
    angle, ascent, and descent; `FPDFTextObj_CanEncodeText` now correctly
    rejects char code 0 (missing glyph) instead of only `kInvalidCharCode`;
  - fork patch `0004-text-style-copy-measure.patch` adds text style copying
    (size, spacing, text matrix/scale, render mode) and advance measurement;
  - `PdfSystemFontCatalog` parses TTF/OTF name/OS2/head/hhea/post/cmap tables
    from device fonts (respecting OS/2 embedding restrictions) without loading
    full font bodies; `PdfFontMatcher` scores coverage, name, weight, italic,
    serif/fixed pitch flags, and vertical metrics; native
    `fontOutlineSimilarity` compares normalized glyph outline signatures
    (bbox, advance, contour length, area, segment count);
  - native `replaceTextWithFallback` splits text into original-font and
    fallback-font runs, preserves matrix/style/color/render mode, measures and
    places runs, replaces the original object in place, and saves with
    `FPDF_SUBSET_NEW_FONTS`; verified with Helvetica plus Roboto for Cyrillic
    and Greek including text extraction and subset size;
  - KeyPDF edit dialog lists ranked matching fonts after encoding failure and
    supports user-imported TTF/OTF files.
- Phase 6a (completed): first vector shape editing slice:
  - `NativePdfEditor.listShapes` enumerates path objects with bounds, solid
    fill/stroke ARGB, draw mode, and stroke width;
  - `updateShapeStyle` edits solid fill/stroke and stroke width;
  - `addVectorShape` creates native rectangle, ellipse, and line paths;
  - translation and deletion reuse the existing page-object APIs and copy-on-
    write page regeneration;
  - KeyPDF adds a Shapes tool with add controls, shape list/selection, fill and
    stroke swatches, no-fill/no-stroke toggles, delete, and drag-to-move on the
    page using `PdfEditMath.displayVectorToPdf` for rotated/cropped pages.
- Phase 6b follow-ups: z-order controls, scale/rotate handles, path node
  editing and Skia boolean operations, gradients/patterns, Form XObject
  internal editing with resource copy-on-write, and multi-select/undo.
- Phase 7 (completed foundation): shaped text and offline font fingerprints:
  - `NativePdfEditor.addShapedText` uses HarfBuzz shaping and
    `FPDFText_LoadCidType2Font` with identity CID-to-GID mapping and generated
    ToUnicode CMap; `replaceTextWithShaped` applies shaped glyphs to an
    existing text object preserving matrix, size, fill/stroke, and render mode;
  - native smoke test shaped Devanagari and Tamil text, rendered it, saved with
    font subsetting (about 7 KB), reopened, and extracted Unicode;
  - `fontGlyphMasks` / `textObjectGlyphMasks` compute compact 8x8 normalized
    glyph-outline bitmasks for a fixed multi-script anchor set;
  - `PdfFontFingerprinter` produces fingerprint records with family/style,
    metrics, license/download fields, SHA-256, glyph count, whole-font
    aggregate digest, and anchor masks; `PdfFontFingerprintPack` provides
    compact signed KFP2 serialization and matching without storing TTF files.
    Matching includes an anchor-coverage factor so fonts sharing only ASCII
    digit glyphs cannot outrank a full script match;
  - KFP2 packs carry a pack id, name, publisher, timestamp, key id, entry
    list, and an optional detached 64-byte Ed25519 signature.
    `PdfFontPackCrypto` and `PdfFontFingerprintPack.verify` support signing
    tooling and trust-anchor verification; unsigned, unknown-key, tampered,
    and malformed packs are rejected;
  - `tools/font-pack-generator/generate.py` is the offline external generator
    for large free-font collections. It uses fontTools to compute the same
    multi-script anchor masks and whole-font aggregate digests, enforces
    OFL/Apache/UFL license metadata plus embedding permission, and signs KFP2
    files with an offline Ed25519 private key. The current KeyPDF trust anchor
    is key id `03fd905901dbdc13` (public key embedded in KeyPDF's
    `FontPackTrust`);
  - KeyPDF bundles an OFL Noto Indian language font pack (Devanagari, Bengali,
    Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam, Meetei
    Mayek, Ol Chiki, Urdu, Latin; Regular and Bold where available, 25 font
    entries) and a prebuilt signed fingerprint pack asset
    (`font_packs/keypdf-indic-v1.kfp`, 25 entries, about 21 KB) verified with
    the embedded trust key. KeyPDF also adds a Font packs screen to import
    signed `.kfp` files or download packs from an explicit HTTPS URL, lists
    verified installed packs, removes imported packs, and stores only
    fingerprints/metadata. The editor uses HarfBuzz-shaped runs for new text
    and complex-script replacement, and can download a matched pack's
    permitted font only on user action after HTTPS, SHA-256, embedding
    permission, and glyph-fingerprint checks; downloaded fonts join bundled
    and system fonts as fallback candidates.
- Phase 7 follow-ups: publishing hosted fingerprint packs and a curated pack
  catalog UI, all-glyph per-font fingerprint tables for huge CJK packs,
  optional user font import manager, and remaining script-specific
  kerning/bidi refinements.
- Phase 2b follow-ups: paragraph reflow/multiline layout, complex-script
  shaping, new-text fallback picker (placement still uses Helvetica), and
  DocMDP incremental-update policy interpretation.
