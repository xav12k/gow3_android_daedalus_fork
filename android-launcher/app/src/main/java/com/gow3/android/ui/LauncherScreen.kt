package com.gow3.android.ui

import androidx.activity.compose.BackHandler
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
import com.gow3.android.feature.home.BeltPlate
import com.gow3.android.feature.home.SettingsFrame
import com.gow3.android.feature.home.SettingsHeading
import com.gow3.android.feature.home.SettingsList
import com.gow3.android.feature.home.SettingsNote
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.gow3.android.R
import com.gow3.android.data.LogManager
import com.gow3.android.data.SaveManager
import com.gow3.android.feature.about.AboutScreen
import com.gow3.android.feature.home.HomeScreen
import com.gow3.android.feature.home.HomeSection
import com.gow3.android.feature.mods.ModsScreen
import com.gow3.android.ui.components.ActionButton
import com.gow3.android.ui.components.EmptyState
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
    onCheckPkg: () -> Unit,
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
    fun home(section: HomeSection, plates: List<BeltPlate> = emptyList()) = HomeScreen(
        section, onStartGame, onChooseGameFolder, onChooseUpdateFolder, onInstallBasePkg,
        onInstallUpdatePkg, onRepairFromPkg, onCheckPkg, pkgInstallBusy, pkgInstallMessage, pkgGeneration, plates,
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
                        Modifier.fillMaxSize().padding(16.dp).clip(RoundedCornerShape(10.dp)).background(Color(0xFF17110A)),
                    ) { Extras(saves, logs, onChangeLanguage) }
                }
            }
        }
        return
    }

    home(HomeSection.PLAY, LauncherTab.entries.filter { it != LauncherTab.PLAY }.mapIndexed { index, entry ->
        BeltPlate(if (entry == LauncherTab.DRIVER) "Driver" else stringResource(entry.labelRes), PlateIcons[index]) {
            selectedTab = entry.ordinal
            settingsOpen = true
        }
    })
}

/** Same order as [LauncherTab] without PLAY. */
private val PlateIcons = listOf(
    R.drawable.ic_folder, R.drawable.ic_tune, R.drawable.ic_sound, R.drawable.ic_gamepad, R.drawable.ic_chip, R.drawable.ic_settings,
)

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
