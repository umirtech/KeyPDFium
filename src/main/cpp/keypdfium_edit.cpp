// KeyPDFium editing spike: inspect text objects, replace an existing text
// object in place, and save a copy to bytes. Built over PDFium public edit/save
// APIs; deeper text-run/font work lands in native/patches/pdfium later.
#include <jni.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "fpdf_edit.h"
#include "fpdf_save.h"
#include "fpdf_text.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;

struct BufferWriter {
  FPDF_FILEWRITE base;
  std::vector<uint8_t> data;

  BufferWriter() {
    base.version = 1;
    base.WriteBlock = &WriteBlock;
  }

  static int WriteBlock(FPDF_FILEWRITE* self,
                        const void* data,
                        unsigned long size) {
    if (self == nullptr || (data == nullptr && size > 0)) return 0;
    auto* writer = reinterpret_cast<BufferWriter*>(
        reinterpret_cast<uint8_t*>(self) - offsetof(BufferWriter, base));
    const auto* bytes = static_cast<const uint8_t*>(data);
    writer->data.insert(writer->data.end(), bytes, bytes + size);
    return 1;
  }
};

bool LoadTextPage(FPDF_DOCUMENT doc, jint page_index, FPDF_PAGE* out_page) {
  if (doc == nullptr || page_index < 0 ||
      page_index >= FPDF_GetPageCount(doc)) {
    return false;
  }
  *out_page = FPDF_LoadPage(doc, page_index);
  return *out_page != nullptr;
}

}  // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeListTextObjects(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return nullptr;

  FPDF_PAGE page = nullptr;
  if (!LoadTextPage(entry->doc, page_index, &page)) return nullptr;

  FPDF_TEXTPAGE text_page = FPDFText_LoadPage(page);
  const int object_count = FPDFPage_CountObjects(page);

  std::vector<jint> indices;
  std::vector<std::vector<FPDF_WCHAR>> texts;
  std::vector<jfloat> coords;
  std::vector<std::string> font_names;
  std::vector<jint> font_embedded;

  for (int i = 0; i < object_count; ++i) {
    FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, i);
    if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_TEXT) {
      continue;
    }

    // Extract text.
    std::vector<FPDF_WCHAR> text;
    if (text_page != nullptr) {
      const unsigned long bytes =
          FPDFTextObj_GetText(obj, text_page, nullptr, 0);
      if (bytes >= 2) {
        text.resize((bytes + 1) / 2, 0);
        const unsigned long got =
            FPDFTextObj_GetText(obj, text_page, text.data(), bytes);
        if (got < 2) {
          text.clear();
        } else {
          size_t chars = got / 2;
          if (chars > 0 && text[chars - 1] == 0) --chars;
          text.resize(chars);
        }
      }
    }

    FS_RECTF bounds{};
    float left = 0, bottom = 0, right = 0, top = 0;
    if (FPDFPageObj_GetBounds(obj, &left, &bottom, &right, &top)) {
      bounds.left = left;
      bounds.bottom = bottom;
      bounds.right = right;
      bounds.top = top;
    }
    float font_size = 0.0f;
    if (!FPDFTextObj_GetFontSize(obj, &font_size) || font_size < 0.0f) {
      font_size = 0.0f;
    }

    std::string font_name;
    int embedded = -1;
    FPDF_FONT font = FPDFTextObj_GetFont(obj);
    if (font != nullptr) {
      embedded = FPDFFont_GetIsEmbedded(font);
      const size_t name_len = FPDFFont_GetBaseFontName(font, nullptr, 0);
      if (name_len > 1) {
        std::vector<char> name_buf(name_len, 0);
        if (FPDFFont_GetBaseFontName(font, name_buf.data(), name_len) > 1) {
          font_name.assign(name_buf.data());
        }
      }
    }

    indices.push_back(static_cast<jint>(i));
    texts.push_back(std::move(text));
    coords.push_back(bounds.left);
    coords.push_back(bounds.bottom);
    coords.push_back(bounds.right - bounds.left);
    coords.push_back(bounds.top - bounds.bottom);
    coords.push_back(font_size);
    font_names.push_back(std::move(font_name));
    font_embedded.push_back(static_cast<jint>(embedded));
  }

  if (text_page != nullptr) FPDFText_ClosePage(text_page);
  FPDF_ClosePage(page);

  jclass object_cls = env->FindClass("java/lang/Object");
  jclass string_cls = env->FindClass("java/lang/String");
  if (object_cls == nullptr || string_cls == nullptr) return nullptr;

  const jsize n = static_cast<jsize>(indices.size());
  jintArray jindices = env->NewIntArray(n);
  jobjectArray jtexts = env->NewObjectArray(n, string_cls, nullptr);
  jfloatArray jcoords = env->NewFloatArray(n * 5);
  jobjectArray jfonts = env->NewObjectArray(n, string_cls, nullptr);
  jintArray jembedded = env->NewIntArray(n);
  if (jindices == nullptr || jtexts == nullptr || jcoords == nullptr ||
      jfonts == nullptr || jembedded == nullptr) {
    return nullptr;
  }

  if (n > 0) {
    env->SetIntArrayRegion(jindices, 0, n, indices.data());
    env->SetFloatArrayRegion(jcoords, 0, n * 5, coords.data());
    env->SetIntArrayRegion(jembedded, 0, n, font_embedded.data());
    for (jsize i = 0; i < n; ++i) {
      const auto& text = texts[static_cast<size_t>(i)];
      jstring s = env->NewString(
          reinterpret_cast<const jchar*>(text.data()),
          static_cast<jsize>(text.size()));
      if (s != nullptr) {
        env->SetObjectArrayElement(jtexts, i, s);
        env->DeleteLocalRef(s);
      }
      const std::string& font = font_names[static_cast<size_t>(i)];
      jstring f = env->NewStringUTF(font.c_str());
      if (f != nullptr) {
        env->SetObjectArrayElement(jfonts, i, f);
        env->DeleteLocalRef(f);
      }
    }
  }

  jobjectArray result = env->NewObjectArray(5, object_cls, nullptr);
  if (result != nullptr) {
    env->SetObjectArrayElement(result, 0, jindices);
    env->SetObjectArrayElement(result, 1, jtexts);
    env->SetObjectArrayElement(result, 2, jcoords);
    env->SetObjectArrayElement(result, 3, jfonts);
    env->SetObjectArrayElement(result, 4, jembedded);
  }
  env->DeleteLocalRef(jindices);
  env->DeleteLocalRef(jtexts);
  env->DeleteLocalRef(jcoords);
  env->DeleteLocalRef(jfonts);
  env->DeleteLocalRef(jembedded);
  env->DeleteLocalRef(string_cls);
  env->DeleteLocalRef(object_cls);
  return result;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeReplaceTextObject(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jstring new_text) {
  if (new_text == nullptr) return JNI_FALSE;

  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;

  FPDF_PAGE page = nullptr;
  if (!LoadTextPage(entry->doc, page_index, &page)) return JNI_FALSE;

  const int object_count = FPDFPage_CountObjects(page);
  if (object_index < 0 || object_index >= object_count) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, object_index);
  if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_TEXT) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }

  const jsize len = env->GetStringLength(new_text);
  const jchar* chars = env->GetStringChars(new_text, nullptr);
  if (chars == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  std::vector<FPDF_WCHAR> wide(static_cast<size_t>(len) + 1, 0);
  for (jsize i = 0; i < len; ++i) {
    wide[static_cast<size_t>(i)] = static_cast<FPDF_WCHAR>(chars[i]);
  }
  env->ReleaseStringChars(new_text, chars);

  bool ok = FPDFTextObj_CanEncodeText(obj, wide.data()) != 0;
  if (ok) {
    ok = FPDFText_SetText(obj, wide.data()) != 0;
  }
  if (ok) {
    ok = FPDFPage_GenerateContent(page) != 0;
  }
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeCanEncodeTextObject(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jint page_index,
    jint object_index,
    jstring text) {
  if (text == nullptr) return JNI_FALSE;
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr) return JNI_FALSE;
  FPDF_PAGE page = nullptr;
  if (!LoadTextPage(entry->doc, page_index, &page)) return JNI_FALSE;
  FPDF_PAGEOBJECT obj = nullptr;
  const int count = FPDFPage_CountObjects(page);
  if (object_index >= 0 && object_index < count) {
    obj = FPDFPage_GetObject(page, object_index);
  }
  if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_TEXT) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  const jsize len = env->GetStringLength(text);
  const jchar* chars = env->GetStringChars(text, nullptr);
  if (chars == nullptr) {
    FPDF_ClosePage(page);
    return JNI_FALSE;
  }
  std::vector<FPDF_WCHAR> wide(static_cast<size_t>(len) + 1, 0);
  for (jsize i = 0; i < len; ++i) {
    wide[static_cast<size_t>(i)] = static_cast<FPDF_WCHAR>(chars[i]);
  }
  env->ReleaseStringChars(text, chars);
  const bool ok = FPDFTextObj_CanEncodeText(obj, wide.data()) != 0;
  FPDF_ClosePage(page);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jbyteArray JNICALL
Java_com_umirtech_keypdfium_NativePdfEditor_nativeSaveCopyWithOptions(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle,
    jboolean incremental,
    jboolean remove_security) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return nullptr;

  BufferWriter writer;
  const bool remove_security_flag = remove_security == JNI_TRUE;
  FPDF_DWORD flags = FPDF_NO_INCREMENTAL;
  if (remove_security_flag) {
    flags |= FPDF_REMOVE_SECURITY;
  } else if (incremental == JNI_TRUE) {
    flags = FPDF_INCREMENTAL;
  }
  if (!FPDF_SaveAsCopy(entry->doc, &writer.base, flags)) return nullptr;

  const jsize size = static_cast<jsize>(writer.data.size());
  jbyteArray out = env->NewByteArray(size);
  if (out == nullptr) return nullptr;
  if (size > 0) {
    env->SetByteArrayRegion(
        out, 0, size, reinterpret_cast<const jbyte*>(writer.data.data()));
  }
  return out;
}

}  // extern "C"
