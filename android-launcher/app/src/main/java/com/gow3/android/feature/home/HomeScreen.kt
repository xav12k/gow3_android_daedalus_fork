package com.gow3.android.feature.home

import android.content.Context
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
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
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
    ScreenColumn(horizontalAlignment = Alignment.CenterHorizontally) {
        when (section) {
            HomeSection.FILES -> {
                LaunchParameters(gameDir, updateDir, iniValues, ::save, onChooseGameFolder, onChooseUpdateFolder, groupFilter = emptySet())
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    PkgAction(stringResource(R.string.pkg_install), onInstallBasePkg, !pkgInstallBusy, Modifier.weight(1f))
                    PkgAction(stringResource(R.string.pkg_update), onInstallUpdatePkg, !pkgInstallBusy, Modifier.weight(1f))
                }
                if (pkgInstallMessage != null) {
                    Text(pkgInstallMessage, color = LauncherColors.textMuted, fontSize = 12.sp)
                }
            }
            HomeSection.GRAPHICS -> LaunchParameters(
                gameDir, updateDir, iniValues, ::save, onChooseGameFolder, onChooseUpdateFolder,
                showFolders = false,
                groupFilter = setOf(R.string.param_group_fps, R.string.param_group_display, R.string.param_group_performance),
            )
            HomeSection.DRIVER -> GpuDriverCard()
            HomeSection.PLAY -> Unit
        }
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

@Composable
private fun PlayHero(ready: Boolean, ini: Map<String, String>, onStartGame: () -> Unit) {
    Box(Modifier.fillMaxSize()) {
        Image(
            painter = painterResource(R.drawable.wwe_cover),
            contentDescription = null,
            modifier = Modifier.align(Alignment.CenterEnd).fillMaxHeight().fillMaxWidth(0.6f).padding(top = 14.dp, end = 12.dp),
            contentScale = ContentScale.Fit,
            alignment = Alignment.BottomEnd,
        )
        Text(
            "MADE BY SHADOW XAVIER",
            color = LauncherColors.textPrimary, fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 3.sp,
            modifier = Modifier.align(Alignment.TopStart).padding(top = 14.dp, start = 24.dp),
        )
        Column(Modifier.align(Alignment.BottomStart).padding(start = 24.dp, bottom = 18.dp)) {
            Row(verticalAlignment = Alignment.Bottom) {
                Text("WWE", color = Color(0xFFD07A1E), fontFamily = FontFamily.Serif, fontStyle = FontStyle.Italic, fontSize = 26.sp, modifier = Modifier.padding(bottom = 7.dp, end = 8.dp))
                Text("2K19", color = LauncherColors.crimson, fontFamily = FontFamily.Serif, fontStyle = FontStyle.Italic, fontWeight = FontWeight.Black, fontSize = 56.sp)
            }
            Text(stringResource(R.string.wwe_sub).uppercase(), color = LauncherColors.textMuted, fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
            Spacer(Modifier.height(14.dp))
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                Box(Modifier.size(width = 172.dp, height = 50.dp)) {
                    Box(Modifier.offset(5.dp, 5.dp).size(width = 166.dp, height = 44.dp).background(LauncherColors.textPrimary))
                    Box(
                        Modifier.size(width = 166.dp, height = 44.dp).background(LauncherColors.crimson).clickable(onClick = onStartGame),
                        contentAlignment = Alignment.Center,
                    ) {
                        Text(stringResource(R.string.wwe_play).uppercase() + "  ▸", color = LauncherColors.onAccent, fontSize = 15.sp, fontWeight = FontWeight.Black, letterSpacing = 5.sp, maxLines = 1)
                    }
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Box(Modifier.size(9.dp).clip(CircleShape).background(if (ready) LauncherColors.ready else LauncherColors.crimson))
                    Text(stringResource(if (ready) R.string.wwe_ready else R.string.wwe_missing), color = LauncherColors.textPrimary, fontSize = 11.sp, fontWeight = FontWeight.SemiBold, modifier = Modifier.padding(start = 7.dp))
                }
            }
        }
        Row(Modifier.align(Alignment.BottomEnd).padding(end = 18.dp, bottom = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LaunchParams.all.filter { it.key == "render_resolution" || it.key == "fps_limit" }.forEach { param ->
                val option = LaunchParams.selectedOption(ini, param)
                Text(
                    if (option != null) stringResource(option.labelRes) else LaunchParams.valueOf(ini, param),
                    color = LauncherColors.textPrimary, fontSize = 10.sp, fontWeight = FontWeight.Bold,
                    modifier = Modifier.background(LauncherColors.surface).border(BorderStroke(1.dp, LauncherColors.textPrimary)).padding(horizontal = 10.dp, vertical = 5.dp),
                )
            }
        }
    }
}
