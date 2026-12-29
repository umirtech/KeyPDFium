// Shared native state for KeyPDFium JNI modules.
//
// Every JNI module serializes PDFium access through g_mutex. Document handles
// are owned by keypdfium.cpp; edit/signature modules look them up via FindDoc.
#ifndef KEYPDFIUM_INTERNAL_H_
#define KEYPDFIUM_INTERNAL_H_

#include <jni.h>

#include <cstdint>
#include <mutex>
#include <vector>

#include "fpdf_formfill.h"
#include "fpdfview.h"

namespace keypdfium {

extern std::mutex g_mutex;
extern thread_local int g_last_error;

struct DocEntry {
  FPDF_DOCUMENT doc = nullptr;
  FPDF_FORMHANDLE form = nullptr;
  std::vector<uint8_t> bytes;
};

void EnsureInit();
jlong RegisterDocument(FPDF_DOCUMENT doc);
DocEntry* FindDoc(jlong handle);

}  // namespace keypdfium

#endif  // KEYPDFIUM_INTERNAL_H_
