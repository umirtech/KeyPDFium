package com.umirtech.keypdfium

import org.bouncycastle.crypto.generators.Ed25519KeyPairGenerator
import org.bouncycastle.crypto.params.Ed25519KeyGenerationParameters
import org.bouncycastle.crypto.params.Ed25519PrivateKeyParameters
import org.bouncycastle.crypto.params.Ed25519PublicKeyParameters
import org.bouncycastle.crypto.signers.Ed25519Signer
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.security.MessageDigest
import java.security.SecureRandom

/** Compact per-glyph outline masks plus metadata for one font. */
data class PdfFontFingerprint(
    val familyName: String,
    val styleName: String,
    val postScriptName: String,
    val weight: Int,
    val italicAngle: Int,
    val flags: Int,
    val ascentPer1000: Float,
    val descentPer1000: Float,
    val embeddingAllowed: Boolean,
    val licenseName: String,
    val licenseUrl: String,
    val downloadUrl: String,
    val sha256: String,
    /** Anchor Unicode codepoint -> 64-bit 8x8 outline occupancy mask. */
    val anchors: Map<Int, Long>,
    /** Number of Unicode codepoints mapped by the font, when known. */
    val glyphCount: Int = 0,
    /**
     * Whole-font aggregate digest over every mapped glyph outline, when
     * produced by the external pack generator. Empty for runtime fingerprints.
     */
    val aggregate: String = "",
)

data class PdfFontFingerprintMatch(
    val fingerprint: PdfFontFingerprint,
    val score: Float,
    val sharedGlyphs: Int,
)

/** Metadata header for a [PdfFontFingerprintPack]. */
data class PdfFontPackHeader(
    val id: String = "",
    val displayName: String = "",
    val publisher: String = "",
    val generatedAtEpochSec: Long = 0L,
    val keyId: String = "",
    /** True when the on-disk file carried a detached Ed25519 signature. */
    val signed: Boolean = false,
)

enum class PdfFontPackStatus {
    /** Signature verified against a trusted key. */
    VERIFIED,
    /** Parsed fine, but the file was not signed. */
    UNSIGNED,
    /** Signed with a key id not present in the trusted key map. */
    UNKNOWN_KEY,
    /** Signature did not verify, for example after tampering. */
    INVALID_SIGNATURE,
    /** Not a KFP2 pack or truncated/corrupt. */
    MALFORMED,
}

data class PdfFontPackVerification(
    val pack: PdfFontFingerprintPack?,
    val status: PdfFontPackStatus,
)

object PdfFontAnchors {
    private val anchorText = listOf(
        "ABEHKMNORSaeghmnos0123456789",
        "अआइईउऊएऐओऔकखगघचजटडतथदधनपबभमयरलवशषसहािीुूेैोौंः्",
        "অআইঈউঊএঐওঔকখগঘচজটডতথদধনপবভমযরলশষসহািীূেৈোৌংঃ্",
        "ਅਆਇਈਉਊਏਐਓਔਕਖਗਘਚਜਟਡਤਥਦਧਨਪਬਭਮਯਰਲਵਸਹਾਿੀੁੂੇੈੋੌੰੱ",
        "અઆઇઈઉઊએઐઓઔકખગઘચજટડતથદધનપબભમયરલવશસહાિીુૂેૈોૌંઃ્",
        "ଅଆଇଈଉଊଏଐଓଔକଖଗଘଚଜଟଡତଥଦଧନପବଭମଯରଲଵଶଷସହାିୀୁୂେୈୋୌଂଃ୍",
        "அஆஇஈஉஊஎஏஐஒஓஔகஙசஞடணதநபமயரலவழளறனாிீுூெேைொோௌஂ்ஃ",
        "అఆఇఈఉఊఎఏఐఒఓఔకఖగఘచజటడతథదధనపబభమయరలవశషసహాిీుూవెేైొోౌంః్",
        "ಅಆಇಈಉಊಎಏಐಒಓಔಕಖಗಘಚಜಟಡತಥದಧನಪಬಭಮಯರಲವಶಷಸಹಾಿೀುೂೆೇೈೊೋೌಂಃ್",
        "അആഇഈഉഊഎഏഐഒഓഔകഖഗഘചജടഡതഥദധനപബഭമയരലവശഷസഹാിീുൂെേൈൊോൌംഃ്",
        "ꯀꯁꯂꯃꯄꯅꯆꯇꯈꯉꯊꯋꯌꯍꯎꯏꯐꯑꯒꯓꯔꯕꯖꯗꯘꯙꯚꯛꯜꯝꯞꯟ",
        "ᱚᱛᱜᱝᱞᱟ᱐᱑᱒᱓᱔᱕᱖᱗᱘᱙",
        "ابتثجحخدذرزسشصضطظعغفقكلمنهويىةءآأإؤئ",
    ).joinToString("")
    val codepoints: IntArray = PdfFontMatcher.codepoints(anchorText).distinct().toIntArray()
}

object PdfFontFingerprinter {
    fun sha256Hex(data: ByteArray): String =
        MessageDigest.getInstance("SHA-256").digest(data)
            .joinToString("") { "%02x".format(it) }

    fun create(
        fontData: ByteArray,
        licenseName: String = "",
        licenseUrl: String = "",
        downloadUrl: String = "",
    ): PdfFontFingerprint? {
        if (fontData.isEmpty()) return null
        val meta = PdfSystemFontCatalog.parseBytes(fontData, "Font") ?: return null
        val masks = NativePdfEditor.fontGlyphMasks(fontData, PdfFontAnchors.codepoints)
            ?: return null
        val anchors = LinkedHashMap<Int, Long>()
        for (i in PdfFontAnchors.codepoints.indices) {
            val mask = masks.getOrElse(i) { 0L }
            if (mask != 0L) anchors[PdfFontAnchors.codepoints[i]] = mask
        }
        if (anchors.isEmpty()) return null
        val glyphCount = meta.coverage.sumOf { (it.last - it.first + 1).toLong() }
            .coerceAtMost(Int.MAX_VALUE.toLong()).toInt()
        return PdfFontFingerprint(
            familyName = meta.familyName,
            styleName = meta.styleName,
            postScriptName = meta.postScriptName,
            weight = meta.weight,
            italicAngle = meta.italicAngle,
            flags = meta.flags,
            ascentPer1000 = meta.ascentPer1000,
            descentPer1000 = meta.descentPer1000,
            embeddingAllowed = meta.embeddingAllowed,
            licenseName = licenseName,
            licenseUrl = licenseUrl,
            downloadUrl = downloadUrl,
            sha256 = sha256Hex(fontData),
            anchors = anchors,
            glyphCount = glyphCount,
        )
    }
}

/** Ed25519 signing and verification helpers for KFP2 packs. */
object PdfFontPackCrypto {
    const val SIGNATURE_BYTES = 64
    const val PUBLIC_KEY_BYTES = 32

    fun generateKeyPair(): Pair<ByteArray, ByteArray> {
        val generator = Ed25519KeyPairGenerator()
        generator.init(Ed25519KeyGenerationParameters(SecureRandom()))
        val pair = generator.generateKeyPair()
        val privateKey = (pair.private as Ed25519PrivateKeyParameters).encoded
        val publicKey = (pair.public as Ed25519PublicKeyParameters).encoded
        return privateKey to publicKey
    }

    fun sign(payload: ByteArray, privateKey: ByteArray): ByteArray {
        val signer = Ed25519Signer()
        signer.init(true, Ed25519PrivateKeyParameters(privateKey, 0))
        signer.update(payload, 0, payload.size)
        return signer.generateSignature()
    }

    fun verify(payload: ByteArray, signature: ByteArray, publicKey: ByteArray): Boolean {
        if (signature.size != SIGNATURE_BYTES || publicKey.size != PUBLIC_KEY_BYTES) return false
        return try {
            val verifier = Ed25519Signer()
            verifier.init(false, Ed25519PublicKeyParameters(publicKey, 0))
            verifier.update(payload, 0, payload.size)
            verifier.verifySignature(signature)
        } catch (_: Throwable) {
            false
        }
    }

    /** Stable key id derived from the raw public key. */
    fun keyIdFor(publicKey: ByteArray): String =
        PdfFontFingerprinter.sha256Hex(publicKey).take(16)
}

/** Serializable collection of font fingerprints, suitable for downloaded packs. */
class PdfFontFingerprintPack(
    val entries: List<PdfFontFingerprint>,
    val header: PdfFontPackHeader = PdfFontPackHeader(),
    /** Hex of the detached Ed25519 signature appended to a signed pack, if any. */
    val signatureHex: String = "",
) {
    private fun encode(header: PdfFontPackHeader, signature: ByteArray?): ByteArray {
        val out = ByteArrayOutputStream()
        DataOutputStream(out).use { d ->
            d.writeBytes(MAGIC)
            d.writeInt(VERSION)
            d.writeInt(if (signature != null || header.signed) FLAG_SIGNED else 0)
            d.writeUTF(header.id)
            d.writeUTF(header.displayName)
            d.writeUTF(header.publisher)
            d.writeLong(header.generatedAtEpochSec)
            d.writeUTF(header.keyId)
            d.writeInt(entries.size)
            for (entry in entries) {
                d.writeUTF(entry.familyName)
                d.writeUTF(entry.styleName)
                d.writeUTF(entry.postScriptName)
                d.writeInt(entry.weight)
                d.writeInt(entry.italicAngle)
                d.writeInt(entry.flags)
                d.writeFloat(entry.ascentPer1000)
                d.writeFloat(entry.descentPer1000)
                d.writeBoolean(entry.embeddingAllowed)
                d.writeUTF(entry.licenseName)
                d.writeUTF(entry.licenseUrl)
                d.writeUTF(entry.downloadUrl)
                d.writeUTF(entry.sha256)
                d.writeInt(entry.glyphCount)
                d.writeUTF(entry.aggregate)
                d.writeInt(entry.anchors.size)
                for (cp in entry.anchors.keys.sorted()) {
                    d.writeInt(cp)
                    d.writeLong(entry.anchors.getValue(cp))
                }
            }
            if (signature != null) d.write(signature)
        }
        return out.toByteArray()
    }

    /** Unsigned payload bytes without a trailing signature. */
    fun payloadBytes(): ByteArray = encode(header.copy(signed = false), null)

    /**
     * Returns payload + Ed25519 signature with the given [keyId] recorded in
     * the header. Signing is only used by tooling/tests; the app verifies.
     */
    fun signedBytes(privateKey: ByteArray, keyId: String): ByteArray {
        val signedHeader = header.copy(keyId = keyId, signed = true)
        val payload = encode(signedHeader, null)
        val signature = PdfFontPackCrypto.sign(payload, privateKey)
        return payload + signature
    }

    fun toBytes(): ByteArray {
        val sig = parseHex(signatureHex)
        return if (header.signed && sig != null && sig.size == PdfFontPackCrypto.SIGNATURE_BYTES) {
            encode(header, sig)
        } else {
            payloadBytes()
        }
    }

    fun matches(
        queryMasks: Map<Int, Long>,
        query: PdfTextObject? = null,
        limit: Int = 5,
    ): List<PdfFontFingerprintMatch> {
        if (queryMasks.isEmpty()) return emptyList()
        val out = ArrayList<PdfFontFingerprintMatch>()
        for (entry in entries) {
            var total = 0.0
            var shared = 0
            for ((cp, queryMask) in queryMasks) {
                val mask = entry.anchors[cp] ?: continue
                if (queryMask == 0L || mask == 0L) continue
                val diff = java.lang.Long.bitCount(queryMask xor mask)
                total += 1.0 - diff / 64.0
                shared++
            }
            if (shared == 0) continue
            val average = (total / shared).toFloat()
            // Noto script fonts share identical ASCII digit glyphs. Penalize
            // entries that only overlap a small fraction of the query anchors
            // so a 10-digit match cannot outrank a full script match.
            val coverage = shared.toFloat() / queryMasks.size
            val glyphScore = average * (0.35f + 0.65f * coverage)
            val metaScore = if (query != null) metadataScore(query, entry) else 0f
            val score = if (query != null) glyphScore * 0.82f + metaScore * 0.18f else glyphScore
            out.add(PdfFontFingerprintMatch(entry, score, shared))
        }
        out.sortWith(
            compareByDescending<PdfFontFingerprintMatch> { it.score }
                .thenByDescending { it.sharedGlyphs }
        )
        return if (out.size > limit) out.subList(0, limit) else out
    }

    private fun metadataScore(query: PdfTextObject, entry: PdfFontFingerprint): Float {
        var score = 0.5f
        val sourceNames = listOf(query.fontFamily, query.fontName)
            .map { PdfFontMatcher.normalizeName(it) }
            .filter { it.isNotBlank() }
        val entryNames = listOf(entry.familyName, entry.postScriptName)
            .map { PdfFontMatcher.normalizeName(it) }
        if (sourceNames.any { s -> entryNames.any { it == s } }) score = 1f
        else if (sourceNames.any { s -> entryNames.any { it.contains(s) || s.contains(it) } }) score = 0.75f
        val srcWeight = if (query.fontWeight > 0) query.fontWeight else 400
        val weightSim = 1f - kotlin.math.abs(srcWeight - entry.weight) / 700f
        return (score * 0.7f + weightSim.coerceIn(0f, 1f) * 0.3f).coerceIn(0f, 1f)
    }

    internal data class Decoded(
        val pack: PdfFontFingerprintPack,
        val payload: ByteArray,
        val signature: ByteArray?,
    )

    companion object {
        const val MAGIC = "KFP2"
        const val VERSION = 2
        const val FLAG_SIGNED = 1
        private const val MAX_ENTRIES = 20000
        private const val MAX_ANCHORS = 10000

        private fun parseHex(hex: String): ByteArray? {
            if (hex.isEmpty() || hex.length % 2 != 0) return null
            return try {
                ByteArray(hex.length / 2) { i ->
                    hex.substring(i * 2, i * 2 + 2).toInt(16).toByte()
                }
            } catch (_: Throwable) {
                null
            }
        }

        private fun hexOf(bytes: ByteArray): String =
            bytes.joinToString("") { "%02x".format(it) }

        internal fun decode(bytes: ByteArray): Decoded? {
            if (bytes.size < 8) return null
            return try {
                val input = ByteArrayInputStream(bytes)
                val d = DataInputStream(input)
                val magic = ByteArray(4)
                d.readFully(magic)
                if (!magic.contentEquals(MAGIC.toByteArray(Charsets.US_ASCII))) return null
                val version = d.readInt()
                if (version != VERSION) return null
                val flags = d.readInt()
                val signed = (flags and FLAG_SIGNED) != 0
                val header = PdfFontPackHeader(
                    id = d.readUTF(),
                    displayName = d.readUTF(),
                    publisher = d.readUTF(),
                    generatedAtEpochSec = d.readLong(),
                    keyId = d.readUTF(),
                    signed = signed,
                )
                val count = d.readInt()
                if (count < 0 || count > MAX_ENTRIES) return null
                val list = ArrayList<PdfFontFingerprint>(count)
                repeat(count) {
                    val family = d.readUTF()
                    val style = d.readUTF()
                    val ps = d.readUTF()
                    val weight = d.readInt()
                    val italic = d.readInt()
                    val entryFlags = d.readInt()
                    val ascent = d.readFloat()
                    val descent = d.readFloat()
                    val embed = d.readBoolean()
                    val license = d.readUTF()
                    val licenseUrl = d.readUTF()
                    val downloadUrl = d.readUTF()
                    val sha = d.readUTF()
                    val glyphCount = d.readInt()
                    val aggregate = d.readUTF()
                    val countAnchors = d.readInt()
                    if (countAnchors < 0 || countAnchors > MAX_ANCHORS) return null
                    val anchors = HashMap<Int, Long>(countAnchors)
                    repeat(countAnchors) {
                        anchors[d.readInt()] = d.readLong()
                    }
                    list.add(
                        PdfFontFingerprint(
                            familyName = family,
                            styleName = style,
                            postScriptName = ps,
                            weight = weight,
                            italicAngle = italic,
                            flags = entryFlags,
                            ascentPer1000 = ascent,
                            descentPer1000 = descent,
                            embeddingAllowed = embed,
                            licenseName = license,
                            licenseUrl = licenseUrl,
                            downloadUrl = downloadUrl,
                            sha256 = sha,
                            anchors = anchors,
                            glyphCount = glyphCount,
                            aggregate = aggregate,
                        )
                    )
                }
                val payloadLength = bytes.size - input.available()
                val payload = bytes.copyOfRange(0, payloadLength)
                var signature: ByteArray? = null
                if (signed) {
                    val remaining = input.available()
                    if (remaining != PdfFontPackCrypto.SIGNATURE_BYTES) return null
                    signature = ByteArray(remaining)
                    d.readFully(signature)
                } else if (input.available() != 0) {
                    return null
                }
                val pack = PdfFontFingerprintPack(
                    entries = list,
                    header = header,
                    signatureHex = signature?.let(::hexOf).orEmpty(),
                )
                Decoded(pack, payload, signature)
            } catch (_: Throwable) {
                null
            }
        }

        /** Parses a KFP2 pack without checking its signature. */
        fun fromBytes(bytes: ByteArray): PdfFontFingerprintPack? = decode(bytes)?.pack

        /**
         * Parses a pack and verifies its detached Ed25519 signature against
         * [trustedKeys] (key id -> raw 32-byte public key).
         */
        fun verify(
            bytes: ByteArray,
            trustedKeys: Map<String, ByteArray>,
        ): PdfFontPackVerification {
            val decoded = decode(bytes) ?: return PdfFontPackVerification(null, PdfFontPackStatus.MALFORMED)
            val pack = decoded.pack
            val signature = decoded.signature
            if (!pack.header.signed || signature == null) {
                return PdfFontPackVerification(pack, PdfFontPackStatus.UNSIGNED)
            }
            val publicKey = trustedKeys[pack.header.keyId]
                ?: return PdfFontPackVerification(pack, PdfFontPackStatus.UNKNOWN_KEY)
            return if (PdfFontPackCrypto.verify(decoded.payload, signature, publicKey)) {
                PdfFontPackVerification(pack, PdfFontPackStatus.VERIFIED)
            } else {
                PdfFontPackVerification(pack, PdfFontPackStatus.INVALID_SIGNATURE)
            }
        }
    }
}
