// KeyPDFium shaped text insertion using HarfBuzz and PDFium Type0/CID fonts.
#include <jni.h>

#include <hb.h>
#include <hb-ot.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "fpdf_edit.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;

struct ShapedGlyph {
  uint32_t gid = 0;
  uint32_t cluster = 0;
  float x_advance = 0.0f;
  float y_advance = 0.0f;
  float x_offset = 0.0f;
  float y_offset = 0.0f;
};

void AppendCodepointUtf16Hex(uint32_t cp, std::string* out) {
  if (cp <= 0xFFFF) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%04X", cp);
    out->append(buf);
  } else {
    cp -= 0x10000;
    const uint32_t hi = 0xD800 + (cp >> 10);
    const uint32_t lo = 0xDC00 + (cp & 0x3FF);
    char buf[12];
    std::snprintf(buf, sizeof(buf), "%04X%04X", hi, lo);
    out->append(buf);
  }
}

std::string Utf8RangeToUtf16Hex(const std::string& text, size_t begin, size_t end) {
  std::string out;
  size_t i = begin;
  while (i < end && i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    uint32_t cp = 0;
    size_t len = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c & 0xE0) == 0xC0) {
      cp = c & 0x1F;
      len = 2;
    } else if ((c & 0xF0) == 0xE0) {
      cp = c & 0x0F;
      len = 3;
    } else if ((c & 0xF8) == 0xF0) {
      cp = c & 0x07;
      len = 4;
    } else {
      ++i;
      continue;
    }
    if (i + len > end || i + len > text.size()) break;
    bool valid = true;
    for (size_t j = 1; j < len; ++j) {
      const unsigned char cc = static_cast<unsigned char>(text[i + j]);
      if ((cc & 0xC0) != 0x80) {
        valid = false;
        break;
      }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (valid) AppendCodepointUtf16Hex(cp, &out);
    i += len;
  }
  return out;
}

std::string BuildToUnicode(const std::string& text,
                           const std::vector<ShapedGlyph>& glyphs,
                           uint32_t glyph_count) {
  std::vector<uint32_t> cluster_offsets;
  cluster_offsets.reserve(glyphs.size());
  for (const auto& g : glyphs) cluster_offsets.push_back(g.cluster);
  std::sort(cluster_offsets.begin(), cluster_offsets.end());
  cluster_offsets.erase(
      std::unique(cluster_offsets.begin(), cluster_offsets.end()),
      cluster_offsets.end());

  std::map<uint32_t, std::string> gid_to_unicode;
  std::vector<uint32_t> seen_clusters;
  for (const auto& g : glyphs) {
    if (g.gid >= glyph_count) continue;
    if (gid_to_unicode.find(g.gid) != gid_to_unicode.end()) continue;
    const bool first_in_cluster =
        std::find(seen_clusters.begin(), seen_clusters.end(), g.cluster) ==
        seen_clusters.end();
    if (!first_in_cluster) {
      // Additional glyphs of a multi-glyph cluster carry no extra Unicode;
      // map them to NUL so extractors that skip NUL see the cluster once.
      gid_to_unicode[g.gid] = "0000";
      continue;
    }
    seen_clusters.push_back(g.cluster);
    auto it = std::upper_bound(cluster_offsets.begin(), cluster_offsets.end(),
                               g.cluster);
    const size_t next =
        it == cluster_offsets.end() ? text.size() : static_cast<size_t>(*it);
    std::string uni = Utf8RangeToUtf16Hex(text, g.cluster, next);
    if (uni.empty()) uni = "0020";
    gid_to_unicode[g.gid] = uni;
  }

  std::string out =
      "/CIDInit /ProcSet findresource begin\n"
      "12 dict begin\n"
      "begincmap\n"
      "/CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> def\n"
      "/CMapName /Adobe-Identity-H def\n"
      "/CMapType 2 def\n"
      "1 begincodespacerange\n"
      "<0000> <FFFF>\n"
      "endcodespacerange\n";
  std::vector<std::pair<uint32_t, std::string>> entries(gid_to_unicode.begin(),
                                                        gid_to_unicode.end());
  for (size_t start = 0; start < entries.size(); start += 100) {
    const size_t end = std::min(entries.size(), start + 100);
    out += std::to_string(end - start) + " beginbfchar\n";
    for (size_t i = start; i < end; ++i) {
      char src[16];
      std::snprintf(src, sizeof(src), "<%04X> <", entries[i].first & 0xFFFF);
      out += src;
      out += entries[i].second;
      out += ">\n";
    }
    out += "endbfchar\n";
  }
  out +=
      "endcmap\n"
      "CMapName currentdict /CMap defineresource pop\n"
      "end\n"
      "end\n";
  return out;
}

bool ShapeText(const std::vector<uint8_t>& font_data,
               const std::string& text,
               const std::string& language,
               std::vector<ShapedGlyph>* out_glyphs,
               uint32_t* out_upem,
               uint32_t* out_glyph_count) {
  if (font_data.empty() || text.empty()) return false;
  hb_blob_t* blob = hb_blob_create(
      reinterpret_cast<const char*>(font_data.data()),
      static_cast<unsigned int>(font_data.size()), HB_MEMORY_MODE_READONLY,
      nullptr, nullptr);
  if (!blob) return false;
  hb_face_t* face = hb_face_create(blob, 0);
  hb_blob_destroy(blob);
  if (!face) return false;
  hb_font_t* hb_font = hb_font_create(face);
  if (!hb_font) {
    hb_face_destroy(face);
    return false;
  }
  const unsigned int upem = hb_face_get_upem(face);
  const unsigned int glyph_count = hb_face_get_glyph_count(face);
  if (upem == 0 || glyph_count == 0 || glyph_count > 65535) {
    hb_font_destroy(hb_font);
    hb_face_destroy(face);
    return false;
  }
  hb_font_set_scale(hb_font, upem, upem);
  hb_buffer_t* buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, text.c_str(), static_cast<int>(text.size()), 0,
                     static_cast<int>(text.size()));
  hb_buffer_guess_segment_properties(buffer);
  if (!language.empty()) {
    hb_buffer_set_language(buffer, hb_language_from_string(language.c_str(), -1));
  }
  hb_shape(hb_font, buffer, nullptr, 0);
  unsigned int count = 0;
  const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
  const hb_glyph_position_t* positions =
      hb_buffer_get_glyph_positions(buffer, &count);
  bool ok = count > 0;
  out_glyphs->clear();
  out_glyphs->reserve(count);
  for (unsigned int i = 0; i < count && ok; ++i) {
    if (infos[i].codepoint == 0 || infos[i].codepoint >= glyph_count) {
      ok = false;
      break;
    }
    ShapedGlyph g;
    g.gid = infos[i].codepoint;
    g.cluster = infos[i].cluster;
    g.x_advance = static_cast<float>(positions[i].x_advance);
    g.y_advance = static_cast<float>(positions[i].y_advance);
    g.x_offset = static_cast<float>(positions[i].x_offset);
    g.y_offset = static_cast<float>(positions[i].y_offset);
    out_glyphs->push_back(g);
  }
  hb_buffer_destroy(buffer);
  hb_font_destroy(hb_font);
  hb_face_destroy(face);
  if (!ok) {
    out_glyphs->clear();
    return false;
  }
  *out_upem = upem;
  *out_glyph_count = glyph_count;
  return true;
}


uint64_t ComputeGlyphMask(FPDF_FONT font, uint32_t cp) {
  FPDF_GLYPHPATH path = FPDFFont_GetGlyphPath(font, cp, 100.0f);
  if (path == nullptr) return 0;
  const int count = FPDFGlyphPath_CountGlyphSegments(path);
  if (count <= 0) return 0;
  std::vector<std::pair<float, float>> points;
  points.reserve(static_cast<size_t>(count));
  float min_x = 1e30f, max_x = -1e30f, min_y = 1e30f, max_y = -1e30f;
  for (int i = 0; i < count; ++i) {
    FPDF_PATHSEGMENT seg = FPDFGlyphPath_GetGlyphPathSegment(path, i);
    if (seg == nullptr) continue;
    float x = 0.0f, y = 0.0f;
    if (!FPDFPathSegment_GetPoint(seg, &x, &y)) continue;
    points.emplace_back(x, y);
    min_x = std::min(min_x, x);
    max_x = std::max(max_x, x);
    min_y = std::min(min_y, y);
    max_y = std::max(max_y, y);
  }
  if (points.empty()) return 0;
  const float w = max_x - min_x;
  const float h = max_y - min_y;
  uint64_t mask = 0;
  for (const auto& pt : points) {
    const float nx = w > 1e-4f ? (pt.first - min_x) / w : 0.5f;
    const float ny = h > 1e-4f ? (pt.second - min_y) / h : 0.5f;
    const int cx = std::clamp(static_cast<int>(nx * 8.0f), 0, 7);
    const int cy = std::clamp(static_cast<int>(ny * 8.0f), 0, 7);
    mask |= (uint64_t{1} << (cy * 8 + cx));
  }
  return mask;
}

std::vector<FPDF_WCHAR> OneWide(uint32_t cp) {
  std::vector<FPDF_WCHAR> out;
  if (cp <= 0xFFFF) {
    out.push_back(static_cast<FPDF_WCHAR>(cp));
  } else {
    const uint32_t v = cp - 0x10000;
    out.push_back(static_cast<FPDF_WCHAR>(0xD800 + (v >> 10)));
    out.push_back(static_cast<FPDF_WCHAR>(0xDC00 + (v & 0x3FF)));
  }
  out.push_back(0);
  return out;
}

FPDF_FONT LoadShapedFont(FPDF_DOCUMENT doc,
                         const std::vector<uint8_t>& font_bytes,
                         const std::string& cmap,
                         const std::vector<uint8_t>& cid_to_gid) {
  FPDF_FONT font = FPDFText_LoadCidType2Font(
      doc, font_bytes.data(), static_cast<uint32_t>(font_bytes.size()),
      cmap.c_str(), cid_to_gid.data(),
      static_cast<uint32_t>(cid_to_gid.size()));
  if (font == nullptr) {
    font = FPDFText_LoadCidType2Font(
        doc, font_bytes.data(), static_cast<uint32_t>(font_bytes.size()),
        cmap.c_str(), cid_to_gid.data(),
        static_cast<uint32_t>(cid_to_gid.size()));
  }
  return font;
}

bool IsRtlText(const std::vector<uint8_t>& font_data, const std::string& text) {
  hb_blob_t* blob = hb_blob_create(
      reinterpret_cast<const char*>(font_data.data()),
      static_cast<unsigned int>(font_data.size()), HB_MEMORY_MODE_READONLY,
      nullptr, nullptr);
  hb_face_t* face = hb_face_create(blob, 0);
  hb_blob_destroy(blob);
  if (face == nullptr) return false;
  hb_font_t* hb_font = hb_font_create(face);
  hb_face_destroy(face);
  if (hb_font == nullptr) return false;
  hb_buffer_t* buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, text.c_str(), static_cast<int>(text.size()), 0,
                     static_cast<int>(text.size()));
  hb_buffer_guess_segment_properties(buffer);
  const bool rtl = hb_buffer_get_direction(buffer) == HB_DIRECTION_RTL;
  hb_buffer_destroy(buffer);
  hb_font_destroy(hb_font);
  return rtl;
}

}  // namespace

extern "C" {

JNIEXPORT jfloat JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddShapedText(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jbyteArray utf8_text,
    jfloat x,
    jfloat y,
    jfloat font_size,
    jint r,
    jint g,
    jint b,
    jint alpha,
    jbyteArray font_data,
    jstring language) {
  if (utf8_text == nullptr || font_data == nullptr || font_size <= 0.0f) {
    return -1.0f;
  }
  const jsize text_len = env->GetArrayLength(utf8_text);
  const jsize font_len = env->GetArrayLength(font_data);
  if (text_len <= 0 || font_len <= 0) return -1.0f;
  std::string text(static_cast<size_t>(text_len), '\0');
  env->GetByteArrayRegion(utf8_text, 0, text_len,
                          reinterpret_cast<jbyte*>(text.data()));
  std::vector<uint8_t> font_bytes(static_cast<size_t>(font_len));
  env->GetByteArrayRegion(font_data, 0, font_len,
                          reinterpret_cast<jbyte*>(font_bytes.data()));
  std::string lang;
  if (language != nullptr) {
    const char* chars = env->GetStringUTFChars(language, nullptr);
    if (chars != nullptr) {
      lang = chars;
      env->ReleaseStringUTFChars(language, chars);
    }
  }

  std::vector<ShapedGlyph> glyphs;
  uint32_t upem = 0;
  uint32_t glyph_count = 0;
  if (!ShapeText(font_bytes, text, lang, &glyphs, &upem, &glyph_count)) {
    return -1.0f;
  }

  const std::string cmap = BuildToUnicode(text, glyphs, glyph_count);
  std::vector<uint8_t> cid_to_gid(glyph_count * 2, 0);
  for (uint32_t i = 0; i < glyph_count; ++i) {
    cid_to_gid[i * 2] = static_cast<uint8_t>((i >> 8) & 0xFF);
    cid_to_gid[i * 2 + 1] = static_cast<uint8_t>(i & 0xFF);
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return -1.0f;
  if (page_index < 0 || page_index >= FPDF_GetPageCount(entry->doc)) {
    return -1.0f;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return -1.0f;
  FPDF_FONT pdf_font = FPDFText_LoadCidType2Font(
      entry->doc, font_bytes.data(), static_cast<uint32_t>(font_bytes.size()),
      cmap.c_str(), cid_to_gid.data(),
      static_cast<uint32_t>(cid_to_gid.size()));
  if (pdf_font == nullptr) {
    FPDF_ClosePage(page);
    return -1.0f;
  }

  const float scale = font_size / static_cast<float>(upem);
  float total_width = 0.0f;
  for (const auto& glyph : glyphs) total_width += glyph.x_advance * scale;
  // HarfBuzz returns RTL glyphs in visual order. Anchor RTL at the start point
  // on the right by advancing the initial pen to the total width.
  bool rtl = false;
  {
    hb_blob_t* blob = hb_blob_create(
        reinterpret_cast<const char*>(font_bytes.data()),
        static_cast<unsigned int>(font_bytes.size()), HB_MEMORY_MODE_READONLY,
        nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, 0);
    hb_blob_destroy(blob);
    if (face != nullptr) {
      hb_font_t* hb_font = hb_font_create(face);
      hb_face_destroy(face);
      if (hb_font != nullptr) {
        hb_buffer_t* buffer = hb_buffer_create();
        hb_buffer_add_utf8(buffer, text.c_str(), static_cast<int>(text.size()),
                           0, static_cast<int>(text.size()));
        hb_buffer_guess_segment_properties(buffer);
        if (hb_buffer_get_direction(buffer) == HB_DIRECTION_RTL) rtl = true;
        hb_buffer_destroy(buffer);
        hb_font_destroy(hb_font);
      }
    }
  }
  float pen_x = 0.0f;
  float pen_y = 0.0f;
  if (rtl) {
    pen_x = -total_width;
  }

  std::vector<FPDF_PAGEOBJECT> created;
  created.reserve(glyphs.size());
  bool ok = true;
  for (const auto& glyph : glyphs) {
    FPDF_PAGEOBJECT obj =
        FPDFPageObj_CreateTextObj(entry->doc, pdf_font, font_size);
    if (obj == nullptr) {
      ok = false;
      break;
    }
    created.push_back(obj);
    uint32_t code = glyph.gid;
    if (!FPDFText_SetCharcodes(obj, &code, 1) ||
        !FPDFPageObj_SetFillColor(obj, std::clamp(static_cast<int>(r), 0, 255),
                                  std::clamp(static_cast<int>(g), 0, 255),
                                  std::clamp(static_cast<int>(b), 0, 255),
                                  std::clamp(static_cast<int>(alpha), 0, 255))) {
      ok = false;
      break;
    }
    FS_MATRIX matrix = {1.0f, 0.0f, 0.0f, 1.0f,
                        x + (pen_x + glyph.x_offset * scale),
                        y + (pen_y + glyph.y_offset * scale)};
    if (!FPDFPageObj_SetMatrix(obj, &matrix)) {
      ok = false;
      break;
    }
    pen_x += glyph.x_advance * scale;
    pen_y += glyph.y_advance * scale;
  }
  if (ok) {
    for (FPDF_PAGEOBJECT obj : created) {
      if (!FPDFPage_InsertObject(page, obj)) {
        ok = false;
        break;
      }
    }
  }
  if (!ok) {
    for (FPDF_PAGEOBJECT obj : created) {
      // Not inserted objects are still owned by us; inserted objects cannot be
      // double destroyed, so remove any already inserted before cleanup.
      bool inserted = false;
      const int count = FPDFPage_CountObjects(page);
      for (int i = 0; i < count; ++i) {
        if (FPDFPage_GetObject(page, i) == obj) {
          inserted = true;
          break;
        }
      }
      if (inserted) {
        FPDFPage_RemoveObject(page, obj);
      }
      FPDFPageObj_Destroy(obj);
    }
  } else {
    ok = FPDFPage_GenerateContent(page) != 0;
  }
  FPDFFont_Close(pdf_font);
  FPDF_ClosePage(page);
  return ok ? total_width : -1.0f;
}


JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeReplaceTextWithShaped(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jbyteArray utf8_text,
    jbyteArray font_data,
    jstring language) {
  if (utf8_text == nullptr || font_data == nullptr) return JNI_FALSE;
  const jsize text_len = env->GetArrayLength(utf8_text);
  const jsize font_len = env->GetArrayLength(font_data);
  if (text_len <= 0 || font_len <= 0) return JNI_FALSE;
  std::string text(static_cast<size_t>(text_len), '\0');
  env->GetByteArrayRegion(utf8_text, 0, text_len,
                          reinterpret_cast<jbyte*>(text.data()));
  std::vector<uint8_t> font_bytes(static_cast<size_t>(font_len));
  env->GetByteArrayRegion(font_data, 0, font_len,
                          reinterpret_cast<jbyte*>(font_bytes.data()));
  std::string lang;
  if (language != nullptr) {
    const char* chars = env->GetStringUTFChars(language, nullptr);
    if (chars != nullptr) {
      lang = chars;
      env->ReleaseStringUTFChars(language, chars);
    }
  }
  std::vector<ShapedGlyph> glyphs;
  uint32_t upem = 0;
  uint32_t glyph_count = 0;
  if (!ShapeText(font_bytes, text, lang, &glyphs, &upem, &glyph_count)) {
    return JNI_FALSE;
  }
  const std::string cmap = BuildToUnicode(text, glyphs, glyph_count);
  std::vector<uint8_t> cid_to_gid(glyph_count * 2, 0);
  for (uint32_t i = 0; i < glyph_count; ++i) {
    cid_to_gid[i * 2] = static_cast<uint8_t>((i >> 8) & 0xFF);
    cid_to_gid[i * 2 + 1] = static_cast<uint8_t>(i & 0xFF);
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return JNI_FALSE;
  if (page_index < 0 || page_index >= FPDF_GetPageCount(entry->doc)) {
    return JNI_FALSE;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return JNI_FALSE;
  FPDF_PAGEOBJECT original = nullptr;
  if (object_index >= 0 && object_index < FPDFPage_CountObjects(page)) {
    original = FPDFPage_GetObject(page, object_index);
  }
  if (original == nullptr || FPDFPageObj_GetType(original) != FPDF_PAGEOBJ_TEXT) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  float font_size = 0.0f;
  FS_MATRIX matrix{};
  if (!FPDFTextObj_GetFontSize(original, &font_size) || font_size <= 0.0f ||
      !FPDFPageObj_GetMatrix(original, &matrix)) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDF_FONT pdf_font =
      LoadShapedFont(entry->doc, font_bytes, cmap, cid_to_gid);
  if (pdf_font == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  const float scale = font_size / static_cast<float>(upem);
  float total_width = 0.0f;
  for (const auto& g : glyphs) total_width += g.x_advance * scale;
  float pen_x = IsRtlText(font_bytes, text) ? -total_width : 0.0f;

  unsigned int fill_r = 0, fill_g = 0, fill_b = 0, fill_a = 255;
  unsigned int stroke_r = 0, stroke_g = 0, stroke_b = 0, stroke_a = 255;
  const bool has_fill =
      FPDFPageObj_GetFillColor(original, &fill_r, &fill_g, &fill_b, &fill_a) != 0;
  const bool has_stroke =
      FPDFPageObj_GetStrokeColor(original, &stroke_r, &stroke_g, &stroke_b,
                                 &stroke_a) != 0;
  float stroke_width = 0.0f;
  const bool has_stroke_width =
      FPDFPageObj_GetStrokeWidth(original, &stroke_width) != 0;

  std::vector<FPDF_PAGEOBJECT> created;
  created.reserve(glyphs.size());
  bool ok = true;
  for (const auto& glyph : glyphs) {
    FPDF_PAGEOBJECT obj =
        FPDFPageObj_CreateTextObj(entry->doc, pdf_font, font_size);
    if (obj == nullptr) {
      ok = false;
      break;
    }
    created.push_back(obj);
    uint32_t code = glyph.gid;
    if (!FPDFText_SetCharcodes(obj, &code, 1) ||
        !FPDFTextObj_CopyTextStyle(obj, original)) {
      ok = false;
      break;
    }
    if (has_fill) FPDFPageObj_SetFillColor(obj, fill_r, fill_g, fill_b, fill_a);
    if (has_stroke) {
      FPDFPageObj_SetStrokeColor(obj, stroke_r, stroke_g, stroke_b, stroke_a);
      if (has_stroke_width) FPDFPageObj_SetStrokeWidth(obj, stroke_width);
    }
    const float offset_x = pen_x + glyph.x_offset * scale;
    const float offset_y = glyph.y_offset * scale;
    FS_MATRIX glyph_matrix = matrix;
    glyph_matrix.e = matrix.e + matrix.a * offset_x + matrix.c * offset_y;
    glyph_matrix.f = matrix.f + matrix.b * offset_x + matrix.d * offset_y;
    if (!FPDFPageObj_SetMatrix(obj, &glyph_matrix)) {
      ok = false;
      break;
    }
    pen_x += glyph.x_advance * scale;
  }
  if (ok && !FPDFPage_RemoveObject(page, original)) {
    ok = false;
  }
  if (ok) {
    for (size_t i = 0; i < created.size(); ++i) {
      if (!FPDFPage_InsertObjectAtIndex(
              page, created[i], static_cast<size_t>(object_index) + i)) {
        for (size_t j = 0; j < i; ++j) {
          FPDF_PAGEOBJECT inserted =
              FPDFPage_GetObject(page, object_index + static_cast<int>(j));
          if (inserted != nullptr) {
            FPDFPage_RemoveObject(page, inserted);
            FPDFPageObj_Destroy(inserted);
          }
        }
        FPDFPage_InsertObjectAtIndex(page, original,
                                     static_cast<size_t>(object_index));
        for (size_t j = i + 1; j < created.size(); ++j) {
          FPDFPageObj_Destroy(created[j]);
        }
        created.clear();
        original = nullptr;
        ok = false;
        break;
      }
    }
  }
  if (ok) {
    FPDFPageObj_Destroy(original);
    original = nullptr;
    ok = FPDFPage_GenerateContent(page) != 0;
  } else if (original != nullptr) {
    for (FPDF_PAGEOBJECT obj : created) {
      if (obj != nullptr) {
        bool inserted = false;
        const int count = FPDFPage_CountObjects(page);
        for (int i = 0; i < count; ++i) {
          if (FPDFPage_GetObject(page, i) == obj) {
            inserted = true;
            break;
          }
        }
        if (inserted) FPDFPage_RemoveObject(page, obj);
        FPDFPageObj_Destroy(obj);
      }
    }
  }
  FPDFFont_Close(pdf_font);
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}


JNIEXPORT jlongArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeFontGlyphMasks(
    JNIEnv* env,
    jobject /*thiz*/,
    jbyteArray font_data,
    jintArray codepoints) {
  if (font_data == nullptr || codepoints == nullptr) return nullptr;
  const jsize font_len = env->GetArrayLength(font_data);
  const jsize cp_len = env->GetArrayLength(codepoints);
  if (font_len <= 0 || cp_len <= 0) return nullptr;
  std::vector<uint8_t> font_bytes(static_cast<size_t>(font_len));
  env->GetByteArrayRegion(font_data, 0, font_len,
                          reinterpret_cast<jbyte*>(font_bytes.data()));
  std::vector<jint> cps(static_cast<size_t>(cp_len));
  env->GetIntArrayRegion(codepoints, 0, cp_len, cps.data());

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  FPDF_DOCUMENT doc = FPDF_CreateNewDocument();
  if (doc == nullptr) return nullptr;
  FPDF_FONT font = FPDFText_LoadFont(
      doc, font_bytes.data(), static_cast<uint32_t>(font_bytes.size()),
      FPDF_FONT_TRUETYPE, 1);
  if (font == nullptr) {
    font = FPDFText_LoadFont(
        doc, font_bytes.data(), static_cast<uint32_t>(font_bytes.size()),
        FPDF_FONT_TYPE1, 1);
  }
  if (font == nullptr) {
    font = FPDFText_LoadFont(
        doc, font_bytes.data(), static_cast<uint32_t>(font_bytes.size()),
        FPDF_FONT_TRUETYPE, 0);
  }
  if (font == nullptr) {
    FPDF_CloseDocument(doc);
    return nullptr;
  }
  FPDF_PAGEOBJECT probe = FPDFPageObj_CreateTextObj(doc, font, 100.0f);
  if (probe == nullptr) {
    FPDFFont_Close(font);
    FPDF_CloseDocument(doc);
    return nullptr;
  }
  std::vector<jlong> masks(static_cast<size_t>(cp_len), 0);
  for (jsize i = 0; i < cp_len; ++i) {
    const uint32_t cp = static_cast<uint32_t>(cps[static_cast<size_t>(i)]);
    const std::vector<FPDF_WCHAR> wide = OneWide(cp);
    if (FPDFTextObj_CanEncodeText(probe, wide.data()) != 0) {
      masks[static_cast<size_t>(i)] =
          static_cast<jlong>(ComputeGlyphMask(font, cp));
    }
  }
  FPDFPageObj_Destroy(probe);
  FPDFFont_Close(font);
  FPDF_CloseDocument(doc);
  jlongArray out = env->NewLongArray(cp_len);
  if (out != nullptr) {
    env->SetLongArrayRegion(out, 0, cp_len, masks.data());
  }
  return out;
}

JNIEXPORT jlongArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeTextObjectGlyphMasks(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jintArray codepoints) {
  if (codepoints == nullptr) return nullptr;
  const jsize cp_len = env->GetArrayLength(codepoints);
  if (cp_len <= 0) return nullptr;
  std::vector<jint> cps(static_cast<size_t>(cp_len));
  env->GetIntArrayRegion(codepoints, 0, cp_len, cps.data());

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return nullptr;
  if (page_index < 0 || page_index >= FPDF_GetPageCount(entry->doc)) {
    return nullptr;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return nullptr;
  FPDF_PAGEOBJECT original = nullptr;
  if (object_index >= 0 && object_index < FPDFPage_CountObjects(page)) {
    original = FPDFPage_GetObject(page, object_index);
  }
  if (original == nullptr || FPDFPageObj_GetType(original) != FPDF_PAGEOBJ_TEXT) {
    FPDF_ClosePage(page);
    return nullptr;
  }
  FPDF_FONT font = FPDFTextObj_GetFont(original);
  if (font == nullptr) {
    FPDF_ClosePage(page);
    return nullptr;
  }
  std::vector<jlong> masks(static_cast<size_t>(cp_len), 0);
  for (jsize i = 0; i < cp_len; ++i) {
    const uint32_t cp = static_cast<uint32_t>(cps[static_cast<size_t>(i)]);
    const std::vector<FPDF_WCHAR> wide = OneWide(cp);
    if (FPDFTextObj_CanEncodeText(original, wide.data()) != 0) {
      masks[static_cast<size_t>(i)] =
          static_cast<jlong>(ComputeGlyphMask(font, cp));
    }
  }
  FPDF_ClosePage(page);
  jlongArray out = env->NewLongArray(cp_len);
  if (out != nullptr) {
    env->SetLongArrayRegion(out, 0, cp_len, masks.data());
  }
  return out;
}

}  // extern "C"
