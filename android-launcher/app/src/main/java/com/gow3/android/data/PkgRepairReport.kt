package com.gow3.android.data

/** Reads what `orbis-pkg-util repair` prints (tools/android/bionic/orbis-repair.patch). */
internal data class PkgRepairReport(
    val files: Int, val fixed: Int, val bad: Int, val empty: Int, val failed: Int,
    val firstBad: String?, val firstEmpty: String?, val firstFailed: String?,
) {
    /** Plain words for the result window. */
    fun describe(): String = buildList {
        val clean = bad + empty + failed == 0
        add(when {
            fixed > 0 && clean -> "REPAIRED: $fixed files were fixed. The game folder now matches the PKG."
            fixed > 0 -> "$fixed files were fixed, but not everything could be repaired."
            clean -> "All $files files already match the PKG. Nothing was changed."
            else -> "Nothing could be repaired."
        })
        if (bad > 0) add("$bad files cannot be unpacked: the PKG file itself is damaged. Get a fresh copy of the PKG " +
            "from your own backup, then repair again. First one: $firstBad")
        if (empty > 0) add("$empty data files are empty inside the PKG, so this PKG was made from a damaged copy. " +
            "First one: $firstEmpty")
        if (failed > 0) add("$failed files in the game folder could not be opened or written (is the storage full?). " +
            "First one: $firstFailed")
    }.joinToString("\n\n")

    companion object {
        private val SUMMARY = Regex("""^REPAIR-SUMMARY files=(\d+) fixed=(\d+) bytes=\d+ bad=(\d+) empty=(\d+) failed=(\d+)$""")

        fun percent(line: String): Int? =
            if (line.startsWith("REPAIR-PROGRESS ")) line.substringAfter(' ').trim().toIntOrNull() else null

        fun parse(output: String): PkgRepairReport? {
            val lines = output.lines()
            val n = lines.firstNotNullOfOrNull { SUMMARY.find(it.trim()) }?.groupValues?.drop(1)?.map { it.toInt() } ?: return null
            fun first(kind: String) = lines.firstOrNull { it.startsWith("REPAIR-$kind ") }?.substringAfter(' ')
            return PkgRepairReport(n[0], n[1], n[2], n[3], n[4], first("BAD"), first("EMPTY"), first("FAILED"))
        }
    }
}
