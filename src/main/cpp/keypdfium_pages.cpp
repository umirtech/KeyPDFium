// KeyPDFium page editing module: create/delete/move/rotate pages and import
// pages from another open document handle.
#include <jni.h>

#include <mutex>
#include <vector>

#include "fpdf_edit.h"
#include "fpdf_ppo.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;
using keypdfium::RegisterDocument;

bool ValidPageIndex(FPDF_DOCUMENT doc, jint page_index) {
  return doc != nullptr && page_index >= 0 &&
         page_index < FPDF_GetPageCount(doc);
}

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeCreateDocument(
    JNIEnv* /*env*/, jobject /*thiz*/) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  FPDF_DOCUMENT doc = FPDF_CreateNewDocument();
  if (doc == nullptr) return 0;
  return RegisterDocument(doc);
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeAddPage(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jfloat width,
    jfloat height) {
  if (width <= 0.0f || height <= 0.0f) return JNI_FALSE;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return JNI_FALSE;
  if (page_index < 0) page_index = FPDF_GetPageCount(entry->doc);

  FPDF_PAGE page = FPDFPage_New(entry->doc, page_index, width, height);
  if (page == nullptr) return JNI_FALSE;
  FPDF_ClosePage(page);
  return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeDeletePage(
    JNIEnv* /*env*/, jobject /*thiz*/, jlong handle, jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || !ValidPageIndex(entry->doc, page_index)) {
    return JNI_FALSE;
  }
  FPDFPage_Delete(entry->doc, page_index);
  return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeMovePage(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint from_index,
    jint to_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  const int count = FPDF_GetPageCount(entry->doc);
  if (from_index < 0 || from_index >= count || to_index < 0 ||
      to_index >= count || from_index == to_index) {
    return from_index == to_index && ValidPageIndex(entry->doc, from_index)
               ? JNI_TRUE
               : JNI_FALSE;
  }
  const int index = from_index;
  return FPDF_MovePages(entry->doc, &index, 1, to_index) ? JNI_TRUE
                                                          : JNI_FALSE;
}

JNIEXPORT jintArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeDocumentSecurity(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return nullptr;
  const jint vals[3] = {
      static_cast<jint>(FPDF_GetSecurityHandlerRevision(entry->doc)),
      static_cast<jint>(FPDF_GetDocPermissions(entry->doc)),
      static_cast<jint>(FPDF_GetDocUserPermissions(entry->doc)),
  };
  jintArray out = env->NewIntArray(3);
  if (out != nullptr) env->SetIntArrayRegion(out, 0, 3, vals);
  return out;
}

JNIEXPORT jfloatArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativePageGeometry(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || !ValidPageIndex(entry->doc, page_index)) {
    return nullptr;
  }
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return nullptr;

  FS_RECTF bbox{};
  float left = 0.0f;
  float bottom = 0.0f;
  float right = FPDF_GetPageWidthF(page);
  float top = FPDF_GetPageHeightF(page);
  if (FPDF_GetPageBoundingBox(page, &bbox)) {
    left = bbox.left;
    bottom = bbox.bottom;
    right = bbox.right;
    top = bbox.top;
  }
  const jfloat vals[7] = {
      static_cast<jfloat>(FPDFPage_GetRotation(page)),
      left,
      bottom,
      right,
      top,
      FPDF_GetPageWidthF(page),
      FPDF_GetPageHeightF(page),
  };
  FPDF_ClosePage(page);
  jfloatArray out = env->NewFloatArray(7);
  if (out != nullptr) env->SetFloatArrayRegion(out, 0, 7, vals);
  return out;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeRotatePage(
    JNIEnv* /*env*/,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint rotation) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || !ValidPageIndex(entry->doc, page_index)) {
    return JNI_FALSE;
  }
  if (rotation < 0 || rotation > 3) return JNI_FALSE;
  FPDF_PAGE page = FPDF_LoadPage(entry->doc, page_index);
  if (page == nullptr) return JNI_FALSE;
  FPDFPage_SetRotation(page, rotation);
  FPDF_ClosePage(page);
  return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeImportPages(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong dest_handle,
    jlong src_handle,
    jintArray page_indices,
    jint insert_index) {
  if (page_indices == nullptr) return JNI_FALSE;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* dest = FindDoc(dest_handle);
  DocEntry* src = FindDoc(src_handle);
  if (dest == nullptr || src == nullptr || dest->doc == nullptr ||
      src->doc == nullptr) {
    return JNI_FALSE;
  }
  const jsize count = env->GetArrayLength(page_indices);
  if (count <= 0) return JNI_FALSE;
  if (insert_index < 0) insert_index = FPDF_GetPageCount(dest->doc);
  if (insert_index > FPDF_GetPageCount(dest->doc)) return JNI_FALSE;

  std::vector<jint> indices(static_cast<size_t>(count));
  env->GetIntArrayRegion(page_indices, 0, count, indices.data());
  const int src_count = FPDF_GetPageCount(src->doc);
  for (jint idx : indices) {
    if (idx < 0 || idx >= src_count) return JNI_FALSE;
  }
  return FPDF_ImportPagesByIndex(dest->doc, src->doc, indices.data(),
                                 static_cast<unsigned long>(count),
                                 insert_index)
             ? JNI_TRUE
             : JNI_FALSE;
}

}  // extern "C"
