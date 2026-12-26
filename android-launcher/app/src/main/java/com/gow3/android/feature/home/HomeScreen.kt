package com.gow3.android.feature.home

import android.content.Context
import android.widget.Toast
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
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
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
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
    plates: List<BeltPlate> = emptyList(),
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
        BeltHome(gameDir != null, iniValues, plates, onStartGame)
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
            Modifier.fillMaxSize().padding(16.dp).clip(RoundedCornerShape(10.dp)).background(Color(0xFF17110A)),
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
