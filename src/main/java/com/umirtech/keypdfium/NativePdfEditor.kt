package com.umirtech.keypdfium

import android.util.Log

/**
 * KeyPDFium editing API.
 *
 * Uses the same document handles returned by [NativePdfium.open] and the same
 * global native PDFium lock. Call off the main thread.
 */
object NativePdfEditor {
    private const val TAG = "NativePdfEditor"

    private fun ensure(): Boolean = NativePdfium.init()

    /**
     * Lists text page objects on [page]. Returned [PdfTextObject.objectIndex]
     * values are the page object indexes accepted by [replaceTextObject].
     */
    fun listTextObjects(handle: Long, page: Int): List<PdfTextObject> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativeListTextObjects(handle, page)
        } catch (t: Throwable) {
            Log.w(TAG, "listTextObjects failed: ${t.message}")
            null
        } ?: return emptyList()
        val indices = raw.getOrNull(0) as? IntArray ?: return emptyList()
        val texts = raw.getOrNull(1) as? Array<*> ?: return emptyList()
        val coords = raw.getOrNull(2) as? FloatArray ?: return emptyList()
        val n = minOf(indices.size, texts.size, coords.size / 5)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfTextObject>(n)
        for (i in 0 until n) {
            val text = texts[i] as? String ?: continue
            val o = i * 5
            out.add(
                PdfTextObject(
                    objectIndex = indices[i],
                    text = text,
                    x = coords[o],
                    yBottom = coords[o + 1],
                    width = coords[o + 2],
                    height = coords[o + 3],
                    fontSize = coords[o + 4],
                )
            )
        }
        return out
    }

    /**
     * Replaces the text of the text page object at [objectIndex] on [page] and
     * regenerates that page's content. Returns false if the object is not a
     * text object, the edit cannot be encoded, or saving is not yet possible.
     */
    fun replaceTextObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeReplaceTextObject(handle, page, objectIndex, text)
        } catch (t: Throwable) {
            Log.w(TAG, "replaceTextObject failed: ${t.message}")
            false
        }
    }

    /**
     * Saves the current in-memory document to PDF bytes. When [incremental] is
     * true, PDFium appends an incremental update; otherwise a full copy is
     * written. Returns null on failure.
     */
    fun saveCopy(handle: Long, incremental: Boolean = false): ByteArray? {
        if (handle == 0L || !ensure()) return null
        return try {
            nativeSaveCopy(handle, incremental)
        } catch (t: Throwable) {
            Log.w(TAG, "saveCopy failed: ${t.message}")
            null
        }
    }

    private external fun nativeListTextObjects(
        handle: Long,
        page: Int,
    ): Array<Any?>?

    private external fun nativeReplaceTextObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
    ): Boolean

    private external fun nativeSaveCopy(
        handle: Long,
        incremental: Boolean,
    ): ByteArray?
}
