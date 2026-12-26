package com.gow3.android

import com.gow3.android.data.GameFileCheck
import com.gow3.android.data.LogArchive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.util.zip.ZipInputStream
import ro.cobrabm.fexdroid.GameLogs

class LogArchiveTest {

    private fun tempDir(): File {
        val dir = java.nio.file.Files.createTempDirectory("logarchive-test").toFile()
        dir.deleteOnExit()
        return dir
    }

    private fun makeLogs(root: File): File {
        val logs = File(root, "logs").apply { mkdirs() }
        File(logs, "android-game.log").writeText("Texture integrity: title=CUSA01623\n")
        val nested = File(logs, "turnip").apply { mkdirs() }
        File(nested, "driver.log").writeText("turnip main\n")
        return logs
    }

    private fun zipEntries(zip: File): Map<String, String> {
        val entries = HashMap<String, String>()
        ZipInputStream(zip.inputStream()).use { stream ->
            while (true) {
                val entry = stream.nextEntry ?: break
                if (entry.isDirectory) continue
                entries[entry.name] = stream.readBytes().toString(Charsets.UTF_8)
            }
        }
        return entries
    }

    private fun listFiles(dir: File): Map<String, String> {
        val root = dir.parentFile ?: dir
        return dir.walkTopDown().filter { it.isFile }
            .associate { it.relativeTo(root).invariantSeparatorsPath to it.readText() }
    }

    @Test
    fun `hasLogs is true for a non-empty logs tree`() {
        assertTrue(LogArchive.hasLogs(makeLogs(tempDir())))
    }

    @Test
    fun `hasLogs is false for missing and empty directories`() {
        val dir = tempDir()
        assertFalse(LogArchive.hasLogs(File(dir, "missing")))
        File(dir, "logs").mkdirs()
        assertFalse(LogArchive.hasLogs(File(dir, "logs")))
    }

    @Test
    fun `pack round-trips the logs tree contents`() {
        val dir = tempDir()
        val logs = makeLogs(dir)
        val zip = File(dir, "export.zip")
        LogArchive.pack(logs, zip)
        assertTrue(zip.isFile)
        assertEquals(listFiles(logs), zipEntries(zip))
    }

    @Test
    fun `pack keeps the logs prefix on every entry`() {
        val dir = tempDir()
        val zip = File(dir, "export.zip")
        LogArchive.pack(makeLogs(dir), zip)
        val entries = zipEntries(zip).keys
        assertTrue(entries.contains("logs/android-game.log"))
        assertTrue(entries.contains("logs/turnip/driver.log"))
        assertTrue(entries.all { it.startsWith("logs/") })
    }

    @Test
    fun `pack does not modify the source log files`() {
        val dir = tempDir()
        val logs = makeLogs(dir)
        val before = listFiles(logs)
        LogArchive.pack(logs, File(dir, "export.zip"))
        assertEquals(before, listFiles(logs))
    }

    @Test
    fun `stamp uses the yyyyMMdd-HHmmss layout`() {
        assertTrue(LogArchive.stamp().matches(Regex("""\d{8}-\d{6}""")))
    }

    @Test
    fun shortTextDropsDumpsAndKeepsBothEnds() {
        val log = File(tempDir(), "android-game.log")
        val middle = "Game check: EMPTY FILE, 1 bytes of zeros: pac/a.pac\nGame check (whole game): 9 pac files\n" + (1..4000).joinToString("\n") { "Runtime: open(/app0/file$it.pac) -> fd 3" }
        log.writeText("first line\nCODE 10:00ff\nMEM sp4 0:00\nGame folder: a.pac 5 bytes\nRuntime: memory pool range reserved at 0x1\nCODE64 d90000:AAAA\n$middle\nArchive read: a.cak 16 @0 -> 16 00\nGuest fault at the end")
        val text = LogArchive.shortText(log, 10_000)
        assertTrue(text.length <= 10_000)
        assertTrue(text.startsWith("Game check (whole game): 9 pac files\nArchive read: a.cak 16 @0 -> 16 00\nfirst line\n"))
        assertFalse(text.contains("EMPTY FILE"))
        assertTrue(text.endsWith("Guest fault at the end"))
        assertFalse(text.contains("CODE64") || text.contains("MEM sp4") || text.contains("a.pac") || text.contains("memory pool range"))
        assertTrue(text.contains("CODE 10"))
    }

    @Test
    fun olderLogsAreKeptAndTheUsefulOneIsCopied() {
        val logs = File(tempDir(), "logs").apply { mkdirs() }
        fun start(text: String) {
            GameLogs.keepOlder(logs)
            GameLogs.file(logs, 0).writeText(text)
        }
        assertEquals(null, LogArchive.shortTextOf(logs))
        start("match\n2K23 damaged data: MDL! left out\nStall: 90 ms\n       1 draws\nMissing object 1: access to 0x0")
        assertEquals("Missing object 1: access to 0x0\nmatch\n2K23 damaged data: MDL! left out", LogArchive.shortTextOf(logs))
        start("only the menu")
        val copied = LogArchive.shortTextOf(logs)!!
        assertTrue(copied.startsWith("Log of an earlier start (android-game-1.log)"))
        assertTrue(copied.contains("Missing object 1"))
        start("next\nStatus: 60 s, 30.0 frames per second")
        assertTrue(LogArchive.shortTextOf(logs)!!.startsWith("next"))
        start("AOT: translating the game once for this phone (armv8.2, 3 at a time)\nAOT: 5 % after 1.0 minutes")
        assertTrue(LogArchive.shortTextOf(logs)!!.startsWith("AOT: translating"))
        for (i in 1..9) start("start $i")
        assertEquals("start 9", LogArchive.shortTextOf(logs))
        assertEquals((0..4).map { "start ${9 - it}" }, (0..4).map { GameLogs.file(logs, it).readText() })
        assertEquals(5, logs.listFiles()!!.size)
    }

    @Test
    fun measurementsOfAMatchStayInTheCopiedLog() {
        val log = File(tempDir(), "android-game.log")
        val filler = (1..4000).joinToString("\n") { "Frame stats: $it" }
        log.writeText("start\n$filler\nSpeed test: as now 20.0 FPS\nother\nGPU profile: 40 ms/frame\n  17.0 ms/frame pass\n" +
            "CPU profile: x\nCPU SAMPLES AAAA\n  not of it\n$filler\nend")
        val text = LogArchive.shortText(log, 20_000)
        assertTrue(text.startsWith("Speed test: as now 20.0 FPS\nGPU profile: 40 ms/frame\n  17.0 ms/frame pass\nCPU profile: x\n"))
        assertFalse(text.contains("CPU SAMPLES"))
        assertTrue(text.endsWith("end"))
    }

    @Test
    fun heatLineTellsTemperatureAndClocks() {
        val cpu = File(tempDir(), "cpufreq")
        for ((name, now, allowed) in listOf(Triple("policy0", 1_804_800, 1_804_800), Triple("policy4", 1_000_000, 1_500_000))) {
            File(cpu, name).mkdirs()
            File(cpu, "$name/scaling_cur_freq").writeText("$now\n")
            File(cpu, "$name/scaling_max_freq").writeText("$allowed\n")
        }
        File(cpu, "policy4/cpuinfo_max_freq").writeText("2496000\n")
        val clocks = GameLogs.clocks(cpu, File("/none"))
        assertEquals("processor MHz 1804 (allowed 1804 of ?) / 1000 (allowed 1500 of 2496)", clocks)
        assertEquals("Status: battery 43.5 C, charging, heat level moderate, $clocks", GameLogs.heat(435, true, 2, clocks))
        assertEquals("Status: battery ? C, heat level ?", GameLogs.heat(0, false, -1, GameLogs.clocks(File("/none"), File("/none"))))
    }

    @Test
    fun statusLinesGetTheFreeMemory() {
        val info = File(tempDir(), "meminfo").apply { writeText("MemTotal: 8388608 kB\nMemAvailable:    2097152 kB\nSwapFree:  1024 kB\n") }
        assertEquals("Status: 10 s, 30.0 frames per second, phone memory free: 2048 of 8192 MiB and 1 MiB swap",
            GameLogs.withMemory("Status: 10 s, 30.0 frames per second", info))
        assertEquals("Runtime: x", GameLogs.withMemory("Runtime: x", info))
        assertEquals("Status: 1 s, 1 frames per second", GameLogs.withMemory("Status: 1 s, 1 frames per second", File("/none")))
        assertEquals("low memory of the phone", GameLogs.reason(3))
    }

    @Test
    fun gameFileCheckFindsScrambledPart() {
        val game = tempDir()
        val mib = 1024 * 1024
        val random = java.util.Random(7)
        // Packed data: not every byte value equally often.
        val packed = ByteArray(mib) { (random.nextInt(256) and random.nextInt(1024)).toByte() }
        val noise = ByteArray(mib).also(random::nextBytes)
        fun write(name: String, noisy: IntRange) = File(game, name).outputStream().use { out ->
            for (i in 0 until 200) {
                val part = (if (i in noisy) noise else packed).copyOf()
                if (i == 0) "FDIR".forEachIndexed { k, c -> part[k] = c.code.toByte() }
                out.write(part)
            }
        }
        write("bakedfile51.cak", IntRange.EMPTY)
        write("bakedfile52.cak", 100..199)
        write("bakedfile54.cak", 50..60)
        val result = GameFileCheck.run(game)
        assertEquals(listOf(GameFileCheck.Stretch("bakedfile52.cak", 100L * mib, 200L * mib)), result.scrambled)
        assertTrue(result.damaged)
        val text = GameFileCheck.describe(result)
        assertTrue(text, text.contains("bakedfile52.cak: scrambled from 0.10 GB to 0.21 GB"))
    }

    @Test
    fun gameFileCheckFindsEmptyFiles() {
        val game = tempDir()
        val pac = File(game, "pac/menu").apply { mkdirs() }
        File(pac, "good.pac").writeText("EPK8 data")
        File(pac, "empty.pac").writeBytes(ByteArray(12288))
        File(pac, "late.pac").writeBytes(ByteArray(70000).also { it[69999] = 1 })
        File(pac, "note.txt").writeBytes(ByteArray(10))
        File(game, "sce_sys").mkdirs()
        File(game, "sce_sys/zero.bin").writeBytes(ByteArray(100))
        val big = ByteArray(40 * 1024 * 1024) { (it % 251 + 1).toByte() }
        "FDIR".forEachIndexed { i, c -> big[i] = c.code.toByte() }
        File(game, "good.cak").writeBytes(big)
        big[0] = 'X'.code.toByte()
        File(game, "scrambled.cak").writeBytes(big)
        big.fill(0, 8 * 1024 * 1024, 20 * 1024 * 1024)
        File(game, "hole.cak").writeBytes(big)
        big.fill(1)
        big.fill(0, big.size - 65536, big.size)
        File(game, "tail.cak").writeBytes(big)
        val result = GameFileCheck.run(game)
        assertEquals(8, result.files) // sce_sys is left out
        assertEquals(1, result.wrongStart) // scrambled.cak
        assertEquals(2, result.empty) // empty.pac and note.txt
        assertEquals(3, result.partlyEmpty) // late.pac, hole.cak and tail.cak
        assertEquals(0, result.unreadable)
        assertTrue(result.damaged)
    }

    @Test
    fun shortTextPutsSkippedShadersFirstAndLeavesTheirCodeOut() {
        val log = File.createTempFile("runtime", ".log")
        try {
            log.writeText(
                "first line\nRuntime: direct allocation offset=0x0, size=65536 bytes, type=0\n" +
                    "Runtime: mapped direct memory 0x100, size=65536, prot=0x32\n" +
                    "SHADER CODE 1 00000 beeb03ff\nBAD SHADER 1: cs 0x1, 64 bytes, skipped: x\nlast line\n"
            )
            assertEquals(
                "BAD SHADER 1: cs 0x1, 64 bytes, skipped: x\nfirst line\nlast line", LogArchive.shortText(log)
            )
        } finally {
            log.delete()
        }
    }
}
