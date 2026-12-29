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
