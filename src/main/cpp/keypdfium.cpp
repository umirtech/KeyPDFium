// KeyPDFium native bridge: JNI entry points over upstream Chromium PDFium's
// stable public C API. Built against the static libpdfium.a produced by
// native/build-native.sh; linked statically into libkeypdfium.so.
//
// Concurrency: PDFium's public API is not documented as thread-safe for a
// shared document, so every entry point serializes on g_mutex. Calls are
// short (page render / text extraction); Kotlin coroutines dispatch them on
// Dispatchers.IO.

#include <jni.h>
#include <android/bitmap.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "fpdf_annot.h"
#include "fpdf_doc.h"
#include "fpdf_edit.h"
#include "fpdf_formfill.h"
#include "fpdf_text.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

#ifndef KEYPDFIUM_PDFIUM_REVISION
#define KEYPDFIUM_PDFIUM_REVISION "unknown"
#endif

namespace keypdfium {

std::mutex g_mutex;
std::once_flag g_init_once;
thread_local int g_last_error = FPDF_ERR_SUCCESS;
jlong g_next_id = 1;

void EnsureInit() {
  std::call_once(g_init_once, []() { FPDF_InitLibrary(); });
}

std::unordered_map<jlong, DocEntry> g_docs;

jlong RegisterDocument(FPDF_DOCUMENT doc) {
  const jlong id = g_next_id++;
  DocEntry entry;
  entry.doc = doc;
  g_docs.emplace(id, std::move(entry));
  return id;
}

DocEntry* FindDoc(jlong handle) {
  auto it = g_docs.find(handle);
  return it == g_docs.end() ? nullptr : &it->second;
}

}  // namespace keypdfium

namespace {

using namespace keypdfium;

// Display-space geometry: maps PDF user-space coordinates (bottom-left origin)
// to the page image's top-left origin coordinates, honoring /CropBox origin
// and /Rotate. Mirrors CPDF_Page::GetDisplayMatrix(rect, 0).
struct PageGeometry {
  float left = 0;
  float bottom = 0;
  float right = 0;
  float top = 0;
  float width = 0;
  float height = 0;
  int rotation = 0;

  float MapX(float x, float y) const {
    switch (rotation) {
      case 1:
        return y - bottom;
      case 2:
        return right - x;
      case 3:
        return top - y;
      default:
        return x - left;
    }
  }

  float MapY(float x, float y) const {
    switch (rotation) {
      case 1:
        return x - left;
      case 2:
        return y - bottom;
      case 3:
        return right - x;
      default:
        return top - y;
    }
  }
};

PageGeometry GetGeometry(FPDF_PAGE page) {
  PageGeometry g;
  FS_RECTF bbox;
  if (FPDF_GetPageBoundingBox(page, &bbox)) {
    g.left = bbox.left;
    g.bottom = bbox.bottom;
    g.right = bbox.right;
    g.top = bbox.top;
  } else {
    g.width = FPDF_GetPageWidthF(page);
    g.height = FPDF_GetPageHeightF(page);
    g.right = g.width;
    g.top = g.height;
  }
  g.width = FPDF_GetPageWidthF(page);
  g.height = FPDF_GetPageHeightF(page);
  if (g.width <= 0 || g.height <= 0) {
    g.width = g.right - g.left;
    g.height = g.top - g.bottom;
  }
  g.rotation = FPDFPage_GetRotation(page);
  if (g.rotation < 0 || g.rotation > 3) {
    g.rotation = 0;
  }
  return g;
}

bool LoadPassword(JNIEnv* env, jstring password, std::string* out, bool* present) {
  *present = password != nullptr;
  if (password == nullptr) return true;
  const char* utf = env->GetStringUTFChars(password, nullptr);
  if (utf == nullptr) return false;
  out->assign(utf);
  env->ReleaseStringUTFChars(password, utf);
  return true;
}

void SecureZeroString(std::string* value) {
  if (value == nullptr) return;
  volatile char* data = value->empty() ? nullptr : &(*value)[0];
  for (size_t i = 0; i < value->size(); ++i) {
    data[i] = 0;
  }
  value->clear();
}

void AppendUtf16(std::u16string* out, uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF) return;
  if (cp <= 0xFFFF) {
    out->push_back(static_cast<char16_t>(cp));
  } else {
    cp -= 0x10000;
    out->push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
    out->push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
  }
}

bool IsWhitespace(uint32_t cp) {
  if (cp == 0x20 || (cp >= 0x09 && cp <= 0x0D) || cp == 0xA0) return true;
  if (cp >= 0x2000 && cp <= 0x200A) return true;
  if (cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
      cp == 0x3000) {
    return true;
  }
  return false;
}

struct Glyph {
  uint32_t cp = 0;
  float left = 0;
  float right = 0;
  float baseline = 0;  // Display-space baseline (top-origin), for lines.
  float top = 0;       // Display-space line-box top.
  float bottom = 0;    // Display-space line-box bottom.
};

struct WordBox {
  std::u16string text;
  int line = 0;
  float x = 0;
  float baseline = 0;
  float width = 0;
  float height = 0;
};

struct CharRun {
  std::vector<Glyph> glyphs;
};

struct LineGroup {
  float baseline = 0;
  std::vector<Glyph> glyphs;
};

jobjectArray BuildWordResult(JNIEnv* env, const std::vector<WordBox>& words) {
  jclass object_cls = env->FindClass("java/lang/Object");
  jclass string_cls = env->FindClass("java/lang/String");
  if (object_cls == nullptr || string_cls == nullptr) return nullptr;

  jobjectArray texts =
      env->NewObjectArray(static_cast<jsize>(words.size()), string_cls, nullptr);
  jfloatArray coords =
      env->NewFloatArray(static_cast<jsize>(words.size() * 5));
  if (texts == nullptr || coords == nullptr) return nullptr;

  std::vector<jfloat> flat(words.size() * 5);
  for (size_t i = 0; i < words.size(); ++i) {
    const WordBox& w = words[i];
    jstring s = env->NewString(
        reinterpret_cast<const jchar*>(w.text.data()),
        static_cast<jsize>(w.text.size()));
    if (s != nullptr) {
      env->SetObjectArrayElement(texts, static_cast<jsize>(i), s);
      env->DeleteLocalRef(s);
    }
    const size_t o = i * 5;
    flat[o + 0] = static_cast<jfloat>(w.line);
    flat[o + 1] = static_cast<jfloat>(w.x);
    flat[o + 2] = static_cast<jfloat>(w.baseline);
    flat[o + 3] = static_cast<jfloat>(w.width);
    flat[o + 4] = static_cast<jfloat>(w.height);
  }
  env->SetFloatArrayRegion(coords, 0, static_cast<jsize>(flat.size()),
                           flat.data());

  jobjectArray result = env->NewObjectArray(2, object_cls, nullptr);
  if (result == nullptr) return nullptr;
  env->SetObjectArrayElement(result, 0, texts);
  env->SetObjectArrayElement(result, 1, coords);
  env->DeleteLocalRef(texts);
  env->DeleteLocalRef(coords);
  env->DeleteLocalRef(string_cls);
  env->DeleteLocalRef(object_cls);
  return result;
}

jobjectArray BuildLinkResult(JNIEnv* env,
                             const std::vector<float>& coords,
                             const std::vector<std::string>& uris,
                             const std::vector<jint>& dest_pages) {
  const size_t n = dest_pages.size();
  jclass object_cls = env->FindClass("java/lang/Object");
  jclass string_cls = env->FindClass("java/lang/String");
  if (object_cls == nullptr || string_cls == nullptr) return nullptr;

  jfloatArray jcoords =
      env->NewFloatArray(static_cast<jsize>(coords.size()));
  jobjectArray juris =
      env->NewObjectArray(static_cast<jsize>(n), string_cls, nullptr);
  jintArray jdest = env->NewIntArray(static_cast<jsize>(n));
  if (jcoords == nullptr || juris == nullptr || jdest == nullptr) return nullptr;

  env->SetFloatArrayRegion(jcoords, 0, static_cast<jsize>(coords.size()),
                           coords.data());
  for (size_t i = 0; i < n; ++i) {
    if (uris[i].empty()) continue;
    jstring s = env->NewStringUTF(uris[i].c_str());
    if (s != nullptr) {
      env->SetObjectArrayElement(juris, static_cast<jsize>(i), s);
      env->DeleteLocalRef(s);
    }
  }
  env->SetIntArrayRegion(jdest, 0, static_cast<jsize>(n), dest_pages.data());

  jobjectArray result = env->NewObjectArray(3, object_cls, nullptr);
  if (result == nullptr) return nullptr;
  env->SetObjectArrayElement(result, 0, jcoords);
  env->SetObjectArrayElement(result, 1, juris);
  env->SetObjectArrayElement(result, 2, jdest);
  env->DeleteLocalRef(jcoords);
  env->DeleteLocalRef(juris);
  env->DeleteLocalRef(jdest);
  env->DeleteLocalRef(string_cls);
  env->DeleteLocalRef(object_cls);
  return result;
}

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeVersion(JNIEnv* env,
                                                           jobject /*thiz*/) {
  return env->NewStringUTF("keypdfium/1 (upstream chromium/" KEYPDFIUM_PDFIUM_REVISION ")");
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeInit(JNIEnv* /*env*/,
                                                         jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeLastError(JNIEnv* /*env*/,
                                                             jobject /*thiz*/) {
  return g_last_error;
}

JNIEXPORT jlong JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeOpen(
    JNIEnv* env, jobject /*thiz*/, jbyteArray bytes, jstring password) {
  if (bytes == nullptr) {
    g_last_error = FPDF_ERR_FORMAT;
    return 0;
  }
  std::string pwd;
  bool has_password = false;
  if (!LoadPassword(env, password, &pwd, &has_password)) {
    g_last_error = FPDF_ERR_UNKNOWN;
    return 0;
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();

  const jsize len = env->GetArrayLength(bytes);
  if (len <= 0) {
    g_last_error = FPDF_ERR_FORMAT;
    return 0;
  }
  std::vector<uint8_t> data(static_cast<size_t>(len));
  env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(data.data()));

  const char* pwd_ptr = has_password ? pwd.c_str() : nullptr;
  FPDF_DOCUMENT doc =
      FPDF_LoadMemDocument64(data.data(), data.size(), pwd_ptr);
  if (doc == nullptr) {
    g_last_error = FPDF_GetLastError();
    return 0;
  }
  g_last_error = FPDF_ERR_SUCCESS;

  const jlong id = g_next_id++;
  DocEntry entry;
  entry.doc = doc;
  entry.bytes = std::move(data);
  g_docs.emplace(id, std::move(entry));
  return id;
}

JNIEXPORT jlong JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeOpenWithPasswordBytes(
    JNIEnv* env,
    jobject /*thiz*/,
    jbyteArray bytes,
    jbyteArray password) {
  if (bytes == nullptr) {
    g_last_error = FPDF_ERR_FORMAT;
    return 0;
  }
  std::string pwd;
  bool has_password = password != nullptr;
  if (password != nullptr) {
    const jsize pwd_len = env->GetArrayLength(password);
    if (pwd_len > 0) {
      pwd.resize(static_cast<size_t>(pwd_len));
      env->GetByteArrayRegion(password, 0, pwd_len,
                              reinterpret_cast<jbyte*>(&pwd[0]));
    }
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();

  const jsize len = env->GetArrayLength(bytes);
  if (len <= 0) {
    SecureZeroString(&pwd);
    g_last_error = FPDF_ERR_FORMAT;
    return 0;
  }
  std::vector<uint8_t> data(static_cast<size_t>(len));
  env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(data.data()));

  const char* pwd_ptr = has_password ? pwd.c_str() : nullptr;
  FPDF_DOCUMENT doc =
      FPDF_LoadMemDocument64(data.data(), data.size(), pwd_ptr);
  SecureZeroString(&pwd);
  if (doc == nullptr) {
    g_last_error = FPDF_GetLastError();
    return 0;
  }
  g_last_error = FPDF_ERR_SUCCESS;

  const jlong id = g_next_id++;
  DocEntry entry;
  entry.doc = doc;
  entry.bytes = std::move(data);
  g_docs.emplace(id, std::move(entry));
  return id;
}

JNIEXPORT void JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeClose(JNIEnv* /*env*/,
                                                         jobject /*thiz*/,
                                                         jlong handle) {
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_docs.find(handle);
  if (it == g_docs.end()) return;
  if (it->second.form != nullptr) {
    FPDFDOC_ExitFormFillEnvironment(it->second.form);
  }
  if (it->second.doc != nullptr) {
    FPDF_CloseDocument(it->second.doc);
  }
  g_docs.erase(it);
}

JNIEXPORT jint JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativePageCount(JNIEnv* /*env*/,
                                                             jobject /*thiz*/,
                                                             jlong handle) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return -1;
  return FPDF_GetPageCount(entry->doc);
}

JNIEXPORT jfloatArray JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativePageSize(JNIEnv* env,
                                                            jobject /*thiz*/,
                                                            jlong handle,
                                                            jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(entry->doc)) {
    return nullptr;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return nullptr;
  const jfloat vals[2] = {FPDF_GetPageWidthF(page), FPDF_GetPageHeightF(page)};
  FPDF_ClosePage(page);
  jfloatArray out = env->NewFloatArray(2);
  if (out != nullptr) env->SetFloatArrayRegion(out, 0, 2, vals);
  return out;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativeRenderPage(
    JNIEnv* env, jobject /*thiz*/, jlong handle, jint page_index,
    jobject bitmap) {
  if (bitmap == nullptr) return JNI_FALSE;

  AndroidBitmapInfo info;
  if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS) {
    return JNI_FALSE;
  }
  if (info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || info.width == 0 ||
      info.height == 0) {
    return JNI_FALSE;
  }

  std::lock_guard<std::mutex> lock(g_mutex);
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(entry->doc)) {
    return JNI_FALSE;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return JNI_FALSE;

  void* pixels = nullptr;
  if (AndroidBitmap_lockPixels(env, bitmap, &pixels) !=
          ANDROID_BITMAP_RESULT_SUCCESS ||
      pixels == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }

  bool ok = false;
  FPDF_BITMAP fpdf_bitmap = FPDFBitmap_CreateEx(
      static_cast<int>(info.width), static_cast<int>(info.height),
      FPDFBitmap_BGRA, pixels, static_cast<int>(info.stride));
  if (fpdf_bitmap != nullptr) {
    FPDFBitmap_FillRect(fpdf_bitmap, 0, 0, static_cast<int>(info.width),
                        static_cast<int>(info.height), 0xFFFFFFFFu);
    FPDF_RenderPageBitmap(fpdf_bitmap, page, 0, 0,
                          static_cast<int>(info.width),
                          static_cast<int>(info.height), 0, FPDF_ANNOT);
    FPDFBitmap_Destroy(fpdf_bitmap);

    // PDFium writes BGRA bytes; Android Bitmap ARGB_8888 holds RGBA bytes on
    // little-endian devices. Swap red and blue in place.
    uint8_t* base = static_cast<uint8_t*>(pixels);
    for (uint32_t y = 0; y < info.height; ++y) {
      uint8_t* row = base + static_cast<size_t>(y) * info.stride;
      for (uint32_t x = 0; x < info.width; ++x) {
        uint8_t* p = row + static_cast<size_t>(x) * 4;
        std::swap(p[0], p[2]);
      }
    }
    ok = true;
  }

  AndroidBitmap_unlockPixels(env, bitmap);
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativePageWords(
    JNIEnv* env, jobject /*thiz*/, jlong handle, jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(entry->doc)) {
    return nullptr;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return nullptr;
  const PageGeometry geom = GetGeometry(page);

  FPDF_TEXTPAGE text_page = FPDFText_LoadPage(page);
  if (text_page == nullptr) {
    FPDF_ClosePage(page);
    return nullptr;
  }

  std::vector<Glyph> glyphs;
  std::vector<float> space_widths;
  const int count = FPDFText_CountChars(text_page);
  for (int i = 0; i < count; ++i) {
    const uint32_t cp = FPDFText_GetUnicode(text_page, i);
    if (cp == 0) continue;

    double left = 0, right = 0, bottom = 0, top = 0;
    if (!FPDFText_GetCharBox(text_page, i, &left, &right, &bottom, &top)) {
      continue;
    }
    double origin_x = left, origin_y = bottom;
    FPDFText_GetCharOrigin(text_page, i, &origin_x, &origin_y);
    const double font_size = FPDFText_GetFontSize(text_page, i);

    auto map_box = [&geom](double l, double b, double r, double t, float* x0,
                           float* x1, float* y0, float* y1) {
      const float fl = static_cast<float>(l);
      const float fb = static_cast<float>(b);
      const float fr = static_cast<float>(r);
      const float ft = static_cast<float>(t);
      const float xs[4] = {geom.MapX(fl, fb), geom.MapX(fr, fb),
                           geom.MapX(fr, ft), geom.MapX(fl, ft)};
      const float ys[4] = {geom.MapY(fl, fb), geom.MapY(fr, fb),
                           geom.MapY(fr, ft), geom.MapY(fl, ft)};
      *x0 = *std::min_element(xs, xs + 4);
      *x1 = *std::max_element(xs, xs + 4);
      *y0 = *std::min_element(ys, ys + 4);
      *y1 = *std::max_element(ys, ys + 4);
    };

    float tx0 = 0, tx1 = 0, ty0 = 0, ty1 = 0;
    map_box(left, bottom, right, top, &tx0, &tx1, &ty0, &ty1);
    const float tight_w = std::fabs(tx1 - tx0);

    // Loose char box spans the font's ascent/descent line box and full
    // advance width (matches the viewer's word-box convention better than
    // tight glyph ink bounds). Fall back to the tight box for degenerate
    // metrics (e.g. rotated text where matrix.a is ~0).
    float lx0 = tx0, lx1 = tx1, ly0 = ty0, ly1 = ty1;
    FS_RECTF loose;
    if (FPDFText_GetLooseCharBox(text_page, i, &loose)) {
      map_box(loose.left, loose.bottom, loose.right, loose.top, &lx0, &lx1,
              &ly0, &ly1);
    }
    const float loose_w = std::fabs(lx1 - lx0);
    const float loose_h = std::fabs(ly1 - ly0);
    const float box_w = loose_w > 0.05f ? loose_w : tight_w;

    if (IsWhitespace(cp)) {
      if (box_w > 0.5f) space_widths.push_back(box_w);
      continue;
    }
    if (cp < 0x20 || cp == 0xFFFE || cp == 0xFFFF) continue;

    const float x0 = loose_w > 0.05f ? lx0 : tx0;
    const float x1 = (loose_w > 0.05f ? lx1 : tx1);
    float y0 = ly0;
    float y1 = ly1;
    if (!(loose_h > 0.05f)) {
      y0 = ty0;
      y1 = ty1;
    }
    if (!std::isfinite(x0) || !std::isfinite(x1) || !std::isfinite(y0) ||
        !std::isfinite(y1)) {
      continue;
    }
    float baseline = geom.MapY(static_cast<float>(origin_x),
                               static_cast<float>(origin_y));
    if (!std::isfinite(baseline)) baseline = y1;
    float width = x1 - x0;
    if (width <= 0.0f) width = 0.5f;
    if (y1 - y0 < 0.5f) {
      float fontSize = static_cast<float>(font_size);
      if (!std::isfinite(fontSize) || fontSize <= 0.0f) fontSize = 10.0f;
      y0 = baseline - fontSize;
      y1 = baseline + fontSize * 0.25f;
    }

    Glyph g;
    g.cp = cp;
    g.left = x0;
    g.right = x0 + std::max(width, 0.1f);
    g.baseline = baseline;
    g.top = y0;
    g.bottom = y1;
    glyphs.push_back(g);
  }
  FPDFText_ClosePage(text_page);
  FPDF_ClosePage(page);

  // Cluster glyphs into lines by origin baseline, top line first.
  std::vector<Glyph> by_baseline = glyphs;
  std::sort(by_baseline.begin(), by_baseline.end(),
            [](const Glyph& a, const Glyph& b) { return a.baseline < b.baseline; });

  float avg_h = 12.0f;
  if (!glyphs.empty()) {
    double sum_h = 0;
    for (const Glyph& g : glyphs) {
      sum_h += std::max(1.0f, g.bottom - g.top);
    }
    avg_h = static_cast<float>(sum_h / glyphs.size());
  }
  const float tol = std::max(2.0f, avg_h * 0.4f);

  std::vector<LineGroup> lines;
  for (const Glyph& g : by_baseline) {
    LineGroup* target = nullptr;
    for (LineGroup& line : lines) {
      if (std::fabs(line.baseline - g.baseline) <= tol) {
        target = &line;
        break;
      }
    }
    if (target == nullptr) {
      LineGroup line;
      line.baseline = g.baseline;
      line.glyphs.push_back(g);
      lines.push_back(std::move(line));
    } else {
      target->glyphs.push_back(g);
    }
  }
  std::sort(lines.begin(), lines.end(), [](const LineGroup& a, const LineGroup& b) {
    return a.baseline < b.baseline;
  });

  float avg_w = 6.0f;
  if (!glyphs.empty()) {
    double sum_w = 0;
    for (const Glyph& g : glyphs) {
      sum_w += std::max(0.1f, g.right - g.left);
    }
    avg_w = static_cast<float>(sum_w / glyphs.size());
  }
  float space_width = 0;
  if (!space_widths.empty()) {
    double sum_s = 0;
    for (float w : space_widths) sum_s += w;
    space_width = static_cast<float>(sum_s / space_widths.size());
  }
  const float threshold =
      space_width > 0.5f ? space_width * 0.6f : avg_w * 0.35f;

  std::vector<WordBox> words;
  for (size_t li = 0; li < lines.size(); ++li) {
    std::vector<Glyph>& line = lines[li].glyphs;
    std::sort(line.begin(), line.end(),
              [](const Glyph& a, const Glyph& b) { return a.left < b.left; });

    std::vector<Glyph> current;
    float prev_end = 0;
    bool first = true;
    auto flush = [&]() {
      if (current.empty()) return;
      WordBox box;
      box.line = static_cast<int>(li);
      box.x = current.front().left;
      float end = current.front().right;
      float min_top = current.front().top;
      float max_bottom = current.front().bottom;
      for (const Glyph& g : current) {
        box.x = std::min(box.x, g.left);
        end = std::max(end, g.right);
        min_top = std::min(min_top, g.top);
        max_bottom = std::max(max_bottom, g.bottom);
        AppendUtf16(&box.text, g.cp);
      }
      // Match the viewer's highlight convention: baseline sits at the bottom
      // of the font line box and height spans ascent through descent.
      box.baseline = max_bottom;
      box.width = std::max(1.0f, end - box.x);
      box.height = std::max(1.0f, max_bottom - min_top);
      if (!box.text.empty()) words.push_back(std::move(box));
      current.clear();
    };

    for (const Glyph& g : line) {
      if (!first) {
        const float gap = g.left - prev_end;
        if (gap > threshold) flush();
      }
      current.push_back(g);
      prev_end = std::max(prev_end, g.right);
      if (first) {
        prev_end = g.right;
        first = false;
      }
    }
    flush();
  }

  return BuildWordResult(env, words);
}

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfium_nativePageLinks(
    JNIEnv* env, jobject /*thiz*/, jlong handle, jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(entry->doc)) {
    return nullptr;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return nullptr;
  const PageGeometry geom = GetGeometry(page);
  const int page_count = FPDF_GetPageCount(entry->doc);

  std::vector<float> coords;
  std::vector<std::string> uris;
  std::vector<jint> dest_pages;

  int pos = 0;
  FPDF_LINK link = nullptr;
  while (FPDFLink_Enumerate(page, &pos, &link)) {
    if (link == nullptr) continue;
    FS_RECTF rect;
    if (!FPDFLink_GetAnnotRect(link, &rect)) continue;

    const float xs[4] = {
        geom.MapX(rect.left, rect.bottom),
        geom.MapX(rect.right, rect.bottom),
        geom.MapX(rect.right, rect.top),
        geom.MapX(rect.left, rect.top)};
    const float ys[4] = {
        geom.MapY(rect.left, rect.bottom),
        geom.MapY(rect.right, rect.bottom),
        geom.MapY(rect.right, rect.top),
        geom.MapY(rect.left, rect.top)};
    const float x0 = *std::min_element(xs, xs + 4);
    const float x1 = *std::max_element(xs, xs + 4);
    const float y0 = *std::min_element(ys, ys + 4);
    const float y1 = *std::max_element(ys, ys + 4);
    const float w = x1 - x0;
    const float h = y1 - y0;
    if (w <= 0.0f || h <= 0.0f) continue;

    std::string uri;
    int dest = -1;

    FPDF_ACTION action = FPDFLink_GetAction(link);
    if (action != nullptr) {
      const unsigned long type = FPDFAction_GetType(action);
      if (type == PDFACTION_URI) {
        const unsigned long len =
            FPDFAction_GetURIPath(entry->doc, action, nullptr, 0);
        if (len > 1) {
          std::vector<char> buf(len, 0);
          const unsigned long got =
              FPDFAction_GetURIPath(entry->doc, action, buf.data(), len);
          if (got > 1) uri.assign(buf.data());
        }
      } else if (type == PDFACTION_GOTO ||
                 type == PDFACTION_EMBEDDEDGOTO) {
        FPDF_DEST d = FPDFAction_GetDest(entry->doc, action);
        if (d != nullptr) dest = FPDFDest_GetDestPageIndex(entry->doc, d);
      }
    }
    if (dest < 0) {
      FPDF_DEST d = FPDFLink_GetDest(entry->doc, link);
      if (d != nullptr) dest = FPDFDest_GetDestPageIndex(entry->doc, d);
    }
    if (dest >= page_count) dest = -1;

    if (uri.empty() && dest < 0) continue;

    coords.push_back(x0);
    coords.push_back(geom.height - y1);  // yBottom (bottom-left origin)
    coords.push_back(w);
    coords.push_back(h);
    uris.push_back(uri);
    dest_pages.push_back(static_cast<jint>(dest));
  }

  FPDF_ClosePage(page);
  return BuildLinkResult(env, coords, uris, dest_pages);
}

}  // extern "C"
