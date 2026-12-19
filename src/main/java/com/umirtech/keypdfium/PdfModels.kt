package com.umirtech.keypdfium

/**
 * Selectable word box in PDF points with top-left origin. [baseline] is the
 * bottom of the font line box (baseline + descent) and [height] spans the
 * line box, so the highlight rect is [baseline - height, baseline].
 */
data class PdfWord(
    val text: String,
    val line: Int,
    val x: Float,
    val baseline: Float,
    val width: Float,
    val height: Float
)

/** Link annotation rect in PDF points with bottom-left origin. */
data class PdfLink(
    val x: Float,
    val yBottom: Float,
    val width: Float,
    val height: Float,
    val uri: String?,
    /** 0-based page index for internal go-to actions. */
    val destPage: Int?
)
