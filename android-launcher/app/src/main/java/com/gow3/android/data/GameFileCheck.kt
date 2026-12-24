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
        val wrongStart: Int = 0,
    ) {
        val damaged: Boolean get() = empty + partlyEmpty + unreadable + wrongStart > 0
    }

    /** Every .cak archive starts with this; the game leaves out one that does not. */
    private val CAK_MARK = "FDIR".toByteArray(Charsets.US_ASCII)

    private const val HEAD = 4096
    private const val BLOCK = 65536
    /** Big archives are not read whole: one block out of every [STEP] bytes is enough to find a damaged stretch. */
    private const val BIG = 16L * 1024 * 1024
    private const val STEP = 4L * 1024 * 1024

    /** Reads the start of every data file. Only files that start with zeros are read further; big ones are sampled. */
    fun run(gameDir: File): Result {
        var files = 0
        var empty = 0
        var partly = 0
        var unreadable = 0
        var wrongStart = 0
        var firstBad: String? = null
        val block = ByteArray(BLOCK)
        gameDir.walkTopDown().onEnter { it.name != "sce_sys" }.filter { it.isFile && it.length() > 0 }.forEach { file ->
            ++files
            when (runCatching { classify(file, block) }.getOrDefault(State.UNREADABLE)) {
                State.GOOD -> return@forEach
                State.EMPTY -> ++empty
                State.PARTLY -> ++partly
                State.UNREADABLE -> ++unreadable
                State.WRONG_START -> ++wrongStart
            }
            if (firstBad == null) firstBad = file.relativeTo(gameDir).invariantSeparatorsPath
        }
        return Result(files, empty, partly, unreadable, firstBad, wrongStart)
    }

    private enum class State { GOOD, EMPTY, PARTLY, UNREADABLE, WRONG_START }

    private fun classify(file: File, block: ByteArray): State = RandomAccessFile(file, "r").use { input ->
        var count = input.read(block, 0, HEAD)
        if (count <= 0) return@use State.UNREADABLE
        val pac = file.extension.equals("pac", ignoreCase = true)
        val marked = !file.extension.equals("cak", ignoreCase = true) || CAK_MARK.indices.all { it < count && block[it] == CAK_MARK[it] }
        if (!pac && input.length() >= BIG) {
            val state = sample(input, block)
            return@use if (state == State.GOOD && !marked) State.WRONG_START else state
        }
        if (!allZero(block, count)) return@use State.GOOD
        do {
            count = input.read(block, 0, BLOCK)
        } while (count > 0 && allZero(block, count))
        // Other formats may really start with zeros; a .pac never does.
        if (count <= 0) State.EMPTY else if (pac) State.PARTLY else State.GOOD
    }

    private fun sample(input: RandomAccessFile, block: ByteArray): State {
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

    /** Plain words for the launcher. */
    fun describe(result: Result): String = when {
        result.files == 0 -> "No game files were found in this folder."
        !result.damaged -> "All ${result.files} data files have content. No empty files found."
        else -> "DAMAGED: ${result.empty} of ${result.files} data files are empty" +
            (if (result.partlyEmpty > 0) ", ${result.partlyEmpty} more are partly empty" else "") +
            (if (result.unreadable > 0) ", ${result.unreadable} cannot be read" else "") +
            (if (result.wrongStart > 0) ", ${result.wrongStart} have the wrong data at the start" else "") +
            ". First one: ${result.firstBad}"
    }
}
