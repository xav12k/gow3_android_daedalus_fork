package com.gow3.android.data

import java.io.File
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
    const val COPY_LIMIT = 60_000
    private const val COPY_HEAD = 8_000
    private const val COPY_LINE = 300

    /**
     * A short version of [log] for the clipboard: the raw code and memory dumps and the memory pool chatter are
     * left out, long lines are cut, and when it is still too long the middle goes, because the start (phone,
     * driver, settings) and the end (the crash) matter most. The result of the game file check is moved to the
     * top, without its list of files. The full log goes out through share or export.
     */
    fun shortText(log: File, limit: Int = COPY_LIMIT): String {
        val (check, lines) = log.useLines { all ->
            all.filterNot {
                it.startsWith("CODE ") || it.startsWith("MEM ") || it.startsWith("Runtime: memory pool range ") ||
                    it.startsWith("Game check: EMPTY FILE") || it.startsWith("Game check: starts with zeros")
            }
                .map { if (it.length > COPY_LINE) it.take(COPY_LINE) + "…" else it }
                .partition { it.startsWith("Game check") || it.startsWith("Game folder: ") && " holds " in it }
        }
        val text = (check.take(40) + lines).joinToString("\n")
        if (text.length <= limit) return text
        val head = text.take(minOf(COPY_HEAD, limit / 4)).substringBeforeLast('\n')
        val note = "\n\n[... middle left out, share the logs for the full file ...]\n\n"
        val tail = text.takeLast(limit - head.length - note.length).substringAfter('\n')
        return head + note + tail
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