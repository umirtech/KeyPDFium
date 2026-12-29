package com.umirtech.keypdfium

import java.io.ByteArrayInputStream
import java.security.Security
import java.security.Signature
import java.security.cert.CertPathBuilder
import java.security.cert.CertStore
import java.security.cert.CertificateFactory
import java.security.cert.CollectionCertStoreParameters
import java.security.cert.PKIXBuilderParameters
import java.security.cert.TrustAnchor
import java.security.cert.X509CertSelector
import java.security.cert.X509Certificate
import java.security.interfaces.RSAPublicKey
import org.bouncycastle.asn1.ASN1Primitive
import org.bouncycastle.cert.X509CertificateHolder
import org.bouncycastle.cert.jcajce.JcaX509CertificateConverter
import org.bouncycastle.cms.CMSProcessableByteArray
import org.bouncycastle.cms.CMSSignedData
import org.bouncycastle.jce.provider.BouncyCastleProvider
import org.bouncycastle.cms.jcajce.JcaSimpleSignerInfoVerifierBuilder
import org.bouncycastle.util.Selector

/** Result of validating one PDF signature. */
data class PdfSignatureVerificationResult(
    val cryptoValid: Boolean,
    /** null when no trust roots were provided, so trust could not be decided. */
    val trusted: Boolean?,
    val byteRangeValid: Boolean,
    val coversEntireFile: Boolean,
    val hasTrailingChanges: Boolean,
    val endsAtRevisionBoundary: Boolean,
    val signerSubject: String?,
    val signerIssuer: String?,
    val error: String? = null,
)

internal data class ByteRangeCheck(
    val valid: Boolean,
    val signedBytes: ByteArray,
    val coversEntireFile: Boolean,
    val hasTrailingChanges: Boolean,
    val endsAtRevisionBoundary: Boolean = false,
    val error: String? = null,
)

/**
 * Cryptographic PDF signature verifier.
 *
 * Verifies detached CMS/PKCS#7 signatures over strict ByteRange spans. It
 * reports cryptographic validity separately from document coverage and trust.
 */
object PdfSignatureVerifier {
    private val provider = BouncyCastleProvider().also { Security.addProvider(it) }

    private val allHolders = object : Selector<X509CertificateHolder> {
        override fun match(holder: X509CertificateHolder): Boolean = true
        override fun clone(): Any = this
    }

    private fun isPdfWhitespace(b: Byte): Boolean {
        val v = b.toInt() and 0xFF
        return v == 0 || v == 9 || v == 10 || v == 12 || v == 13 || v == 32
    }

    internal fun checkByteRange(pdf: ByteArray, byteRange: IntArray): ByteRangeCheck {
        if (byteRange.size != 4) {
            return ByteRangeCheck(false, ByteArray(0), false, false, false, "ByteRange must have 4 entries")
        }
        val start = byteRange[0].toLong()
        val range1Len = byteRange[1].toLong()
        val range2Start = byteRange[2].toLong()
        val range2Len = byteRange[3].toLong()
        if (start != 0L || range1Len < 0L || range2Start <= range1Len ||
            range2Len < 0L) {
            return ByteRangeCheck(false, ByteArray(0), false, false, false, "Malformed ByteRange")
        }
        val endLong = range2Start + range2Len
        if (endLong > pdf.size.toLong() || range2Start > pdf.size.toLong()) {
            return ByteRangeCheck(false, ByteArray(0), false, false, false, "ByteRange exceeds file")
        }
        val end = endLong.toInt()
        val gapStart = range1Len.toInt()
        val gapEnd = range2Start.toInt()
        if (!isSignatureGap(pdf, gapStart, gapEnd)) {
            return ByteRangeCheck(false, ByteArray(0), false, false, false, "ByteRange gap is not signature contents")
        }
        val signed = ByteArray(range1Len.toInt() + range2Len.toInt())
        System.arraycopy(pdf, 0, signed, 0, range1Len.toInt())
        System.arraycopy(pdf, range2Start.toInt(), signed, range1Len.toInt(), range2Len.toInt())
        val trailing = end < pdf.size && pdf.copyOfRange(end, pdf.size).any { !isPdfWhitespace(it) }
        return ByteRangeCheck(
            valid = true,
            signedBytes = signed,
            coversEntireFile = end == pdf.size,
            hasTrailingChanges = trailing,
            endsAtRevisionBoundary = endsAtRevisionBoundary(pdf, end),
        )
    }

    private fun endsAtRevisionBoundary(pdf: ByteArray, end: Int): Boolean {
        var e = end.coerceAtMost(pdf.size)
        while (e > 0 && isPdfWhitespace(pdf[e - 1])) e--
        if (e < 5) return false
        val marker = "%%EOF".toByteArray(Charsets.US_ASCII)
        for (i in marker.indices) {
            if (pdf[e - marker.size + i] != marker[i]) return false
        }
        return true
    }

    private fun isSignatureGap(pdf: ByteArray, start: Int, end: Int): Boolean {
        if (start < 0 || end <= start || end > pdf.size) return false
        var s = start
        var e = end
        while (s < e && isPdfWhitespace(pdf[s])) s++
        while (e > s && isPdfWhitespace(pdf[e - 1])) e--
        if (s >= e) return false
        if (pdf[s] == '<'.code.toByte() && pdf[e - 1] == '>'.code.toByte()) {
            s++
            e--
        }
        if (s >= e) return false
        for (i in s until e) {
            val c = pdf[i].toInt().toChar()
            if (!isPdfWhitespace(pdf[i]) && c !in '0'..'9' && c !in 'a'..'f' && c !in 'A'..'F') {
                return false
            }
        }
        return true
    }

    fun verify(
        pdfBytes: ByteArray,
        signature: PdfSignatureInfo,
        trustRoots: Collection<X509Certificate> = emptyList(),
    ): PdfSignatureVerificationResult {
        val range = checkByteRange(pdfBytes, signature.byteRange)
        if (!range.valid) {
            return PdfSignatureVerificationResult(
                cryptoValid = false,
                trusted = null,
                byteRangeValid = false,
                coversEntireFile = false,
                hasTrailingChanges = false,
                endsAtRevisionBoundary = false,
                signerSubject = null,
                signerIssuer = null,
                error = range.error,
            )
        }
        if (signature.contents.all { it == 0.toByte() }) {
            return PdfSignatureVerificationResult(
                cryptoValid = false,
                trusted = null,
                byteRangeValid = true,
                coversEntireFile = range.coversEntireFile,
                hasTrailingChanges = range.hasTrailingChanges,
                endsAtRevisionBoundary = range.endsAtRevisionBoundary,
                signerSubject = null,
                signerIssuer = null,
                error = "Empty signature contents",
            )
        }
        if (signature.subFilter.startsWith("adbe.x509.", ignoreCase = true)) {
            return verifyPkcs1(range, signature, trustRoots)
        }
        val contents = extractCms(signature.contents)
        if (contents.isEmpty()) {
            return failure(range, "Empty signature contents")
        }
        return try {
            val cms = CMSSignedData(CMSProcessableByteArray(range.signedBytes), contents)
            val signers = cms.signerInfos.signers
            if (signers.isEmpty()) {
                return failure(range, "No signer information")
            }
            val certStore = cms.certificates
            var valid = false
            var signerCert: X509Certificate? = null
            var lastError: String? = null
            for (signer in signers) {
                @Suppress("UNCHECKED_CAST")
                val selector = signer.sid as Selector<X509CertificateHolder>
                val matches = certStore.getMatches(selector)
                var found = false
                for (holder in matches) {
                    val cert = JcaX509CertificateConverter()
                        .setProvider(provider)
                        .getCertificate(holder)
                    try {
                        val verifier = JcaSimpleSignerInfoVerifierBuilder()
                            .setProvider(provider)
                            .build(cert)
                        if (signer.verify(verifier)) {
                            valid = true
                            signerCert = cert
                            found = true
                            break
                        }
                    } catch (t: Throwable) {
                        lastError = t.message
                    }
                }
                if (!found && matches.isEmpty()) lastError = "Signer certificate not found"
            }
            if (!valid || signerCert == null) {
                return failure(range, lastError ?: "Signature verification failed")
            }
            val allCerts = certStore.getMatches(allHolders).mapNotNull { holder ->
                runCatching {
                    JcaX509CertificateConverter().setProvider(provider).getCertificate(holder)
                }.getOrNull()
            }
            val trusted = if (trustRoots.isEmpty()) null else {
                isTrusted(signerCert, allCerts, trustRoots, provider)
            }
            PdfSignatureVerificationResult(
                cryptoValid = true,
                trusted = trusted,
                byteRangeValid = true,
                coversEntireFile = range.coversEntireFile,
                hasTrailingChanges = range.hasTrailingChanges,
                endsAtRevisionBoundary = range.endsAtRevisionBoundary,
                signerSubject = signerCert.subjectX500Principal.name,
                signerIssuer = signerCert.issuerX500Principal.name,
            )
        } catch (t: Throwable) {
            failure(range, t.message ?: "Signature parse failed")
        }
    }

    private fun parseCertificates(derCerts: List<ByteArray>): List<X509Certificate> {
        val factory = try {
            CertificateFactory.getInstance("X.509")
        } catch (_: Throwable) {
            return emptyList()
        }
        val out = ArrayList<X509Certificate>(derCerts.size)
        for (der in derCerts) {
            try {
                (factory.generateCertificate(ByteArrayInputStream(der)) as? X509Certificate)?.let {
                    out.add(it)
                }
            } catch (_: Throwable) {
                // Skip malformed /Cert entries; a later valid entry can still be the signer.
            }
        }
        return out
    }

    private fun unwrapOctetString(bytes: ByteArray): ByteArray? {
        if (bytes.size < 2 || bytes[0] != 0x04.toByte()) return null
        val first = bytes[1].toInt() and 0xFF
        val headerLen: Int
        val len: Long
        if (first < 0x80) {
            headerLen = 2
            len = first.toLong()
        } else {
            val count = first and 0x7F
            if (count !in 1..4 || bytes.size < 2 + count) return null
            var value = 0L
            for (i in 0 until count) {
                value = (value shl 8) or (bytes[2 + i].toLong() and 0xFF)
            }
            headerLen = 2 + count
            len = value
        }
        if (len < 0 || headerLen.toLong() + len > bytes.size) return null
        return bytes.copyOfRange(headerLen, headerLen + len.toInt())
    }

    /**
     * Verifies legacy PKCS#1 signatures (`adbe.x509.rsa_sha1`): `/Contents` is
     * an RSA PKCS#1 v1.5 signature (optionally padded with zeros or wrapped in
     * a DER OCTET STRING) and `/Cert` carries the signer certificate chain.
     */
    private fun verifyPkcs1(
        range: ByteRangeCheck,
        signature: PdfSignatureInfo,
        trustRoots: Collection<X509Certificate>,
    ): PdfSignatureVerificationResult {
        val certs = parseCertificates(signature.certificates)
        if (certs.isEmpty()) {
            return failure(range, "Signature certificate missing")
        }
        val signer = certs.first()
        val keyBytes = (signer.publicKey as? RSAPublicKey)?.let {
            (it.modulus.bitLength() + 7) / 8
        }
        val raw = signature.contents
        var trimmedEnd = raw.size
        while (trimmedEnd > 0 && raw[trimmedEnd - 1] == 0.toByte()) trimmedEnd--
        val candidates = ArrayList<ByteArray>()
        fun addCandidate(bytes: ByteArray) {
            if (bytes.isNotEmpty() && candidates.none { it.contentEquals(bytes) }) {
                candidates.add(bytes)
            }
        }
        fun addWithKeyLength(bytes: ByteArray) {
            if (bytes.isEmpty()) return
            if (keyBytes != null && bytes.size >= keyBytes) {
                addCandidate(bytes.copyOfRange(0, keyBytes))
            }
            addCandidate(bytes)
        }
        addWithKeyLength(raw)
        if (trimmedEnd > 0) addWithKeyLength(raw.copyOfRange(0, trimmedEnd))
        unwrapOctetString(raw)?.let { addWithKeyLength(it) }
        if (trimmedEnd > 0) {
            unwrapOctetString(raw.copyOfRange(0, trimmedEnd))?.let { addWithKeyLength(it) }
        }
        val algorithms = listOf(
            "SHA1withRSA", "SHA256withRSA", "SHA384withRSA", "SHA512withRSA"
        )
        var verified = false
        outer@ for (candidate in candidates) {
            for (algorithm in algorithms) {
                try {
                    val verifier = Signature.getInstance(algorithm, provider)
                    verifier.initVerify(signer.publicKey)
                    verifier.update(range.signedBytes)
                    if (verifier.verify(candidate)) {
                        verified = true
                        break@outer
                    }
                } catch (_: Throwable) {
                    // Try the next algorithm / candidate encoding.
                }
            }
        }
        if (!verified) {
            return failure(range, "PKCS#1 signature verification failed")
        }
        val trusted = if (trustRoots.isEmpty()) null else {
            isTrusted(signer, certs, trustRoots, provider)
        }
        return PdfSignatureVerificationResult(
            cryptoValid = true,
            trusted = trusted,
            byteRangeValid = true,
            coversEntireFile = range.coversEntireFile,
            hasTrailingChanges = range.hasTrailingChanges,
            endsAtRevisionBoundary = range.endsAtRevisionBoundary,
            signerSubject = signer.subjectX500Principal.name,
            signerIssuer = signer.issuerX500Principal.name,
        )
    }

    private fun failure(range: ByteRangeCheck, error: String) =
        PdfSignatureVerificationResult(
            cryptoValid = false,
            trusted = null,
            byteRangeValid = range.valid,
            coversEntireFile = range.coversEntireFile,
            hasTrailingChanges = range.hasTrailingChanges,
            endsAtRevisionBoundary = range.endsAtRevisionBoundary,
            signerSubject = null,
            signerIssuer = null,
            error = error,
        )

    private fun isTrusted(
        signer: X509Certificate,
        allCerts: Collection<X509Certificate>,
        trustRoots: Collection<X509Certificate>,
        provider: java.security.Provider,
    ): Boolean {
        return try {
            val anchors = trustRoots.map { TrustAnchor(it, null) }.toSet()
            val params = PKIXBuilderParameters(anchors, X509CertSelector().apply { certificate = signer })
            params.isRevocationEnabled = false
            params.addCertStore(
                CertStore.getInstance("Collection", CollectionCertStoreParameters(allCerts))
            )
            CertPathBuilder.getInstance("PKIX", provider).build(params)
            true
        } catch (_: Throwable) {
            false
        }
    }

    /**
     * Extracts the CMS bytes, tolerating the zero padding PDF /Contents often
     * has. Trimming all trailing zeros would corrupt a valid signature whose
     * last byte happens to be 0x00, so definite-length DER is sliced by its
     * ASN.1 header length and indefinite-length BER is disambiguated from
     * padding by trying candidate EOC positions.
     */
    private fun extractCms(contents: ByteArray): ByteArray {
        if (contents.isEmpty() || contents.all { it == 0.toByte() }) {
            return ByteArray(0)
        }
        if (contents[0] != 0x30.toByte() || contents.size < 2) return contents
        val first = contents[1].toInt() and 0xFF
        if (first != 0x80) {
            val headerLen: Int
            val bodyLen: Int
            if (first < 0x80) {
                headerLen = 2
                bodyLen = first
            } else {
                val count = first and 0x7F
                if (count !in 1..4 || contents.size < 2 + count) return contents
                var len = 0L
                for (i in 0 until count) {
                    len = (len shl 8) or (contents[2 + i].toLong() and 0xFF)
                }
                if (len > Int.MAX_VALUE - 2 - count) return contents
                headerLen = 2 + count
                bodyLen = len.toInt()
            }
            val total = headerLen + bodyLen
            if (total <= contents.size) return contents.copyOf(total)
        }
        var end = contents.size
        while (end > 0 && contents[end - 1] == 0.toByte()) end--
        val zeroCount = contents.size - end
        if (zeroCount < 2) return contents
        for (k in 2..zeroCount) {
            val candidate = contents.copyOf(end + k)
            try {
                ASN1Primitive.fromByteArray(candidate)
                return candidate
            } catch (_: Throwable) {
                // Try a longer candidate; the real EOC may be followed by padding.
            }
        }
        return contents
    }
}
