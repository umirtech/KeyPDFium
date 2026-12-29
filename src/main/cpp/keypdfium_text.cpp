// KeyPDFium mixed-font text replacement. Uses PDFium's public text/font APIs
// plus fork helpers for style copying and advance measurement.
#include <jni.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

#include "fpdf_edit.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;

struct CodePoint {
  uint32_t value = 0;
  bool surrogate_pair = false;
};

bool DecodeUtf16(const jchar* chars, jsize len, std::vector<CodePoint>* out) {
  if (chars == nullptr || len <= 0 || out == nullptr) return false;
  out->clear();
  for (jsize i = 0; i < len; ++i) {
    uint32_t unit = chars[i];
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      if (i + 1 >= len) return false;
      uint32_t low = chars[i + 1];
      if (low < 0xDC00 || low > 0xDFFF) return false;
      const uint32_t cp = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
      out->push_back({cp, true});
      ++i;
    } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
      return false;
    } else {
      out->push_back({unit, false});
    }
  }
  return !out->empty();
}

void AppendUtf16(const std::vector<CodePoint>& cps,
                 size_t start,
                 size_t end,
                 std::vector<FPDF_WCHAR>* out) {
  out->clear();
  for (size_t i = start; i < end; ++i) {
    const uint32_t cp = cps[i].value;
    if (cps[i].surrogate_pair) {
      const uint32_t v = cp - 0x10000;
      out->push_back(static_cast<FPDF_WCHAR>(0xD800 + (v >> 10)));
      out->push_back(static_cast<FPDF_WCHAR>(0xDC00 + (v & 0x3FF)));
    } else {
      out->push_back(static_cast<FPDF_WCHAR>(cp));
    }
  }
  out->push_back(0);
}

std::vector<FPDF_WCHAR> SingleCharWide(const CodePoint& cp) {
  std::vector<FPDF_WCHAR> out;
  AppendUtf16({cp}, 0, 1, &out);
  return out;
}

FPDF_FONT LoadFallbackFont(FPDF_DOCUMENT doc, const std::vector<uint8_t>& data) {
  FPDF_FONT font = FPDFText_LoadFont(doc, data.data(),
                                     static_cast<uint32_t>(data.size()),
                                     FPDF_FONT_TRUETYPE, 1);
  if (font == nullptr) {
    font = FPDFText_LoadFont(doc, data.data(),
                             static_cast<uint32_t>(data.size()),
                             FPDF_FONT_TYPE1, 1);
  }
  if (font == nullptr) {
    font = FPDFText_LoadFont(doc, data.data(),
                             static_cast<uint32_t>(data.size()),
                             FPDF_FONT_TRUETYPE, 0);
  }
  return font;
}

struct Run {
  bool fallback = false;
  size_t start = 0;
  size_t end = 0;
};

void CopyPaintStyle(FPDF_PAGEOBJECT src, FPDF_PAGEOBJECT dst) {
  unsigned int r = 0, g = 0, b = 0, a = 0;
  if (FPDFPageObj_GetFillColor(src, &r, &g, &b, &a)) {
    FPDFPageObj_SetFillColor(dst, r, g, b, a);
  }
  if (FPDFPageObj_GetStrokeColor(src, &r, &g, &b, &a)) {
    FPDFPageObj_SetStrokeColor(dst, r, g, b, a);
  }
  float stroke_width = 0.0f;
  if (FPDFPageObj_GetStrokeWidth(src, &stroke_width)) {
    FPDFPageObj_SetStrokeWidth(dst, stroke_width);
  }
  const int line_join = FPDFPageObj_GetLineJoin(src);
  if (line_join >= 0) FPDFPageObj_SetLineJoin(dst, line_join);
  const int line_cap = FPDFPageObj_GetLineCap(src);
  if (line_cap >= 0) FPDFPageObj_SetLineCap(dst, line_cap);
}


struct GlyphSignature {
  bool valid = false;
  float advance = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
  float length = 0.0f;
  float area = 0.0f;
  int segments = 0;
};

GlyphSignature GetGlyphSignature(FPDF_FONT font, uint32_t cp, float size) {
  GlyphSignature sig;
  if (font == nullptr) return sig;
  FPDF_GLYPHPATH path = FPDFFont_GetGlyphPath(font, cp, size);
  if (path == nullptr) return sig;
  const int count = FPDFGlyphPath_CountGlyphSegments(path);
  if (count <= 0) return sig;
  float min_x = 1e30f, max_x = -1e30f, min_y = 1e30f, max_y = -1e30f;
  float prev_x = 0.0f, prev_y = 0.0f, first_x = 0.0f, first_y = 0.0f;
  float length = 0.0f, area = 0.0f;
  bool have_prev = false;
  for (int i = 0; i < count; ++i) {
    FPDF_PATHSEGMENT seg = FPDFGlyphPath_GetGlyphPathSegment(path, i);
    if (seg == nullptr) continue;
    float x = 0.0f, y = 0.0f;
    if (!FPDFPathSegment_GetPoint(seg, &x, &y)) continue;
    min_x = std::min(min_x, x);
    max_x = std::max(max_x, x);
    min_y = std::min(min_y, y);
    max_y = std::max(max_y, y);
    if (!have_prev) {
      first_x = x;
      first_y = y;
      have_prev = true;
    } else {
      const float dx = x - prev_x;
      const float dy = y - prev_y;
      length += std::sqrt(dx * dx + dy * dy);
      area += prev_x * y - x * prev_y;
    }
    prev_x = x;
    prev_y = y;
  }
  if (!have_prev) return sig;
  const float dx = first_x - prev_x;
  const float dy = first_y - prev_y;
  length += std::sqrt(dx * dx + dy * dy);
  area += prev_x * first_y - first_x * prev_y;
  float advance = 0.0f;
  if (!FPDFFont_GetGlyphWidth(font, cp, size, &advance)) advance = 0.0f;
  sig.valid = true;
  sig.advance = advance;
  sig.width = max_x - min_x;
  sig.height = max_y - min_y;
  sig.length = length;
  sig.area = std::fabs(area) * 0.5f;
  sig.segments = count;
  return sig;
}

float RatioSimilarity(float a, float b) {
  const float scale = std::max(std::max(std::fabs(a), std::fabs(b)), 1e-4f);
  return std::clamp(1.0f - std::fabs(a - b) / scale, 0.0f, 1.0f);
}

float SignatureSimilarity(const GlyphSignature& a, const GlyphSignature& b) {
  if (!a.valid || !b.valid) return 0.0f;
  const float width_sim = RatioSimilarity(a.width, b.width);
  const float height_sim = RatioSimilarity(a.height, b.height);
  const float advance_sim = RatioSimilarity(a.advance, b.advance);
  const float length_sim = RatioSimilarity(a.length, b.length);
  const float area_sim = RatioSimilarity(a.area, b.area);
  const float seg_sim = RatioSimilarity(static_cast<float>(a.segments),
                                        static_cast<float>(b.segments));
  return width_sim * 0.18f + height_sim * 0.16f + advance_sim * 0.20f +
         length_sim * 0.16f + area_sim * 0.18f + seg_sim * 0.12f;
}

}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeReplaceTextWithFallback(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jstring new_text,
    jbyteArray font_data) {
  if (new_text == nullptr || font_data == nullptr) return JNI_FALSE;
  const jsize text_len = env->GetStringLength(new_text);
  if (text_len <= 0) return JNI_FALSE;
  const jchar* text_chars = env->GetStringChars(new_text, nullptr);
  if (text_chars == nullptr) return JNI_FALSE;
  std::vector<CodePoint> codepoints;
  const bool decoded = DecodeUtf16(text_chars, text_len, &codepoints);
  env->ReleaseStringChars(new_text, text_chars);
  if (!decoded) return JNI_FALSE;

  const jsize font_len = env->GetArrayLength(font_data);
  if (font_len <= 0) return JNI_FALSE;
  std::vector<uint8_t> font_bytes(static_cast<size_t>(font_len));
  env->GetByteArrayRegion(font_data, 0, font_len,
                          reinterpret_cast<jbyte*>(font_bytes.data()));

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
  FPDF_FONT original_font = FPDFTextObj_GetFont(original);
  float font_size = 0.0f;
  if (original_font == nullptr ||
      !FPDFTextObj_GetFontSize(original, &font_size) || font_size <= 0.0f) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }

  FPDF_FONT fallback_font = LoadFallbackFont(entry->doc, font_bytes);
  if (fallback_font == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDF_PAGEOBJECT fallback_probe =
      FPDFPageObj_CreateTextObj(entry->doc, fallback_font, font_size);
  if (fallback_probe == nullptr) {
    FPDFFont_Close(fallback_font);
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }

  // Decide which font handles each codepoint and group into runs.
  std::vector<Run> runs;
  for (size_t i = 0; i < codepoints.size(); ++i) {
    const std::vector<FPDF_WCHAR> one = SingleCharWide(codepoints[i]);
    const bool original_ok =
        FPDFTextObj_CanEncodeText(original, one.data()) != 0;
    const bool fallback_ok = !original_ok &&
        FPDFTextObj_CanEncodeText(fallback_probe, one.data()) != 0;
    if (!original_ok && !fallback_ok) {
      FPDFPageObj_Destroy(fallback_probe);
      FPDFFont_Close(fallback_font);
      FPDF_ClosePage(page);
      return JNI_FALSE;
    }
    const bool use_fallback = !original_ok;
    if (runs.empty() || runs.back().fallback != use_fallback) {
      runs.push_back({use_fallback, i, i + 1});
    } else {
      runs.back().end = i + 1;
    }
  }

  FS_MATRIX original_matrix{};
  if (!FPDFPageObj_GetMatrix(original, &original_matrix)) {
    FPDFPageObj_Destroy(fallback_probe);
    FPDFFont_Close(fallback_font);
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }

  std::vector<FPDF_PAGEOBJECT> created;
  created.reserve(runs.size());
  float offset = 0.0f;
  bool ok = true;
  for (const Run& run : runs) {
    std::vector<FPDF_WCHAR> run_wide;
    AppendUtf16(codepoints, run.start, run.end, &run_wide);
    FPDF_FONT run_font = run.fallback ? fallback_font : original_font;
    FPDF_PAGEOBJECT run_obj =
        FPDFPageObj_CreateTextObj(entry->doc, run_font, font_size);
    if (run_obj == nullptr) {
      ok = false;
      break;
    }
    created.push_back(run_obj);
    if (!FPDFTextObj_CopyTextStyle(run_obj, original)) {
      ok = false;
      break;
    }
    CopyPaintStyle(original, run_obj);
    if (FPDFText_SetText(run_obj, run_wide.data()) == 0) {
      ok = false;
      break;
    }
    float run_width = 0.0f;
    if (!FPDFTextObj_MeasureTextWithFont(original, run_font, run_wide.data(),
                                         &run_width)) {
      ok = false;
      break;
    }
    FS_MATRIX matrix = original_matrix;
    matrix.e = original_matrix.e + original_matrix.a * offset;
    matrix.f = original_matrix.f + original_matrix.b * offset;
    if (!FPDFPageObj_SetMatrix(run_obj, &matrix)) {
      ok = false;
      break;
    }
    offset += run_width;
  }

  if (ok) {
    // Validate insertion index before mutating the page.
    const int count = FPDFPage_CountObjects(page);
    if (object_index < 0 || object_index >= count) {
      ok = false;
    }
  }
  if (ok) {
    if (!FPDFPage_RemoveObject(page, original)) {
      ok = false;
    }
  }
  if (ok) {
    for (size_t i = 0; i < created.size(); ++i) {
      if (!FPDFPage_InsertObjectAtIndex(page, created[i],
                                        static_cast<size_t>(object_index) + i)) {
        // Restore as much as possible: remove already inserted runs and put
        // the original object back in place.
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
        // The failed InsertObjectAtIndex already consumes/destroys its
        // object through a unique_ptr; only later runs remain ours.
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
    if (FPDFPage_GenerateContent(page) == 0) ok = false;
  } else {
    if (original != nullptr) {
      // Original was not inserted back yet (failure happened before removal).
      for (FPDF_PAGEOBJECT obj : created) {
        FPDFPageObj_Destroy(obj);
      }
    }
  }

  FPDFPageObj_Destroy(fallback_probe);
  FPDFFont_Close(fallback_font);
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}


JNIEXPORT jfloat JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeFontOutlineSimilarity(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jbyteArray font_data,
    jstring sample_text) {
  if (font_data == nullptr || sample_text == nullptr) return -1.0f;
  const jsize sample_len = env->GetStringLength(sample_text);
  const jchar* sample_chars = env->GetStringChars(sample_text, nullptr);
  if (sample_chars == nullptr) return -1.0f;
  std::vector<CodePoint> sample;
  const bool decoded = DecodeUtf16(sample_chars, sample_len, &sample);
  env->ReleaseStringChars(sample_text, sample_chars);
  if (!decoded) return -1.0f;
  const jsize font_len = env->GetArrayLength(font_data);
  if (font_len <= 0) return -1.0f;
  std::vector<uint8_t> font_bytes(static_cast<size_t>(font_len));
  env->GetByteArrayRegion(font_data, 0, font_len,
                          reinterpret_cast<jbyte*>(font_bytes.data()));

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return -1.0f;
  if (page_index < 0 || page_index >= FPDF_GetPageCount(entry->doc)) {
    return -1.0f;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return -1.0f;
  FPDF_PAGEOBJECT original = nullptr;
  if (object_index >= 0 && object_index < FPDFPage_CountObjects(page)) {
    original = FPDFPage_GetObject(page, object_index);
  }
  FPDF_FONT source_font =
      (original != nullptr && FPDFPageObj_GetType(original) == FPDF_PAGEOBJ_TEXT)
          ? FPDFTextObj_GetFont(original)
          : nullptr;
  if (source_font == nullptr) {
    FPDF_ClosePage(page);
    return -1.0f;
  }

  FPDF_DOCUMENT scratch_doc = FPDF_CreateNewDocument();
  if (scratch_doc == nullptr) {
    FPDF_ClosePage(page);
    return -1.0f;
  }
  FPDF_FONT fallback_font = LoadFallbackFont(scratch_doc, font_bytes);
  if (fallback_font == nullptr) {
    FPDF_CloseDocument(scratch_doc);
    FPDF_ClosePage(page);
    return -1.0f;
  }
  FPDF_PAGEOBJECT fallback_probe =
      FPDFPageObj_CreateTextObj(scratch_doc, fallback_font, 100.0f);
  if (fallback_probe == nullptr) {
    FPDFFont_Close(fallback_font);
    FPDF_CloseDocument(scratch_doc);
    FPDF_ClosePage(page);
    return -1.0f;
  }

  float total = 0.0f;
  int compared = 0;
  std::vector<uint32_t> seen;
  for (const CodePoint& cp : sample) {
    if (compared >= 24) break;
    if (std::find(seen.begin(), seen.end(), cp.value) != seen.end()) continue;
    seen.push_back(cp.value);
    const std::vector<FPDF_WCHAR> one = SingleCharWide(cp);
    if (FPDFTextObj_CanEncodeText(original, one.data()) == 0) continue;
    if (FPDFTextObj_CanEncodeText(fallback_probe, one.data()) == 0) continue;
    const GlyphSignature src = GetGlyphSignature(source_font, cp.value, 100.0f);
    const GlyphSignature dst = GetGlyphSignature(fallback_font, cp.value, 100.0f);
    if (!src.valid || !dst.valid) continue;
    total += SignatureSimilarity(src, dst);
    ++compared;
  }

  FPDFPageObj_Destroy(fallback_probe);
  FPDFFont_Close(fallback_font);
  FPDF_CloseDocument(scratch_doc);
  FPDF_ClosePage(page);
  return compared > 0 ? total / static_cast<float>(compared) : -1.0f;
}

}  // extern "C"
