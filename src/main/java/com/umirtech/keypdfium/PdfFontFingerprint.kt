package com.umirtech.keypdfium

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.security.MessageDigest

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
)

data class PdfFontFingerprintMatch(
    val fingerprint: PdfFontFingerprint,
    val score: Float,
    val sharedGlyphs: Int,
)

object PdfFontAnchors {
    private val anchorText = listOf(
        "ABEHKMNORSaeghmnos0123456789",
        "अआइईउऊएऐओऔकखगघचजटडतथदधनपबभमयरलवशषसहािीुूेैोौंः्",
        "অআইঈউঊএঐওঔকখগঘচজটডতথদধনপবভমযরলশষসহািীুূেৈোৌংঃ্",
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
        val anchors = HashMap<Int, Long>()
        for (i in PdfFontAnchors.codepoints.indices) {
            val mask = masks.getOrElse(i) { 0L }
            if (mask != 0L) anchors[PdfFontAnchors.codepoints[i]] = mask
        }
        if (anchors.isEmpty()) return null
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
        )
    }
}

/** Serializable collection of font fingerprints, suitable for downloaded packs. */
class PdfFontFingerprintPack(val entries: List<PdfFontFingerprint>) {
    fun toBytes(): ByteArray {
        val out = ByteArrayOutputStream()
        DataOutputStream(out).use { d ->
            d.writeBytes("KFP1")
            d.writeInt(1)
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
                d.writeInt(entry.anchors.size)
                for ((cp, mask) in entry.anchors) {
                    d.writeInt(cp)
                    d.writeLong(mask)
                }
            }
        }
        return out.toByteArray()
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
            val glyphScore = (total / shared).toFloat()
            val metaScore = if (query != null) metadataScore(query, entry) else 0f
            val score = if (query != null) glyphScore * 0.82f + metaScore * 0.18f else glyphScore
            out.add(PdfFontFingerprintMatch(entry, score, shared))
        }
        out.sortWith(compareByDescending<PdfFontFingerprintMatch> { it.score }
            .thenByDescending { it.sharedGlyphs })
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

    companion object {
        fun fromBytes(bytes: ByteArray): PdfFontFingerprintPack? {
            if (bytes.size < 8) return null
            return try {
                DataInputStream(ByteArrayInputStream(bytes)).use { d ->
                    val magic = ByteArray(4)
                    d.readFully(magic)
                    if (!magic.contentEquals("KFP1".toByteArray(Charsets.US_ASCII))) return null
                    val version = d.readInt()
                    if (version != 1) return null
                    val count = d.readInt()
                    if (count < 0 || count > 20000) return null
                    val list = ArrayList<PdfFontFingerprint>(count)
                    repeat(count) {
                        val family = d.readUTF()
                        val style = d.readUTF()
                        val ps = d.readUTF()
                        val weight = d.readInt()
                        val italic = d.readInt()
                        val flags = d.readInt()
                        val ascent = d.readFloat()
                        val descent = d.readFloat()
                        val embed = d.readBoolean()
                        val license = d.readUTF()
                        val licenseUrl = d.readUTF()
                        val downloadUrl = d.readUTF()
                        val sha = d.readUTF()
                        val countAnchors = d.readInt()
                        if (countAnchors < 0 || countAnchors > 10000) return null
                        val anchors = HashMap<Int, Long>(countAnchors)
                        repeat(countAnchors) {
                            anchors[d.readInt()] = d.readLong()
                        }
                        list.add(
                            PdfFontFingerprint(
                                family, style, ps, weight, italic, flags, ascent, descent,
                                embed, license, licenseUrl, downloadUrl, sha, anchors,
                            )
                        )
                    }
                    PdfFontFingerprintPack(list)
                }
            } catch (_: Throwable) {
                null
            }
        }
    }
}
