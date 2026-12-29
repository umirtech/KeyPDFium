// KeyPDFium form-field module: list form fields and set text values using the
// fork's FPDFAnnot_SetFormFieldValue extension.
#include <jni.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "fpdf_annot.h"
#include "fpdf_formfill.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;

FPDF_FORMFILLINFO g_form_info = []() {
  FPDF_FORMFILLINFO info{};
  info.version = 1;
  return info;
}();

FPDF_FORMHANDLE EnsureForm(DocEntry* entry) {
  if (entry == nullptr || entry->doc == nullptr) return nullptr;
  if (entry->form == nullptr) {
    entry->form = FPDFDOC_InitFormFillEnvironment(entry->doc, &g_form_info);
  }
  return entry->form;
}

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

std::vector<FPDF_WCHAR> GetFieldString(FPDF_FORMHANDLE form,
                                       FPDF_ANNOTATION annot,
                                       bool name) {
  std::vector<FPDF_WCHAR> out;
  const unsigned long bytes =
      name ? FPDFAnnot_GetFormFieldName(form, annot, nullptr, 0)
           : FPDFAnnot_GetFormFieldValue(form, annot, nullptr, 0);
  if (bytes < 2) return out;
  out.resize((bytes + 1) / 2, 0);
  const unsigned long got =
      name ? FPDFAnnot_GetFormFieldName(form, annot, out.data(), bytes)
           : FPDFAnnot_GetFormFieldValue(form, annot, out.data(), bytes);
  if (got < 2) {
    out.clear();
    return out;
  }
  size_t chars = got / 2;
  if (chars > 0 && out[chars - 1] == 0) --chars;
  out.resize(chars);
  return out;
}

}  // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeListFormFields(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return nullptr;
  FPDF_FORMHANDLE form = EnsureForm(entry);
  if (form == nullptr) return nullptr;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return nullptr;
  FORM_OnAfterLoadPage(page, form);

  const int annot_count = FPDFPage_GetAnnotCount(page);
  std::vector<jint> indices;
  std::vector<jint> types;
  std::vector<jint> flags;
  std::vector<std::vector<FPDF_WCHAR>> names;
  std::vector<std::vector<FPDF_WCHAR>> values;
  for (int i = 0; i < annot_count; ++i) {
    FPDF_ANNOTATION annot = FPDFPage_GetAnnot(page, i);
    if (annot == nullptr) continue;
    const int type = FPDFAnnot_GetFormFieldType(form, annot);
    if (type > 0) {
      indices.push_back(static_cast<jint>(i));
      types.push_back(static_cast<jint>(type));
      flags.push_back(FPDFAnnot_GetFormFieldFlags(form, annot));
      names.push_back(GetFieldString(form, annot, true));
      values.push_back(GetFieldString(form, annot, false));
    }
    FPDFPage_CloseAnnot(annot);
  }
  FORM_OnBeforeClosePage(page, form);
  FPDF_ClosePage(page);

  jclass object_cls = env->FindClass("java/lang/Object");
  jclass string_cls = env->FindClass("java/lang/String");
  if (object_cls == nullptr || string_cls == nullptr) return nullptr;
  const jsize n = static_cast<jsize>(indices.size());
  jintArray jindices = env->NewIntArray(n);
  jintArray jtypes = env->NewIntArray(n);
  jintArray jflags = env->NewIntArray(n);
  jobjectArray jnames = env->NewObjectArray(n, string_cls, nullptr);
  jobjectArray jvalues = env->NewObjectArray(n, string_cls, nullptr);
  if (jindices == nullptr || jtypes == nullptr || jflags == nullptr ||
      jnames == nullptr || jvalues == nullptr) {
    return nullptr;
  }
  if (n > 0) {
    env->SetIntArrayRegion(jindices, 0, n, indices.data());
    env->SetIntArrayRegion(jtypes, 0, n, types.data());
    env->SetIntArrayRegion(jflags, 0, n, flags.data());
    for (jsize i = 0; i < n; ++i) {
      const auto& name = names[static_cast<size_t>(i)];
      const auto& value = values[static_cast<size_t>(i)];
      jstring jname = env->NewString(
          reinterpret_cast<const jchar*>(name.data()),
          static_cast<jsize>(name.size()));
      jstring jvalue = env->NewString(
          reinterpret_cast<const jchar*>(value.data()),
          static_cast<jsize>(value.size()));
      if (jname != nullptr) {
        env->SetObjectArrayElement(jnames, i, jname);
        env->DeleteLocalRef(jname);
      }
      if (jvalue != nullptr) {
        env->SetObjectArrayElement(jvalues, i, jvalue);
        env->DeleteLocalRef(jvalue);
      }
    }
  }
  jobjectArray result = env->NewObjectArray(5, object_cls, nullptr);
  if (result != nullptr) {
    env->SetObjectArrayElement(result, 0, jindices);
    env->SetObjectArrayElement(result, 1, jnames);
    env->SetObjectArrayElement(result, 2, jtypes);
    env->SetObjectArrayElement(result, 3, jvalues);
    env->SetObjectArrayElement(result, 4, jflags);
  }
  env->DeleteLocalRef(jindices);
  env->DeleteLocalRef(jtypes);
  env->DeleteLocalRef(jflags);
  env->DeleteLocalRef(jnames);
  env->DeleteLocalRef(jvalues);
  env->DeleteLocalRef(string_cls);
  env->DeleteLocalRef(object_cls);
  return result;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeSetFormFieldValue(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint annot_index,
    jstring value) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_FORMHANDLE form = EnsureForm(entry);
  if (form == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadPage(entry->doc, page_index, &page)) return JNI_FALSE;
  FORM_OnAfterLoadPage(page, form);

  bool ok = false;
  FPDF_ANNOTATION annot = FPDFPage_GetAnnot(page, annot_index);
  if (annot != nullptr) {
    if (FPDFAnnot_GetFormFieldType(form, annot) > 0) {
      const std::vector<FPDF_WCHAR> wide = ToWide(env, value);
      ok = !wide.empty() &&
           FPDFAnnot_SetFormFieldValue(form, annot, wide.data()) != 0;
    }
    FPDFPage_CloseAnnot(annot);
  }
  FORM_OnBeforeClosePage(page, form);
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

}  // extern "C"
