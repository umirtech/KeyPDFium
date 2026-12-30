#!/usr/bin/env python3
"""Build, sign, and inspect KeyPDF font fingerprint packs (KFP2).

The tool scans TTF/OTF files outside the app, computes compact 8x8 glyph
outline masks for a fixed multi-script anchor set, adds whole-font aggregate
digests plus license/download metadata, and emits a signed .kfp file. No font
files or PDF data are included in a pack.

Requires: pip install fonttools cryptography
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import struct
import sys
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import (
    Ed25519PrivateKey,
    Ed25519PublicKey,
)
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.ttLib import TTFont

MAGIC = b"KFP2"
VERSION = 2
FLAG_SIGNED = 1
SIGNATURE_BYTES = 64

# Must stay in sync with PdfFontAnchors.anchorText in KeyPDFium.
ANCHOR_STRINGS = [
    "ABEHKMNORSaeghmnos0123456789",
    "\u0905\u0906\u0907\u0908\u0909\u090a\u090f\u0910\u0913\u0914\u0915\u0916\u0917\u0918\u091a\u091c\u091f\u0921\u0924\u0925\u0926\u0927\u0928\u092a\u092c\u092d\u092e\u092f\u0930\u0932\u0935\u0936\u0937\u0938\u0939\u093e\u093f\u0940\u0941\u0942\u0947\u0948\u094b\u094c\u0902\u0903\u094d",
    "\u0985\u0986\u0987\u0988\u0989\u098a\u098f\u0990\u0993\u0994\u0995\u0996\u0997\u0998\u099a\u099c\u099f\u09a1\u09a4\u09a5\u09a6\u09a7\u09a8\u09aa\u09ac\u09ad\u09ae\u09af\u09b0\u09b2\u09b6\u09b7\u09b8\u09b9\u09be\u09bf\u09c0\u09c2\u09c7\u09c8\u09cb\u09cc\u0982\u0983\u09cd",
    "\u0a05\u0a06\u0a07\u0a08\u0a09\u0a0a\u0a0f\u0a10\u0a13\u0a14\u0a15\u0a16\u0a17\u0a18\u0a1a\u0a1c\u0a1f\u0a21\u0a24\u0a25\u0a26\u0a27\u0a28\u0a2a\u0a2c\u0a2d\u0a2e\u0a2f\u0a30\u0a32\u0a35\u0a38\u0a39\u0a3e\u0a3f\u0a40\u0a41\u0a42\u0a47\u0a48\u0a4b\u0a4c\u0a70\u0a71",
    "\u0a85\u0a86\u0a87\u0a88\u0a89\u0a8a\u0a8f\u0a90\u0a93\u0a94\u0a95\u0a96\u0a97\u0a98\u0a9a\u0a9c\u0a9f\u0aa1\u0aa4\u0aa5\u0aa6\u0aa7\u0aa8\u0aaa\u0aac\u0aad\u0aae\u0aaf\u0ab0\u0ab2\u0ab5\u0ab6\u0ab8\u0ab9\u0abe\u0abf\u0ac0\u0ac1\u0ac2\u0ac7\u0ac8\u0acb\u0acc\u0a82\u0a83\u0acd",
    "\u0b05\u0b06\u0b07\u0b08\u0b09\u0b0a\u0b0f\u0b10\u0b13\u0b14\u0b15\u0b16\u0b17\u0b18\u0b1a\u0b1c\u0b1f\u0b21\u0b24\u0b25\u0b26\u0b27\u0b28\u0b2a\u0b2c\u0b2d\u0b2e\u0b2f\u0b30\u0b32\u0b35\u0b36\u0b37\u0b38\u0b39\u0b3e\u0b3f\u0b40\u0b41\u0b42\u0b47\u0b48\u0b4b\u0b4c\u0b02\u0b03\u0b4d",
    "\u0b85\u0b86\u0b87\u0b88\u0b89\u0b8a\u0b8e\u0b8f\u0b90\u0b92\u0b93\u0b94\u0b95\u0b99\u0b9a\u0b9e\u0b9f\u0ba3\u0ba4\u0ba8\u0baa\u0bae\u0baf\u0bb0\u0bb2\u0bb5\u0bb4\u0bb3\u0bb1\u0ba9\u0bbe\u0bbf\u0bc0\u0bc1\u0bc2\u0bc6\u0bc7\u0bc8\u0bca\u0bcb\u0bcc\u0b82\u0bcd\u0b83",
    "\u0c05\u0c06\u0c07\u0c08\u0c09\u0c0a\u0c0e\u0c0f\u0c10\u0c12\u0c13\u0c14\u0c15\u0c16\u0c17\u0c18\u0c1a\u0c1c\u0c1f\u0c21\u0c24\u0c25\u0c26\u0c27\u0c28\u0c2a\u0c2c\u0c2d\u0c2e\u0c2f\u0c30\u0c32\u0c35\u0c36\u0c37\u0c38\u0c39\u0c3e\u0c3f\u0c40\u0c41\u0c42\u0c35\u0c46\u0c47\u0c48\u0c4a\u0c4b\u0c4c\u0c02\u0c03\u0c4d",
    "\u0c85\u0c86\u0c87\u0c88\u0c89\u0c8a\u0c8e\u0c8f\u0c90\u0c92\u0c93\u0c94\u0c95\u0c96\u0c97\u0c98\u0c9a\u0c9c\u0c9f\u0ca1\u0ca4\u0ca5\u0ca6\u0ca7\u0ca8\u0caa\u0cac\u0cad\u0cae\u0caf\u0cb0\u0cb2\u0cb5\u0cb6\u0cb7\u0cb8\u0cb9\u0cbe\u0cbf\u0cc0\u0cc1\u0cc2\u0cc6\u0cc7\u0cc8\u0cca\u0ccb\u0ccc\u0c82\u0c83\u0ccd",
    "\u0d05\u0d06\u0d07\u0d08\u0d09\u0d0a\u0d0e\u0d0f\u0d10\u0d12\u0d13\u0d14\u0d15\u0d16\u0d17\u0d18\u0d1a\u0d1c\u0d1f\u0d21\u0d24\u0d25\u0d26\u0d27\u0d28\u0d2a\u0d2c\u0d2d\u0d2e\u0d2f\u0d30\u0d32\u0d35\u0d36\u0d37\u0d38\u0d39\u0d3e\u0d3f\u0d40\u0d41\u0d42\u0d46\u0d47\u0d48\u0d4a\u0d4b\u0d4c\u0d02\u0d03\u0d4d",
    "\uabc0\uabc1\uabc2\uabc3\uabc4\uabc5\uabc6\uabc7\uabc8\uabc9\uabca\uabcb\uabcc\uabcd\uabce\uabcf\uabd0\uabd1\uabd2\uabd3\uabd4\uabd5\uabd6\uabd7\uabd8\uabd9\uabda\uabdb\uabdc\uabdd\uabde\uabdf",
    "\u1c5a\u1c5b\u1c5c\u1c5d\u1c5e\u1c5f\u1c50\u1c51\u1c52\u1c53\u1c54\u1c55\u1c56\u1c57\u1c58\u1c59",
    "\u0627\u0628\u062a\u062b\u062c\u062d\u062e\u062f\u0630\u0631\u0632\u0633\u0634\u0635\u0636\u0637\u0638\u0639\u063a\u0641\u0642\u0643\u0644\u0645\u0646\u0647\u0648\u064a\u0649\u0629\u0621\u0622\u0623\u0625\u0624\u0626",
]
ALLOWED_LICENSE_PREFIXES = ("ofl", "apache", "ufl")
ALLOWED_LICENSE_HINTS = ("open font license", "ubuntu font license")


def anchor_codepoints() -> list[int]:
    text = "".join(ANCHOR_STRINGS)
    seen: set[int] = set()
    out: list[int] = []
    for ch in text:
        cp = ord(ch)
        if cp not in seen:
            seen.add(cp)
            out.append(cp)
    return out


ANCHORS = anchor_codepoints()


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def key_id_for(public_key_raw: bytes) -> str:
    return sha256_hex(public_key_raw)[:16]


def read_file(path: Path) -> bytes:
    return path.read_bytes()


def load_private_key(path: Path) -> Ed25519PrivateKey:
    key = serialization.load_pem_private_key(read_file(path), password=None)
    if not isinstance(key, Ed25519PrivateKey):
        raise SystemExit("Private key is not an Ed25519 key.")
    return key


def public_key_raw(key: Ed25519PrivateKey | Ed25519PublicKey) -> bytes:
    pub = key.public_key() if isinstance(key, Ed25519PrivateKey) else key
    return pub.public_bytes(
        encoding=serialization.Encoding.Raw,
        format=serialization.PublicFormat.Raw,
    )


def normalize_license_name(name: str) -> str:
    return " ".join(name.strip().lower().split())


def license_allowed(name: str) -> bool:
    norm = normalize_license_name(name)
    if not norm:
        return False
    if norm.startswith(ALLOWED_LICENSE_PREFIXES):
        return True
    return any(hint in norm for hint in ALLOWED_LICENSE_HINTS)


def write_utf(d: bytearray, value: str) -> None:
    encoded = value.encode("utf-8")
    if len(encoded) > 65535:
        raise ValueError(f"String too long for pack field: {len(encoded)} bytes")
    d.extend(struct.pack(">H", len(encoded)))
    d.extend(encoded)


def write_entry(d: bytearray, entry: dict) -> None:
    for field in (
        "familyName",
        "styleName",
        "postScriptName",
    ):
        write_utf(d, entry[field])
    d.extend(struct.pack(">i", int(entry["weight"])))
    d.extend(struct.pack(">i", int(entry["italicAngle"])))
    d.extend(struct.pack(">i", int(entry["flags"])))
    d.extend(struct.pack(">f", float(entry["ascentPer1000"])))
    d.extend(struct.pack(">f", float(entry["descentPer1000"])))
    d.extend(struct.pack(">B", 1 if entry["embeddingAllowed"] else 0))
    write_utf(d, entry["licenseName"])
    write_utf(d, entry["licenseUrl"])
    write_utf(d, entry["downloadUrl"])
    write_utf(d, entry["sha256"])
    d.extend(struct.pack(">i", int(entry["glyphCount"])))
    write_utf(d, entry["aggregate"])
    anchors = sorted(entry["anchors"].items())
    d.extend(struct.pack(">i", len(anchors)))
    for cp, mask in anchors:
        d.extend(struct.pack(">i", int(cp)))
        d.extend(struct.pack(">Q", int(mask) & 0xFFFFFFFFFFFFFFFF))


def encode_payload(header: dict, entries: list[dict]) -> bytes:
    d = bytearray()
    d.extend(MAGIC)
    d.extend(struct.pack(">i", VERSION))
    d.extend(struct.pack(">i", FLAG_SIGNED if header.get("signed") else 0))
    write_utf(d, header["id"])
    write_utf(d, header["displayName"])
    write_utf(d, header["publisher"])
    d.extend(struct.pack(">q", int(header["generatedAtEpochSec"])))
    write_utf(d, header["keyId"])
    d.extend(struct.pack(">i", len(entries)))
    for entry in entries:
        write_entry(d, entry)
    return bytes(d)


def conic_points(cur, ctrl, to):
    """Mirrors PDFium Outline_ConicTo: quadratic converted to a cubic."""
    c1 = (
        cur[0] + (ctrl[0] - cur[0]) * 2.0 / 3.0,
        cur[1] + (ctrl[1] - cur[1]) * 2.0 / 3.0,
    )
    c2 = (
        ctrl[0] + (to[0] - ctrl[0]) / 3.0,
        ctrl[1] + (to[1] - ctrl[1]) / 3.0,
    )
    return c1, c2, to


class GlyphMasker:
    def __init__(self, font: TTFont):
        self.font = font
        self.glyph_set = font.getGlyphSet()
        self.cache: dict[str, int] = {}

    def mask_for_glyph(self, glyph_name: str) -> int:
        cached = self.cache.get(glyph_name)
        if cached is not None:
            return cached
        pen = DecomposingRecordingPen(self.glyph_set)
        try:
            self.glyph_set[glyph_name].draw(pen)
        except Exception:
            self.cache[glyph_name] = 0
            return 0
        pts: list[tuple[float, float]] = []
        cur = None
        for op, args in pen.value:
            if op == "moveTo":
                cur = args[0]
                pts.append(cur)
            elif op == "lineTo":
                cur = args[0]
                pts.append(cur)
            elif op == "curveTo":
                pts.extend(args)
                cur = args[-1]
            elif op == "qCurveTo":
                if not args or cur is None:
                    continue
                on = args[-1]
                offs = list(args[:-1])
                for i, ctrl in enumerate(offs):
                    if i + 1 < len(offs):
                        nxt = (
                            (ctrl[0] + offs[i + 1][0]) / 2.0,
                            (ctrl[1] + offs[i + 1][1]) / 2.0,
                        )
                    elif on is not None:
                        nxt = on
                    else:
                        nxt = (
                            (ctrl[0] + offs[0][0]) / 2.0,
                            (ctrl[1] + offs[0][1]) / 2.0,
                        )
                    c1, c2, end = conic_points(cur, ctrl, nxt)
                    pts.extend([c1, c2, end])
                    cur = end
                if on is not None:
                    cur = on
        if not pts:
            self.cache[glyph_name] = 0
            return 0
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        min_x, max_x = min(xs), max(xs)
        min_y, max_y = min(ys), max(ys)
        w = max_x - min_x
        h = max_y - min_y
        mask = 0
        for x, y in pts:
            nx = (x - min_x) / w if w > 1e-4 else 0.5
            ny = (y - min_y) / h if h > 1e-4 else 0.5
            cx = max(0, min(7, int(nx * 8.0)))
            cy = max(0, min(7, int(ny * 8.0)))
            mask |= 1 << (cy * 8 + cx)
        self.cache[glyph_name] = mask
        return mask


def name_value(font: TTFont, *name_ids: int) -> str:
    name_table = font["name"]
    best: dict[int, tuple[int, str]] = {}
    for rec in name_table.names:
        if rec.nameID not in name_ids:
            continue
        if rec.platformID == 3 or rec.platformID == 0:
            try:
                text = rec.toUnicode().strip("\x00 \t\r\n")
            except Exception:
                continue
        elif rec.platformID == 1 and rec.platEncID == 0:
            try:
                text = rec.toUnicode().strip("\x00 \t\r\n")
            except Exception:
                continue
        else:
            continue
        if not text:
            continue
        if rec.platformID == 3 and rec.langID == 0x0409:
            priority = 3
        elif rec.platformID == 3 and (rec.langID & 0xFF) == 0x09:
            priority = 2
        elif rec.platformID == 1 and rec.langID == 0:
            priority = 2
        else:
            priority = 1
        prev = best.get(rec.nameID)
        if prev is None or priority > prev[0]:
            best[rec.nameID] = (priority, text)
    for nid in name_ids:
        if nid in best:
            return best[nid][1]
    return ""


def parse_metadata(font: TTFont) -> dict:
    family = name_value(font, 16, 1)
    full = name_value(font, 4)
    if not family:
        family = full
    style = name_value(font, 17, 2)
    ps_name = name_value(font, 6)
    full = full or " ".join(x for x in (family, style) if x)
    ps_name = ps_name or full.replace(" ", "")
    family = family or ps_name or "Font"
    upem = font["head"].unitsPerEm or 1000
    mac_style = font["head"].macStyle
    fs_type = 0
    weight = 400
    fs_selection = 0
    panose = None
    ascender = 0
    descender = 0
    if "OS/2" in font:
        os2 = font["OS/2"]
        fs_type = int(getattr(os2, "fsType", 0) or 0)
        weight = int(getattr(os2, "usWeightClass", 400) or 400)
        fs_selection = int(getattr(os2, "fsSelection", 0) or 0)
        panose = getattr(os2, "panose", None)
        ascender = int(getattr(os2, "sTypoAscender", 0) or 0)
        descender = int(getattr(os2, "sTypoDescender", 0) or 0)
    if not (1 <= weight <= 1000):
        weight = 400
    if (fs_selection & 0x20) and not (fs_selection & 0x1) and weight == 400:
        weight = 700
    if (mac_style & 0x1) and weight == 400:
        weight = 700
    italic_angle = 0
    fixed_pitch = False
    if "post" in font:
        post = font["post"]
        italic_angle = int(getattr(post, "italicAngle", 0) or 0)
        fixed_pitch = bool(getattr(post, "isFixedPitch", 0))
    joined_names = " ".join([family, full, ps_name]).lower()
    if any(tok in joined_names for tok in ("mono", "courier", "consolas", "menlo")):
        fixed_pitch = True
    italic = (
        bool(fs_selection & 0x1)
        or bool(mac_style & 0x2)
        or italic_angle != 0
        or "italic" in style.lower()
        or "oblique" in style.lower()
        or any(tok in " ".join([full, ps_name]).lower() for tok in ("italic", "oblique"))
    )
    panose_serif = False
    if panose is not None:
        panose_serif = (
            int(getattr(panose, "bFamilyType", 0)) == 2
            and 2 <= int(getattr(panose, "bSerifStyle", 0)) <= 10
        )
    serif = panose_serif
    if not serif and "sans" not in joined_names:
        serif = any(
            tok in joined_names
            for tok in (
                "serif", "times", "georgia", "roman", "garamond", "book",
                "cambria", "slab", "palatino", "sylfaen", "baskerville",
                "didot", "minion",
            )
        )
    if (ascender == 0 or descender == 0) and "hhea" in font:
        if ascender == 0:
            ascender = int(getattr(font["hhea"], "ascent", 0) or 0)
        if descender == 0:
            descender = int(getattr(font["hhea"], "descent", 0) or 0)
    if ascender == 0:
        ascender = int(upem * 0.8)
    if descender == 0:
        descender = -int(upem * 0.2)
    flags = 0
    if fixed_pitch:
        flags |= 1
    if serif:
        flags |= 2
    flags |= 32
    if italic:
        flags |= 64
    embedding_allowed = (fs_type & 0x0002) == 0 and (fs_type & 0x0200) == 0
    return {
        "familyName": family,
        "styleName": style,
        "postScriptName": ps_name,
        "displayName": full or family,
        "weight": weight,
        "italicAngle": italic_angle,
        "flags": flags,
        "ascentPer1000": ascender * 1000.0 / upem,
        "descentPer1000": descender * 1000.0 / upem,
        "embeddingAllowed": embedding_allowed,
    }


def build_entry(font_path: Path, license_info: dict, include_aggregate: bool = True) -> dict:
    data = font_path.read_bytes()
    font = TTFont(font_path, lazy=True)
    try:
        meta = parse_metadata(font)
        if not meta["embeddingAllowed"]:
            raise ValueError(f"{font_path.name}: font embedding is restricted by OS/2 fsType")
        cmap = font.getBestCmap() or {}
        if not cmap:
            raise ValueError(f"{font_path.name}: no Unicode cmap")
        masker = GlyphMasker(font)
        anchors: dict[int, int] = {}
        for cp in ANCHORS:
            glyph_name = cmap.get(cp)
            if not glyph_name:
                continue
            mask = masker.mask_for_glyph(glyph_name)
            if mask:
                anchors[cp] = mask
        if not anchors:
            raise ValueError(f"{font_path.name}: no anchor glyphs found")
        glyph_count = len(cmap)
        aggregate = ""
        if include_aggregate:
            digest = hashlib.sha256()
            for cp in sorted(cmap.keys()):
                name = cmap[cp]
                mask = masker.mask_for_glyph(name)
                digest.update(struct.pack(">IQ", int(cp), int(mask) & 0xFFFFFFFFFFFFFFFF))
            aggregate = digest.hexdigest()
        return {
            **meta,
            "licenseName": license_info.get("licenseName", ""),
            "licenseUrl": license_info.get("licenseUrl", ""),
            "downloadUrl": license_info.get("downloadUrl", ""),
            "sha256": sha256_hex(data),
            "anchors": anchors,
            "glyphCount": glyph_count,
            "aggregate": aggregate,
        }
    finally:
        font.close()


def collect_font_paths(inputs: list[str]) -> list[Path]:
    out: list[Path] = []
    for raw in inputs:
        path = Path(raw)
        if path.is_dir():
            for child in sorted(path.rglob("*")):
                if child.is_file() and child.suffix.lower() in (".ttf", ".otf"):
                    out.append(child)
        elif path.is_file() and path.suffix.lower() in (".ttf", ".otf"):
            out.append(path)
        else:
            raise SystemExit(f"Not a font file or directory: {raw}")
    if not out:
        raise SystemExit("No .ttf or .otf files found.")
    return out


def load_manifest(path: str | None) -> dict:
    if not path:
        return {}
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise SystemExit("Manifest must be a JSON object keyed by font file name.")
    return data


def resolve_license(path: Path, manifest: dict, default_license: str, default_url: str) -> dict:
    info = manifest.get(path.name)
    if info is None:
        info = {}
    license_name = info.get("licenseName", default_license)
    license_url = info.get("licenseUrl", default_url)
    download_url = info.get("downloadUrl", "")
    if not license_allowed(license_name):
        raise SystemExit(
            f"{path.name}: license '{license_name}' is not allowed. "
            "Only OFL, Apache, and UFL fonts are permitted."
        )
    if license_url and not license_url.startswith("https://"):
        raise SystemExit(f"{path.name}: licenseUrl must be https://")
    if download_url and not download_url.startswith("https://"):
        raise SystemExit(f"{path.name}: downloadUrl must be https://")
    return {
        "licenseName": license_name,
        "licenseUrl": license_url,
        "downloadUrl": download_url,
    }


def cmd_keygen(args) -> int:
    key = Ed25519PrivateKey.generate()
    private_pem = key.private_bytes(
        encoding=serialization.Encoding.PEM,
        format=serialization.PrivateFormat.PKCS8,
        encryption_algorithm=serialization.NoEncryption(),
    )
    public_raw = public_key_raw(key)
    key_id = args.key_id or key_id_for(public_raw)
    private_path = Path(args.private_key)
    private_path.parent.mkdir(parents=True, exist_ok=True)
    private_path.write_bytes(private_pem)
    os.chmod(private_path, 0o600)
    pub_text = base64.b64encode(public_raw).decode("ascii")
    if args.public_key:
        pub_path = Path(args.public_key)
        pub_path.parent.mkdir(parents=True, exist_ok=True)
        pub_path.write_text(pub_text + "\n", encoding="ascii")
    print(f"key_id={key_id}")
    print(f"public_key_base64={pub_text}")
    print(f"private_key={private_path}")
    return 0


def cmd_generate(args) -> int:
    private_key = load_private_key(Path(args.private_key))
    public_raw = public_key_raw(private_key)
    key_id = args.key_id or key_id_for(public_raw)
    manifest = load_manifest(args.manifest)
    paths = collect_font_paths(args.fonts)
    entries = []
    seen_ps = set()
    for path in paths:
        license_info = resolve_license(path, manifest, args.license_name, args.license_url)
        entry = build_entry(path, license_info, include_aggregate=not args.skip_aggregate)
        key = (entry["postScriptName"], entry["styleName"])
        if key in seen_ps:
            print(f"[skip] duplicate font {key}")
            continue
        seen_ps.add(key)
        entries.append(entry)
        print(
            f"[font] {path.name}: {entry['familyName']} {entry['styleName']} "
            f"anchors={len(entry['anchors'])} glyphs={entry['glyphCount']}"
        )
    if not entries:
        raise SystemExit("No usable fonts were found.")
    header = {
        "id": args.id,
        "displayName": args.name,
        "publisher": args.publisher,
        "generatedAtEpochSec": int(args.generated_at or 0),
        "keyId": key_id,
        "signed": True,
    }
    payload = encode_payload(header, entries)
    signature = private_key.sign(payload)
    if len(signature) != SIGNATURE_BYTES:
        raise SystemExit("Unexpected Ed25519 signature length.")
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(payload + signature)
    print(
        f"Wrote {out_path} ({len(payload) + len(signature)} bytes, "
        f"{len(entries)} fonts, key_id={key_id})"
    )
    return 0


def cmd_inspect(args) -> int:
    data = Path(args.pack).read_bytes()
    if len(data) < 16 or data[:4] != MAGIC:
        raise SystemExit("Not a KFP2 pack.")
    version, pack_flags = struct.unpack(">ii", data[4:12])
    if version != VERSION:
        raise SystemExit(f"Unsupported pack version: {version}")
    offset = 12

    def read_utf() -> str:
        nonlocal offset
        (length,) = struct.unpack(">H", data[offset:offset + 2])
        offset += 2
        value = data[offset:offset + length].decode("utf-8")
        offset += length
        return value

    pack_id = read_utf()
    display_name = read_utf()
    publisher = read_utf()
    (generated_at,) = struct.unpack(">q", data[offset:offset + 8])
    offset += 8
    key_id = read_utf()
    (count,) = struct.unpack(">i", data[offset:offset + 4])
    offset += 4
    entries = []
    for _ in range(count):
        family = read_utf()
        style = read_utf()
        ps_name = read_utf()
        weight, italic_angle, entry_flags = struct.unpack(">iii", data[offset:offset + 12])
        offset += 12
        ascent, descent = struct.unpack(">ff", data[offset:offset + 8])
        offset += 8
        embedding_allowed = bool(data[offset])
        offset += 1
        license_name = read_utf()
        license_url = read_utf()
        download_url = read_utf()
        sha = read_utf()
        (glyph_count,) = struct.unpack(">i", data[offset:offset + 4])
        offset += 4
        aggregate = read_utf()
        (anchor_count,) = struct.unpack(">i", data[offset:offset + 4])
        offset += 4
        offset += anchor_count * 12
        entries.append(
            {
                "familyName": family,
                "styleName": style,
                "postScriptName": ps_name,
                "weight": weight,
                "italicAngle": italic_angle,
                "flags": entry_flags,
                "ascentPer1000": ascent,
                "descentPer1000": descent,
                "embeddingAllowed": embedding_allowed,
                "licenseName": license_name,
                "licenseUrl": license_url,
                "downloadUrl": download_url,
                "sha256": sha,
                "glyphCount": glyph_count,
                "aggregate": aggregate,
                "anchors": anchor_count,
            }
        )
    signed = bool(pack_flags & FLAG_SIGNED)
    payload = data[: offset]
    signature = None
    if signed:
        if offset + SIGNATURE_BYTES != len(data):
            raise SystemExit("Signed pack has an invalid trailing signature length.")
        signature = data[offset:]
        payload = data[:offset]
    elif offset != len(data):
        raise SystemExit("Unsigned pack has trailing bytes.")
    status = "UNSIGNED"
    if signed and args.public_key:
        pub_b64 = Path(args.public_key).read_text(encoding="ascii").strip()
        pub = Ed25519PublicKey.from_public_bytes(base64.b64decode(pub_b64))
        try:
            pub.verify(signature, payload)
            status = "VERIFIED"
        except InvalidSignature:
            status = "INVALID_SIGNATURE"
    elif signed:
        status = "SIGNED_UNVERIFIED"
    print(f"id={pack_id}")
    print(f"name={display_name}")
    print(f"publisher={publisher}")
    print(f"generated_at={generated_at}")
    print(f"key_id={key_id}")
    print(f"entries={len(entries)}")
    print(f"signature={status}")
    for entry in entries:
        print(
            f"  {entry['familyName']} {entry['styleName']} "
            f"ps={entry['postScriptName']} glyphs={entry['glyphCount']} "
            f"anchors={entry['anchors']} license={entry['licenseName']} "
            f"sha256={entry['sha256'][:12]} aggregate={entry['aggregate'][:12]}"
        )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    keygen = sub.add_parser("keygen", help="Generate an Ed25519 pack signing key")
    keygen.add_argument("--private-key", required=True)
    keygen.add_argument("--public-key")
    keygen.add_argument("--key-id")
    keygen.set_defaults(func=cmd_keygen)

    generate = sub.add_parser("generate", help="Build and sign a KFP2 pack")
    generate.add_argument("--output", required=True)
    generate.add_argument("--id", required=True)
    generate.add_argument("--name", required=True)
    generate.add_argument("--publisher", required=True)
    generate.add_argument("--private-key", required=True)
    generate.add_argument("--key-id")
    generate.add_argument("--generated-at", type=int, default=0)
    generate.add_argument("--manifest", help="JSON file mapping font file names to license fields")
    generate.add_argument("--license-name", default="OFL-1.1")
    generate.add_argument("--license-url", default="https://openfontlicense.org")
    generate.add_argument("--skip-aggregate", action="store_true")
    generate.add_argument("--fonts", nargs="+", required=True)
    generate.set_defaults(func=cmd_generate)

    inspect = sub.add_parser("inspect", help="Show pack metadata and verify its signature")
    inspect.add_argument("--pack", required=True)
    inspect.add_argument("--public-key", help="Base64 raw public key file for verification")
    inspect.set_defaults(func=cmd_inspect)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
