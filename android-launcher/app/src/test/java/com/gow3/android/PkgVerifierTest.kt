package com.gow3.android

import com.gow3.android.data.PkgVerifier
import com.gow3.android.data.PkgVerifier.State
import java.io.File
import java.nio.ByteBuffer
import java.security.MessageDigest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PkgVerifierTest {
    private fun pkg(change: (ByteArray) -> ByteArray = { it }): File {
        val offset = 0x2000
        val image = ByteArray(5 * 1024 * 1024 + 123) { (it * 31 + it / 7 + 1).toByte() }
        val all = ByteArray(offset + image.size)
        ByteBuffer.wrap(all).apply {
            putInt(0, 0x7F434E54)
            putLong(0x410, offset.toLong())
            putLong(0x418, image.size.toLong())
        }
        "UP1001-CUSA34179_00-TESTTESTTESTTEST".toByteArray().copyInto(all, 0x40)
        MessageDigest.getInstance("SHA-256").digest(image).copyInto(all, 0x440)
        image.copyInto(all, offset)
        return File.createTempFile("check", ".pkg").apply { deleteOnExit(); writeBytes(change(all)) }
    }

    @Test
    fun goodDamagedAndIncomplete() {
        val percents = mutableListOf<Int>()
        val good = PkgVerifier.run(pkg()) { percents += it }
        assertEquals(State.GOOD, good.state)
        assertEquals("CUSA34179", good.title)
        assertEquals(0L, good.emptyBytes)
        assertEquals(100, percents.last())
        val hole = PkgVerifier.run(pkg { it.fill(0, 0x2000 + 0x100000, 0x2000 + 0x140000); it })
        assertEquals(State.DAMAGED, hole.state)
        assertEquals(0x40000L, hole.emptyBytes)
        assertEquals(0x102000L, hole.emptyAt)
        assertEquals(State.DAMAGED, PkgVerifier.run(pkg { it[0x300000] = (it[0x300000] + 1).toByte(); it }).state)
        assertEquals(State.INCOMPLETE, PkgVerifier.run(pkg { it.copyOf(it.size - 1) }).state)
        assertEquals(State.NO_CHECKSUM, PkgVerifier.run(pkg { it.fill(0, 0x440, 0x460); it }).state)
        assertEquals(State.NOT_A_PKG, PkgVerifier.run(pkg { it[0] = 0; it }).state)
        assertTrue(PkgVerifier.describe(good).contains("PKG IS GOOD"))
    }
}
