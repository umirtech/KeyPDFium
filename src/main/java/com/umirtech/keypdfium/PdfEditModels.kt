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
