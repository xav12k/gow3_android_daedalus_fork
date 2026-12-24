package com.gow3.android.data

import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.security.MessageDigest

/**
 * Checks a PKG before it is unpacked. The header holds the SHA-256 of the whole encrypted game image, so one read
 * through the file tells whether it is still the file its maker wrote. It cannot tell whether that maker's own
 * copy of the game was good.
 */
internal object PkgVerifier {
    enum class State { GOOD, DAMAGED, INCOMPLETE, NO_CHECKSUM, NOT_A_PKG }

    /** [emptyAt] is the file offset of the first 64 KiB of zeros: encrypted data never looks like that. */
    data class Result(val state: State, val title: String, val size: Long, val needed: Long, val emptyBytes: Long, val emptyAt: Long)

    private const val HEADER = 0x480
    private const val BLOCK = 0x10000
    private const val CHUNK = 64 * BLOCK

    fun run(pkg: File, onPercent: (Int) -> Unit = {}): Result = RandomAccessFile(pkg, "r").use { input ->
        val size = input.length()
        val header = ByteArray(HEADER)
        if (size < HEADER) return@use Result(State.NOT_A_PKG, "", size, 0, 0, -1)
        input.readFully(header)
        val fields = ByteBuffer.wrap(header) // big endian, like the format
        val title = String(header, 0x47, 9, Charsets.US_ASCII).filter { it.isLetterOrDigit() }
        val offset = fields.getLong(0x410)
        val length = fields.getLong(0x418)
        if (fields.getInt(0) != 0x7F434E54 || offset < HEADER || length <= 0 || length > (1L shl 40) || offset > (1L shl 40))
            return@use Result(State.NOT_A_PKG, title, size, 0, 0, -1)
        val needed = offset + length
        if (size < needed) return@use Result(State.INCOMPLETE, title, size, needed, 0, -1)
        val expected = header.copyOfRange(0x440, 0x460)

        val sha = MessageDigest.getInstance("SHA-256")
        val chunk = ByteArray(CHUNK)
        var done = 0L
        var emptyBytes = 0L
        var emptyAt = -1L
        var shown = -1
        input.seek(offset)
        while (done < length) {
            val want = minOf(CHUNK.toLong(), length - done).toInt()
            input.readFully(chunk, 0, want)
            sha.update(chunk, 0, want)
            var at = 0
            while (at < want) {
                val end = minOf(at + BLOCK, want)
                if (allZero(chunk, at, end)) {
                    if (emptyAt < 0) emptyAt = offset + done + at
                    emptyBytes += end - at
                }
                at = end
            }
            done += want
            val percent = (done * 100 / length).toInt()
            if (percent != shown) { shown = percent; onPercent(percent) }
        }
        val state = when {
            sha.digest().contentEquals(expected) -> State.GOOD
            allZero(expected, 0, expected.size) -> State.NO_CHECKSUM
            else -> State.DAMAGED
        }
        Result(state, title, size, needed, emptyBytes, emptyAt)
    }

    private fun allZero(data: ByteArray, from: Int, to: Int): Boolean {
        for (i in from until to) if (data[i] != 0.toByte()) return false
        return true
    }

    private fun gib(bytes: Long): String = String.format(java.util.Locale.US, "%.2f GB", bytes / 1073741824.0)

    /** Plain words for the result window. */
    fun describe(result: Result): String {
        val name = if (result.title.isEmpty()) "" else "Game: ${result.title}, ${gib(result.size)}\n\n"
        return name + when (result.state) {
            State.GOOD -> "PKG IS GOOD. Its checksum matches, so the file was not damaged while copying or downloading. " +
                "You can install it."
            State.DAMAGED -> "PKG IS DAMAGED. Its checksum does not match, so the file changed after it was made" +
                (if (result.emptyBytes > 0) " (${result.emptyBytes / 1048576} MB of it is empty, first at ${gib(result.emptyAt)})" else "") +
                ". Do not install it. Copy it again from your own backup."
            State.INCOMPLETE -> "PKG IS NOT COMPLETE. It has ${gib(result.size)} of ${gib(result.needed)}. " +
                "Copy it again from your own backup."
            State.NO_CHECKSUM -> "This PKG has no checksum inside, so it cannot be checked this way."
            State.NOT_A_PKG -> "This is not a PS4 game PKG that can be read."
        }
    }
}
