// KeyPDFium annotation editing module: list, create, and remove annotations.
#include <jni.h>

#include <algorithm>
#include <mutex>
#include <vector>

#include "fpdf_annot.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;

bool LoadPage(FPDF_DOCUMENT doc, jint page_index, FPDF_PAGE* out) {
  if (doc == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(doc)) {
    return false;
  }
  *out = FPDF_LoadPage(doc, page_index);
  return *out != nullptr;
}

unsigned int Channel(jint value) {
  return static_cast<unsigned int>(std::clamp(value, 0, 255));
}

std::vector<FPDF_WCHAR> ToWide(JNIEnv* env, jstring value) {
  std::vector<FPDF_WCHAR> out;
  if (value == nullptr) return out;
  const jsize len = env->GetStringLength(value);
  const jchar* chars = env->GetStringChars(value, nullptr);
  if (chars == nullptr) return out;
  out.resize(static_cast<size_t>(len) + 1, 0);
  for (jsize i = 0; i < len; ++i) {
    out[static_cast<size_t>(i)] = static_cast<FPDF_WCHAR>(chars[i]);
  }
  env->ReleaseStringChars(value, chars);
  return out;
}

std::vector<FPDF_WCHAR> GetAnnotString(FPDF_ANNOTATION annot,
                                       FPDF_BYTESTRING key) {
  std::vector<FPDF_WCHAR> out;
  const unsigned long bytes =
      FPDFAnnot_GetStringValue(annot, key, nullptr, 0);
  if (bytes < 2) return out;
  out.resize((bytes + 1) / 2, 0);
  const unsigned long got =
      FPDFAnnot_GetStringValue(annot, key, out.data(), bytes);
  if (got < 2) {
    out.clear();
    return out;
  }
  size_t chars = got / 2;
  if (chars > 0 && out[chars - 1] == 0) --chars;
  out.resize(chars);
  return out;
}

bool IsMarkupSubtype(jint subtype) {
  return subtype == FPDF_ANNOT_HIGHLIGHT ||
         subtype == FPDF_ANNOT_UNDERLINE ||
         subtype == FPDF_ANNOT_SQUIGGLY ||
         subtype == FPDF_ANNOT_STRIKEOUT;
}

}  // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeListAnnotations(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return nullptr;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return nullptr;

  const int count = FPDFPage_GetAnnotCount(page);
  std::vector<jint> subtypes;
  std::vector<jfloat> rects;
  std::vector<std::vector<FPDF_WCHAR>> contents;
  subtypes.reserve(static_cast<size_t>(std::max(count, 0)));
  for (int i = 0; i < count; ++i) {
    FPDF_ANNOTATION annot = FPDFPage_GetAnnot(page, i);
    if (annot == nullptr) continue;
    const jint subtype = FPDFAnnot_GetSubtype(annot);
    FS_RECTF rect{};
    if (!FPDFAnnot_GetRect(annot, &rect)) {
      FPDFPage_CloseAnnot(annot);
      continue;
    }
    subtypes.push_back(subtype);
    rects.push_back(rect.left);
    rects.push_back(rect.bottom);
    rects.push_back(rect.right - rect.left);
    rects.push_back(rect.top - rect.bottom);
    contents.push_back(GetAnnotString(annot, "Contents"));
    FPDFPage_CloseAnnot(annot);
  }
  FPDF_ClosePage(page);

  jclass object_cls = env->FindClass("java/lang/Object");
  jclass string_cls = env->FindClass("java/lang/String");
  if (object_cls == nullptr || string_cls == nullptr) return nullptr;
  const jsize n = static_cast<jsize>(subtypes.size());
  jintArray jsubtypes = env->NewIntArray(n);
  jfloatArray jrects = env->NewFloatArray(n * 4);
  jobjectArray jcontents = env->NewObjectArray(n, string_cls, nullptr);
  if (jsubtypes == nullptr || jrects == nullptr || jcontents == nullptr) {
    return nullptr;
  }
  if (n > 0) {
    env->SetIntArrayRegion(jsubtypes, 0, n, subtypes.data());
    env->SetFloatArrayRegion(jrects, 0, n * 4, rects.data());
    for (jsize i = 0; i < n; ++i) {
      const auto& text = contents[static_cast<size_t>(i)];
      jstring s = env->NewString(
          reinterpret_cast<const jchar*>(text.data()),
          static_cast<jsize>(text.size()));
      if (s != nullptr) {
        env->SetObjectArrayElement(jcontents, i, s);
        env->DeleteLocalRef(s);
      }
    }
  }
  jobjectArray result = env->NewObjectArray(3, object_cls, nullptr);
  if (result != nullptr) {
    env->SetObjectArrayElement(result, 0, jsubtypes);
    env->SetObjectArrayElement(result, 1, jrects);
    env->SetObjectArrayElement(result, 2, jcontents);
  }
  env->DeleteLocalRef(jsubtypes);
  env->DeleteLocalRef(jrects);
  env->DeleteLocalRef(jcontents);
  env->DeleteLocalRef(string_cls);
  env->DeleteLocalRef(object_cls);
  return result;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddAnnotation(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint subtype,
    jfloat x,
    jfloat y,
    jfloat width,
    jfloat height,
    jint r,
    jint g,
    jint b,
    jint a,
    jstring contents) {
  if (width <= 0.0f || height <= 0.0f) return JNI_FALSE;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;

  FPDF_ANNOTATION annot =
      FPDFPage_CreateAnnot(page, static_cast<FPDF_ANNOTATION_SUBTYPE>(subtype));
  if (annot == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FS_RECTF rect{x, y, x + width, y + height};
  bool ok = FPDFAnnot_SetRect(annot, &rect) != 0;
  if (ok) {
    ok = FPDFAnnot_SetColor(annot, FPDFANNOT_COLORTYPE_Color,
                            Channel(r), Channel(g), Channel(b),
                            Channel(a)) != 0;
  }
  if (ok && IsMarkupSubtype(subtype)) {
    FS_QUADPOINTSF quad{};
    quad.x1 = x;
    quad.y1 = y + height;
    quad.x2 = x + width;
    quad.y2 = y + height;
    quad.x3 = x;
    quad.y3 = y;
    quad.x4 = x + width;
    quad.y4 = y;
    ok = FPDFAnnot_AppendAttachmentPoints(annot, &quad) != 0;
  }
  if (ok && contents != nullptr) {
    const std::vector<FPDF_WCHAR> wide = ToWide(env, contents);
    if (!wide.empty()) {
      ok = FPDFAnnot_SetStringValue(annot, "Contents", wide.data()) != 0;
    }
  }
  FPDFPage_CloseAnnot(annot);
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddInkAnnotation(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jfloatArray points,
    jint r,
    jint g,
    jint b,
    jint a,
    jfloat stroke_width) {
  if (points == nullptr || stroke_width <= 0.0f) return JNI_FALSE;
  const jsize len = env->GetArrayLength(points);
  if (len < 4 || len % 2 != 0) return JNI_FALSE;
  std::vector<jfloat> coords(static_cast<size_t>(len));
  env->GetFloatArrayRegion(points, 0, len, coords.data());

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;

  FPDF_ANNOTATION annot = FPDFPage_CreateAnnot(page, FPDF_ANNOT_INK);
  if (annot == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  float min_x = coords[0], max_x = coords[0];
  float min_y = coords[1], max_y = coords[1];
  std::vector<FS_POINTF> pts(static_cast<size_t>(len / 2));
  for (size_t i = 0; i < pts.size(); ++i) {
    const float x = coords[i * 2];
    const float y = coords[i * 2 + 1];
    pts[i].x = x;
    pts[i].y = y;
    min_x = std::min(min_x, x);
    max_x = std::max(max_x, x);
    min_y = std::min(min_y, y);
    max_y = std::max(max_y, y);
  }
  const float pad = stroke_width * 0.5f;
  FS_RECTF rect{min_x - pad, min_y - pad, max_x + pad, max_y + pad};
  bool ok = FPDFAnnot_SetRect(annot, &rect) != 0;
  if (ok) {
    ok = FPDFAnnot_SetColor(annot, FPDFANNOT_COLORTYPE_Color,
                            Channel(r), Channel(g), Channel(b),
                            Channel(a)) != 0;
  }
  if (ok) {
    ok = FPDFAnnot_SetBorder(annot, 0.0f, 0.0f, stroke_width) != 0;
  }
  if (ok) {
    ok = FPDFAnnot_AddInkStroke(annot, pts.data(), pts.size()) >= 0;
  }
  FPDFPage_CloseAnnot(annot);
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeRemoveAnnotation(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint annot_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;
  bool ok = FPDFPage_RemoveAnnot(page, annot_index) != 0;
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

}  // extern "C"
