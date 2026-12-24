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
import com.gow3.android.feature.home.CardShape
import com.gow3.android.feature.home.PlayCardStart
import com.gow3.android.feature.home.PlayCardWidth
import com.gow3.android.feature.home.RailBottom
import com.gow3.android.feature.home.RailHeight
import com.gow3.android.feature.home.RopeColors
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
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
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
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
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
    fun home(section: HomeSection) = HomeScreen(
        section, onStartGame, onChooseGameFolder, onChooseUpdateFolder, onInstallBasePkg,
        onInstallUpdatePkg, onRepairFromPkg, onCheckPkg, pkgInstallBusy, pkgInstallMessage, pkgGeneration,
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
                        Modifier.fillMaxSize().padding(16.dp).clip(RoundedCornerShape(10.dp)).background(Color(0xFF120A26)),
                    ) { Extras(saves, logs, onChangeLanguage) }
                }
            }
        }
        return
    }

    Box(Modifier.fillMaxSize().background(Color(0xFF07050F))) {
        // Arena art (original), title on the left, everything else in one rail along the bottom.
        Image(
            painter = painterResource(R.drawable.wwe2k22_home),
            contentDescription = null,
            modifier = Modifier.fillMaxSize(),
            contentScale = ContentScale.Crop,
            alignment = Alignment.TopCenter,
        )
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(0.62f to Color(0x0007050F), 1f to Color(0xF007050F))))
        Box(Modifier.fillMaxSize().safeDrawingPadding()) {
            home(HomeSection.PLAY)
            Row(
                Modifier
                    .align(Alignment.BottomStart)
                    .fillMaxWidth()
                    .padding(start = PlayCardStart + PlayCardWidth + 10.dp, end = 22.dp, bottom = RailBottom)
                    .height(RailHeight),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                LauncherTab.entries.filter { it != LauncherTab.PLAY }.forEachIndexed { index, entry ->
                    RailCard(stringResource(entry.labelRes), RailIcons[index], RopeColors[index % RopeColors.size], Modifier.weight(1f).fillMaxHeight()) {
                        selectedTab = entry.ordinal
                        settingsOpen = true
                    }
                }
            }
        }
    }
}

/** Same order as [LauncherTab] without PLAY. */
private val RailIcons = listOf(
    R.drawable.ic_folder, R.drawable.ic_tune, R.drawable.ic_sound, R.drawable.ic_gamepad, R.drawable.ic_chip, R.drawable.ic_settings,
)

@Composable
private fun RailCard(label: String, icon: Int, rope: Color, modifier: Modifier, onClick: () -> Unit) {
    Column(
        modifier
            .clip(CardShape)
            .background(Color(0xD9150C2E))
            .border(1.dp, Color(0x668A5BFF), CardShape)
            .clickable(onClick = onClick),
    ) {
        Box(Modifier.fillMaxWidth().height(4.dp).background(rope))
        Column(
            Modifier.fillMaxSize().padding(horizontal = 9.dp, vertical = 9.dp),
            verticalArrangement = Arrangement.SpaceBetween,
        ) {
            Image(painterResource(icon), null, Modifier.size(22.dp), colorFilter = ColorFilter.tint(rope))
            Text(
                label.uppercase(), color = Color.White, fontSize = 10.5.sp, fontWeight = FontWeight.Black,
                letterSpacing = 0.3.sp, maxLines = 1,
            )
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
