package com.gow3.android.data

import java.io.File
import java.io.RandomAccessFile

/**
 * Looks for data files that hold only zeros. A bad dump or a bad unpack leaves such files behind: they have the
 * right name and size but no content, and the game then crashes far away from the cause.
 */
internal object GameFileCheck {
    data class Result(val files: Int, val empty: Int, val partlyEmpty: Int, val unreadable: Int, val firstBad: String?) {
        val damaged: Boolean get() = empty + partlyEmpty + unreadable > 0
    }

    private const val HEAD = 4096
    private const val BLOCK = 65536

    /** Reads the start of every .pac below [gameDir]/pac. Only files that start with zeros are read further. */
    fun run(gameDir: File): Result {
        var files = 0
        var empty = 0
        var partly = 0
        var unreadable = 0
        var firstBad: String? = null
        val block = ByteArray(BLOCK)
        File(gameDir, "pac").walkTopDown().filter { it.isFile && it.extension.equals("pac", ignoreCase = true) }.forEach { file ->
            ++files
            when (runCatching { classify(file, block) }.getOrDefault(State.UNREADABLE)) {
                State.GOOD -> return@forEach
                State.EMPTY -> ++empty
                State.PARTLY -> ++partly
                State.UNREADABLE -> ++unreadable
            }
            if (firstBad == null) firstBad = file.relativeTo(gameDir).invariantSeparatorsPath
        }
        return Result(files, empty, partly, unreadable, firstBad)
    }

    private enum class State { GOOD, EMPTY, PARTLY, UNREADABLE }

    private fun classify(file: File, block: ByteArray): State = RandomAccessFile(file, "r").use { input ->
        var count = input.read(block, 0, HEAD)
        if (count <= 0) return@use State.UNREADABLE
        if (!allZero(block, count)) return@use State.GOOD
        do {
            count = input.read(block, 0, BLOCK)
        } while (count > 0 && allZero(block, count))
        if (count <= 0) State.EMPTY else State.PARTLY
    }

    private fun allZero(block: ByteArray, count: Int): Boolean {
        for (i in 0 until count) if (block[i] != 0.toByte()) return false
        return true
    }

    /** Plain words for the launcher. */
    fun describe(result: Result): String = when {
        result.files == 0 -> "No game data files (.pac) were found in this folder."
        !result.damaged -> "All ${result.files} data files have content. No empty files found."
        else -> "DAMAGED: ${result.empty} of ${result.files} data files are empty" +
            (if (result.partlyEmpty > 0) ", ${result.partlyEmpty} more have an empty start" else "") +
            (if (result.unreadable > 0) ", ${result.unreadable} cannot be read" else "") +
            ". First one: ${result.firstBad}"
    }
}
