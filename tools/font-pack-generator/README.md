# Font fingerprint pack generator

This tool builds signed KFP2 font fingerprint packs for KeyPDF without bundling
TTF files or scanning fonts on the device. It uses `fontTools` to read glyph
outlines and `cryptography` for Ed25519 signatures.

Requirements:

```sh
pip install -r tools/font-pack-generator/requirements.txt
```

## Generate a signing key

```sh
python3 generate.py keygen \
  --private-key ~/.keypdf/font-pack-signing-key.pem \
  --public-key ~/.keypdf/font-pack-public-key.b64
```

Keep the private key offline and out of the repository. The first 16 hex
characters of SHA-256 over the raw public key become the pack `key_id`. Embed
the matching key id and base64 public key in the app trust store before
shipping packs signed with it.

## Build a pack

```sh
python3 generate.py generate \
  --output keypdf-indic-v1.kfp \
  --id keypdf-indic-v1 \
  --name "KeyPDF Indian Language Fonts" \
  --publisher "KeyPDF (Noto Project Authors)" \
  --private-key ~/.keypdf/font-pack-signing-key.pem \
  --license-name OFL-1.1 \
  --license-url https://openfontlicense.org \
  --generated-at 1798502400 \
  --fonts fonts/
```

Only OFL, Apache, and UFL fonts with unrestricted embedding (`OS/2 fsType`
bits 0x0002 and 0x0200 clear) are accepted. Use `--manifest fonts.json` to set
per-font license and optional HTTPS download metadata:

```json
{
  "SomeFont-Regular.ttf": {
    "licenseName": "OFL-1.1",
    "licenseUrl": "https://openfontlicense.org",
    "downloadUrl": "https://example.org/fonts/SomeFont-Regular.ttf"
  }
}
```

Each entry contains metadata, license fields, SHA-256 of the font file, anchor
glyph outline masks for the shared multi-script anchor set, the mapped
codepoint count, and a whole-font aggregate digest. Font binaries are never
stored in packs.

The signing payload is `KFP2` + version + flags + pack header + entries, with
a detached 64-byte Ed25519 signature appended. The app verifies the signature
before installing or using a pack.

## Inspect a pack

```sh
python3 generate.py inspect \
  --pack keypdf-indic-v1.kfp \
  --public-key ~/.keypdf/font-pack-public-key.b64
```

Masks approximate PDFium glyph paths using the same 8x8 normalized outline grid
and quadratic-to-cubic control point conversion. Phone-side matching remains
tolerant to small rounding differences between fontTools and PDFium.
