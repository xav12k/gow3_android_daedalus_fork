package com.gow3.android.feature.home

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import com.gow3.android.ui.components.soundClick
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.R
import com.gow3.android.ui.components.LauncherColors
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import ro.cobrabm.fexdroid.GpuDriverManager

/** The file's name without its ending: the name of a driver that brings none. */
private fun nameOf(context: Context, uri: Uri): String = try {
    context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
        val column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
        if (column >= 0 && cursor.moveToFirst()) cursor.getString(column)?.substringBeforeLast('.') else null
    }.orEmpty()
} catch (_: Exception) { "" }

@Composable
internal fun GpuDriverCard() {
    val context = LocalContext.current
    if (!GpuDriverManager.supported(context)) return
    val scope = rememberCoroutineScope()
    var installed by remember { mutableStateOf(GpuDriverManager.installed(context)) }
    var selected by remember { mutableStateOf(GpuDriverManager.selected(context)) }
    var expanded by remember { mutableStateOf(false) }
    var busy by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<String?>(null) }
    // Mali test build: the Turnip choices only on an Adreno phone, the app's PanVK only on a Mali phone.
    val adreno = GpuDriverManager.adrenoDevice()
    val mali = GpuDriverManager.maliDevice()
    val choices = listOf(
        "auto" to stringResource(R.string.gpu_driver_auto),
        "system" to stringResource(R.string.gpu_driver_system),
    ) + (if (mali) listOf("panvk-next" to stringResource(R.string.gpu_driver_panvk_next)) else emptyList()) +
        (if (mali && GpuDriverManager.csfMali(GpuDriverManager.renderer(context)))
            listOf("panvk" to stringResource(R.string.gpu_driver_panvk)) else emptyList()) + (if (adreno) listOf(
        "gen8" to stringResource(R.string.gpu_driver_bundled),
        "adreno7xx" to stringResource(R.string.gpu_driver_adreno7xx),
    ) else emptyList()) + installed.map { "custom:${it.id}" to "${it.name} (${it.id.take(8)})" }
    val label = choices.firstOrNull { it.first == selected }?.second
        ?: stringResource(R.string.gpu_driver_missing)
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) {
            busy = true
            scope.launch {
                try {
                    withContext(Dispatchers.IO) { GpuDriverManager.importDriver(context, uri, nameOf(context, uri)) }
                    installed = GpuDriverManager.installed(context)
                    selected = GpuDriverManager.selected(context)
                } catch (ex: Exception) {
                    error = GpuDriverManager.error(context, ex)
                } finally { busy = false }
            }
        }
    }
    Column(
        modifier = Modifier.padding(top = 12.dp).fillMaxWidth().clip(RoundedCornerShape(14.dp))
            .background(LauncherColors.surface)
            .border(BorderStroke(1.dp, LauncherColors.gold.copy(alpha = 0.5f)), RoundedCornerShape(14.dp))
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Text(stringResource(R.string.gpu_driver_title), color = LauncherColors.gold,
            fontSize = 11.sp, fontWeight = FontWeight.Bold)
        Column {
            Text(label, color = LauncherColors.textPrimary, fontSize = 14.sp,
                modifier = Modifier.fillMaxWidth().soundClick(enabled = !busy) { expanded = true }.padding(vertical = 8.dp))
            DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                choices.forEach { (value, name) ->
                    DropdownMenuItem(text = { Text(if (value == selected) "✓ $name" else name) }, onClick = {
                        ro.cobrabm.fexdroid.UiSound.tap(context)
                        expanded = false
                        try { GpuDriverManager.select(context, value); selected = value }
                        catch (ex: Exception) { error = GpuDriverManager.error(context, ex) }
                    })
                }
            }
        }
        if (mali) {
            val chip = GpuDriverManager.renderer(context)
            Text(stringResource(R.string.gpu_driver_mali_note, chip.ifEmpty { "Mali" }),
                color = LauncherColors.textMuted, fontSize = 12.sp)
        }
        Text(stringResource(R.string.gpu_driver_hint), color = LauncherColors.textMuted, fontSize = 12.sp)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            TextButton(enabled = !busy, onClick = {
                ro.cobrabm.fexdroid.UiSound.tap(context)
                try { picker.launch(arrayOf("*/*")) }
                catch (ex: Exception) { error = GpuDriverManager.error(context, ex) }
            }) { Text(stringResource(if (busy) R.string.gpu_driver_importing else R.string.gpu_driver_import), color = LauncherColors.gold) }
        }
    }
    if (error != null) {
        AlertDialog(onDismissRequest = { error = null },
            title = { Text(stringResource(R.string.gpu_driver_error)) },
            text = { Text(error.orEmpty()) },
            confirmButton = { TextButton(onClick = { error = null }) { Text(stringResource(android.R.string.ok)) } })
    }
}
