package com.gow3.android

import com.gow3.android.data.PkgRepairReport
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PkgRepairReportTest {
    @Test
    fun readsProgressAndSummary() {
        assertEquals(42, PkgRepairReport.percent("REPAIR-PROGRESS 42"))
        assertNull(PkgRepairReport.percent("REPAIR-FIXED pac/a.pac"))
        assertNull(PkgRepairReport.parse("Error: failed to open PKG file"))
        val fixed = PkgRepairReport.parse("REPAIR-FIXED pac/a.pac\nREPAIR-SUMMARY files=8 fixed=1 bytes=12288 bad=0 empty=0 failed=0\n")!!
        assertTrue(fixed.describe().startsWith("REPAIRED: 1 files"))
        val bad = PkgRepairReport.parse("REPAIR-BAD pac/b.pac at 0: corrupt\nREPAIR-SUMMARY files=8 fixed=0 bytes=0 bad=1 empty=2 failed=0")!!
        assertTrue(bad.describe().contains("PKG file itself is damaged") && bad.describe().contains("pac/b.pac"))
        assertTrue(bad.describe().contains("2 data files are empty inside the PKG"))
    }
}
