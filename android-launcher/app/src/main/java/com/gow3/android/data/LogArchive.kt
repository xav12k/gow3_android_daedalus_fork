package com.gow3.android.data

import java.io.File
import ro.cobrabm.fexdroid.GameLogs
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/**
 * 纯日志归档逻辑：将 launcher 运行时的 `logs/` 目录树打包成 `.zip`，条目保留
 * `logs/` 前缀（例如 `logs/android-game.log`）。
 *
 * 保持不依赖 Android，以便宿主端 JVM 测试可以直接验证它，与 [SaveArchive]
 * 思路一致。导出是只读的：日志目录树绝不会被修改、截断或删除，只对打包时
 * 已存在于磁盘上的文件做快照。
 */
internal object LogArchive {

    private const val ROOT = "logs"

    /** 当目录中至少含一个日志文件时为 true。 */
    fun hasLogs(logs: File): Boolean =
        logs.isDirectory && logs.walkTopDown().any { it.isFile }

    /** `yyyyMMdd-HHmmss`，与存档导出使用相同的时间戳格式。 */
    fun stamp(now: Date = Date()): String = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(now)

    /** Longest text put on the clipboard: Android refuses a transaction near 1 MB (two bytes per character). */
    const val COPY_LIMIT = 80_000
    private const val COPY_HEAD = 8_000
    private const val COPY_LINE = 300
    private const val COPY_SHADERS = 60
    private const val COPY_ARCHIVES = 80
    private const val COPY_MISSING = 200
    private const val COPY_MEASURED = 130
    private val MEASURED = listOf("AOT", "Speed test: ", "GPU profile", "CPU profile: ", "Wait profile: ", "Pixels: ", "Pictures: ", "Steady FPS: ", "Frame generation: ", "2K23 picture: ", "2K23 time: ", "2K23 rate: ", "2K23 loading: ", "2K23 tasks:", "Clock users: ",
        "Picture: ", "Two drawing threads", "The game stopped with two")
    /** Lines that are long or many and only useful in the complete log. */
    private val SKIPPED = listOf(
        "MEM sp", "MEM vt", "SHADER CODE ", "CPU SAMPLES ", "Scene native read", "Scene fill", "Scene resolve", "CODE64 ", "Runtime: memory pool range ",
        "Runtime: direct allocation offset=", "Runtime: mapped direct memory ",
        "Game check: EMPTY FILE", "Game check: starts with zeros", "Runtime: reserved virtual range ", "MISSING: ",
        "GPU [Render.Vulkan] <Warning> vk_instance.cpp:", "Runtime: open(/app0/sound/",
        "Stall: ", "       ", "Texture helper: ", "Compiler stats: ", "2K23 owner ", "Scene pass: reduced 1",
        "2K23 model: ", "2K23 task: ", "Runtime: semaphore id=", "Clock user: ", "Clock number: ", "Clock place: ", "Name: ",
    )

    /**
     * A short version of [log] for the clipboard: the deeper memory dumps and the memory chatter are left out,
     * long lines are cut (not the memory dumps), and when it is still too long the middle goes, because the start
     * (phone, driver, settings) and the end (the crash) matter most. The result of the game file check is moved
     * to the top, without its list of files. The full log goes out through share or export.
     */
    fun shortText(log: File, limit: Int = COPY_LIMIT): String {
        val lines = log.useLines { all ->
            all.filterNot { line ->
                SKIPPED.any(line::startsWith) || line.startsWith("Game folder: ") && " holds " !in line
            }
                .map { if (it.length > COPY_LINE && !it.startsWith("MEM ") && !it.startsWith("Frame stats: ") && !it.startsWith("Speed test: ") && !it.startsWith("CPU profile: ")) it.take(COPY_LINE) + "…" else it }.toList()
        }
        // What matters most goes first: shaders that were left out, then the state of the game files.
        val (shaders, others) = lines.partition { it.startsWith("BAD SHADER") }
        val (check, rest) = others.partition {
            it.startsWith("Game check") || it.startsWith("Game folder: ") && " holds " in it
        }
        // Then how the game read the headers of its big archives.
        val (archives, played) = rest.partition { it.startsWith("Archive read: ") }
        // And every place of the game that needed data which is not there: a long match must not push them out.
        val (missing, running) = played.partition { it.startsWith("Missing object ") }
        // The measurements of a match come once, early in it: a long match must not push them out either.
        val (measured, remaining) = measurements(running)
        val first = shaders.take(COPY_SHADERS) + check.take(40) + archives.take(COPY_ARCHIVES) + missing.take(COPY_MISSING) +
            measured.take(COPY_MEASURED)
        val text = (first + remaining).joinToString("\n")
        if (text.length <= limit) return text
        val head = text.take(minOf(COPY_HEAD + first.sumOf { it.length + 1 }, limit / 3)).substringBeforeLast('\n')
        val note = "\n\n[... middle left out, share the logs for the full file ...]\n\n"
        val tail = text.takeLast(limit - head.length - note.length).substringAfter('\n')
        return head + note + tail
    }

    /** The speed test, the list of the costly passes with its indented lines, who waits: apart from the other lines. */
    private fun measurements(lines: List<String>): Pair<List<String>, List<String>> {
        var inside = false
        return lines.partition { line ->
            inside = MEASURED.any(line::startsWith) || inside && line.startsWith("  ")
            inside
        }
    }

    /** Signs that a start got far enough to tell something: a crash, an end, a minute of play, or the translation of the game. */
    private val TELLING = listOf("Guest fault", "Host fault", "Fault (signal", "Missing object ", "2K23 damaged data:", "Status: 60 s", "STOP:",
        "AOT: translating")

    /**
     * The newest log that tells something, or the newest one: after a crash the game is often started again before
     * the log is copied, and that short start says nothing.
     */
    fun mostUseful(folder: File): File? {
        val logs = (0..GameLogs.OLDER).map { GameLogs.file(folder, it) }.filter { it.isFile && it.length() > 0L }
        return logs.firstOrNull { log ->
            log.useLines { lines -> lines.any { line -> TELLING.any(line::startsWith) } }
        } ?: logs.firstOrNull()
    }

    /** [shortText] of the most useful log, with a note when it is not the newest one. */
    fun shortTextOf(folder: File): String? {
        val log = mostUseful(folder) ?: return null
        if (log.name == GameLogs.NEWEST) return shortText(log)
        val note = "Log of an earlier start (${log.name}), the newest one is short and has no problem in it\n"
        return note + shortText(log, COPY_LIMIT - note.length)
    }

    /** 将整个 [logs] 目录树写入 [target] 的 zip，条目保留 `logs/` 前缀。 */
    fun pack(logs: File, target: File) {
        val root = logs.parentFile ?: throw IllegalStateException("logs has no parent directory")
        ZipOutputStream(target.outputStream().buffered()).use { zip ->
            logs.walkTopDown().forEach { file ->
                val relative = file.relativeTo(root).invariantSeparatorsPath
                if (file.isDirectory) {
                    zip.putNextEntry(ZipEntry("$relative/"))
                    zip.closeEntry()
                } else {
                    zip.putNextEntry(ZipEntry(relative))
                    file.inputStream().use { it.copyTo(zip) }
                    zip.closeEntry()
                }
            }
        }
    }
}