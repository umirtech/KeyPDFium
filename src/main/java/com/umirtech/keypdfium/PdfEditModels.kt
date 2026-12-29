package com.umirtech.keypdfium

/**
 * One editable text page object on a PDF page.
 *
 * Coordinates are PDF user-space points with a bottom-left origin:
 * [x] is the left edge, [yBottom] the bottom edge, [width]/[height] the object
 * bounds, and [fontSize] the text object's font size in points.
 */
data class PdfTextObject(
    val objectIndex: Int,
    val text: String,
    val x: Float,
    val yBottom: Float,
    val width: Float,
    val height: Float,
    val fontSize: Float,
    val fontName: String = "",
    val fontEmbedded: Boolean = false,
    val fontFamily: String = "",
    val fontFlags: Int = -1,
    val fontWeight: Int = -1,
    val fontItalicAngle: Int = 0,
    val fontAscent: Float = 0f,
    val fontDescent: Float = 0f,
)

/** Annotation rectangle in PDF user-space points with bottom-left origin. */
data class PdfAnnotationInfo(
    val subtype: Int,
    val x: Float,
    val yBottom: Float,
    val width: Float,
    val height: Float,
    val contents: String,
)

/** Image XObject on a page. */
data class PdfImageObject(
    val objectIndex: Int,
    val x: Float,
    val yBottom: Float,
    val width: Float,
    val height: Float,
)

/** Editable vector path object on a page. Colors are packed ARGB (non-null when painted). */
data class PdfShapeObject(
    val objectIndex: Int,
    val x: Float,
    val yBottom: Float,
    val width: Float,
    val height: Float,
    val fillColor: Int?,
    val strokeColor: Int?,
    val strokeWidth: Float,
    val isLine: Boolean = false,
) {
    val hasFill: Boolean get() = fillColor != null
    val hasStroke: Boolean get() = strokeColor != null
}

/** Security metadata from PDFium after opening a document. */
data class PdfDocumentSecurity(
    val encrypted: Boolean,
    /** PDFium security handler revision, or -1 when not encrypted. */
    val revision: Int,
    /** Effective permissions (full when owner-unlocked or unencrypted). */
    val permissions: Int,
    /** User permissions, even when the owner password unlocked the document. */
    val userPermissions: Int,
    /** True when an encrypted document was opened with the owner password. */
    val ownerUnlocked: Boolean,
    /**
     * True when the effective permissions allow modifying content, annotations,
     * form fields, and assembling pages. Filling fields only is not enough for
     * the general editor.
     */
    val canModify: Boolean,
) {
    companion object {
        /** Modify contents, annotations, fill forms, assemble document. */
        const val EDIT_PERMISSION_MASK = 0x8 or 0x20 or 0x100 or 0x400
        const val PERMISSION_FULL = 0xFFFFFFFC.toInt()
    }
}

/**
 * Page box and rotation for mapping between display-normalized coordinates
 * (top-left origin) and PDF user-space points (bottom-left origin).
 */
data class PdfPageGeometry(
    /** 0, 1, 2, 3 for 0/90/180/270 degrees clockwise. */
    val rotation: Int,
    val left: Float,
    val bottom: Float,
    val right: Float,
    val top: Float,
    /** Display width/height in points after rotation. */
    val displayWidth: Float,
    val displayHeight: Float,
)

/** Interactive form field on a page. [annotIndex] is its page annotation index. */
data class PdfFormField(
    val annotIndex: Int,
    val name: String,
    val type: Int,
    val value: String,
    val flags: Int,
)

/** PDFium form field type values (public/fpdf_formfill.h). */
object PdfFormFieldType {
    const val UNKNOWN = 0
    const val PUSHBUTTON = 1
    const val CHECKBOX = 2
    const val RADIOBUTTON = 3
    const val COMBOBOX = 4
    const val LISTBOX = 5
    const val TEXTFIELD = 6
    const val SIGNATURE = 7
}

/** PDFium annotation subtype values (public/fpdf_annot.h). */
object PdfAnnotationSubtype {
    const val TEXT = 1
    const val LINK = 2
    const val FREETEXT = 3
    const val LINE = 4
    const val SQUARE = 5
    const val CIRCLE = 6
    const val HIGHLIGHT = 9
    const val UNDERLINE = 10
    const val SQUIGGLY = 11
    const val STRIKEOUT = 12
    const val STAMP = 13
    const val INK = 15
    const val REDACT = 28
}
