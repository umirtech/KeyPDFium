package com.umirtech.keypdfium

import android.graphics.Bitmap
import android.util.Log

/**
 * JNI bridge over upstream Chromium PDFium (built from source as a static
 * library and linked into libkeypdfium.so). PDFium has a single global native
 * lock, so callers should invoke these off the main thread (for example on
 * Dispatchers.IO).
 */
object NativePdfium {
    private const val TAG = "NativePdfium"

    // Values from PDFium's public fpdfview.h (FPDF_GetLastError()).
    const val ERR_SUCCESS = 0
    const val ERR_UNKNOWN = 1
    const val ERR_FILE = 2
    const val ERR_FORMAT = 3
    const val ERR_PASSWORD = 4
    const val ERR_SECURITY = 5
    const val ERR_PAGE = 6

    /** True once libkeypdfium.so loaded and FPDF_InitLibrary succeeded. */
    @Volatile
    var ready: Boolean = false
        private set

    /** Version/probe string from native code, null when unavailable. */
    @Volatile
    var version: String? = null
        private set

    @Synchronized
    fun init(): Boolean {
        if (ready) return true
        return try {
            System.loadLibrary("keypdfium")
            version = nativeVersion()
            ready = nativeInit() && version != null
            Log.d(TAG, "native ready: $version")
            ready
        } catch (t: Throwable) {
            Log.w(TAG, "native unavailable: ${t.message}")
            ready = false
            false
        }
    }

    private fun ensure(): Boolean = ready || init()

    data class OpenResult(val handle: Long, val error: Int)

    /**
     * Opens a memory-buffered PDF. Native code copies [bytes] into its own
     * buffer, so the caller may drop its copy immediately. On failure
     * [OpenResult.handle] is 0 and [OpenResult.error] is the PDFium error code
     * (see ERR_*), e.g. [ERR_PASSWORD] for a locked document.
     */
    fun open(bytes: ByteArray, password: String? = null): OpenResult {
        val utf8 = password?.toByteArray(Charsets.UTF_8)
        return try {
            openWithPasswordBytes(bytes, utf8)
        } finally {
            utf8?.fill(0)
        }
    }

    /**
     * Opens a PDF with a UTF-8 password byte array (empty array means the empty
     * password, null means no password supplied). The caller keeps ownership of
     * [passwordUtf8]; native code copies it and wipes its own temporary copy.
     */
    fun openWithPasswordBytes(bytes: ByteArray, passwordUtf8: ByteArray?): OpenResult {
        if (!ensure()) return OpenResult(0L, ERR_UNKNOWN)
        return try {
            val handle = nativeOpenWithPasswordBytes(bytes, passwordUtf8)
            val error = if (handle == 0L) nativeLastError() else ERR_SUCCESS
            OpenResult(handle, error)
        } catch (t: Throwable) {
            Log.w(TAG, "open failed: ${t.message}")
            OpenResult(0L, ERR_UNKNOWN)
        }
    }

    fun pageCount(handle: Long): Int {
        if (handle == 0L || !ensure()) return -1
        return try {
            nativePageCount(handle)
        } catch (_: Throwable) {
            -1
        }
    }

    /** Page width/height in PDF points, rotation applied. Null if unavailable. */
    fun pageSize(handle: Long, page: Int): FloatArray? {
        if (handle == 0L || !ensure()) return null
        return try {
            nativePageSize(handle, page)
        } catch (_: Throwable) {
            null
        }
    }

    /** Renders [page] into the full extent of [bitmap] (ARGB_8888, RGBA bytes). */
    fun renderPage(handle: Long, page: Int, bitmap: Bitmap): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeRenderPage(handle, page, bitmap)
        } catch (_: Throwable) {
            false
        }
    }

    /** Selectable words of [page], top-origin PDF coordinates. */
    fun pageWords(handle: Long, page: Int): List<PdfWord> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativePageWords(handle, page)
        } catch (_: Throwable) {
            null
        } ?: return emptyList()
        val texts = raw.getOrNull(0) as? Array<*> ?: return emptyList()
        val coords = raw.getOrNull(1) as? FloatArray ?: return emptyList()
        val n = minOf(texts.size, coords.size / 5)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfWord>(n)
        for (i in 0 until n) {
            val o = i * 5
            val text = texts[i] as? String ?: continue
            if (text.isEmpty()) continue
            out.add(
                PdfWord(
                    text = text,
                    line = coords[o].toInt(),
                    x = coords[o + 1],
                    baseline = coords[o + 2],
                    width = coords[o + 3],
                    height = coords[o + 4]
                )
            )
        }
        return out
    }

    /** Link annotations of [page] (URI and/or internal go-to). */
    fun pageLinks(handle: Long, page: Int): List<PdfLink> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativePageLinks(handle, page)
        } catch (_: Throwable) {
            null
        } ?: return emptyList()
        val coords = raw.getOrNull(0) as? FloatArray ?: return emptyList()
        val uris = raw.getOrNull(1) as? Array<*> ?: return emptyList()
        val dests = raw.getOrNull(2) as? IntArray ?: return emptyList()
        val n = minOf(uris.size, dests.size, coords.size / 4)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfLink>(n)
        for (i in 0 until n) {
            val o = i * 4
            val uri = (uris[i] as? String)?.takeIf { it.isNotEmpty() }
            val dest = dests[i].takeIf { it >= 0 }
            if (uri == null && dest == null) continue
            out.add(
                PdfLink(
                    x = coords[o],
                    yBottom = coords[o + 1],
                    width = coords[o + 2],
                    height = coords[o + 3],
                    uri = uri,
                    destPage = dest
                )
            )
        }
        return out
    }

    fun close(handle: Long) {
        if (handle == 0L) return
        try {
            nativeClose(handle)
        } catch (_: Throwable) { }
    }

    private external fun nativeVersion(): String
    private external fun nativeInit(): Boolean
    private external fun nativeLastError(): Int
    private external fun nativeOpen(bytes: ByteArray, password: String?): Long
    private external fun nativeOpenWithPasswordBytes(
        bytes: ByteArray,
        password: ByteArray?,
    ): Long
    private external fun nativeClose(handle: Long)
    private external fun nativePageCount(handle: Long): Int
    private external fun nativePageSize(handle: Long, page: Int): FloatArray?
    private external fun nativeRenderPage(handle: Long, page: Int, bitmap: Bitmap): Boolean
    private external fun nativePageWords(handle: Long, page: Int): Array<Any?>?
    private external fun nativePageLinks(handle: Long, page: Int): Array<Any?>?
}
