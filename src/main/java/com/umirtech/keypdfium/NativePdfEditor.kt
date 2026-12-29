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
        val fontNames = raw.getOrNull(3) as? Array<*> ?: return emptyList()
        val embedded = raw.getOrNull(4) as? IntArray ?: return emptyList()
        val families = raw.getOrNull(5) as? Array<*>
        val flags = raw.getOrNull(6) as? IntArray
        val weights = raw.getOrNull(7) as? IntArray
        val italics = raw.getOrNull(8) as? IntArray
        val ascents = raw.getOrNull(9) as? FloatArray
        val descents = raw.getOrNull(10) as? FloatArray
        val n = minOf(indices.size, texts.size, coords.size / 5, fontNames.size, embedded.size)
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
                    fontName = fontNames[i] as? String ?: "",
                    fontEmbedded = embedded[i] == 1,
                    fontFamily = families?.getOrNull(i) as? String ?: "",
                    fontFlags = flags?.getOrNull(i) ?: -1,
                    fontWeight = weights?.getOrNull(i) ?: -1,
                    fontItalicAngle = italics?.getOrNull(i) ?: 0,
                    fontAscent = ascents?.getOrNull(i) ?: 0f,
                    fontDescent = descents?.getOrNull(i) ?: 0f,
                )
            )
        }
        return out
    }

    /** Returns true when [text] can be fully encoded by the object's font. */
    fun canEncodeTextObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeCanEncodeTextObject(handle, page, objectIndex, text)
        } catch (t: Throwable) {
            Log.w(TAG, "canEncodeTextObject failed: ${t.message}")
            false
        }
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

    /** Computes compact 8x8 glyph outline masks for font bytes at [codepoints]. */
    fun fontGlyphMasks(fontData: ByteArray, codepoints: IntArray): LongArray? {
        if (fontData.isEmpty() || codepoints.isEmpty() || !ensure()) return null
        return try {
            nativeFontGlyphMasks(fontData, codepoints)
        } catch (t: Throwable) {
            Log.w(TAG, "fontGlyphMasks failed: ${t.message}")
            null
        }
    }

    /** Computes glyph outline masks for an existing PDF text object's font. */
    fun textObjectGlyphMasks(
        handle: Long,
        page: Int,
        objectIndex: Int,
        codepoints: IntArray,
    ): LongArray? {
        if (handle == 0L || codepoints.isEmpty() || !ensure()) return null
        return try {
            nativeTextObjectGlyphMasks(handle, page, objectIndex, codepoints)
        } catch (t: Throwable) {
            Log.w(TAG, "textObjectGlyphMasks failed: ${t.message}")
            null
        }
    }

    /**
     * Adds shaped text using HarfBuzz with the given font bytes. Returns the
     * advance width in PDF points, or a negative value on failure.
     */
    fun addShapedText(
        handle: Long,
        page: Int,
        text: String,
        x: Float,
        y: Float,
        fontSize: Float,
        r: Int,
        g: Int,
        b: Int,
        fontData: ByteArray,
        language: String? = null,
        alpha: Int = 255,
    ): Float {
        if (handle == 0L || text.isEmpty() || fontData.isEmpty() || fontSize <= 0f || !ensure()) {
            return -1f
        }
        val utf8 = text.toByteArray(Charsets.UTF_8)
        return try {
            nativeAddShapedText(
                handle, page, utf8, x, y, fontSize, r, g, b, alpha, fontData, language
            )
        } catch (t: Throwable) {
            Log.w(TAG, "addShapedText failed: ${t.message}")
            -1f
        }
    }

    /**
     * Replaces an existing text object with HarfBuzz-shaped glyphs using
     * [fontData], preserving position, size, matrix, fill/stroke, and render
     * mode. Intended for complex scripts that require shaping.
     */
    fun replaceTextWithShaped(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
        fontData: ByteArray,
        language: String? = null,
    ): Boolean {
        if (handle == 0L || text.isEmpty() || fontData.isEmpty() || !ensure()) return false
        val utf8 = text.toByteArray(Charsets.UTF_8)
        return try {
            nativeReplaceTextWithShaped(handle, page, objectIndex, utf8, fontData, language)
        } catch (t: Throwable) {
            Log.w(TAG, "replaceTextWithShaped failed: ${t.message}")
            false
        }
    }

    /**
     * Replaces a text object with mixed runs: characters supported by the
     * original font keep it, other characters use [fontData] (TTF/OTF). Style,
     * spacing, matrix, colors, and render mode are preserved. Returns false if
     * neither font can encode every character.
     */
    fun replaceTextWithFallback(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
        fontData: ByteArray,
    ): Boolean {
        if (handle == 0L || text.isEmpty() || fontData.isEmpty() || !ensure()) return false
        return try {
            nativeReplaceTextWithFallback(handle, page, objectIndex, text, fontData)
        } catch (t: Throwable) {
            Log.w(TAG, "replaceTextWithFallback failed: ${t.message}")
            false
        }
    }

    /**
     * Returns a 0..1 outline similarity score between the text object's current
     * font and [fontData] over shared sample characters, or -1 when no glyphs
     * could be compared.
     */
    fun fontOutlineSimilarity(
        handle: Long,
        page: Int,
        objectIndex: Int,
        fontData: ByteArray,
        sampleText: String,
    ): Float {
        if (handle == 0L || fontData.isEmpty() || sampleText.isEmpty() || !ensure()) return -1f
        return try {
            nativeFontOutlineSimilarity(handle, page, objectIndex, fontData, sampleText)
        } catch (t: Throwable) {
            Log.w(TAG, "fontOutlineSimilarity failed: ${t.message}")
            -1f
        }
    }

    /**
     * Saves the current in-memory document to PDF bytes. When [incremental] is
     * true, PDFium appends an incremental update; otherwise a full copy is
     * written. Returns null on failure.
     */
    fun saveCopy(handle: Long, incremental: Boolean = false): ByteArray? =
        saveCopyWithOptions(handle, incremental, removeSecurity = false)

    /**
     * Saves the current in-memory document to PDF bytes. Encrypted documents
     * keep their original encryption and permissions by default. When
     * [removeSecurity] is true, PDFium writes a decrypted copy using
     * FPDF_REMOVE_SECURITY (incremental is ignored in that mode).
     */
    fun saveCopyWithOptions(
        handle: Long,
        incremental: Boolean = false,
        removeSecurity: Boolean = false,
    ): ByteArray? {
        if (handle == 0L || !ensure()) return null
        return try {
            nativeSaveCopyWithOptions(handle, incremental, removeSecurity)
        } catch (t: Throwable) {
            Log.w(TAG, "saveCopy failed: ${t.message}")
            null
        }
    }

    /** Opens a new empty in-memory PDF document. Close with [NativePdfium.close]. */
    fun createDocument(): Long {
        if (!ensure()) return 0L
        return try {
            nativeCreateDocument()
        } catch (t: Throwable) {
            Log.w(TAG, "createDocument failed: ${t.message}")
            0L
        }
    }

    /** Inserts a blank page. [index] outside 0..pageCount appends; sizes are PDF points. */
    fun addPage(handle: Long, index: Int, width: Float, height: Float): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeAddPage(handle, index, width, height)
        } catch (t: Throwable) {
            Log.w(TAG, "addPage failed: ${t.message}")
            false
        }
    }

    fun deletePage(handle: Long, index: Int): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeDeletePage(handle, index)
        } catch (t: Throwable) {
            Log.w(TAG, "deletePage failed: ${t.message}")
            false
        }
    }

    fun movePage(handle: Long, fromIndex: Int, toIndex: Int): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeMovePage(handle, fromIndex, toIndex)
        } catch (t: Throwable) {
            Log.w(TAG, "movePage failed: ${t.message}")
            false
        }
    }

    /** Returns encryption, permission, and owner-unlock metadata for a document. */
    fun documentSecurity(handle: Long): PdfDocumentSecurity? {
        if (handle == 0L || !ensure()) return null
        val raw = try {
            nativeDocumentSecurity(handle)
        } catch (t: Throwable) {
            Log.w(TAG, "documentSecurity failed: ${t.message}")
            null
        } ?: return null
        if (raw.size < 3) return null
        val encrypted = raw[0] >= 0
        val permissions = raw[1]
        val userPermissions = raw[2]
        return PdfDocumentSecurity(
            encrypted = encrypted,
            revision = raw[0],
            permissions = permissions,
            userPermissions = userPermissions,
            ownerUnlocked = encrypted && permissions != userPermissions,
            canModify = (permissions and PdfDocumentSecurity.EDIT_PERMISSION_MASK) ==
                PdfDocumentSecurity.EDIT_PERMISSION_MASK,
        )
    }

    /** Returns page bounds, rotation, and display size for coordinate mapping. */
    fun pageGeometry(handle: Long, page: Int): PdfPageGeometry? {
        if (handle == 0L || !ensure()) return null
        val vals = try {
            nativePageGeometry(handle, page)
        } catch (t: Throwable) {
            Log.w(TAG, "pageGeometry failed: ${t.message}")
            null
        } ?: return null
        if (vals.size < 7) return null
        return PdfPageGeometry(
            rotation = vals[0].toInt().coerceIn(0, 3),
            left = vals[1],
            bottom = vals[2],
            right = vals[3],
            top = vals[4],
            displayWidth = vals[5],
            displayHeight = vals[6],
        )
    }

    /** [rotation] is 0, 1, 2, or 3 for 0/90/180/270 degrees clockwise. */
    fun rotatePage(handle: Long, index: Int, rotation: Int): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeRotatePage(handle, index, rotation)
        } catch (t: Throwable) {
            Log.w(TAG, "rotatePage failed: ${t.message}")
            false
        }
    }

    /** Imports selected [pageIndices] from [srcHandle] into [destHandle]. */
    fun importPages(
        destHandle: Long,
        srcHandle: Long,
        pageIndices: IntArray,
        insertIndex: Int,
    ): Boolean {
        if (destHandle == 0L || srcHandle == 0L || pageIndices.isEmpty() || !ensure()) {
            return false
        }
        return try {
            nativeImportPages(destHandle, srcHandle, pageIndices, insertIndex)
        } catch (t: Throwable) {
            Log.w(TAG, "importPages failed: ${t.message}")
            false
        }
    }

    /**
     * Adds a text object to [page]. Coordinates are PDF user-space points
     * (bottom-left origin). [fontName] defaults to Helvetica when blank/null.
     */
    fun addTextObject(
        handle: Long,
        page: Int,
        text: String,
        x: Float,
        y: Float,
        fontSize: Float,
        r: Int = 0,
        g: Int = 0,
        b: Int = 0,
        a: Int = 255,
        fontName: String? = null,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeAddTextObject(handle, page, text, fontName, x, y, fontSize, r, g, b, a)
        } catch (t: Throwable) {
            Log.w(TAG, "addTextObject failed: ${t.message}")
            false
        }
    }

    /** Adds a filled rectangle with optional stroke; values are RGBA 0..255. */
    fun addRectObject(
        handle: Long,
        page: Int,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
        r: Int = 0,
        g: Int = 0,
        b: Int = 0,
        a: Int = 255,
        strokeWidth: Float = 0f,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeAddRectObject(handle, page, x, y, width, height, r, g, b, a, strokeWidth)
        } catch (t: Throwable) {
            Log.w(TAG, "addRectObject failed: ${t.message}")
            false
        }
    }

    /** Adds a JPEG image object scaled into the rectangle [x], [y], [width], [height]. */
    fun addJpegImageObject(
        handle: Long,
        page: Int,
        jpegBytes: ByteArray,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
    ): Boolean {
        if (handle == 0L || jpegBytes.isEmpty() || !ensure()) return false
        return try {
            nativeAddJpegImageObject(handle, page, jpegBytes, x, y, width, height)
        } catch (t: Throwable) {
            Log.w(TAG, "addJpegImageObject failed: ${t.message}")
            false
        }
    }

    /** Removes the page object at [objectIndex] and regenerates the page. */
    fun removeObject(handle: Long, page: Int, objectIndex: Int): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeRemoveObject(handle, page, objectIndex)
        } catch (t: Throwable) {
            Log.w(TAG, "removeObject failed: ${t.message}")
            false
        }
    }

    /** Lists vector path objects on [page] with transformed bounds and style. */
    fun listShapes(handle: Long, page: Int): List<PdfShapeObject> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativeListShapes(handle, page)
        } catch (t: Throwable) {
            Log.w(TAG, "listShapes failed: ${t.message}")
            null
        } ?: return emptyList()
        val indices = raw.getOrNull(0) as? IntArray ?: return emptyList()
        val rects = raw.getOrNull(1) as? FloatArray ?: return emptyList()
        val flags = raw.getOrNull(2) as? IntArray ?: return emptyList()
        val fills = raw.getOrNull(3) as? IntArray ?: return emptyList()
        val strokes = raw.getOrNull(4) as? IntArray ?: return emptyList()
        val widths = raw.getOrNull(5) as? FloatArray ?: return emptyList()
        val n = minOf(indices.size, rects.size / 4, flags.size, fills.size, strokes.size, widths.size)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfShapeObject>(n)
        for (i in 0 until n) {
            val o = i * 4
            val width = rects[o + 2]
            val height = rects[o + 3]
            val flag = flags[i]
            out.add(
                PdfShapeObject(
                    objectIndex = indices[i],
                    x = rects[o],
                    yBottom = rects[o + 1],
                    width = width,
                    height = height,
                    fillColor = if ((flag and 1) != 0) fills[i] else null,
                    strokeColor = if ((flag and 2) != 0) strokes[i] else null,
                    strokeWidth = widths[i],
                    isLine = (flag and 2) != 0 && (flag and 1) == 0 && height <= 0.01f,
                )
            )
        }
        return out
    }

    /**
     * Replaces solid fill/stroke styling on a shape object. Pass null to remove
     * fill or stroke. [strokeWidth] is used when [strokeArgb] is non-null.
     */
    fun updateShapeStyle(
        handle: Long,
        page: Int,
        objectIndex: Int,
        fillArgb: Int?,
        strokeArgb: Int?,
        strokeWidth: Float,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeUpdateShapeStyle(
                handle, page, objectIndex,
                fillArgb ?: -1, strokeArgb ?: -1, strokeWidth,
            )
        } catch (t: Throwable) {
            Log.w(TAG, "updateShapeStyle failed: ${t.message}")
            false
        }
    }

    /**
     * Appends a native vector path: kind 0 rectangle, 1 ellipse, 2 line. Returns
     * the new page object index, or -1 on failure.
     */
    fun addVectorShape(
        handle: Long,
        page: Int,
        kind: Int,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
        fillArgb: Int?,
        strokeArgb: Int?,
        strokeWidth: Float,
    ): Int {
        if (handle == 0L || !ensure()) return -1
        return try {
            nativeAddVectorShape(
                handle, page, kind, x, y, width, height,
                fillArgb ?: -1, strokeArgb ?: -1, strokeWidth,
            )
        } catch (t: Throwable) {
            Log.w(TAG, "addVectorShape failed: ${t.message}")
            -1
        }
    }

    /** Lists image objects on [page] with transformed bounds. */
    fun listImages(handle: Long, page: Int): List<PdfImageObject> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativeListImages(handle, page)
        } catch (t: Throwable) {
            Log.w(TAG, "listImages failed: ${t.message}")
            null
        } ?: return emptyList()
        val indices = raw.getOrNull(0) as? IntArray ?: return emptyList()
        val rects = raw.getOrNull(1) as? FloatArray ?: return emptyList()
        val n = minOf(indices.size, rects.size / 4)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfImageObject>(n)
        for (i in 0 until n) {
            val o = i * 4
            out.add(
                PdfImageObject(
                    objectIndex = indices[i],
                    x = rects[o],
                    yBottom = rects[o + 1],
                    width = rects[o + 2],
                    height = rects[o + 3],
                )
            )
        }
        return out
    }

    /** Translates the page object at [objectIndex] by [dx], [dy] PDF points. */
    fun translateObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
        dx: Float,
        dy: Float,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeTranslateObject(handle, page, objectIndex, dx, dy)
        } catch (t: Throwable) {
            Log.w(TAG, "translateObject failed: ${t.message}")
            false
        }
    }

    /** Lists annotations on [page] in page order. */
    fun listAnnotations(handle: Long, page: Int): List<PdfAnnotationInfo> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativeListAnnotations(handle, page)
        } catch (t: Throwable) {
            Log.w(TAG, "listAnnotations failed: ${t.message}")
            null
        } ?: return emptyList()
        val subtypes = raw.getOrNull(0) as? IntArray ?: return emptyList()
        val rects = raw.getOrNull(1) as? FloatArray ?: return emptyList()
        val contents = raw.getOrNull(2) as? Array<*> ?: return emptyList()
        val n = minOf(subtypes.size, contents.size, rects.size / 4)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfAnnotationInfo>(n)
        for (i in 0 until n) {
            val o = i * 4
            out.add(
                PdfAnnotationInfo(
                    subtype = subtypes[i],
                    x = rects[o],
                    yBottom = rects[o + 1],
                    width = rects[o + 2],
                    height = rects[o + 3],
                    contents = contents[i] as? String ?: "",
                )
            )
        }
        return out
    }

    /**
     * Creates an annotation with a rectangular bounds in PDF user-space
     * points. Markup subtypes get matching quad points; [contents] maps to the
     * annotation Contents entry when non-null.
     */
    fun addAnnotation(
        handle: Long,
        page: Int,
        subtype: Int,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
        r: Int = 255,
        g: Int = 220,
        b: Int = 0,
        a: Int = 255,
        contents: String? = null,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeAddAnnotation(
                handle, page, subtype, x, y, width, height, r, g, b, a, contents
            )
        } catch (t: Throwable) {
            Log.w(TAG, "addAnnotation failed: ${t.message}")
            false
        }
    }

    /**
     * Adds a freehand ink annotation. [points] is x0, y0, x1, y1, ... in PDF
     * user-space points. Returns false for fewer than two points.
     */
    fun addInkAnnotation(
        handle: Long,
        page: Int,
        points: FloatArray,
        r: Int = 0,
        g: Int = 0,
        b: Int = 0,
        a: Int = 255,
        strokeWidth: Float = 2f,
    ): Boolean {
        if (handle == 0L || points.size < 4 || points.size % 2 != 0 || !ensure()) {
            return false
        }
        return try {
            nativeAddInkAnnotation(handle, page, points, r, g, b, a, strokeWidth)
        } catch (t: Throwable) {
            Log.w(TAG, "addInkAnnotation failed: ${t.message}")
            false
        }
    }

    fun removeAnnotation(handle: Long, page: Int, annotationIndex: Int): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeRemoveAnnotation(handle, page, annotationIndex)
        } catch (t: Throwable) {
            Log.w(TAG, "removeAnnotation failed: ${t.message}")
            false
        }
    }

    /** Lists interactive form fields on [page] with values and field flags. */
    fun listFormFields(handle: Long, page: Int): List<PdfFormField> {
        if (handle == 0L || !ensure()) return emptyList()
        val raw = try {
            nativeListFormFields(handle, page)
        } catch (t: Throwable) {
            Log.w(TAG, "listFormFields failed: ${t.message}")
            null
        } ?: return emptyList()
        val indices = raw.getOrNull(0) as? IntArray ?: return emptyList()
        val names = raw.getOrNull(1) as? Array<*> ?: return emptyList()
        val types = raw.getOrNull(2) as? IntArray ?: return emptyList()
        val values = raw.getOrNull(3) as? Array<*> ?: return emptyList()
        val flags = raw.getOrNull(4) as? IntArray ?: return emptyList()
        val n = minOf(indices.size, names.size, types.size, values.size, flags.size)
        if (n <= 0) return emptyList()
        val out = ArrayList<PdfFormField>(n)
        for (i in 0 until n) {
            out.add(
                PdfFormField(
                    annotIndex = indices[i],
                    name = names[i] as? String ?: "",
                    type = types[i],
                    value = values[i] as? String ?: "",
                    flags = flags[i],
                )
            )
        }
        return out
    }

    /** Sets the value of the form field at [annotIndex] and updates appearance. */
    fun setFormFieldValue(
        handle: Long,
        page: Int,
        annotIndex: Int,
        value: String,
    ): Boolean {
        if (handle == 0L || !ensure()) return false
        return try {
            nativeSetFormFieldValue(handle, page, annotIndex, value)
        } catch (t: Throwable) {
            Log.w(TAG, "setFormFieldValue failed: ${t.message}")
            false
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

    private external fun nativeCanEncodeTextObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
    ): Boolean

    private external fun nativeFontGlyphMasks(
        fontData: ByteArray,
        codepoints: IntArray,
    ): LongArray?
    private external fun nativeTextObjectGlyphMasks(
        handle: Long,
        page: Int,
        objectIndex: Int,
        codepoints: IntArray,
    ): LongArray?
    private external fun nativeReplaceTextWithShaped(
        handle: Long,
        page: Int,
        objectIndex: Int,
        utf8Text: ByteArray,
        fontData: ByteArray,
        language: String?,
    ): Boolean
    private external fun nativeAddShapedText(
        handle: Long,
        page: Int,
        utf8Text: ByteArray,
        x: Float,
        y: Float,
        fontSize: Float,
        r: Int,
        g: Int,
        b: Int,
        alpha: Int,
        fontData: ByteArray,
        language: String?,
    ): Float
    private external fun nativeFontOutlineSimilarity(
        handle: Long,
        page: Int,
        objectIndex: Int,
        fontData: ByteArray,
        sampleText: String,
    ): Float
    private external fun nativeReplaceTextWithFallback(
        handle: Long,
        page: Int,
        objectIndex: Int,
        text: String,
        fontData: ByteArray,
    ): Boolean
    private external fun nativeSaveCopyWithOptions(
        handle: Long,
        incremental: Boolean,
        removeSecurity: Boolean,
    ): ByteArray?
    private external fun nativeDocumentSecurity(handle: Long): IntArray?

    private external fun nativeCreateDocument(): Long
    private external fun nativeAddPage(
        handle: Long,
        pageIndex: Int,
        width: Float,
        height: Float,
    ): Boolean
    private external fun nativeDeletePage(handle: Long, pageIndex: Int): Boolean
    private external fun nativeMovePage(
        handle: Long,
        fromIndex: Int,
        toIndex: Int,
    ): Boolean
    private external fun nativeRotatePage(
        handle: Long,
        pageIndex: Int,
        rotation: Int,
    ): Boolean
    private external fun nativePageGeometry(
        handle: Long,
        page: Int,
    ): FloatArray?
    private external fun nativeImportPages(
        destHandle: Long,
        srcHandle: Long,
        pageIndices: IntArray,
        insertIndex: Int,
    ): Boolean
    private external fun nativeAddTextObject(
        handle: Long,
        page: Int,
        text: String,
        fontName: String?,
        x: Float,
        y: Float,
        fontSize: Float,
        r: Int,
        g: Int,
        b: Int,
        a: Int,
    ): Boolean
    private external fun nativeAddRectObject(
        handle: Long,
        page: Int,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
        r: Int,
        g: Int,
        b: Int,
        a: Int,
        strokeWidth: Float,
    ): Boolean
    private external fun nativeAddJpegImageObject(
        handle: Long,
        page: Int,
        jpegBytes: ByteArray,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
    ): Boolean
    private external fun nativeRemoveObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
    ): Boolean
    private external fun nativeListImages(
        handle: Long,
        page: Int,
    ): Array<Any?>?
    private external fun nativeListShapes(
        handle: Long,
        page: Int,
    ): Array<Any?>?
    private external fun nativeUpdateShapeStyle(
        handle: Long,
        page: Int,
        objectIndex: Int,
        fillArgb: Int,
        strokeArgb: Int,
        strokeWidth: Float,
    ): Boolean
    private external fun nativeAddVectorShape(
        handle: Long,
        page: Int,
        kind: Int,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
        fillArgb: Int,
        strokeArgb: Int,
        strokeWidth: Float,
    ): Int
    private external fun nativeTranslateObject(
        handle: Long,
        page: Int,
        objectIndex: Int,
        dx: Float,
        dy: Float,
    ): Boolean
    private external fun nativeListAnnotations(
        handle: Long,
        page: Int,
    ): Array<Any?>?
    private external fun nativeAddAnnotation(
        handle: Long,
        page: Int,
        subtype: Int,
        x: Float,
        y: Float,
        width: Float,
        height: Float,
        r: Int,
        g: Int,
        b: Int,
        a: Int,
        contents: String?,
    ): Boolean
    private external fun nativeAddInkAnnotation(
        handle: Long,
        page: Int,
        points: FloatArray,
        r: Int,
        g: Int,
        b: Int,
        a: Int,
        strokeWidth: Float,
    ): Boolean
    private external fun nativeRemoveAnnotation(
        handle: Long,
        page: Int,
        annotationIndex: Int,
    ): Boolean
    private external fun nativeListFormFields(
        handle: Long,
        page: Int,
    ): Array<Any?>?
    private external fun nativeSetFormFieldValue(
        handle: Long,
        page: Int,
        annotIndex: Int,
        value: String,
    ): Boolean
}
