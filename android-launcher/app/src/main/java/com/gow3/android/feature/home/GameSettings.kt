package com.gow3.android.feature.home

import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.height
import com.gow3.android.ui.components.soundClick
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
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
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
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.data.LaunchParam
import com.gow3.android.data.LaunchParams

/** Which row of a settings list is selected (gold border). */
internal class RowFocus(initial: String?) {
    var id by mutableStateOf(initial)
}

@Composable
internal fun rememberRowFocus(initial: String?) = remember { RowFocus(initial) }

// ---------------------------------------------------------------------------------------------
// Frame: the side menu of the home screen, a title with a gold line, L1/R1 and a close button.
// ---------------------------------------------------------------------------------------------

@Composable
internal fun SettingsFrame(
    entries: List<HomeEntry>,
    active: Int,
    onPrevious: () -> Unit,
    onNext: () -> Unit,
    onClose: () -> Unit,
    content: @Composable BoxScope.() -> Unit,
) {
    BoxWithConstraints(Modifier.fillMaxSize().background(HomeColors.night)) {
        val metrics = rememberHomeMetrics(maxWidth, maxHeight)
        HomeArt(dim = true)
        HomeRail(metrics, entries, active)
        Column(
            Modifier.fillMaxSize().padding(start = metrics.contentStart + 18.dp, end = maxOf(20.dp, metrics.safeEnd + 10.dp)),
        ) {
            Row(
                Modifier.fillMaxWidth().padding(top = 12.dp).height(52.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Text(
                    entries[active].label.uppercase(), color = Color.White, fontFamily = TitleFont, fontSize = 30.sp,
                    lineHeight = 46.sp, letterSpacing = 0.5.sp, maxLines = 1, modifier = Modifier.weight(1f),
                )
                Badge("L1", onPrevious)
                Badge("R1", onNext)
                val shape = RoundedCornerShape(10.dp)
                Box(
                    Modifier
                        .size(38.dp)
                        .clip(shape)
                        .background(HomeColors.gold.copy(alpha = 0.14f))
                        .border(1.dp, HomeColors.gold.copy(alpha = 0.6f), shape)
                        .soundClick(onClick = onClose),
                    contentAlignment = Alignment.Center,
                ) {
                    Text("✕", color = HomeColors.gold, fontSize = 16.sp, fontWeight = FontWeight.Black)
                }
            }
            GoldLine(Modifier.fillMaxWidth(0.8f).height(3.dp))
            Box(Modifier.weight(1f).fillMaxWidth(), content = content)
        }
    }
}

@Composable
private fun Badge(text: String, onClick: () -> Unit) {
    val shape = RoundedCornerShape(8.dp)
    Box(
        Modifier
            .clip(shape)
            .border(1.dp, HomeColors.soft.copy(alpha = 0.4f), shape)
            .soundClick(onClick = onClick)
            .padding(horizontal = 11.dp, vertical = 7.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(text, color = HomeColors.soft, fontSize = 11.sp, lineHeight = 14.sp, fontWeight = FontWeight.Black)
    }
}

/** A dark card for the pages that bring their own content (driver, extras). */
@Composable
internal fun SettingsPanel(content: @Composable BoxScope.() -> Unit) {
    val shape = RoundedCornerShape(16.dp)
    Box(
        Modifier.fillMaxSize().padding(top = 12.dp, bottom = 14.dp).clip(shape).background(HomeColors.card)
            .border(1.dp, HomeColors.hairline, shape),
        content = content,
    )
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
            .padding(top = 6.dp, bottom = 22.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
        content = content,
    )
}

@Composable
internal fun SettingsHeading(text: String) {
    Text(
        text.uppercase(),
        color = HomeColors.gold,
        fontSize = 11.sp,
        lineHeight = 14.sp,
        fontWeight = FontWeight.Black,
        letterSpacing = 2.sp,
        modifier = Modifier.padding(start = 4.dp, top = 6.dp),
    )
}

/** [stacked]: the choices get a line of their own, for rows with many of them. A tap on the row only selects it. */
@Composable
internal fun SettingsRow(
    id: String,
    focus: RowFocus,
    title: String,
    subtitle: String? = null,
    stacked: Boolean = false,
    trailing: @Composable RowScope.() -> Unit,
) {
    val focused = focus.id == id
    val shape = RoundedCornerShape(14.dp)
    val frame = Modifier
        .fillMaxWidth()
        .then(
            if (focused) Modifier.shadow(12.dp, shape, ambientColor = HomeColors.gold, spotColor = HomeColors.gold)
            else Modifier,
        )
        .clip(shape)
        .background(if (focused) Color(0xFF161C34) else HomeColors.card)
        .border(if (focused) 2.dp else 1.dp, if (focused) HomeColors.gold else HomeColors.hairline, shape)
        .clickable { focus.id = id }
        .heightIn(min = 54.dp)
        .padding(horizontal = 15.dp, vertical = 10.dp)

    @Composable
    fun words(modifier: Modifier) = Column(modifier) {
        Text(title, color = Color.White, fontSize = 14.sp, lineHeight = 18.sp, fontWeight = FontWeight.ExtraBold, maxLines = 2)
        if (subtitle != null) {
            Text(
                subtitle, color = HomeColors.soft, fontSize = 11.5.sp, lineHeight = 15.sp, maxLines = if (stacked) 2 else 3,
                overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 2.dp),
            )
        }
    }

    @Composable
    fun choices() = Row(
        Modifier.horizontalScroll(rememberScrollState()),
        horizontalArrangement = Arrangement.spacedBy(7.dp),
        verticalAlignment = Alignment.CenterVertically,
        content = trailing,
    )
    if (stacked) {
        Column(frame, verticalArrangement = Arrangement.spacedBy(9.dp)) {
            words(Modifier.fillMaxWidth())
            choices()
        }
    } else {
        Row(frame, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            words(Modifier.weight(0.52f))
            Box(Modifier.weight(0.48f), contentAlignment = Alignment.CenterEnd) { choices() }
        }
    }
}

/** One choice of a row; the selected one is gold. */
@Composable
internal fun Segment(label: String, selected: Boolean, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = RoundedCornerShape(8.dp)
    Box(
        Modifier
            .clip(shape)
            .then(
                if (selected) Modifier.background(HomeColors.gold)
                else Modifier.border(1.dp, HomeColors.soft.copy(alpha = if (enabled) 0.4f else 0.2f), shape),
            )
            .soundClick(enabled = enabled, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 9.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = when {
                selected -> HomeColors.onGold
                enabled -> Color(0xFFE6E9FA)
                else -> HomeColors.soft.copy(alpha = 0.5f)
            },
            fontSize = 12.5.sp,
            lineHeight = 16.sp,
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
    SettingsRow(id, focus, title, subtitle, stacked = options.size > 4) {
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
        color = HomeColors.soft,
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
            "Makes a picture between every two in a match: 30 FPS look like 60. It starts by itself when the phone has room for it: a smaller picture size helps. Turns frame skip off.",
        ) { if (it == "1") saveAll(mapOf("frame_gen" to "1", "frame_skip" to "0")) else save("frame_gen", it) }
        SegmentRow(
            "frame_skip", focus, "Frame skip",
            listOf("0" to "Off", "1" to "1", "2" to "2"),
            iniOr(ini, "frame_skip", "0"),
            "Leaves out drawing 1 or 2 pictures of every 2 or 3, so the game keeps its speed on a slow phone. Moves look less smooth. Turns frame generation off.",
        ) { if (it == "0") save("frame_skip", it) else saveAll(mapOf("frame_skip" to it, "frame_gen" to "0")) }
        SettingsHeading("Processor")
        SegmentRow(
            "native_code", focus, "Ahead-of-time code",
            listOf("1" to "On", "0" to "Off"),
            iniOr(ini, "native_code", "0"),
            "Translates the whole game once (can take 2 hours or more, needs 1.3 GB), then the phone has less work and stays cooler. Connect the charger first.",
        ) { save("native_code", it) }
        SegmentRow(
            "power_hint", focus, "Smart power",
            listOf("1" to "On", "0" to "Off"),
            iniOr(ini, "power_hint", "1"),
            "Tells the phone how much speed each picture needs, so that it does not get hot for nothing. Leave it on: without it some phones keep their graphics chip slow. Needs Android 13.",
        ) { save("power_hint", it) }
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
        SegmentRow(
            "gpu_mode", focus, "Graphics chip mode",
            listOf("auto" to "Auto", "tiles" to "Tiles", "direct" to "Direct"),
            iniOr(ini, "gpu_mode", "auto"),
            "How the chip draws a picture. Auto measures it in your first match (about 2 minutes) and keeps the fastest. Only with a Turnip driver.",
        ) { save("gpu_mode", it) }
        ParamSegmentRow("frames_queued", "Frames queued", ini, focus, save = saveKey)
        ParamSegmentRow("vsync", "V-Sync", ini, focus, save = saveKey)
        ParamSegmentRow("anisotropy", "Texture filtering", ini, focus, save = saveKey)
        ParamSegmentRow("show_fps", "FPS meter", ini, focus, save = saveKey)
        ParamSegmentRow(
            "overlay_layout", "FPS meter style", ini, focus,
            subtitle = "Full also shows processor, graphics chip, memory and battery temperature.", save = saveKey,
        )
        ParamSegmentRow("overlay_corner", "FPS meter position", ini, focus, save = saveKey)
        ParamSegmentRow(
            "overlay_scale", "FPS meter size", ini, focus, only = setOf("75", "100", "125", "150"), save = saveKey,
        )
        ParamSegmentRow("android_fullscreen", "Android fullscreen", ini, focus, save = saveKey)
    }
}
