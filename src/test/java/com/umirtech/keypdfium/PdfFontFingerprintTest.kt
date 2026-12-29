package com.umirtech.keypdfium

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PdfFontFingerprintTest {
    private fun sample(name: String, maskSeed: Long) = PdfFontFingerprint(
        familyName = name,
        styleName = "Regular",
        postScriptName = name.replace(" ", "") + "-Regular",
        weight = 400,
        italicAngle = 0,
        flags = 32,
        ascentPer1000 = 900f,
        descentPer1000 = -220f,
        embeddingAllowed = true,
        licenseName = "OFL-1.1",
        licenseUrl = "https://openfontlicense.org",
        downloadUrl = "https://example.invalid/font.ttf",
        sha256 = "abc",
        anchors = mapOf(0x41 to maskSeed, 0x42 to (maskSeed xor 0x0101010101010101L)),
    )

    @Test
    fun packRoundTripsAndMatchesClosestFingerprint() {
        val a = sample("Alpha Sans", 0x5555555555555555L)
        val b = sample("Beta Serif", 0x0F0F0F0F0F0F0F0FL)
        val pack = PdfFontFingerprintPack(listOf(a, b))
        val decoded = PdfFontFingerprintPack.fromBytes(pack.toBytes())!!
        assertEquals(2, decoded.entries.size)
        val matches = decoded.matches(mapOf(0x41 to 0x5555555555555555L, 0x42 to 0x5454545454545454L))
        assertTrue(matches.isNotEmpty())
        assertEquals("Alpha Sans", matches.first().fingerprint.familyName)
        assertEquals(2, matches.first().sharedGlyphs)
        assertTrue(matches.first().score > 0.9f)
    }

    @Test
    fun malformedPackReturnsNull() {
        assertTrue(PdfFontFingerprintPack.fromBytes(ByteArray(0)) == null)
        assertTrue(PdfFontFingerprintPack.fromBytes("not a pack".toByteArray()) == null)
    }
}
