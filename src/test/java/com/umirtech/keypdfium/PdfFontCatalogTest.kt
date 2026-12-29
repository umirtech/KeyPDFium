package com.umirtech.keypdfium

import java.io.File
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test

class PdfFontCatalogTest {
    @Test
    fun codepointsHandleSurrogatePairs() {
        val cps = PdfFontMatcher.codepoints("AΩ😀B")
        assertTrue(cps == listOf(0x41, 0x3A9, 0x1F600, 0x42))
        assertTrue(PdfFontMatcher.stringOf(0x1F600) == "😀")
    }

    @Test
    fun parsesSystemFontAndRanksByNameAndMetrics() {
        val file = File("/system/fonts/Roboto-Regular.ttf")
        assumeTrue(file.isFile)
        val candidate = PdfSystemFontCatalog.parseFile(file)
        assertTrue(candidate != null)
        candidate!!
        assertTrue(candidate.embeddingAllowed)
        assertTrue(candidate.coversAll(PdfFontMatcher.codepoints("Привет Ω")))
        assertTrue(candidate.familyName.contains("Roboto", ignoreCase = true))

        val source = PdfTextObject(
            objectIndex = 0,
            text = "Привет",
            x = 0f, yBottom = 0f, width = 0f, height = 0f, fontSize = 12f,
            fontName = "ABCDEF+Roboto-Regular",
            fontEmbedded = true,
            fontFamily = "Roboto",
            fontFlags = 32,
            fontWeight = 400,
            fontItalicAngle = 0,
            fontAscent = 928f,
            fontDescent = -244f,
        )
        val serifBold = PdfFontCandidate(
            path = null,
            displayName = "Times Bold",
            familyName = "Times New Roman",
            styleName = "Bold",
            postScriptName = "TimesNewRomanPS-BoldMT",
            weight = 700,
            italicAngle = 0,
            flags = 2 or 32,
            fixedPitch = false,
            serif = true,
            ascentPer1000 = 891f,
            descentPer1000 = -216f,
            embeddingAllowed = true,
            coverage = candidate.coverage,
        )
        val ranked = PdfFontMatcher.rank(
            source,
            PdfFontMatcher.codepoints("Привет"),
            listOf(serifBold, candidate),
        )
        assertTrue(ranked.isNotEmpty())
        assertTrue(ranked.first().candidate.familyName.contains("Roboto"))
        assertTrue(ranked.first().score > ranked.last().score)
        assertFalse(PdfFontMatcher.normalizeName("ABCDEF+Roboto-Regular").contains("abcdef"))
    }
}
