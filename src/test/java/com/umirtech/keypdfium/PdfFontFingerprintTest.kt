package com.umirtech.keypdfium

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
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
        glyphCount = 1234,
        aggregate = "feedbeef",
    )

    private fun pack() = PdfFontFingerprintPack(
        entries = listOf(sample("Alpha Sans", 0x5555555555555555L), sample("Beta Serif", 0x0F0F0F0F0F0F0F0FL)),
        header = PdfFontPackHeader(
            id = "test-pack",
            displayName = "Test Pack",
            publisher = "KeyPDF Tests",
            generatedAtEpochSec = 1_700_000_000L,
            keyId = "test-key",
        ),
    )

    @Test
    fun packRoundTripsAndMatchesClosestFingerprint() {
        val toBytes = pack().toBytes()
        val decoded = PdfFontFingerprintPack.fromBytes(toBytes)!!
        assertEquals(2, decoded.entries.size)
        assertEquals("test-pack", decoded.header.id)
        assertEquals("Test Pack", decoded.header.displayName)
        assertEquals("KeyPDF Tests", decoded.header.publisher)
        assertEquals(1_700_000_000L, decoded.header.generatedAtEpochSec)
        assertEquals(1234, decoded.entries[0].glyphCount)
        assertEquals("feedbeef", decoded.entries[0].aggregate)
        val matches = decoded.matches(mapOf(0x41 to 0x5555555555555555L, 0x42 to 0x5454545454545454L))
        assertTrue(matches.isNotEmpty())
        assertEquals("Alpha Sans", matches.first().fingerprint.familyName)
        assertEquals(2, matches.first().sharedGlyphs)
        assertTrue(matches.first().score > 0.9f)
    }

    @Test
    fun signedPackVerifiesAndTamperingIsDetected() {
        val (privateKey, publicKey) = PdfFontPackCrypto.generateKeyPair()
        val keyId = PdfFontPackCrypto.keyIdFor(publicKey)
        val signed = pack().signedBytes(privateKey, keyId)
        val trusted = mapOf(keyId to publicKey)

        val verified = PdfFontFingerprintPack.verify(signed, trusted)
        assertEquals(PdfFontPackStatus.VERIFIED, verified.status)
        assertEquals("test-pack", verified.pack?.header?.id)
        assertTrue(verified.pack!!.header.signed)
        assertNotNull(PdfFontFingerprintPack.fromBytes(signed))

        val tampered = signed.copyOf()
        tampered[signed.size - 70] = (tampered[signed.size - 70].toInt() xor 0x01).toByte()
        assertEquals(
            PdfFontPackStatus.INVALID_SIGNATURE,
            PdfFontFingerprintPack.verify(tampered, trusted).status,
        )

        val unknown = PdfFontFingerprintPack.verify(
            signed,
            mapOf("another-key" to publicKey),
        )
        assertEquals(PdfFontPackStatus.UNKNOWN_KEY, unknown.status)

        val unsigned = pack().toBytes()
        assertEquals(PdfFontPackStatus.UNSIGNED, PdfFontFingerprintPack.verify(unsigned, trusted).status)

        val corrupt = signed.copyOf(signed.size - 1)
        assertEquals(PdfFontPackStatus.MALFORMED, PdfFontFingerprintPack.verify(corrupt, trusted).status)
        assertNull(PdfFontFingerprintPack.verify(ByteArray(0), trusted).pack)
    }

    @Test
    fun malformedPackReturnsNull() {
        assertTrue(PdfFontFingerprintPack.fromBytes(ByteArray(0)) == null)
        assertTrue(PdfFontFingerprintPack.fromBytes("not a pack".toByteArray()) == null)
        val legacy = pack().toBytes().copyOf()
        legacy[3] = '1'.code.toByte()
        assertNull(PdfFontFingerprintPack.fromBytes(legacy))
    }

    @Test
    fun sharedDigitsOnlyDoNotOutrankFullScriptCoverage() {
        val digitAnchors = (0x30..0x39).associateWith { 0x5555555555555555L }
        val indicAnchors = (0x900..0x909).associateWith { 0x6666666666666666L }
        val digitsOnly = sample("Digits Only", 0L).copy(anchors = digitAnchors)
        val fullScript = sample("Full Script", 0L).copy(anchors = digitAnchors + indicAnchors)
        val pack = PdfFontFingerprintPack(listOf(digitsOnly, fullScript))
        val query = digitAnchors + indicAnchors.mapValues { 0x6666666666666666L xor 0x0101010101010101L }
        val matches = pack.matches(query)
        assertEquals("Full Script", matches.first().fingerprint.familyName)
        assertEquals(20, matches.first().sharedGlyphs)
        assertTrue(matches.first().score > 0.7f)
        assertTrue(matches[1].score < matches.first().score * 0.8f)
    }

    @Test
    fun keyIdIsStableAndDerivedFromPublicKey() {
        val (privateKey, publicKey) = PdfFontPackCrypto.generateKeyPair()
        assertEquals(32, privateKey.size)
        assertEquals(32, publicKey.size)
        assertEquals(PdfFontPackCrypto.keyIdFor(publicKey), PdfFontPackCrypto.keyIdFor(publicKey))
        assertFalse(PdfFontPackCrypto.keyIdFor(publicKey) == PdfFontPackCrypto.keyIdFor(privateKey))
        val payload = "pack-payload".toByteArray()
        val sig = PdfFontPackCrypto.sign(payload, privateKey)
        assertEquals(64, sig.size)
        assertTrue(PdfFontPackCrypto.verify(payload, sig, publicKey))
        assertFalse(PdfFontPackCrypto.verify("other".toByteArray(), sig, publicKey))
    }
}
