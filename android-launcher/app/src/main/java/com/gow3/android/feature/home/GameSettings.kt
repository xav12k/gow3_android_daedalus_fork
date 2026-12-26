package com.gow3.android.feature.home

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.data.LaunchParam
import com.gow3.android.data.LaunchParams

/** Colours of the in-game style settings page: light grey, dark ink, pink selection. */
internal object SettingsColors {
    val page = Color(0xFFF1ECE0)
    val pageDark = Color(0xFFE2D8C2)
    val header = Color(0xFFF6F6F7)
    val row = Color(0xFFFFFFFF)
    val line = Color(0xFF2A2A30)
    val ink = Color(0xFF1A1204)
    val muted = Color(0xFF6C6C75)
    val faint = Color(0xFFB4B4BC)
    val pink = Color(0xFF9A6200) // the accent: dark gold in this design
}

/** Which row of a settings list is selected (thick pink border). */
internal class RowFocus(initial: String?) {
    var id by mutableStateOf(initial)
}

@Composable
internal fun rememberRowFocus(initial: String?) = remember { RowFocus(initial) }

// ---------------------------------------------------------------------------------------------
// Frame: header with L1/R1 badges, centred tabs with a pink underline, close button, watermark.
// ---------------------------------------------------------------------------------------------

@Composable
internal fun SettingsFrame(
    tabs: List<String>,
    selected: Int,
    onSelect: (Int) -> Unit,
    onClose: () -> Unit,
    content: @Composable BoxScope.() -> Unit,
) {
    Box(
        Modifier
            .fillMaxSize()
            .background(Brush.verticalGradient(listOf(SettingsColors.page, SettingsColors.pageDark))),
    ) {
        Text(
            "SETTINGS",
            color = Color(0x16000000),
            fontSize = 120.sp,
            fontWeight = FontWeight.Black,
            fontStyle = FontStyle.Italic,
            letterSpacing = 4.sp,
            maxLines = 1,
            modifier = Modifier.align(Alignment.BottomEnd).padding(end = 18.dp, bottom = 0.dp),
        )
        Column(Modifier.fillMaxSize().safeDrawingPadding()) {
            Row(
                Modifier
                    .fillMaxWidth()
                    .background(SettingsColors.header)
                    .drawBehind {
                        drawRect(
                            SettingsColors.line.copy(alpha = 0.55f),
                            Offset(0f, size.height - 1.dp.toPx()),
                            Size(size.width, 1.dp.toPx()),
                        )
                    }
                    .padding(horizontal = 12.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Badge("L1")
                Box(Modifier.weight(1f), contentAlignment = Alignment.Center) {
                    Row(
                        Modifier.horizontalScroll(rememberScrollState()),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        tabs.forEachIndexed { index, label -> HeaderTab(label, index == selected) { onSelect(index) } }
                    }
                }
                Badge("R1")
                Spacer(Modifier.width(10.dp))
                Box(
                    Modifier
                        .size(34.dp)
                        .border(2.dp, SettingsColors.ink, RoundedCornerShape(3.dp))
                        .clip(RoundedCornerShape(3.dp))
                        .clickable(onClick = onClose),
                    contentAlignment = Alignment.Center,
                ) {
                    Text("✕", color = SettingsColors.ink, fontSize = 16.sp, fontWeight = FontWeight.Black)
                }
            }
            Box(Modifier.weight(1f).fillMaxWidth(), content = content)
        }
    }
}

@Composable
private fun Badge(text: String) {
    Box(
        Modifier
            .clip(RoundedCornerShape(5.dp))
            .background(SettingsColors.ink)
            .padding(horizontal = 9.dp, vertical = 4.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(text, color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.Black)
    }
}

@Composable
private fun HeaderTab(label: String, active: Boolean, onClick: () -> Unit) {
    Box(
        Modifier
            .clickable(onClick = onClick)
            .drawBehind {
                if (active) {
                    drawRect(
                        SettingsColors.pink,
                        Offset(10.dp.toPx(), size.height - 3.dp.toPx()),
                        Size(size.width - 20.dp.toPx(), 3.dp.toPx()),
                    )
                }
            }
            .padding(horizontal = 15.dp, vertical = 17.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label.uppercase(),
            color = if (active) SettingsColors.ink else SettingsColors.muted,
            fontSize = 13.sp,
            fontWeight = FontWeight.Black,
            fontStyle = FontStyle.Italic,
            letterSpacing = 1.sp,
            maxLines = 1,
        )
    }
}

// ---------------------------------------------------------------------------------------------
// List + rows
// ---------------------------------------------------------------------------------------------

@Composable
internal fun SettingsList(content: @Composable ColumnScope.() -> Unit) {
    Column(
        Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(start = 28.dp, end = 28.dp, top = 16.dp, bottom = 24.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
        content = content,
    )
}

@Composable
internal fun SettingsHeading(text: String) {
    Text(
        text.uppercase(),
        color = SettingsColors.pink,
        fontSize = 11.sp,
        fontWeight = FontWeight.Black,
        letterSpacing = 2.sp,
        modifier = Modifier.padding(start = 4.dp, top = 6.dp),
    )
}

@Composable
internal fun SettingsRow(
    id: String,
    focus: RowFocus,
    title: String,
    subtitle: String? = null,
    onTap: (() -> Unit)? = null,
    trailing: @Composable RowScope.() -> Unit,
) {
    val focused = focus.id == id
    val shape = RoundedCornerShape(3.dp)
    Row(
        Modifier
            .fillMaxWidth()
            .then(
                if (focused) Modifier.shadow(12.dp, shape, ambientColor = SettingsColors.pink, spotColor = SettingsColors.pink)
                else Modifier,
            )
            .clip(shape)
            .background(SettingsColors.row)
            .border(if (focused) 3.dp else 1.dp, if (focused) SettingsColors.pink else SettingsColors.line.copy(alpha = 0.75f), shape)
            .clickable {
                focus.id = id
                onTap?.invoke()
            }
            .heightIn(min = 54.dp)
            .padding(horizontal = 16.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Column(Modifier.weight(0.42f)) {
            Text(
                title.uppercase(),
                color = SettingsColors.ink,
                fontSize = 14.sp,
                fontWeight = FontWeight.Black,
                fontStyle = FontStyle.Italic,
                letterSpacing = 0.8.sp,
                maxLines = 2,
            )
            if (subtitle != null) {
                Text(
                    subtitle,
                    color = SettingsColors.muted,
                    fontSize = 11.sp,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 2.dp),
                )
            }
        }
        Box(Modifier.weight(0.58f), contentAlignment = Alignment.CenterEnd) {
            Row(
                Modifier.horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically,
                content = trailing,
            )
        }
    }
}

/** One choice of a segmented row; the selected one is a dark box with a pink underline. */
@Composable
internal fun Segment(label: String, selected: Boolean, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = RoundedCornerShape(2.dp)
    Box(
        Modifier
            .clip(shape)
            .then(
                if (selected) Modifier.background(SettingsColors.ink)
                else Modifier.border(1.dp, SettingsColors.faint, shape),
            )
            .clickable(enabled = enabled, onClick = onClick)
            .drawBehind {
                if (selected) {
                    drawRect(SettingsColors.pink, Offset(0f, size.height - 3.dp.toPx()), Size(size.width, 3.dp.toPx()))
                }
            }
            .padding(horizontal = 14.dp, vertical = 9.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = when {
                selected -> Color.White
                enabled -> SettingsColors.ink
                else -> SettingsColors.faint
            },
            fontSize = 12.5.sp,
            fontWeight = FontWeight.Bold,
            textAlign = TextAlign.Center,
            maxLines = 1,
        )
    }
}

@Composable
internal fun SegmentRow(
    id: String,
    focus: RowFocus,
    title: String,
    options: List<Pair<String, String>>,
    current: String?,
    subtitle: String? = null,
    onPick: (String) -> Unit,
) {
    SettingsRow(id, focus, title, subtitle) {
        options.forEach { (value, label) -> Segment(label, value == current) { focus.id = id; onPick(value) } }
    }
}

/** A row from the launcher's existing parameter table, shown as segments. */
@Composable
internal fun ParamSegmentRow(
    key: String,
    title: String,
    ini: Map<String, String>,
    focus: RowFocus,
    only: Set<String>? = null,
    subtitle: String? = null,
    save: (String, String) -> Unit,
) {
    val context = LocalContext.current
    val param: LaunchParam = LaunchParams.all.firstOrNull { it.key == key } ?: return
    val options = param.options
        .filter { only == null || it.value in only }
        .map { it.value to context.getString(it.labelRes) }
    SegmentRow(key, focus, title, options, LaunchParams.valueOf(ini, param), subtitle) { save(key, it) }
}

@Composable
internal fun ActionRow(
    id: String,
    focus: RowFocus,
    title: String,
    subtitle: String?,
    button: String,
    enabled: Boolean = true,
    onClick: () -> Unit,
) {
    SettingsRow(id, focus, title, subtitle) {
        Segment(button, selected = enabled, enabled = enabled) { focus.id = id; onClick() }
    }
}

@Composable
internal fun SettingsNote(text: String) {
    Text(
        text,
        color = SettingsColors.muted,
        fontSize = 12.sp,
        lineHeight = 17.sp,
        modifier = Modifier.padding(horizontal = 6.dp, vertical = 4.dp),
    )
}

// ---------------------------------------------------------------------------------------------
// Quick presets (same numbers as the design: FAST and BALANCED, anything else is CUSTOM).
// ---------------------------------------------------------------------------------------------

internal data class QuickPreset(
    val id: String,
    val label: String,
    val resolution: String,
    val fps: String,
    val queue: String,
)

internal val QuickPresets = listOf(
    QuickPreset("fast", "FAST", "540p", "30", "2"),
    QuickPreset("balanced", "BALANCED", "720p", "30", "3"),
)

internal enum class Upscale(val id: String, val label: String, val fsr1: String, val rcas: String) {
    OFF("off", "Off", "0", "0"),
    SOFT("soft", "FSR 1 (soft)", "1", "0"),
    SHARP("sharp", "FSR 1 (sharp)", "1", "1"),
}

internal fun currentUpscale(ini: Map<String, String>): Upscale {
    val fsr1 = ini["fsr1"]?.trim() == "1"
    val rcas = (ini["rcas"]?.trim() ?: "1") == "1"
    return when {
        !fsr1 -> Upscale.OFF
        rcas -> Upscale.SHARP
        else -> Upscale.SOFT
    }
}

private fun iniOr(ini: Map<String, String>, key: String, fallback: String): String =
    ini[key]?.trim().takeUnless { it.isNullOrEmpty() } ?: fallback

internal fun detectPreset(ini: Map<String, String>): String {
    val res = LaunchParams.all.first { it.key == "render_resolution" }.let { LaunchParams.valueOf(ini, it) }
    val fps = iniOr(ini, "fps_limit", "60")
    val queue = iniOr(ini, "frames_queued", "2")
    val upscale = currentUpscale(ini)
    return QuickPresets.firstOrNull {
        it.resolution == res && it.fps == fps && it.queue == queue && upscale == Upscale.SHARP
    }?.id ?: "custom"
}

/** The Graphics page. [saveAll] writes several keys in one go. */
@Composable
internal fun GraphicsSettings(
    ini: Map<String, String>,
    save: (String, String) -> Unit,
    saveAll: (Map<String, String>) -> Unit,
) {
    val focus = rememberRowFocus("preset")
    var customPicked by remember { mutableStateOf(false) }
    val preset = if (customPicked) "custom" else detectPreset(ini)
    val resolutionParam = LaunchParams.all.first { it.key == "render_resolution" }
    val resolutions = listOf(
        "360p" to "640x360", "480p" to "832x468", "540p" to "960x540", "720p" to "1280x720",
        "900p" to "1600x900", "native" to "1920x1080",
    )
    val saveKey: (String, String) -> Unit = { k, v -> customPicked = false; save(k, v) }

    SettingsList {
        SettingsHeading("Quick preset")
        SegmentRow(
            "preset", focus, "Quick Preset",
            QuickPresets.map { it.id to it.label } + ("custom" to "CUSTOM"),
            preset,
            "Fast: 960x540 · Balanced: 1280x720. Both run at 30 FPS and are sharpened to 1920x1080.",
        ) { picked ->
            val p = QuickPresets.firstOrNull { it.id == picked }
            customPicked = p == null
            if (p != null) {
                saveAll(
                    mapOf(
                        "render_resolution" to p.resolution, "fps_limit" to p.fps, "frames_queued" to p.queue,
                        "fsr1" to Upscale.SHARP.fsr1, "rcas" to Upscale.SHARP.rcas,
                    ),
                )
            }
        }
        SettingsHeading("Picture")
        SegmentRow(
            "fps_limit", focus, "Frame rate limit",
            listOf("20" to "20", "30" to "30", "60" to "60"),
            iniOr(ini, "fps_limit", "60"),
            "A lower limit runs cooler. Use 20 or 30 if the phone gets hot.",
        ) { saveKey("fps_limit", it) }
        SegmentRow(
            "render_resolution", focus, "Rendering resolution",
            resolutions,
            LaunchParams.valueOf(ini, resolutionParam),
            "The size the game draws at. FSR 1 stretches it to your screen.",
        ) { saveKey("render_resolution", it) }
        SegmentRow(
            "upscaling", focus, "Upscaling",
            Upscale.entries.map { it.id to it.label },
            currentUpscale(ini).id,
            "Needs a render size below your screen size. Sharp adds extra sharpening.",
        ) { picked ->
            customPicked = false
            val u = Upscale.entries.first { it.id == picked }
            saveAll(mapOf("fsr1" to u.fsr1, "rcas" to u.rcas))
        }
        SegmentRow(
            "frame_gen", focus, "Frame generation",
            listOf("1" to "On", "0" to "Off"),
            iniOr(ini, "frame_gen", "1"),
            "Makes a picture between every two in a match: 30 FPS look like 60. It starts by itself when the phone has room for it: a smaller picture size helps.",
        ) { save("frame_gen", it) }
        SettingsHeading("Processor")
        SegmentRow(
            "native_code", focus, "Ahead-of-time code",
            listOf("1" to "On", "0" to "Off"),
            iniOr(ini, "native_code", "0"),
            "Translates the whole game once (20 minutes or more, needs 1.3 GB), then the phone has less work and stays cooler. Connect the charger first.",
        ) { save("native_code", it) }
        SettingsHeading("More")
        SegmentRow(
            "steady_fps", focus, "Steady FPS",
            listOf("1" to "On", "0" to "Off"),
            iniOr(ini, "steady_fps", "1"),
            "Draws the arena with less detail when the phone cannot keep up. Wrestlers stay sharp.",
        ) { save("steady_fps", it) }
        SegmentRow(
            "picture_storage", focus, "Fast pictures",
            listOf("1" to "On", "0" to "Off"),
            iniOr(ini, "picture_storage", "1"),
            "Less work for the graphics chip. Turn it off only if the picture is broken.",
        ) { save("picture_storage", it) }
        ParamSegmentRow("frames_queued", "Frames queued", ini, focus, save = saveKey)
        ParamSegmentRow("vsync", "V-Sync", ini, focus, save = saveKey)
        ParamSegmentRow("anisotropy", "Texture filtering", ini, focus, save = saveKey)
        ParamSegmentRow("show_fps", "FPS counter", ini, focus, save = saveKey)
        ParamSegmentRow("android_fullscreen", "Android fullscreen", ini, focus, save = saveKey)
    }
}
