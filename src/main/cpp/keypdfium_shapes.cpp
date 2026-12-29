// KeyPDFium vector shape editing: list path objects, update solid fill/stroke
// style, add native rectangle/ellipse/line paths, and move page objects.
#include <jni.h>

#include <algorithm>
#include <cmath>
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

jint PackArgb(unsigned int r, unsigned int g, unsigned int b, unsigned int a) {
  return static_cast<jint>((a << 24) | (r << 16) | (g << 8) | b);
}

void UnpackArgb(jint argb, unsigned int* r, unsigned int* g, unsigned int* b,
                unsigned int* a) {
  const unsigned int v = static_cast<unsigned int>(argb);
  *a = (v >> 24) & 0xFF;
  *r = (v >> 16) & 0xFF;
  *g = (v >> 8) & 0xFF;
  *b = v & 0xFF;
}

bool FinishPage(FPDF_PAGE page, bool ok) {
  if (ok) ok = FPDFPage_GenerateContent(page) != 0;
  FPDF_ClosePage(page);
  return ok;
}

}  // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeListShapes(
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

  std::vector<jint> indices;
  std::vector<jfloat> rects;
  std::vector<jint> flags;
  std::vector<jint> fills;
  std::vector<jint> strokes;
  std::vector<jfloat> widths;

  const int count = FPDFPage_CountObjects(page);
  for (int i = 0; i < count; ++i) {
    FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, i);
    if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_PATH) {
      continue;
    }
    float left = 0, bottom = 0, right = 0, top = 0;
    if (!FPDFPageObj_GetBounds(obj, &left, &bottom, &right, &top)) continue;
    int fill_mode = FPDF_FILLMODE_NONE;
    FPDF_BOOL stroke = 0;
    if (!FPDFPath_GetDrawMode(obj, &fill_mode, &stroke)) continue;
    const bool has_fill = fill_mode != FPDF_FILLMODE_NONE;
    const bool has_stroke = stroke != 0;
    unsigned int fr = 0, fg = 0, fb = 0, fa = 0;
    unsigned int sr = 0, sg = 0, sb = 0, sa = 0;
    int fill_argb = 0;
    int stroke_argb = 0;
    if (has_fill && FPDFPageObj_GetFillColor(obj, &fr, &fg, &fb, &fa)) {
      fill_argb = PackArgb(fr, fg, fb, fa);
    }
    if (has_stroke && FPDFPageObj_GetStrokeColor(obj, &sr, &sg, &sb, &sa)) {
      stroke_argb = PackArgb(sr, sg, sb, sa);
    }
    float stroke_width = 0.0f;
    if (has_stroke && !FPDFPageObj_GetStrokeWidth(obj, &stroke_width)) {
      stroke_width = 0.0f;
    }

    indices.push_back(static_cast<jint>(i));
    rects.push_back(left);
    rects.push_back(bottom);
    rects.push_back(right - left);
    rects.push_back(top - bottom);
    flags.push_back((has_fill ? 1 : 0) | (has_stroke ? 2 : 0));
    fills.push_back(fill_argb);
    strokes.push_back(stroke_argb);
    widths.push_back(stroke_width);
  }
  FPDF_ClosePage(page);

  jclass object_cls = env->FindClass("java/lang/Object");
  if (object_cls == nullptr) return nullptr;
  const jsize n = static_cast<jsize>(indices.size());
  jintArray jindices = env->NewIntArray(n);
  jfloatArray jrects = env->NewFloatArray(n * 4);
  jintArray jflags = env->NewIntArray(n);
  jintArray jfills = env->NewIntArray(n);
  jintArray jstrokes = env->NewIntArray(n);
  jfloatArray jwidths = env->NewFloatArray(n);
  if (jindices == nullptr || jrects == nullptr || jflags == nullptr ||
      jfills == nullptr || jstrokes == nullptr || jwidths == nullptr) {
    return nullptr;
  }
  if (n > 0) {
    env->SetIntArrayRegion(jindices, 0, n, indices.data());
    env->SetFloatArrayRegion(jrects, 0, n * 4, rects.data());
    env->SetIntArrayRegion(jflags, 0, n, flags.data());
    env->SetIntArrayRegion(jfills, 0, n, fills.data());
    env->SetIntArrayRegion(jstrokes, 0, n, strokes.data());
    env->SetFloatArrayRegion(jwidths, 0, n, widths.data());
  }
  jobjectArray result = env->NewObjectArray(6, object_cls, nullptr);
  if (result != nullptr) {
    env->SetObjectArrayElement(result, 0, jindices);
    env->SetObjectArrayElement(result, 1, jrects);
    env->SetObjectArrayElement(result, 2, jflags);
    env->SetObjectArrayElement(result, 3, jfills);
    env->SetObjectArrayElement(result, 4, jstrokes);
    env->SetObjectArrayElement(result, 5, jwidths);
  }
  env->DeleteLocalRef(jindices);
  env->DeleteLocalRef(jrects);
  env->DeleteLocalRef(jflags);
  env->DeleteLocalRef(jfills);
  env->DeleteLocalRef(jstrokes);
  env->DeleteLocalRef(jwidths);
  env->DeleteLocalRef(object_cls);
  return result;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeUpdateShapeStyle(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jint fill_argb,
    jint stroke_argb,
    jfloat stroke_width) {
  if (stroke_width < 0.0f) return JNI_FALSE;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;
  FPDF_PAGEOBJECT obj = nullptr;
  if (object_index >= 0 && object_index < FPDFPage_CountObjects(page)) {
    obj = FPDFPage_GetObject(page, object_index);
  }
  if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_PATH) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  bool ok = true;
  if (fill_argb >= 0) {
    unsigned int r, g, b, a;
    UnpackArgb(fill_argb, &r, &g, &b, &a);
    ok = FPDFPageObj_SetFillColor(obj, r, g, b, a) != 0;
  }
  if (ok && stroke_argb >= 0) {
    unsigned int r, g, b, a;
    UnpackArgb(stroke_argb, &r, &g, &b, &a);
    ok = FPDFPageObj_SetStrokeColor(obj, r, g, b, a) != 0;
    if (ok) ok = FPDFPageObj_SetStrokeWidth(obj, stroke_width) != 0;
  }
  if (ok) {
    const int fill_mode = fill_argb >= 0 ? FPDF_FILLMODE_ALTERNATE : FPDF_FILLMODE_NONE;
    ok = FPDFPath_SetDrawMode(obj, fill_mode, stroke_argb >= 0 ? 1 : 0) != 0;
  }
  return FinishPage(page, ok) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddVectorShape(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint kind,
    jfloat x,
    jfloat y,
    jfloat width,
    jfloat height,
    jint fill_argb,
    jint stroke_argb,
    jfloat stroke_width) {
  if (width <= 0.0f || height < 0.0f || stroke_width < 0.0f) return -1;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return -1;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return -1;

  FPDF_PAGEOBJECT path = nullptr;
  bool ok = true;
  if (kind == 0) {  // rectangle
    path = FPDFPageObj_CreateNewRect(x, y, width, height);
  } else if (kind == 1) {  // ellipse
    const float rx = width / 2.0f;
    const float ry = height / 2.0f;
    const float cx = x + rx;
    const float cy = y + ry;
    const float k = 0.5522847498f;
    const float kx = rx * k;
    const float ky = ry * k;
    path = FPDFPageObj_CreateNewPath(cx + rx, cy);
    if (path != nullptr) {
      ok = FPDFPath_BezierTo(path, cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry) &&
           FPDFPath_BezierTo(path, cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy) &&
           FPDFPath_BezierTo(path, cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry) &&
           FPDFPath_BezierTo(path, cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy) &&
           FPDFPath_Close(path);
    }
  } else if (kind == 2) {  // line
    path = FPDFPageObj_CreateNewPath(x, y + height);
    if (path != nullptr) {
      ok = FPDFPath_LineTo(path, x + width, y);
    }
  } else {
    ok = false;
  }
  if (path == nullptr) {
    FPDF_ClosePage(page);
    return -1;
  }
  if (ok && fill_argb >= 0) {
    unsigned int r, g, b, a;
    UnpackArgb(fill_argb, &r, &g, &b, &a);
    ok = FPDFPageObj_SetFillColor(path, r, g, b, a) != 0;
  }
  if (ok && stroke_argb >= 0) {
    unsigned int r, g, b, a;
    UnpackArgb(stroke_argb, &r, &g, &b, &a);
    ok = FPDFPageObj_SetStrokeColor(path, r, g, b, a) != 0;
    if (ok) {
      ok = FPDFPageObj_SetStrokeWidth(path, stroke_width > 0.0f ? stroke_width : 1.0f) != 0;
    }
    if (ok) ok = FPDFPageObj_SetLineJoin(path, FPDF_LINEJOIN_ROUND) != 0;
    if (ok) ok = FPDFPageObj_SetLineCap(path, FPDF_LINECAP_ROUND) != 0;
  }
  if (ok) {
    ok = FPDFPath_SetDrawMode(
        path,
        fill_argb >= 0 ? FPDF_FILLMODE_ALTERNATE : FPDF_FILLMODE_NONE,
        stroke_argb >= 0 ? 1 : 0) != 0;
  }
  const int new_index = FPDFPage_CountObjects(page);
  if (ok) {
    ok = FPDFPage_InsertObject(page, path) != 0;
    if (!ok) FPDFPageObj_Destroy(path);
  } else {
    FPDFPageObj_Destroy(path);
  }
  bool generated = FinishPage(page, ok);
  return generated ? static_cast<jint>(new_index) : static_cast<jint>(-1);
}


JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeListImages(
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

  std::vector<jint> indices;
  std::vector<jfloat> rects;
  const int count = FPDFPage_CountObjects(page);
  for (int i = 0; i < count; ++i) {
    FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, i);
    if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_IMAGE) {
      continue;
    }
    float left = 0, bottom = 0, right = 0, top = 0;
    if (!FPDFPageObj_GetBounds(obj, &left, &bottom, &right, &top)) continue;
    indices.push_back(static_cast<jint>(i));
    rects.push_back(left);
    rects.push_back(bottom);
    rects.push_back(right - left);
    rects.push_back(top - bottom);
  }
  FPDF_ClosePage(page);
  jclass object_cls = env->FindClass("java/lang/Object");
  if (object_cls == nullptr) return nullptr;
  const jsize n = static_cast<jsize>(indices.size());
  jintArray jindices = env->NewIntArray(n);
  jfloatArray jrects = env->NewFloatArray(n * 4);
  if (jindices == nullptr || jrects == nullptr) return nullptr;
  if (n > 0) {
    env->SetIntArrayRegion(jindices, 0, n, indices.data());
    env->SetFloatArrayRegion(jrects, 0, n * 4, rects.data());
  }
  jobjectArray result = env->NewObjectArray(2, object_cls, nullptr);
  if (result != nullptr) {
    env->SetObjectArrayElement(result, 0, jindices);
    env->SetObjectArrayElement(result, 1, jrects);
  }
  env->DeleteLocalRef(jindices);
  env->DeleteLocalRef(jrects);
  env->DeleteLocalRef(object_cls);
  return result;
}

}  // extern "C"
