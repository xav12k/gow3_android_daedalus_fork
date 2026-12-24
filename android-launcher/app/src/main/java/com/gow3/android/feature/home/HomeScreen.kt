package com.gow3.android.feature.home

import android.content.Context
import android.content.pm.PackageManager
import android.widget.Toast
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import androidx.compose.foundation.shape.GenericShape
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.gow3.android.R
import com.gow3.android.data.GameFileCheck
import com.gow3.android.data.Gow3Ini
import com.gow3.android.ui.components.LauncherColors
import com.gow3.android.ui.components.ScreenColumn
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.CutCornerShape
import androidx.compose.foundation.layout.width
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontStyle
import com.gow3.android.data.LaunchParams
import java.io.File

internal enum class HomeSection { PLAY, FILES, GRAPHICS, DRIVER }

@Composable
internal fun HomeScreen(
    section: HomeSection,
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
) {
    val context = LocalContext.current
    var iniValues by remember { mutableStateOf(loadIni(context)) }
    var gameDir by remember(pkgGeneration) { mutableStateOf(currentGameDir(context)) }
    var updateDir by remember(pkgGeneration) { mutableStateOf(currentUpdateDir(context)) }

    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                gameDir = currentGameDir(context)
                updateDir = currentUpdateDir(context)
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    fun save(key: String, value: String) {
        if (Gow3Ini.write(gow3IniFile(context), mapOf(key to value))) {
            iniValues = iniValues + (key to value)
        } else {
            Toast.makeText(context, context.getString(R.string.settings_save_failed), Toast.LENGTH_SHORT).show()
        }
    }

    if (section == HomeSection.PLAY) {
        PlayHero(gameDir != null, iniValues, onStartGame)
        return
    }
    fun saveAll(values: Map<String, String>) {
        if (Gow3Ini.write(gow3IniFile(context), values)) {
            iniValues = iniValues + values
        } else {
            Toast.makeText(context, context.getString(R.string.settings_save_failed), Toast.LENGTH_SHORT).show()
        }
    }
    when (section) {
        HomeSection.FILES -> {
            val focus = rememberRowFocus("game")
            val scope = rememberCoroutineScope()
            var checking by remember { mutableStateOf(false) }
            var checkMessage by remember(gameDir, pkgGeneration) { mutableStateOf<String?>(null) }
            SettingsList {
                SettingsHeading("Game files")
                ActionRow(
                    "game", focus, "Game folder",
                    gameDir ?: stringResource(R.string.game_folder_not_selected), "CHANGE",
                    onClick = onChooseGameFolder,
                )
                ActionRow(
                    "update", focus, "Update folder",
                    updateDir ?: stringResource(R.string.update_folder_not_set), "CHANGE",
                    onClick = onChooseUpdateFolder,
                )
                ActionRow(
                    "check", focus, "Check game files", "Looks for empty (damaged) files in the game folder.",
                    if (checking) "CHECKING" else "CHECK", enabled = gameDir != null && !checking && !pkgInstallBusy,
                    onClick = {
                        val folder = gameDir
                        if (folder != null) {
                            checking = true
                            checkMessage = "Checking $folder. This can take a minute."
                            scope.launch {
                                val text = withContext(Dispatchers.IO) {
                                    runCatching { GameFileCheck.describe(GameFileCheck.run(File(folder))) }
                                        .getOrElse { "The check failed: ${it.message}" }
                                }
                                checkMessage = "$text\nFolder: $folder"
                                checking = false
                            }
                        }
                    },
                )
                checkMessage?.let { SettingsNote(it) }
                SettingsHeading("Install from a package")
                ActionRow(
                    "pkgcheck", focus, "1. Check PKG", "Do this first. Finds out if the PKG was damaged, before you unpack it.",
                    "CHECK", enabled = !checking && !pkgInstallBusy, onClick = onCheckPkg,
                )
                ActionRow(
                    "pkg", focus, "2. " + stringResource(R.string.pkg_install), "Install the base game from a .pkg file.",
                    "INSTALL", enabled = !pkgInstallBusy, onClick = onInstallBasePkg,
                )
                ActionRow(
                    "pkgu", focus, stringResource(R.string.pkg_update), "Install an update .pkg on top of the game.",
                    "INSTALL", enabled = !pkgInstallBusy, onClick = onInstallUpdatePkg,
                )
                ActionRow(
                    "repair", focus, "Repair from PKG",
                    "Compares the game folder with your base game PKG and replaces only the damaged parts. " +
                        "No extra space needed. If you installed an update, install it again afterwards.",
                    "REPAIR", enabled = gameDir != null && !checking && !pkgInstallBusy, onClick = onRepairFromPkg,
                )
                if (pkgInstallMessage != null) SettingsNote(pkgInstallMessage)
            }
        }
        HomeSection.GRAPHICS -> GraphicsSettings(iniValues, ::save, ::saveAll)
        HomeSection.DRIVER -> Box(
            Modifier.fillMaxSize().padding(16.dp).clip(RoundedCornerShape(10.dp)).background(Color(0xFF120A26)),
        ) {
            ScreenColumn(horizontalAlignment = Alignment.CenterHorizontally) { GpuDriverCard() }
        }
        HomeSection.PLAY -> Unit
    }
}

@Composable
private fun PkgAction(label: String, action: () -> Unit, enabled: Boolean, modifier: Modifier = Modifier) {
    Text(
        text = label,
        color = if (enabled) LauncherColors.textPrimary else LauncherColors.textMuted,
        fontSize = 13.sp,
        fontWeight = FontWeight.Bold,
        modifier = modifier
            .clip(RoundedCornerShape(10.dp))
            .background(LauncherColors.navSurface)
            .border(BorderStroke(1.dp, LauncherColors.gold.copy(alpha = 0.55f)), RoundedCornerShape(10.dp))
            .clickable(enabled = enabled, onClick = action)
            .padding(horizontal = 10.dp, vertical = 15.dp),
    )
}

/** launcher 的 gow3.ini 路径，即游戏、run-gow3.sh 和 GameActivity 读取的同一个文件。 */
private fun gow3IniFile(context: Context): File = File(context.filesDir, "gow3port/gow3.ini")

private fun loadIni(context: Context): Map<String, String> {
    val config = gow3IniFile(context)
    return Gow3Ini.read(java.io.File(config.parentFile, "gow3.default.ini")) + Gow3Ini.read(config)
}

private fun currentGameDir(context: Context): String? =
    context.getSharedPreferences("gow3", Context.MODE_PRIVATE).getString("game_dir", null)

private fun currentUpdateDir(context: Context): String? =
    context.getSharedPreferences("gow3", Context.MODE_PRIVATE).getString("update_dir", null)

private fun clockText(): String = java.text.SimpleDateFormat("HH:mm", java.util.Locale.getDefault()).format(java.util.Date())

/** Title and status on top of the arena art, and the big PLAY card at the bottom left. The rail is in LauncherScreen. */
@Composable
private fun PlayHero(ready: Boolean, ini: Map<String, String>, onStartGame: () -> Unit) {
    val context = LocalContext.current
    val codeReady = remember { File(context.filesDir, "gow3port").isDirectory }
    val graphicsReady = remember { context.packageManager.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_LEVEL) }
    var clock by remember { mutableStateOf(clockText()) }
    LaunchedEffect(Unit) {
        while (true) { clock = clockText(); delay(20_000) }
    }
    Box(Modifier.fillMaxSize()) {
        Column(Modifier.align(Alignment.TopStart).padding(start = 24.dp, top = 16.dp)) {
            Text("WWE", color = Color(0xFFFFC23D), fontSize = 17.sp, fontWeight = FontWeight.Black, letterSpacing = 7.sp)
            Text("2K22", color = Color.White, fontSize = 62.sp, lineHeight = 62.sp, fontWeight = FontWeight.Black, letterSpacing = (-2).sp)
            Row(Modifier.padding(top = 4.dp), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                RopeColors.forEach { Box(Modifier.size(width = 44.dp, height = 3.dp).background(it)) }
            }
            Text(
                "ANDROID PORT BY SHADOW XAVIER", color = LauncherColors.textMuted, fontSize = 9.sp,
                fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp, modifier = Modifier.padding(top = 9.dp),
            )
        }
        Row(
            Modifier.align(Alignment.TopEnd).padding(top = 16.dp, end = 22.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(7.dp),
        ) {
            StatusChip("GAME", ready)
            StatusChip("CODE", codeReady)
            StatusChip("GRAPHICS", graphicsReady)
            Text(clock, color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(start = 8.dp))
        }
        Column(Modifier.align(Alignment.BottomStart).padding(start = PlayCardStart, bottom = RailBottom).width(PlayCardWidth)) {
            Text(
                stringResource(if (ready) R.string.wwe_ready else R.string.wwe_missing),
                color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.SemiBold,
            )
            Text(
                LaunchParams.all.filter { it.key == "render_resolution" || it.key == "fps_limit" }.map { param ->
                    val option = LaunchParams.selectedOption(ini, param)
                    if (option != null) stringResource(option.labelRes) else LaunchParams.valueOf(ini, param)
                }.joinToString("  /  ").uppercase(),
                color = Color(0xFF29D3FF), fontSize = 10.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp,
                modifier = Modifier.padding(top = 2.dp, bottom = 9.dp),
            )
            Row(
                Modifier
                    .fillMaxWidth()
                    .height(RailHeight)
                    .clip(CardShape)
                    .background(Brush.linearGradient(listOf(Color(0xFFFFD76A), Color(0xFFF5A300))))
                    .clickable(onClick = onStartGame)
                    .padding(horizontal = 18.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column {
                    Text(
                        stringResource(R.string.wwe_play).uppercase(), color = Color(0xFF1A0B3D), fontSize = 34.sp,
                        lineHeight = 36.sp, fontWeight = FontWeight.Black, letterSpacing = 1.sp, maxLines = 1,
                    )
                    Text("RING THE BELL", color = Color(0xCC1A0B3D), fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.5.sp)
                }
                Box(Modifier.size(42.dp).clip(CircleShape).background(Color(0xFF1A0B3D)), contentAlignment = Alignment.Center) {
                    Text("\u25B6", color = Color(0xFFFFC23D), fontSize = 17.sp)
                }
            }
        }
    }
}

/** Sizes shared by the PLAY card and the rail next to it. */
internal val PlayCardStart = 22.dp
internal val PlayCardWidth = 224.dp
internal val RailBottom = 16.dp
internal val RailHeight = 84.dp
internal val CardShape = CutCornerShape(topEnd = 16.dp)
internal val RopeColors = listOf(Color(0xFF29D3FF), Color(0xFFFFFFFF), Color(0xFFFFC23D))

@Composable
private fun StatusChip(label: String, ok: Boolean) {
    Row(
        Modifier
            .clip(RoundedCornerShape(50))
            .background(Color(0xB3120A26))
            .border(BorderStroke(1.dp, Color(0x808A5BFF)), RoundedCornerShape(50))
            .padding(horizontal = 10.dp, vertical = 5.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(Modifier.size(7.dp).clip(CircleShape).background(if (ok) LauncherColors.ready else Color(0xFFFF4D5E)))
        Text(label, color = LauncherColors.textPrimary, fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp, modifier = Modifier.padding(start = 6.dp))
    }
}
