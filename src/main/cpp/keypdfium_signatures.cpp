// KeyPDFium signature extraction module. Uses PDFium's public signature APIs to
// expose raw signature bytes, ByteRange, SubFilter, reason, time, and DocMDP
// permission for verification in KeyPDFium/app layers.
#include <jni.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "fpdf_signature.h"
#include "fpdfview.h"
#include "keypdfium_internal.h"

namespace {

using keypdfium::DocEntry;
using keypdfium::EnsureInit;
using keypdfium::FindDoc;
using keypdfium::g_mutex;

jstring WideToJString(JNIEnv* env, const std::vector<FPDF_WCHAR>& data) {
  size_t chars = data.size();
  if (chars > 0 && data[chars - 1] == 0) --chars;
  return env->NewString(reinterpret_cast<const jchar*>(data.data()),
                        static_cast<jsize>(chars));
}

std::vector<FPDF_WCHAR> ReadWideSignature(JNIEnv* env,
                                           FPDF_SIGNATURE sig,
                                           bool reason) {
  std::vector<FPDF_WCHAR> out;
  const unsigned long bytes =
      reason ? FPDFSignatureObj_GetReason(sig, nullptr, 0)
             : FPDFSignatureObj_GetContents(sig, nullptr, 0);
  if (reason) {
    if (bytes < 2) return out;
    out.resize((bytes + 1) / 2, 0);
    if (FPDFSignatureObj_GetReason(sig, out.data(), bytes) < 2) {
      out.clear();
    } else if (!out.empty() && out.back() == 0) {
      out.pop_back();
    }
  }
  return out;
}

std::string ReadAscii(JNIEnv* /*env*/,
                      FPDF_SIGNATURE sig,
                      bool sub_filter) {
  const unsigned long bytes =
      sub_filter ? FPDFSignatureObj_GetSubFilter(sig, nullptr, 0)
                 : FPDFSignatureObj_GetTime(sig, nullptr, 0);
  if (bytes < 1) return {};
  std::vector<char> buf(bytes + 1, 0);
  const unsigned long got =
      sub_filter ? FPDFSignatureObj_GetSubFilter(sig, buf.data(), bytes)
                 : FPDFSignatureObj_GetTime(sig, buf.data(), bytes);
  if (got < 1) return {};
  return std::string(buf.data());
}

}  // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_umirtech_keypdfium_NativePdfSignatures_nativeListSignatures(
    JNIEnv* env,
    jobject /*thiz*/,
    jlong handle) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureInit();
  DocEntry* entry = FindDoc(handle);
  if (entry == nullptr || entry->doc == nullptr) return nullptr;
  const int count = FPDF_GetSignatureCount(entry->doc);
  if (count < 0) return nullptr;

  std::vector<std::vector<uint8_t>> contents_list;
  std::vector<std::vector<jint>> ranges;
  std::vector<std::string> sub_filters;
  std::vector<std::vector<FPDF_WCHAR>> reasons;
  std::vector<std::string> times;
  std::vector<jint> permissions;
  std::vector<std::vector<uint8_t>> certificates;
  std::vector<jint> certificate_counts;

  for (int i = 0; i < count; ++i) {
    FPDF_SIGNATURE sig = FPDF_GetSignatureObject(entry->doc, i);
    if (sig == nullptr) continue;

    std::vector<uint8_t> contents;
    const unsigned long content_len =
        FPDFSignatureObj_GetContents(sig, nullptr, 0);
    if (content_len > 0) {
      contents.resize(content_len);
      const unsigned long got =
          FPDFSignatureObj_GetContents(sig, contents.data(), content_len);
      contents.resize(got);
    }

    std::vector<jint> range;
    const unsigned long range_count =
        FPDFSignatureObj_GetByteRange(sig, nullptr, 0);
    if (range_count > 0) {
      std::vector<int> ints(range_count, 0);
      const unsigned long got =
          FPDFSignatureObj_GetByteRange(sig, ints.data(), range_count);
      range.reserve(got);
      for (unsigned long j = 0; j < got; ++j) {
        range.push_back(static_cast<jint>(ints[j]));
      }
    }

    contents_list.push_back(std::move(contents));
    ranges.push_back(std::move(range));
    sub_filters.push_back(ReadAscii(env, sig, true));
    reasons.push_back(ReadWideSignature(env, sig, true));
    times.push_back(ReadAscii(env, sig, false));
    permissions.push_back(static_cast<jint>(
        FPDFSignatureObj_GetDocMDPPermission(sig)));

    int cert_count = FPDFSignatureObj_GetCertCount(sig);
    if (cert_count < 0) cert_count = 0;
    certificate_counts.push_back(static_cast<jint>(cert_count));
    for (int cert_index = 0; cert_index < cert_count; ++cert_index) {
      const unsigned long cert_len =
          FPDFSignatureObj_GetCert(sig, cert_index, nullptr, 0);
      std::vector<uint8_t> cert;
      if (cert_len > 0) {
        cert.resize(cert_len);
        const unsigned long got = FPDFSignatureObj_GetCert(
            sig, cert_index, cert.data(), cert_len);
        cert.resize(got);
      }
      certificates.push_back(std::move(cert));
    }
  }

  jclass object_cls = env->FindClass("java/lang/Object");
  jclass string_cls = env->FindClass("java/lang/String");
  jclass bytes_cls = env->FindClass("[B");
  jclass ints_cls = env->FindClass("[I");
  if (object_cls == nullptr || string_cls == nullptr || bytes_cls == nullptr ||
      ints_cls == nullptr) {
    return nullptr;
  }
  const jsize n = static_cast<jsize>(contents_list.size());
  jobjectArray jcontents = env->NewObjectArray(n, bytes_cls, nullptr);
  jobjectArray jranges = env->NewObjectArray(n, ints_cls, nullptr);
  jobjectArray jsubs = env->NewObjectArray(n, string_cls, nullptr);
  jobjectArray jreasons = env->NewObjectArray(n, string_cls, nullptr);
  jobjectArray jtimes = env->NewObjectArray(n, string_cls, nullptr);
  jintArray jperms = env->NewIntArray(n);
  const jsize total_certs = static_cast<jsize>(certificates.size());
  jobjectArray jcerts = env->NewObjectArray(total_certs, bytes_cls, nullptr);
  jintArray jcert_counts = env->NewIntArray(n);
  if (jcontents == nullptr || jranges == nullptr || jsubs == nullptr ||
      jreasons == nullptr || jtimes == nullptr || jperms == nullptr ||
      jcerts == nullptr || jcert_counts == nullptr) {
    return nullptr;
  }
  if (n > 0) {
    env->SetIntArrayRegion(jperms, 0, n, permissions.data());
    env->SetIntArrayRegion(jcert_counts, 0, n, certificate_counts.data());
    for (jsize i = 0; i < total_certs; ++i) {
      const auto& cert = certificates[static_cast<size_t>(i)];
      jbyteArray jc = env->NewByteArray(static_cast<jsize>(cert.size()));
      if (jc != nullptr) {
        if (!cert.empty()) {
          env->SetByteArrayRegion(
              jc, 0, static_cast<jsize>(cert.size()),
              reinterpret_cast<const jbyte*>(cert.data()));
        }
        env->SetObjectArrayElement(jcerts, i, jc);
        env->DeleteLocalRef(jc);
      }
    }
    for (jsize i = 0; i < n; ++i) {
      const auto& contents = contents_list[static_cast<size_t>(i)];
      jbyteArray jb = env->NewByteArray(static_cast<jsize>(contents.size()));
      if (jb != nullptr) {
        if (!contents.empty()) {
          env->SetByteArrayRegion(
              jb, 0, static_cast<jsize>(contents.size()),
              reinterpret_cast<const jbyte*>(contents.data()));
        }
        env->SetObjectArrayElement(jcontents, i, jb);
        env->DeleteLocalRef(jb);
      }
      const auto& range = ranges[static_cast<size_t>(i)];
      jintArray jr = env->NewIntArray(static_cast<jsize>(range.size()));
      if (jr != nullptr) {
        if (!range.empty()) {
          env->SetIntArrayRegion(jr, 0, static_cast<jsize>(range.size()),
                                 range.data());
        }
        env->SetObjectArrayElement(jranges, i, jr);
        env->DeleteLocalRef(jr);
      }
      jstring jsub = env->NewStringUTF(sub_filters[static_cast<size_t>(i)].c_str());
      if (jsub != nullptr) {
        env->SetObjectArrayElement(jsubs, i, jsub);
        env->DeleteLocalRef(jsub);
      }
      jstring jreason = WideToJString(env, reasons[static_cast<size_t>(i)]);
      if (jreason != nullptr) {
        env->SetObjectArrayElement(jreasons, i, jreason);
        env->DeleteLocalRef(jreason);
      }
      jstring jtime = env->NewStringUTF(times[static_cast<size_t>(i)].c_str());
      if (jtime != nullptr) {
        env->SetObjectArrayElement(jtimes, i, jtime);
        env->DeleteLocalRef(jtime);
      }
    }
  }
  jobjectArray result = env->NewObjectArray(8, object_cls, nullptr);
  if (result != nullptr) {
    env->SetObjectArrayElement(result, 0, jcontents);
    env->SetObjectArrayElement(result, 1, jranges);
    env->SetObjectArrayElement(result, 2, jsubs);
    env->SetObjectArrayElement(result, 3, jreasons);
    env->SetObjectArrayElement(result, 4, jtimes);
    env->SetObjectArrayElement(result, 5, jperms);
    env->SetObjectArrayElement(result, 6, jcerts);
    env->SetObjectArrayElement(result, 7, jcert_counts);
  }
  env->DeleteLocalRef(jcerts);
  env->DeleteLocalRef(jcert_counts);
  env->DeleteLocalRef(jcontents);
  env->DeleteLocalRef(jranges);
  env->DeleteLocalRef(jsubs);
  env->DeleteLocalRef(jreasons);
  env->DeleteLocalRef(jtimes);
  env->DeleteLocalRef(jperms);
  env->DeleteLocalRef(string_cls);
  env->DeleteLocalRef(bytes_cls);
  env->DeleteLocalRef(ints_cls);
  env->DeleteLocalRef(object_cls);
  return result;
}

}  // extern "C"
