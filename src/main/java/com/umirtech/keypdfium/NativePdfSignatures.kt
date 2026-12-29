package com.umirtech.keypdfium

import android.util.Log

/** Digital signature metadata extracted from a PDF. */
data class PdfSignatureInfo(
    val contents: ByteArray,
    val byteRange: IntArray,
    val subFilter: String,
    val reason: String,
    val time: String,
    val docMdpPermission: Int,
    /** DER X.509 certificates from the signature dictionary /Cert entry. */
    val certificates: List<ByteArray> = emptyList(),
)

/** Extracts PDF signature dictionaries. Verification is layered above this. */
object NativePdfSignatures {
    private const val TAG = "NativePdfSignatures"

    fun listSignatures(handle: Long): List<PdfSignatureInfo> {
        if (handle == 0L || !NativePdfium.init()) return emptyList()
        val raw = try {
            nativeListSignatures(handle)
        } catch (t: Throwable) {
            Log.w(TAG, "listSignatures failed: ${t.message}")
            null
        } ?: return emptyList()
        val contents = raw.getOrNull(0) as? Array<*> ?: return emptyList()
        val ranges = raw.getOrNull(1) as? Array<*> ?: return emptyList()
        val subs = raw.getOrNull(2) as? Array<*> ?: return emptyList()
        val reasons = raw.getOrNull(3) as? Array<*> ?: return emptyList()
        val times = raw.getOrNull(4) as? Array<*> ?: return emptyList()
        val perms = raw.getOrNull(5) as? IntArray ?: return emptyList()
        val allCerts = raw.getOrNull(6) as? Array<*>
        val certCounts = raw.getOrNull(7) as? IntArray
        val n = minOf(contents.size, ranges.size, subs.size, reasons.size, times.size, perms.size)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfSignatureInfo>(n)
        var certCursor = 0
        for (i in 0 until n) {
            val certCount = certCounts?.getOrNull(i)?.coerceAtLeast(0) ?: 0
            val certs = ArrayList<ByteArray>(certCount)
            repeat(certCount) { c ->
                val cert = allCerts?.getOrNull(certCursor + c) as? ByteArray
                if (cert != null) certs.add(cert)
            }
            certCursor += certCount
            out.add(
                PdfSignatureInfo(
                    contents = contents[i] as? ByteArray ?: ByteArray(0),
                    byteRange = ranges[i] as? IntArray ?: IntArray(0),
                    subFilter = subs[i] as? String ?: "",
                    reason = reasons[i] as? String ?: "",
                    time = times[i] as? String ?: "",
                    docMdpPermission = perms[i],
                    certificates = certs,
                )
            )
        }
        return out
    }

    private external fun nativeListSignatures(handle: Long): Array<Any?>?
}
