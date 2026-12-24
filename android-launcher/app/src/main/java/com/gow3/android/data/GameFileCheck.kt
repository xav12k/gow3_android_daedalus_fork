package com.gow3.android.data

import java.io.File
import java.io.RandomAccessFile

/**
 * Looks for data files that hold only zeros. A bad dump or a bad unpack leaves such files behind: they have the
 * right name and size but no content, and the game then crashes far away from the cause.
 */
internal object GameFileCheck {
    data class Result(
        val files: Int, val empty: Int, val partlyEmpty: Int, val unreadable: Int, val firstBad: String?,
        val wrongStart: Int = 0, val scrambled: List<Stretch> = emptyList(),
    ) {
        val damaged: Boolean get() = empty + partlyEmpty + unreadable + wrongStart > 0 || scrambled.isNotEmpty()
    }

    /** A long part of a file that holds only noise. */
    data class Stretch(val file: String, val from: Long, val to: Long)

    /** Every .cak archive starts with this; the game leaves out one that does not. */
    private val CAK_MARK = "FDIR".toByteArray(Charsets.US_ASCII)

    private const val HEAD = 4096
    private const val BLOCK = 65536
    /** Big archives are not read whole: one block out of every [STEP] bytes is enough to find a damaged stretch. */
    private const val BIG = 16L * 1024 * 1024
    private const val STEP = 4L * 1024 * 1024
    /** Noise uses all byte values equally often (chi-square near 255); packed game data does not. */
    private const val NOISE = 340.0
    /** A stretch counts when nearly every block in this many samples in a row (64 MiB) is noise. */
    private const val WINDOW = 16

    /** Reads the start of every data file. Only files that start with zeros are read further; big ones are sampled. */
    fun run(gameDir: File): Result {
        var files = 0
        var empty = 0
        var partly = 0
        var unreadable = 0
        var wrongStart = 0
        var firstBad: String? = null
        val block = ByteArray(BLOCK)
        val noise = LinkedHashMap<String, BooleanArray>()
        gameDir.walkTopDown().onEnter { it.name != "sce_sys" }.filter { it.isFile && it.length() > 0 }.forEach { file ->
            ++files
            val samples = if (isArchive(file)) BooleanArray((file.length() / STEP + 1).toInt()) else null
            val state = runCatching { classify(file, block, samples) }.getOrDefault(State.UNREADABLE)
            if (samples != null) noise[file.relativeTo(gameDir).invariantSeparatorsPath] = samples
            when (state) {
                State.GOOD -> return@forEach
                State.EMPTY -> ++empty
                State.PARTLY -> ++partly
                State.UNREADABLE -> ++unreadable
                State.WRONG_START -> ++wrongStart
            }
            if (firstBad == null) firstBad = file.relativeTo(gameDir).invariantSeparatorsPath
        }
        // When most of the game looks like noise, its data is packed too well for this test: say nothing.
        val all = noise.values.sumOf { it.size }
        val scrambled = if (noise.values.sumOf { list -> list.count { it } } * 2 > all) emptyList() else
            noise.mapNotNull { (name, list) -> stretch(list)?.let { Stretch(name, it.first * STEP, minOf((it.last + 1) * STEP, File(gameDir, name).length())) } }
        return Result(files, empty, partly, unreadable, firstBad ?: scrambled.firstOrNull()?.file, wrongStart, scrambled)
    }

    private fun isArchive(file: File) = file.extension.equals("cak", ignoreCase = true) && file.length() >= BIG

    /** First to last sample of the longest stretch of noise, or null. One other block per window is allowed. */
    internal fun stretch(noise: BooleanArray): IntRange? {
        var best: IntRange? = null
        var from = -1
        var last = -1
        for (at in 0..noise.size - WINDOW) {
            if ((at until at + WINDOW).count { noise[it] } < WINDOW - 1) continue
            if (from < 0 || at > last + 1) from = at
            last = at + WINDOW - 1
            if (best == null || last - from > best.last - best.first) best = from..last
        }
        val found = best ?: return null
        return found.first { noise[it] }..found.last { noise[it] }
    }

    internal fun isNoise(block: ByteArray): Boolean {
        val counts = IntArray(256)
        for (b in block) ++counts[b.toInt() and 255]
        val expected = block.size / 256.0
        return counts.sumOf { (it - expected) * (it - expected) } / expected < NOISE
    }

    private enum class State { GOOD, EMPTY, PARTLY, UNREADABLE, WRONG_START }

    private fun classify(file: File, block: ByteArray, noise: BooleanArray?): State = RandomAccessFile(file, "r").use { input ->
        var count = input.read(block, 0, HEAD)
        if (count <= 0) return@use State.UNREADABLE
        val pac = file.extension.equals("pac", ignoreCase = true)
        val marked = !file.extension.equals("cak", ignoreCase = true) || CAK_MARK.indices.all { it < count && block[it] == CAK_MARK[it] }
        if (!pac && input.length() >= BIG) {
            val state = sample(input, block, noise)
            return@use if (state == State.GOOD && !marked) State.WRONG_START else state
        }
        if (!allZero(block, count)) return@use State.GOOD
        do {
            count = input.read(block, 0, BLOCK)
        } while (count > 0 && allZero(block, count))
        // Other formats may really start with zeros; a .pac never does.
        if (count <= 0) State.EMPTY else if (pac) State.PARTLY else State.GOOD
    }

    private fun sample(input: RandomAccessFile, block: ByteArray, noise: BooleanArray?): State {
        var samples = 0
        var zero = 0
        // The header and the end (where such archives keep their directory) must have content.
        input.seek(0)
        input.readFully(block)
        var edgeEmpty = allZero(block, BLOCK)
        input.seek(input.length() - BLOCK)
        input.readFully(block)
        if (allZero(block, BLOCK)) edgeEmpty = true
        var at = 0L
        while (at + BLOCK <= input.length()) {
            input.seek(at)
            input.readFully(block)
            noise?.set(samples, isNoise(block))
            ++samples
            if (allZero(block, BLOCK)) ++zero
            at += STEP
        }
        return when {
            zero == samples -> State.EMPTY
            edgeEmpty || zero * 20 >= samples -> State.PARTLY // 5% or more
            else -> State.GOOD
        }
    }

    private fun allZero(block: ByteArray, count: Int): Boolean {
        for (i in 0 until count) if (block[i] != 0.toByte()) return false
        return true
    }

    private fun gigabytes(bytes: Long) = String.format(java.util.Locale.US, "%.2f GB", bytes / 1e9)

    /** Plain words for the launcher. */
    fun describe(result: Result): String = when {
        result.files == 0 -> "No game files were found in this folder."
        !result.damaged -> "All ${result.files} data files have content. No empty files found."
        else -> "DAMAGED: ${result.empty} of ${result.files} data files are empty" +
            (if (result.partlyEmpty > 0) ", ${result.partlyEmpty} more are partly empty" else "") +
            (if (result.unreadable > 0) ", ${result.unreadable} cannot be read" else "") +
            (if (result.wrongStart > 0) ", ${result.wrongStart} have the wrong data at the start" else "") +
            (if (result.scrambled.isEmpty()) "" else ", ${result.scrambled.size} have a scrambled part") +
            ". First one: ${result.firstBad}" +
            result.scrambled.joinToString("") { "\n${it.file}: scrambled from ${gigabytes(it.from)} to ${gigabytes(it.to)}" }
    }
}
