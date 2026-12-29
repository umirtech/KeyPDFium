// KeyPDFium object editing module: add text/rectangle/JPEG objects, remove
// and translate page objects.
#include <jni.h>

#include <algorithm>
#include <cstdint>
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

bool LoadPage(FPDF_DOCUMENT doc, jint page_index, FPDF_PAGE* out) {
  if (doc == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(doc)) {
    return false;
  }
  *out = FPDF_LoadPage(doc, page_index);
  return *out != nullptr;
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

unsigned int Channel(jint value) {
  return static_cast<unsigned int>(std::clamp(value, 0, 255));
}

bool FinishPage(FPDF_PAGE page, bool ok) {
  if (ok) ok = FPDFPage_GenerateContent(page) != 0;
  FPDF_ClosePage(page);
  return ok;
}

int JpegGetBlock(void* param, unsigned long offset, unsigned char* buffer,
                 unsigned long size) {
  if (param == nullptr || buffer == nullptr) return 0;
  const auto* data = static_cast<const std::vector<uint8_t>*>(param);
  if (offset > data->size() || size > data->size() - offset) return 0;
  std::copy_n(data->data() + offset, size, buffer);
  return 1;
}

}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddTextObject(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jstring text,
    jstring font_name,
    jfloat x,
    jfloat y,
    jfloat font_size,
    jint r,
    jint g,
    jint b,
    jint a) {
  if (text == nullptr || font_size < 0.0f) return JNI_FALSE;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;

  std::string font = "Helvetica";
  if (font_name != nullptr) {
    const char* utf = env->GetStringUTFChars(font_name, nullptr);
    if (utf != nullptr) {
      if (utf[0] != '\0') font = utf;
      env->ReleaseStringUTFChars(font_name, utf);
    }
  }
  const std::vector<FPDF_WCHAR> wide = ToWide(env, text);
  if (wide.size() <= 1) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }

  FPDF_PAGEOBJECT obj =
      FPDFPageObj_NewTextObj(entry->doc, font.c_str(), font_size);
  if (obj == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  bool ok = FPDFText_SetText(obj, wide.data()) != 0;
  if (ok) {
    ok = FPDFPageObj_SetFillColor(obj, Channel(r), Channel(g), Channel(b),
                                  Channel(a)) != 0;
  }
  if (ok) {
    FPDFPageObj_Transform(obj, 1, 0, 0, 1, x, y);
    ok = FPDFPage_InsertObject(page, obj) != 0;
    if (!ok) FPDFPageObj_Destroy(obj);
  } else {
    FPDFPageObj_Destroy(obj);
  }
  return FinishPage(page, ok) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddRectObject(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jfloat x,
    jfloat y,
    jfloat width,
    jfloat height,
    jint r,
    jint g,
    jint b,
    jint a,
    jfloat stroke_width) {
  if (width <= 0.0f || height <= 0.0f || stroke_width < 0.0f) {
    return JNI_FALSE;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;

  FPDF_PAGEOBJECT obj = FPDFPageObj_CreateNewRect(x, y, width, height);
  if (obj == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  bool ok = FPDFPageObj_SetFillColor(obj, Channel(r), Channel(g), Channel(b),
                                     Channel(a)) != 0;
  if (ok && stroke_width > 0.0f) {
    ok = FPDFPageObj_SetStrokeColor(obj, Channel(r), Channel(g), Channel(b),
                                    Channel(a)) != 0 &&
         FPDFPageObj_SetStrokeWidth(obj, stroke_width) != 0;
  }
  if (ok) {
    ok = FPDFPath_SetDrawMode(obj, FPDF_FILLMODE_ALTERNATE,
                              stroke_width > 0.0f ? 1 : 0) != 0;
  }
  if (ok) {
    ok = FPDFPage_InsertObject(page, obj) != 0;
    if (!ok) FPDFPageObj_Destroy(obj);
  } else {
    FPDFPageObj_Destroy(obj);
  }
  return FinishPage(page, ok) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddJpegImageObject(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jbyteArray jpeg_bytes,
    jfloat x,
    jfloat y,
    jfloat width,
    jfloat height) {
  if (jpeg_bytes == nullptr || width <= 0.0f || height <= 0.0f) {
    return JNI_FALSE;
  }
  const jsize len = env->GetArrayLength(jpeg_bytes);
  if (len <= 0) return JNI_FALSE;
  std::vector<uint8_t> data(static_cast<size_t>(len));
  env->GetByteArrayRegion(jpeg_bytes, 0, len,
                          reinterpret_cast<jbyte*>(data.data()));

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;

  FPDF_PAGEOBJECT obj = FPDFPageObj_NewImageObj(entry->doc);
  if (obj == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDF_FILEACCESS access{};
  access.m_FileLen = static_cast<unsigned long>(data.size());
  access.m_GetBlock = &JpegGetBlock;
  access.m_Param = &data;
  bool ok = FPDFImageObj_LoadJpegFileInline(&page, 1, obj, &access) != 0;
  if (ok) {
    ok = FPDFImageObj_SetMatrix(obj, width, 0, 0, height, x, y) != 0;
  }
  if (ok) {
    ok = FPDFPage_InsertObject(page, obj) != 0;
    if (!ok) FPDFPageObj_Destroy(obj);
  } else {
    FPDFPageObj_Destroy(obj);
  }
  return FinishPage(page, ok) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeRemoveObject(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;
  const int count = FPDFPage_CountObjects(page);
  if (object_index < 0 || object_index >= count) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, object_index);
  if (obj == nullptr || !FPDFPage_RemoveObject(page, obj)) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDFPageObj_Destroy(obj);
  return FinishPage(page, true) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeTranslateObject(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jfloat dx,
    jfloat dy) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;
  const int count = FPDFPage_CountObjects(page);
  if (object_index < 0 || object_index >= count) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, object_index);
  if (obj == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDFPageObj_Transform(obj, 1, 0, 0, 1, dx, dy);
  return FinishPage(page, true) ? JNI_TRUE : JNI_FALSE;
}

}  // extern "C"
