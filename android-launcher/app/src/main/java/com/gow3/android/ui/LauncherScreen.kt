package com.gow3.android.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.focusable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import com.gow3.android.feature.home.SettingsFrame
import com.gow3.android.feature.home.SettingsHeading
import com.gow3.android.feature.home.SettingsList
import com.gow3.android.feature.home.SettingsNote
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.GenericShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.R
import com.gow3.android.data.LogManager
import com.gow3.android.data.SaveManager
import com.gow3.android.feature.about.AboutScreen
import com.gow3.android.feature.home.HomeScreen
import com.gow3.android.feature.home.HomeSection
import com.gow3.android.feature.mods.ModsScreen
import com.gow3.android.ui.components.ActionButton
import com.gow3.android.ui.components.EmptyState
import com.gow3.android.ui.components.LauncherColors
import com.gow3.android.ui.components.ScreenColumn

private enum class LauncherTab(val labelRes: Int) {
    PLAY(R.string.wwe_play),
    FILES(R.string.wwe_files),
    GRAPHICS(R.string.wwe_graphics),
    AUDIO(R.string.wwe_audio),
    CONTROLS(R.string.wwe_controls),
    DRIVER(R.string.wwe_driver),
    EXTRAS(R.string.wwe_extras),
}

@Composable
internal fun LauncherScreen(
    onStartGame: () -> Unit,
    onChooseGameFolder: () -> Unit,
    onChooseUpdateFolder: () -> Unit,
    onInstallBasePkg: () -> Unit,
    onInstallUpdatePkg: () -> Unit,
    onRepairFromPkg: () -> Unit,
    pkgInstallBusy: Boolean,
    pkgInstallMessage: String?,
    pkgGeneration: Int,
    saves: SaveManager,
    logs: LogManager,
    onChangeLanguage: (String) -> Unit,
) {
    var selectedTab by rememberSaveable { mutableIntStateOf(0) }
    var settingsOpen by rememberSaveable { mutableStateOf(false) }
    val tab = LauncherTab.entries[selectedTab]
    BackHandler(enabled = settingsOpen) { settingsOpen = false; selectedTab = 0 }

    @Composable
    fun home(section: HomeSection) = HomeScreen(
        section, onStartGame, onChooseGameFolder, onChooseUpdateFolder, onInstallBasePkg,
        onInstallUpdatePkg, onRepairFromPkg, pkgInstallBusy, pkgInstallMessage, pkgGeneration,
    )

    if (settingsOpen && tab != LauncherTab.PLAY) {
        // Full-screen light grey page, like the game's own settings menu.
        val tabNames = LauncherTab.entries.map { if (it == LauncherTab.DRIVER) "Driver" else stringResource(it.labelRes) }
        val keyFocus = remember { FocusRequester() }
        LaunchedEffect(Unit) { runCatching { keyFocus.requestFocus() } }
        Box(Modifier.fillMaxSize().onPreviewKeyEvent { event ->
            // Gamepad: L1/R1 change tab, B closes.
            if (event.type != KeyEventType.KeyDown) return@onPreviewKeyEvent false
            when (event.key) {
                Key.ButtonL1 -> { selectedTab = (selectedTab + LauncherTab.entries.size - 1) % LauncherTab.entries.size; true }
                Key.ButtonR1 -> { selectedTab = (selectedTab + 1) % LauncherTab.entries.size; true }
                Key.ButtonB -> { settingsOpen = false; selectedTab = 0; true }
                else -> false
            }
        }.focusRequester(keyFocus).focusable()) {
            SettingsFrame(
                tabs = tabNames,
                selected = selectedTab,
                onSelect = {
                    selectedTab = it
                    if (it == LauncherTab.PLAY.ordinal) settingsOpen = false
                },
                onClose = { settingsOpen = false; selectedTab = 0 },
            ) {
                when (tab) {
                    LauncherTab.PLAY -> Unit
                    LauncherTab.FILES -> home(HomeSection.FILES)
                    LauncherTab.GRAPHICS -> home(HomeSection.GRAPHICS)
                    LauncherTab.AUDIO -> SettingsList {
                        SettingsHeading("Sound")
                        SettingsNote(stringResource(R.string.wwe_audio_note))
                    }
                    LauncherTab.CONTROLS -> SettingsList {
                        SettingsHeading("Touch controls")
                        SettingsNote(stringResource(R.string.wwe_controls_note))
                    }
                    LauncherTab.DRIVER -> home(HomeSection.DRIVER)
                    LauncherTab.EXTRAS -> Box(
                        Modifier.fillMaxSize().padding(16.dp).clip(RoundedCornerShape(10.dp)).background(Color(0xFF140708)),
                    ) { Extras(saves, logs, onChangeLanguage) }
                }
            }
        }
        return
    }

    Box(Modifier.fillMaxSize().background(Color.Black)) {
        // Cover art fills the screen; the logo sits top-left, above the menu.
        Image(
            painter = painterResource(R.drawable.wwe2k19_cover),
            contentDescription = null,
            modifier = Modifier.fillMaxSize(),
            contentScale = ContentScale.Crop,
            alignment = Alignment.TopCenter,
        )
        Box(Modifier.fillMaxSize().background(Brush.horizontalGradient(listOf(Color(0xCC000000), Color(0x55000000), Color(0x00000000)))))
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(listOf(Color(0x00000000), Color(0x99000000)))))
        Row(Modifier.fillMaxSize().safeDrawingPadding()) {
            SideMenu(selectedTab, Modifier.width(214.dp).fillMaxHeight()) {
                selectedTab = it
                // PLAY stays on the key art; every other entry opens the settings page.
                settingsOpen = it != LauncherTab.PLAY.ordinal
            }
            Box(Modifier.weight(1f).fillMaxHeight()) { home(HomeSection.PLAY) }
        }
    }
}

@Composable
private fun InfoTab(titleRes: Int, noteRes: Int) {
    ScreenColumn { EmptyState(stringResource(titleRes), stringResource(noteRes)) }
}

@Composable
private fun Extras(saves: SaveManager, logs: LogManager, onChangeLanguage: (String) -> Unit) {
    var showMods by rememberSaveable { mutableStateOf(false) }
    Column(Modifier.fillMaxSize()) {
        Row(
            Modifier.fillMaxWidth().padding(start = 20.dp, end = 20.dp, top = 12.dp),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            ActionButton(stringResource(R.string.nav_about), !showMods, Modifier.weight(1f)) { showMods = false }
            ActionButton(stringResource(R.string.nav_mods), showMods, Modifier.weight(1f)) { showMods = true }
        }
        Box(Modifier.weight(1f)) {
            if (showMods) ModsScreen() else AboutScreen(saves, logs, onChangeLanguage)
        }
    }
}

/** Parallelogram leaning right, like the buttons of the wrestling game's own menus. */
private val SlantShape = GenericShape { size, _ ->
    val lean = size.height * 0.22f
    moveTo(lean, 0f)
    lineTo(size.width, 0f)
    lineTo(size.width - lean, size.height)
    lineTo(0f, size.height)
    close()
}

@Composable
private fun SideMenu(selected: Int, modifier: Modifier, onSelect: (Int) -> Unit) {
    Column(modifier, verticalArrangement = Arrangement.Bottom) {
        Column(
            Modifier.fillMaxWidth().fillMaxHeight(0.64f).padding(start = 10.dp, end = 6.dp, bottom = 10.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            LauncherTab.entries.forEachIndexed { index, tab ->
                MenuItem(stringResource(tab.labelRes), index == selected, Modifier.weight(1f).fillMaxWidth()) { onSelect(index) }
            }
        }
    }
}

@Composable
private fun MenuItem(label: String, active: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val fill = if (active) Brush.horizontalGradient(listOf(Color(0xFFFF2E1F), Color(0xFFB3170E)))
    else Brush.horizontalGradient(listOf(Color(0xE6140607), Color(0xB3240A0B)))
    Box(
        modifier
            .clip(SlantShape)
            .background(fill)
            .border(1.dp, if (active) Color(0xFFFF7A6D) else LauncherColors.gold.copy(alpha = 0.85f), SlantShape)
            .clickable(onClick = onClick)
            .padding(start = 20.dp),
        contentAlignment = Alignment.CenterStart,
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Bolt(if (active) Color.White else LauncherColors.textMuted)
            Spacer(Modifier.width(11.dp))
            Text(
                label.uppercase(),
                color = if (active) Color.White else LauncherColors.textPrimary,
                fontSize = 14.sp, fontWeight = FontWeight.Black, fontStyle = FontStyle.Italic,
                letterSpacing = 1.sp, maxLines = 1,
            )
        }
    }
}

@Composable
private fun Bolt(color: Color) {
    Canvas(Modifier.size(width = 9.dp, height = 14.dp)) {
        val w = size.width
        val h = size.height
        val path = Path().apply {
            moveTo(w * 0.65f, 0f); lineTo(0f, h * 0.58f); lineTo(w * 0.45f, h * 0.58f)
            lineTo(w * 0.3f, h); lineTo(w, h * 0.38f); lineTo(w * 0.55f, h * 0.38f); close()
        }
        drawPath(path, color)
    }
}
