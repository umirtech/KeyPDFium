package com.umirtech.keypdfium

import java.math.BigInteger
import java.security.KeyPair
import java.security.KeyPairGenerator
import java.security.Security
import java.security.Signature
import java.security.cert.X509Certificate
import java.util.Date
import org.bouncycastle.asn1.x500.X500Name
import org.bouncycastle.asn1.x509.BasicConstraints
import org.bouncycastle.asn1.x509.Extension
import org.bouncycastle.asn1.x509.KeyUsage
import org.bouncycastle.cert.jcajce.JcaCertStore
import org.bouncycastle.cert.jcajce.JcaX509CertificateConverter
import org.bouncycastle.cert.jcajce.JcaX509v3CertificateBuilder
import org.bouncycastle.cms.CMSProcessableByteArray
import org.bouncycastle.cms.CMSSignedDataGenerator
import org.bouncycastle.cms.jcajce.JcaSignerInfoGeneratorBuilder
import org.bouncycastle.jce.provider.BouncyCastleProvider
import org.bouncycastle.operator.jcajce.JcaContentSignerBuilder
import org.bouncycastle.operator.jcajce.JcaDigestCalculatorProviderBuilder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PdfSignatureVerifierTest {
    private val provider = BouncyCastleProvider().also { Security.addProvider(it) }

    private fun indexOfBytes(haystack: ByteArray, needle: ByteArray, from: Int = 0): Int {
        if (needle.isEmpty()) return from
        outer@ for (i in from..haystack.size - needle.size) {
            for (j in needle.indices) {
                if (haystack[i + j] != needle[j]) continue@outer
            }
            return i
        }
        return -1
    }

    private fun keyPair(): KeyPair =
        KeyPairGenerator.getInstance("RSA").apply { initialize(2048) }.generateKeyPair()

    private fun cert(
        subject: String,
        issuer: String,
        publicKey: java.security.PublicKey,
        issuerKey: java.security.PrivateKey,
        isCa: Boolean,
    ): X509Certificate {
        val now = System.currentTimeMillis()
        val builder = JcaX509v3CertificateBuilder(
            X500Name(issuer),
            BigInteger.valueOf(now + (if (isCa) 1 else 2)),
            Date(now - 3_600_000),
            Date(now + 86_400_000),
            X500Name(subject),
            publicKey,
        )
        builder.addExtension(Extension.basicConstraints, true, BasicConstraints(isCa))
        builder.addExtension(
            Extension.keyUsage,
            true,
            if (isCa) KeyUsage(KeyUsage.keyCertSign or KeyUsage.cRLSign)
            else KeyUsage(KeyUsage.digitalSignature),
        )
        val signer = JcaContentSignerBuilder("SHA256withRSA")
            .setProvider(provider)
            .build(issuerKey)
        return JcaX509CertificateConverter()
            .setProvider(provider)
            .getCertificate(builder.build(signer))
    }

    private fun makeCms(
        content: ByteArray,
        signerKey: java.security.PrivateKey,
        signerCert: X509Certificate,
    ): ByteArray {
        val digestProvider = JcaDigestCalculatorProviderBuilder()
            .setProvider(provider)
            .build()
        val generator = CMSSignedDataGenerator()
        generator.addSignerInfoGenerator(
            JcaSignerInfoGeneratorBuilder(digestProvider).build(
                JcaContentSignerBuilder("SHA256withRSA")
                    .setProvider(provider)
                    .build(signerKey),
                signerCert,
            )
        )
        generator.addCertificates(JcaCertStore(listOf(signerCert)))
        return generator.generate(CMSProcessableByteArray(content), false).encoded
    }

    private data class SignedFixture(
        val pdf: ByteArray,
        val signature: PdfSignatureInfo,
        val caCert: X509Certificate,
        val otherRoot: X509Certificate,
        val signedContent: ByteArray,
    )

    private fun signedFixture(): SignedFixture {
        val caKeys = keyPair()
        val caCert = cert(
            "CN=KeyPDF Test CA", "CN=KeyPDF Test CA",
            caKeys.public, caKeys.private, isCa = true,
        )
        val otherRoot = cert(
            "CN=Other CA", "CN=Other CA",
            caKeys.public, caKeys.private, isCa = true,
        )
        val signerKeys = keyPair()
        val signerCert = cert(
            "CN=KeyPDF Test Signer", "CN=KeyPDF Test CA",
            signerKeys.public, caKeys.private, isCa = false,
        )

        val prefix = "%PDF-1.7\n/ByteRange [0 0 0 0]\n/Contents ".toByteArray()
        val suffix = "\n%%EOF\n".toByteArray()
        val signedContent = prefix + suffix
        val cms = makeCms(signedContent, signerKeys.private, signerCert)
        val hex = cms.joinToString("") { "%02x".format(it) } + "0000"
        val hexBytes = hex.toByteArray()
        val range1Len = prefix.size
        val range2Start = range1Len + 1 + hexBytes.size + 1
        val pdf = prefix + "<".toByteArray() + hexBytes + ">".toByteArray() + suffix
        val range2Len = pdf.size - range2Start
        val info = PdfSignatureInfo(
            contents = cms + byteArrayOf(0, 0),
            byteRange = intArrayOf(0, range1Len, range2Start, range2Len),
            subFilter = "adbe.pkcs7.detached",
            reason = "Test",
            time = "D:20261229000000Z",
            docMdpPermission = 0,
        )
        return SignedFixture(pdf, info, caCert, otherRoot, signedContent)
    }

    private fun derOctetString(payload: ByteArray): ByteArray {
        val len = payload.size
        val header = when {
            len < 0x80 -> byteArrayOf(0x04, len.toByte())
            len < 0x100 -> byteArrayOf(0x04, 0x81.toByte(), len.toByte())
            len < 0x10000 -> byteArrayOf(
                0x04, 0x82.toByte(), (len shr 8).toByte(), (len and 0xFF).toByte()
            )
            else -> byteArrayOf(
                0x04, 0x83.toByte(), (len shr 16).toByte(),
                (len shr 8).toByte(), (len and 0xFF).toByte()
            )
        }
        return header + payload
    }

    private fun pkcs1Fixture(octetWrapped: Boolean): SignedFixture {
        val caKeys = keyPair()
        val caCert = cert(
            "CN=KeyPDF Test CA", "CN=KeyPDF Test CA",
            caKeys.public, caKeys.private, isCa = true,
        )
        val otherRoot = cert(
            "CN=Other CA", "CN=Other CA",
            caKeys.public, caKeys.private, isCa = true,
        )
        val signerKeys = keyPair()
        val signerCert = cert(
            "CN=KeyPDF PKCS1 Signer", "CN=KeyPDF Test CA",
            signerKeys.public, caKeys.private, isCa = false,
        )
        val prefix = "%PDF-1.7\n/ByteRange [0 0 0 0]\n/Contents ".toByteArray()
        val suffix = "\n%%EOF\n".toByteArray()
        val signedContent = prefix + suffix
        val rawSig = Signature.getInstance("SHA1withRSA").run {
            initSign(signerKeys.private)
            update(signedContent)
            sign()
        }
        val contents = if (octetWrapped) derOctetString(rawSig) else rawSig
        val padded = contents + ByteArray(16)
        val hex = padded.joinToString("") { "%02x".format(it) } + "0000"
        val hexBytes = hex.toByteArray()
        val range1Len = prefix.size
        val range2Start = range1Len + 1 + hexBytes.size + 1
        val pdf = prefix + "<".toByteArray() + hexBytes + ">".toByteArray() + suffix
        val info = PdfSignatureInfo(
            contents = padded,
            byteRange = intArrayOf(0, range1Len, range2Start, pdf.size - range2Start),
            subFilter = "adbe.x509.rsa_sha1",
            reason = "PKCS1 test",
            time = "D:20261229000000Z",
            docMdpPermission = 0,
            certificates = listOf(signerCert.encoded),
        )
        return SignedFixture(pdf, info, caCert, otherRoot, signedContent)
    }

    @Test
    fun validPkcs1SignatureVerifiesWithCertAndZeroPadding() {
        val fixture = pkcs1Fixture(octetWrapped = false)
        val result = PdfSignatureVerifier.verify(
            fixture.pdf, fixture.signature, listOf(fixture.caCert)
        )
        assertTrue(result.error, result.cryptoValid)
        assertEquals(true, result.trusted)
        assertTrue(result.byteRangeValid)
        assertTrue(result.coversEntireFile)
        assertTrue(result.endsAtRevisionBoundary)
        assertTrue(result.signerSubject!!.contains("KeyPDF PKCS1 Signer"))

        val untrustedRoot = PdfSignatureVerifier.verify(
            fixture.pdf, fixture.signature, listOf(fixture.otherRoot)
        )
        assertTrue(untrustedRoot.cryptoValid)
        assertEquals(false, untrustedRoot.trusted)

        val tampered = fixture.pdf.copyOf()
        tampered[0] = 'X'.code.toByte()
        assertFalse(PdfSignatureVerifier.verify(tampered, fixture.signature).cryptoValid)
    }

    @Test
    fun octetStringWrappedPkcs1SignatureVerifies() {
        val fixture = pkcs1Fixture(octetWrapped = true)
        val result = PdfSignatureVerifier.verify(
            fixture.pdf, fixture.signature, listOf(fixture.caCert)
        )
        assertTrue(result.error, result.cryptoValid)
        assertEquals(true, result.trusted)
    }

    @Test
    fun validStrictByteRangeWithHexGapIsAccepted() {
        val pdf = "%PDF-1.7\n".toByteArray() +
            "/Contents <00112233>\n".toByteArray() +
            "%%EOF\n".toByteArray()
        val gapStart = indexOfBytes(pdf, "<".toByteArray())
        val gapEnd = indexOfBytes(pdf, ">".toByteArray(), gapStart) + 1
        val range = intArrayOf(0, gapStart, gapEnd, pdf.size - gapEnd)
        val check = PdfSignatureVerifier.checkByteRange(pdf, range)
        assertTrue(check.valid)
        assertTrue(check.coversEntireFile)
        assertFalse(check.hasTrailingChanges)
        assertEquals(gapStart + (pdf.size - gapEnd), check.signedBytes.size)
    }

    @Test
    fun malformedByteRangeIsRejected() {
        val pdf = "%PDF-1.7\n".toByteArray()
        assertFalse(PdfSignatureVerifier.checkByteRange(pdf, intArrayOf(0, 4, 20)).valid)
        assertFalse(PdfSignatureVerifier.checkByteRange(pdf, intArrayOf(1, 4, 20, 8)).valid)
        assertFalse(PdfSignatureVerifier.checkByteRange(pdf, intArrayOf(0, 4, 99, 8)).valid)
        assertFalse(PdfSignatureVerifier.checkByteRange(pdf, intArrayOf(0, -1, 20, 8)).valid)
    }

    @Test
    fun trailingBytesAfterSignedRangeAreFlagged() {
        val pdfWithExtra = "%PDF-1.7\n".toByteArray() +
            "/Contents <00112233>\n".toByteArray()
        val gapStart = indexOfBytes(pdfWithExtra, "<".toByteArray())
        val gapEnd = indexOfBytes(pdfWithExtra, ">".toByteArray(), gapStart) + 1
        val extra = pdfWithExtra + "trailing".toByteArray()
        val range = intArrayOf(0, gapStart, gapEnd, extra.size - gapEnd)
        val check = PdfSignatureVerifier.checkByteRange(extra, range)
        // The extra bytes are inside the signed range, so this is normal coverage.
        assertTrue(check.valid)
        assertTrue(check.coversEntireFile)

        val signedRange = intArrayOf(0, gapStart, gapEnd, pdfWithExtra.size - gapEnd)
        val trailingCheck = PdfSignatureVerifier.checkByteRange(extra, signedRange)
        assertTrue(trailingCheck.valid)
        assertFalse(trailingCheck.coversEntireFile)
        assertTrue(trailingCheck.hasTrailingChanges)
    }

    @Test
    fun gapThatIsNotSignatureContentsIsRejected() {
        val pdf = "%PDF-1.7\n".toByteArray() +
            "/Contents <00112233>\n%%EOF\n".toByteArray()
        val bad = intArrayOf(0, 4, 12, pdf.size - 12)
        assertFalse(PdfSignatureVerifier.checkByteRange(pdf, bad).valid)
    }

    @Test
    fun validCmsSignatureVerifiesWithAndWithoutRoots() {
        val fixture = signedFixture()
        val untrusted = PdfSignatureVerifier.verify(fixture.pdf, fixture.signature)
        assertTrue(untrusted.error, untrusted.cryptoValid)
        assertTrue(untrusted.byteRangeValid)
        assertTrue(untrusted.coversEntireFile)
        assertFalse(untrusted.hasTrailingChanges)
        assertTrue(untrusted.endsAtRevisionBoundary)
        assertNull(untrusted.trusted)
        assertTrue(untrusted.signerSubject!!.contains("KeyPDF Test Signer"))
        assertTrue(untrusted.signerIssuer!!.contains("KeyPDF Test CA"))

        val trusted = PdfSignatureVerifier.verify(
            fixture.pdf,
            fixture.signature,
            listOf(fixture.caCert),
        )
        assertTrue(trusted.error, trusted.cryptoValid)
        assertEquals(true, trusted.trusted)

        val untrustedRoot = PdfSignatureVerifier.verify(
            fixture.pdf,
            fixture.signature,
            listOf(fixture.otherRoot),
        )
        assertTrue(untrustedRoot.cryptoValid)
        assertEquals(false, untrustedRoot.trusted)
    }

    @Test
    fun tamperedSignedBytesFailCryptographicVerification() {
        val fixture = signedFixture()
        val tampered = fixture.pdf.copyOf()
        tampered[0] = 'X'.code.toByte()
        val result = PdfSignatureVerifier.verify(tampered, fixture.signature)
        assertFalse(result.cryptoValid)
        assertNull(result.signerSubject)
    }

    @Test
    fun trailingUnsignedChangesAreReportedButDoNotInvalidateCrypto() {
        val fixture = signedFixture()
        val extended = fixture.pdf + "incremental-update".toByteArray()
        val result = PdfSignatureVerifier.verify(extended, fixture.signature)
        assertTrue(result.error, result.cryptoValid)
        assertFalse(result.coversEntireFile)
        assertTrue(result.hasTrailingChanges)
        assertTrue(result.endsAtRevisionBoundary)
    }

    @Test
    fun emptySignatureContentsAreRejected() {
        val fixture = signedFixture()
        val empty = fixture.signature.copy(contents = byteArrayOf(0, 0, 0))
        val result = PdfSignatureVerifier.verify(fixture.pdf, empty)
        assertFalse(result.cryptoValid)
        assertTrue(result.byteRangeValid)
    }
}
