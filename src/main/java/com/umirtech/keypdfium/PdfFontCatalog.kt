package com.umirtech.keypdfium

import java.io.File
import java.io.RandomAccessFile
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/** Font metadata parsed from a TTF/OTF file for fallback matching. */
data class PdfFontCandidate(
    val path: String?,
    val displayName: String,
    val familyName: String,
    val styleName: String,
    val postScriptName: String,
    val weight: Int,
    val italicAngle: Int,
    /** PDF font descriptor flag bits: 1 fixed, 2 serif, 32 nonsymbolic, 64 italic. */
    val flags: Int,
    val fixedPitch: Boolean,
    val serif: Boolean,
    val ascentPer1000: Float,
    val descentPer1000: Float,
    val embeddingAllowed: Boolean,
    val coverage: List<IntRange>,
    private val bytes: ByteArray? = null,
) {
    val italic: Boolean get() = (flags and 64) != 0 || italicAngle != 0

    fun covers(codepoint: Int): Boolean {
        var lo = 0
        var hi = coverage.size - 1
        while (lo <= hi) {
            val mid = (lo + hi) ushr 1
            val range = coverage[mid]
            when {
                codepoint < range.first -> hi = mid - 1
                codepoint > range.last -> lo = mid + 1
                else -> return true
            }
        }
        return false
    }

    fun coversAll(codepoints: Collection<Int>): Boolean = codepoints.all(::covers)

    fun loadBytes(): ByteArray? {
        bytes?.let { return it }
        val file = path?.let(::File) ?: return null
        return try {
            if (file.isFile) file.readBytes() else null
        } catch (_: Throwable) {
            null
        }
    }
}

/** A scored fallback candidate. Higher [score] is better (0..1). */
data class PdfFontMatch(
    val candidate: PdfFontCandidate,
    val score: Float,
    val outlineScore: Float? = null,
)

/** Offline catalog of fonts available on the device. */
object PdfSystemFontCatalog {
    @Volatile
    private var cache: List<PdfFontCandidate>? = null

    fun load(): List<PdfFontCandidate> {
        cache?.let { return it }
        synchronized(this) {
            cache?.let { return it }
            val dirs = listOf("/system/fonts", "/product/fonts", "/system/font")
            val seen = HashSet<String>()
            val out = ArrayList<PdfFontCandidate>()
            for (dir in dirs) {
                val files = try {
                    File(dir).listFiles()
                } catch (_: Throwable) {
                    null
                } ?: continue
                for (file in files) {
                    if (!file.isFile) continue
                    val lower = file.name.lowercase()
                    if (!lower.endsWith(".ttf") && !lower.endsWith(".otf")) continue
                    val candidate = try {
                        PdfFontParser.parseFile(file)
                    } catch (_: Throwable) {
                        null
                    } ?: continue
                    if (candidate.coverage.isEmpty()) continue
                    val key = listOf(
                        candidate.postScriptName,
                        candidate.familyName,
                        candidate.styleName,
                        candidate.weight.toString(),
                        candidate.italic.toString(),
                    ).joinToString("|")
                    if (seen.add(key)) out.add(candidate)
                }
            }
            out.sortWith(compareBy({ it.familyName.lowercase() }, { it.weight }, { it.displayName.lowercase() }))
            cache = out
            return out
        }
    }

    /** Parses an imported font file's bytes without writing to disk. */
    fun parseBytes(data: ByteArray, label: String): PdfFontCandidate? =
        PdfFontParser.parseBytes(data, label)

    /** Parses a font file (for tests or user-selected files). */
    fun parseFile(file: File): PdfFontCandidate? =
        try {
            PdfFontParser.parseFile(file)
        } catch (_: Throwable) {
            null
        }
}

object PdfFontMatcher {
    private val subsetPrefix = Regex("^[A-Z]{6}\\+")

    private val styleTokens = setOf(
        "regular", "normal", "book", "roman", "medium", "light", "thin", "bold",
        "semibold", "demibold", "extrabold", "heavy", "black", "italic", "oblique",
        "condensed", "expanded", "narrow", "semi", "extra", "mt", "ms", "ps", "ui",
        "vf", "variable", "display", "text",
    )

    fun normalizeName(name: String): String =
        name.replace(subsetPrefix, "").lowercase().filter { it.isLetterOrDigit() }

    private fun tokens(name: String): Set<String> {
        val cleaned = name.replace(subsetPrefix, "")
            .replace(Regex("([a-z])([A-Z])"), "$1 $2")
            .lowercase()
            .split(Regex("[^a-z0-9]+"))
        return cleaned.filter { it.isNotBlank() && it !in styleTokens }.toSet()
    }

    private fun nameScore(obj: PdfTextObject, candidate: PdfFontCandidate): Float {
        val sourceNames = listOf(obj.fontFamily, obj.fontName)
            .map { it.replace(subsetPrefix, "") }
            .filter { it.isNotBlank() }
        if (sourceNames.isEmpty()) return 0.25f
        val sourceNorm = sourceNames.map(::normalizeName).filter { it.isNotBlank() }
        val candNames = listOf(candidate.familyName, candidate.postScriptName, candidate.displayName)
        val candNorm = candNames.map(::normalizeName).filter { it.isNotBlank() }
        if (sourceNorm.any { s -> candNorm.any { it == s } }) return 1.0f
        if (sourceNorm.any { s -> candNorm.any { it.contains(s) || s.contains(it) } }) return 0.8f
        val sourceTokens = sourceNames.flatMap { tokens(it) }.toSet()
        val candTokens = candNames.flatMap { tokens(it) }.toSet()
        if (sourceTokens.isNotEmpty() && candTokens.isNotEmpty()) {
            val shared = sourceTokens.intersect(candTokens)
            if (shared.isNotEmpty()) return 0.65f
            val union = sourceTokens.union(candTokens).size
            return 0.45f * shared.size / union
        }
        return 0.2f
    }

    private fun inferSourceWeight(obj: PdfTextObject): Int {
        if (obj.fontWeight in 100..1000) return obj.fontWeight
        val name = "${obj.fontFamily} ${obj.fontName}".lowercase()
        return when {
            "black" in name || "heavy" in name -> 900
            "extrabold" in name || "ultrabold" in name -> 800
            "bold" in name || "semibold" in name -> 700
            "medium" in name -> 500
            "light" in name || "thin" in name -> 300
            else -> 400
        }
    }

    private fun sourceItalic(obj: PdfTextObject): Boolean =
        (obj.fontFlags and 64) != 0 || obj.fontItalicAngle != 0 ||
            "italic" in obj.fontName.lowercase() || "oblique" in obj.fontName.lowercase()

    private fun sourceSerif(obj: PdfTextObject): Boolean {
        if (obj.fontFlags >= 0) return (obj.fontFlags and 2) != 0
        val name = "${obj.fontFamily} ${obj.fontName}".lowercase()
        return listOf("serif", "times", "georgia", "roman", "garamond", "book", "cambria", "slab")
            .any { it in name } && !("sans" in name && "serif" !in name.replace("sans-serif", ""))
    }

    private fun sourceFixedPitch(obj: PdfTextObject): Boolean {
        if (obj.fontFlags >= 0) return (obj.fontFlags and 1) != 0
        val name = "${obj.fontFamily} ${obj.fontName}".lowercase()
        return listOf("mono", "courier", "consolas", "menlo").any { it in name }
    }

    private fun ratioSimilarity(a: Float, b: Float, tolerance: Float): Float {
        if (a == 0f && b == 0f) return 1f
        val scale = max(max(abs(a), abs(b)), 1e-4f)
        return (1f - abs(a - b) / (scale * tolerance)).coerceIn(0f, 1f)
    }

    private fun metricScore(obj: PdfTextObject, candidate: PdfFontCandidate): Float {
        val srcWeight = inferSourceWeight(obj)
        val weightSim = (1f - abs(srcWeight - candidate.weight) / 700f).coerceIn(0f, 1f)
        val italicSim = if (sourceItalic(obj) == candidate.italic) 1f else 0f
        val serifSim = if (sourceSerif(obj) == candidate.serif) 1f else 0f
        val fixedSim = if (sourceFixedPitch(obj) == candidate.fixedPitch) 1f else 0f
        val verticalSim = if (obj.fontAscent > 0f) {
            val asc = ratioSimilarity(obj.fontAscent, candidate.ascentPer1000, 0.35f)
            val desc = ratioSimilarity(abs(obj.fontDescent), abs(candidate.descentPer1000), 0.35f)
            (asc + desc) / 2f
        } else {
            0.5f
        }
        return weightSim * 0.34f + italicSim * 0.18f + serifSim * 0.14f +
            fixedSim * 0.08f + verticalSim * 0.26f
    }

    /**
     * Ranks candidates that can encode every codepoint in [neededCodePoints].
     * [source] supplies the original text object's font descriptor metadata.
     */
    fun rank(
        source: PdfTextObject,
        neededCodePoints: Collection<Int>,
        candidates: List<PdfFontCandidate>,
        limit: Int = 8,
    ): List<PdfFontMatch> {
        if (neededCodePoints.isEmpty()) return emptyList()
        val out = ArrayList<PdfFontMatch>()
        for (candidate in candidates) {
            if (!candidate.embeddingAllowed) continue
            if (!candidate.coversAll(neededCodePoints)) continue
            val name = nameScore(source, candidate)
            val metric = metricScore(source, candidate)
            val score = name * 0.42f + metric * 0.58f
            out.add(PdfFontMatch(candidate, score))
        }
        out.sortWith(
            compareByDescending<PdfFontMatch> { it.score }
                .thenBy { it.candidate.familyName.lowercase() }
                .thenBy { it.candidate.weight }
        )
        return if (out.size > limit) out.subList(0, limit) else out
    }

    fun withOutlineScore(match: PdfFontMatch, outlineScore: Float): PdfFontMatch =
        match.copy(
            score = match.score * 0.65f + outlineScore.coerceIn(0f, 1f) * 0.35f,
            outlineScore = outlineScore,
        )

    fun codepoints(text: String): List<Int> {
        val out = ArrayList<Int>(text.length)
        var i = 0
        while (i < text.length) {
            val c = text[i]
            if (Character.isHighSurrogate(c) && i + 1 < text.length &&
                Character.isLowSurrogate(text[i + 1])
            ) {
                out.add(Character.toCodePoint(c, text[i + 1]))
                i += 2
            } else {
                out.add(c.code)
                i++
            }
        }
        return out
    }

    fun stringOf(codepoint: Int): String =
        if (Character.isBmpCodePoint(codepoint)) {
            codepoint.toChar().toString()
        } else {
            String(Character.toChars(codepoint))
        }
}

private object PdfFontParser {
    private interface Source {
        val length: Long
        fun read(offset: Long, size: Int): ByteArray
    }

    private class FileSource(private val raf: RandomAccessFile) : Source {
        override val length: Long = raf.length()
        override fun read(offset: Long, size: Int): ByteArray {
            require(offset >= 0 && size >= 0 && offset + size <= length)
            val buf = ByteArray(size)
            raf.seek(offset)
            raf.readFully(buf)
            return buf
        }
    }

    private class ByteSource(private val data: ByteArray) : Source {
        override val length: Long = data.size.toLong()
        override fun read(offset: Long, size: Int): ByteArray {
            require(offset >= 0 && size >= 0 && offset + size <= data.size)
            return data.copyOfRange(offset.toInt(), offset.toInt() + size)
        }
    }

    private data class Table(val offset: Long, val length: Int)

    fun parseFile(file: File): PdfFontCandidate? {
        RandomAccessFile(file, "r").use { raf ->
            return parse(FileSource(raf), file.absolutePath, null)
        }
    }

    fun parseBytes(data: ByteArray, label: String): PdfFontCandidate? {
        if (data.isEmpty()) return null
        val parsed = parse(ByteSource(data), null, data) ?: return null
        return if (parsed.displayName.isBlank()) {
            parsed.copy(displayName = label.ifBlank { "Imported font" })
        } else {
            parsed
        }
    }

    private fun u16(b: ByteArray, o: Int): Int =
        ((b[o].toInt() and 0xFF) shl 8) or (b[o + 1].toInt() and 0xFF)

    private fun i16(b: ByteArray, o: Int): Int {
        val v = u16(b, o)
        return if (v >= 0x8000) v - 0x10000 else v
    }

    private fun u32(b: ByteArray, o: Int): Long =
        ((b[o].toLong() and 0xFF) shl 24) or
            ((b[o + 1].toLong() and 0xFF) shl 16) or
            ((b[o + 2].toLong() and 0xFF) shl 8) or
            (b[o + 3].toLong() and 0xFF)

    private fun i32(b: ByteArray, o: Int): Int = u32(b, o).toInt()

    private fun parse(
        source: Source,
        path: String?,
        bytes: ByteArray?,
    ): PdfFontCandidate? {
        if (source.length < 12) return null
        val header = source.read(0, 12)
        val magic = header.copyOfRange(0, 4)
        val validMagic = magic.contentEquals(byteArrayOf(0, 1, 0, 0)) ||
            magic.contentEquals("OTTO".toByteArray(Charsets.US_ASCII)) ||
            magic.contentEquals("true".toByteArray(Charsets.US_ASCII)) ||
            magic.contentEquals("typ1".toByteArray(Charsets.US_ASCII))
        if (!validMagic) return null
        val numTables = u16(header, 4)
        if (numTables <= 0 || numTables > 512) return null
        val dirBytes = source.read(12, numTables * 16)
        val tables = HashMap<String, Table>()
        for (i in 0 until numTables) {
            val o = i * 16
            val tag = String(dirBytes, o, 4, Charsets.US_ASCII)
            val offset = u32(dirBytes, o + 8)
            val length = u32(dirBytes, o + 12).toInt()
            if (offset >= 0 && length >= 0 && offset + length <= source.length) {
                tables[tag] = Table(offset, length)
            }
        }
        val head = table(source, tables, "head", 54) ?: return null
        val unitsPerEm = u16(head, 18).takeIf { it > 0 } ?: 1000
        val macStyle = u16(head, 44)

        val nameBytes = table(source, tables, "name", 6)
        val names = parseNames(nameBytes)
        var family = names["family"].orEmpty().ifBlank { names["full"].orEmpty() }
        var style = names["subfamily"].orEmpty()
        val fullName = names["full"].orEmpty().ifBlank {
            listOf(family, style).filter { it.isNotBlank() }.joinToString(" ")
        }
        val psName = names["ps"].orEmpty().ifBlank { fullName.replace(" ", "") }
        if (family.isBlank()) family = psName.ifBlank { "Imported font" }

        val os2 = table(source, tables, "OS/2", 2)
        val fsType = if (os2 != null && os2.size >= 10) u16(os2, 8) else 0
        val embeddingAllowed = (fsType and 0x0002) == 0 && (fsType and 0x0200) == 0
        var weight = if (os2 != null && os2.size >= 6) u16(os2, 4) else 400
        if (weight !in 1..1000) weight = 400
        val fsSelection = if (os2 != null && os2.size >= 64) u16(os2, 62) else 0
        if ((fsSelection and 0x20) != 0 && (fsSelection and 0x1) == 0 &&
            (os2 == null || u16(os2, 4) == 400)
        ) {
            weight = 700
        }
        if ((macStyle and 0x1) != 0 && weight == 400) weight = 700

        val post = table(source, tables, "post", 16)
        val italicAngle = if (post != null && post.size >= 8) (i32(post, 4) / 65536.0f).toInt() else 0
        val fixedPitch = (post != null && post.size >= 16 && u32(post, 12) != 0L) ||
            nameHasAny(listOf(family, fullName, psName), listOf("mono", "courier", "consolas", "menlo"))
        val italic = (fsSelection and 0x1) != 0 || (macStyle and 0x2) != 0 ||
            italicAngle != 0 || style.lowercase().contains("italic") ||
            style.lowercase().contains("oblique") ||
            nameHasAny(listOf(fullName, psName), listOf("italic", "oblique"))
        val panoseSerif = if (os2 != null && os2.size >= 34) {
            val familyType = os2[32].toInt() and 0xFF
            val serifStyle = os2[33].toInt() and 0xFF
            familyType == 2 && serifStyle in 2..10
        } else {
            false
        }
        val serif = panoseSerif || isSerifName(listOf(family, fullName, psName))

        val hhea = table(source, tables, "hhea", 10)
        var ascender = if (os2 != null && os2.size >= 72) i16(os2, 68) else 0
        var descender = if (os2 != null && os2.size >= 72) i16(os2, 70) else 0
        if (ascender == 0 && hhea != null && hhea.size >= 8) ascender = i16(hhea, 4)
        if (descender == 0 && hhea != null && hhea.size >= 8) descender = i16(hhea, 6)
        if (ascender == 0) ascender = (unitsPerEm * 0.8f).toInt()
        if (descender == 0) descender = -(unitsPerEm * 0.2f).toInt()
        val ascentPer1000 = ascender * 1000f / unitsPerEm
        val descentPer1000 = descender * 1000f / unitsPerEm

        val cmapBytes = table(source, tables, "cmap", 4) ?: return null
        val coverage = parseCmap(cmapBytes) ?: return null
        if (coverage.isEmpty()) return null

        var flags = 0
        if (fixedPitch) flags = flags or 1
        if (serif) flags = flags or 2
        flags = flags or 32 // nonsymbolic
        if (italic) flags = flags or 64

        return PdfFontCandidate(
            path = path,
            displayName = fullName.ifBlank { family },
            familyName = family,
            styleName = style,
            postScriptName = psName,
            weight = weight,
            italicAngle = italicAngle,
            flags = flags,
            fixedPitch = fixedPitch,
            serif = serif,
            ascentPer1000 = ascentPer1000,
            descentPer1000 = descentPer1000,
            embeddingAllowed = embeddingAllowed,
            coverage = coverage,
            bytes = bytes,
        )
    }

    private fun table(
        source: Source,
        tables: Map<String, Table>,
        tag: String,
        minSize: Int,
    ): ByteArray? {
        val t = tables[tag] ?: return null
        if (t.length < minSize || t.length > 8 * 1024 * 1024) return null
        return try {
            source.read(t.offset, t.length)
        } catch (_: Throwable) {
            null
        }
    }

    private fun nameHasAny(names: List<String>, needles: List<String>): Boolean {
        val joined = names.joinToString(" ").lowercase()
        return needles.any { it in joined }
    }

    private fun isSerifName(names: List<String>): Boolean {
        val joined = names.joinToString(" ").lowercase()
        if ("sans" in joined) return false
        return listOf(
            "serif", "times", "georgia", "roman", "garamond", "book", "cambria",
            "slab", "palatino", "sylfaen", "baskerville", "didot", "minion",
        ).any { it in joined }
    }

    private fun parseNames(data: ByteArray?): Map<String, String> {
        if (data == null || data.size < 6) return emptyMap()
        return try {
            val count = u16(data, 2)
            val stringOffset = u16(data, 4)
            val wanted = mapOf(
                1 to "family", 2 to "subfamily", 4 to "full", 6 to "ps",
                16 to "family", 17 to "subfamily",
            )
            val result = HashMap<String, Pair<Int, String>>()
            for (i in 0 until count) {
                val o = 6 + i * 12
                if (o + 12 > data.size) break
                val platformId = u16(data, o)
                val encodingId = u16(data, o + 2)
                val languageId = u16(data, o + 4)
                val nameId = u16(data, o + 6)
                val len = u16(data, o + 8)
                val offset = u16(data, o + 10)
                val key = wanted[nameId] ?: continue
                val start = stringOffset + offset
                if (len <= 0 || start + len > data.size) continue
                val text = when {
                    platformId == 3 || platformId == 0 -> {
                        val chars = CharArray(len / 2) { idx ->
                            ((data[start + idx * 2].toInt() and 0xFF) shl 8 or
                                (data[start + idx * 2 + 1].toInt() and 0xFF)).toChar()
                        }
                        String(chars).trim { it.code == 0 || it.isWhitespace() }
                    }
                    platformId == 1 && encodingId == 0 -> {
                        String(data, start, len, Charsets.ISO_8859_1)
                            .trim { it.code == 0 || it.isWhitespace() }
                    }
                    else -> continue
                }
                if (text.isBlank()) continue
                // Prefer Windows English names, then any English, then first found.
                val priority = when {
                    platformId == 3 && languageId == 0x0409 -> 3
                    platformId == 3 && (languageId and 0xFF) == 0x09 -> 2
                    platformId == 1 && languageId == 0 -> 2
                    else -> 1
                }
                val prev = result[key]
                if (prev == null || priority > prev.first) {
                    result[key] = priority to text
                }
            }
            result.mapValues { it.value.second }
        } catch (_: Throwable) {
            emptyMap()
        }
    }

    private fun parseCmap(data: ByteArray): List<IntRange>? {
        if (data.size < 4) return null
        val count = u16(data, 2)
        var format12Offset = -1
        var format4Offset = -1
        for (i in 0 until count) {
            val o = 4 + i * 8
            if (o + 8 > data.size) break
            val platform = u16(data, o)
            val encoding = u16(data, o + 2)
            val offset = u32(data, o + 4).toInt()
            if (offset < 0 || offset + 2 > data.size) continue
            val format = u16(data, offset)
            if (format == 12 && (platform == 3 && encoding == 10 ||
                    platform == 0 && (encoding == 4 || encoding == 6))
            ) {
                if (format12Offset < 0) format12Offset = offset
            } else if (format == 4 && (platform == 3 && encoding == 1 ||
                    platform == 0 && encoding in 0..3)
            ) {
                if (format4Offset < 0) format4Offset = offset
            }
        }
        return when {
            format12Offset >= 0 -> parseFormat12(data, format12Offset)
            format4Offset >= 0 -> parseFormat4(data, format4Offset)
            else -> null
        }
    }

    private fun mergeRange(ranges: MutableList<IntRange>, start: Int, end: Int) {
        if (end < start) return
        val last = ranges.lastOrNull()
        if (last != null && start <= last.last + 1) {
            ranges[ranges.lastIndex] = last.first..maxOf(last.last, end)
        } else {
            ranges.add(start..end)
        }
    }

    private fun parseFormat12(data: ByteArray, offset: Int): List<IntRange>? {
        if (offset + 16 > data.size) return null
        val nGroups = u32(data, offset + 12).toInt()
        if (nGroups <= 0 || nGroups > 200000) return null
        val ranges = ArrayList<IntRange>()
        for (i in 0 until nGroups) {
            val o = offset + 16 + i * 12
            if (o + 12 > data.size) break
            val start = u32(data, o).toInt()
            val end = u32(data, o + 4).toInt()
            val startGlyph = u32(data, o + 8).toInt()
            if (start < 0 || end < start || start > 0x10FFFF) continue
            val clampedEnd = min(end, 0x10FFFF)
            var effectiveStart = start
            if (startGlyph == 0) effectiveStart++ // glyph 0 is .notdef
            if (effectiveStart <= clampedEnd) {
                mergeRange(ranges, effectiveStart, clampedEnd)
            }
        }
        return ranges
    }

    private fun parseFormat4(data: ByteArray, offset: Int): List<IntRange>? {
        if (offset + 14 > data.size) return null
        val segCountX2 = u16(data, offset + 6)
        val segCount = segCountX2 / 2
        if (segCount <= 0 || segCount > 30000) return null
        val endCodes = offset + 14
        val startCodes = endCodes + segCountX2 + 2
        val deltas = startCodes + segCountX2
        val rangeOffsets = deltas + segCountX2
        if (rangeOffsets + segCountX2 > data.size) return null
        val ranges = ArrayList<IntRange>()
        for (i in 0 until segCount) {
            val end = u16(data, endCodes + i * 2)
            val start = u16(data, startCodes + i * 2)
            if (start > end || start == 0xFFFF) continue
            val delta = i16(data, deltas + i * 2)
            val rangeOffsetPos = rangeOffsets + i * 2
            val rangeOffset = u16(data, rangeOffsetPos)
            var runStart = -1
            var runEnd = -1
            for (cp in start..end) {
                if (cp == 0xFFFF) break
                val glyph = if (rangeOffset == 0) {
                    (cp + delta) and 0xFFFF
                } else {
                    val addr = rangeOffsetPos + rangeOffset + (cp - start) * 2
                    if (addr + 2 > data.size) 0
                    else {
                        val g = u16(data, addr)
                        if (g == 0) 0 else (g + delta) and 0xFFFF
                    }
                }
                if (glyph != 0) {
                    if (runStart < 0) {
                        runStart = cp
                        runEnd = cp
                    } else if (cp == runEnd + 1) {
                        runEnd = cp
                    } else {
                        mergeRange(ranges, runStart, runEnd)
                        runStart = cp
                        runEnd = cp
                    }
                }
            }
            if (runStart >= 0) mergeRange(ranges, runStart, runEnd)
        }
        return ranges
    }
}
