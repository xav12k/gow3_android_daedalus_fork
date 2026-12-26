package com.gow3.android.feature.home

import android.content.pm.PackageManager
import androidx.annotation.DrawableRes
import androidx.compose.foundation.Image
import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.calculateEndPadding
import androidx.compose.foundation.layout.calculateStartPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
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
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.R
import com.gow3.android.data.LaunchParams
import com.gow3.android.ui.components.LauncherColors
import kotlinx.coroutines.delay
import java.io.File

/** One of the small plates of the belt. */
internal class BeltPlate(val label: String, @param:DrawableRes val icon: Int, val onClick: () -> Unit)

private val Gold = Brush.verticalGradient(
    0f to Color(0xFFFFF0B0), 0.45f to Color(0xFFE9B02E), 0.55f to Color(0xFFA86F0C), 1f to Color(0xFFFFDC7A),
)
private val GoldWide = Brush.linearGradient(
    0f to Color(0xFFFFF3C0), 0.3f to Color(0xFFE9B02E), 0.5f to Color(0xFFFFE79A), 0.7f to Color(0xFFB0760E), 1f to Color(0xFFFFDC7A),
)
private val Lit = Brush.verticalGradient(listOf(Color(0xFFE6FAFF), Color(0xFF35C8FF)))
private val Leather = Brush.verticalGradient(listOf(Color(0xFF2A221A), Color(0xFF15100B), Color(0xFF080604)))
private val Enamel = Brush.verticalGradient(listOf(Color(0xFF2B2620), Color(0xFF0D0A07)))
private val EnamelDeep = Brush.radialGradient(listOf(Color(0xFF3A2C16), Color(0xFF0B0805)))
private val OnGold = Color(0xFF1A1204)
private val Cyan = Color(0xFF7FE3FF)

/** A plate whose corners are bent inwards. */
private class NotchedShape(private val notch: Dp) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val r = with(density) { notch.toPx() }.coerceAtMost(size.minDimension / 2)
        val near = r * 2 / 3
        val w = size.width
        val h = size.height
        return Outline.Generic(Path().apply {
            moveTo(r, 0f)
            lineTo(w - r, 0f)
            cubicTo(w - r, near, w - near, r, w, r)
            lineTo(w, h - r)
            cubicTo(w - near, h - r, w - r, h - near, w - r, h)
            lineTo(r, h)
            cubicTo(r, h - near, near, h - r, 0f, h - r)
            lineTo(0f, r)
            cubicTo(near, r, r, near, r, 0f)
            close()
        })
    }
}

/** The plate in the middle of the belt: wide, with a crown at the top and one at the bottom. */
private object CrownShape : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val path = Path()
        fun to(ax: Float, ay: Float, bx: Float, by: Float, x: Float, y: Float) = path.cubicTo(
            ax * size.width, ay * size.height, bx * size.width, by * size.height, x * size.width, y * size.height,
        )
        path.moveTo(0f, size.height / 2)
        to(0f, .24f, .10f, .13f, .27f, .12f)
        to(.36f, .115f, .40f, 0f, .5f, 0f)
        to(.60f, 0f, .64f, .115f, .73f, .12f)
        to(.90f, .13f, 1f, .24f, 1f, .5f)
        to(1f, .76f, .90f, .87f, .73f, .88f)
        to(.64f, .885f, .60f, 1f, .5f, 1f)
        to(.40f, 1f, .36f, .885f, .27f, .88f)
        to(.10f, .87f, 0f, .76f, 0f, .5f)
        path.close()
        return Outline.Generic(path)
    }
}

private fun clockText(): String = java.text.SimpleDateFormat("HH:mm", java.util.Locale.getDefault()).format(java.util.Date())

/**
 * The home screen: the gold art with its own logo, and the menu as a championship belt along the bottom. PLAY is the
 * big plate, three small [plates] on each side open the rest.
 */
@Composable
internal fun BeltHome(ready: Boolean, ini: Map<String, String>, plates: List<BeltPlate>, onStartGame: () -> Unit) {
    val context = LocalContext.current
    val codeReady = remember { File(context.filesDir, "gow3port").isDirectory }
    val graphicsReady = remember { context.packageManager.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_LEVEL) }
    var clock by remember { mutableStateOf(clockText()) }
    LaunchedEffect(Unit) {
        while (true) { clock = clockText(); delay(20_000) }
    }
    // The belt goes from edge to edge, what one touches stays clear of the camera hole; the same on both sides.
    val safe = WindowInsets.safeDrawing.asPaddingValues()
    val direction = LocalLayoutDirection.current
    val side = maxOf(safe.calculateStartPadding(direction), safe.calculateEndPadding(direction), 8.dp) + 14.dp
    BoxWithConstraints(Modifier.fillMaxSize().background(Color(0xFF3A2600))) {
        val centre = (maxWidth * 0.25f).coerceAtMost(218.dp)
        Image(
            painter = painterResource(R.drawable.wwe2k23_home),
            contentDescription = null,
            modifier = Modifier.fillMaxSize(),
            contentScale = ContentScale.Crop,
            alignment = Alignment.TopCenter,
        )
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(0.6f to Color.Transparent, 1f to Color(0xBF000000))))

        Column(
            Modifier.align(Alignment.TopStart).padding(start = side, top = safe.calculateTopPadding() + 14.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                StatusChip("GAME", ready)
                StatusChip("CODE", codeReady)
                StatusChip("GRAPHICS", graphicsReady)
            }
            Text(
                "ANDROID PORT BY SHADOW XAVIER", color = OnGold, fontSize = 9.5.sp,
                fontWeight = FontWeight.ExtraBold, letterSpacing = 1.4.sp,
            )
        }
        Text(
            clock, color = OnGold, fontSize = 13.sp, fontWeight = FontWeight.ExtraBold,
            modifier = Modifier.align(Alignment.TopEnd).padding(end = side, top = safe.calculateTopPadding() + 16.dp),
        )

        Box(
            Modifier.align(Alignment.BottomCenter).fillMaxWidth().padding(bottom = safe.calculateBottomPadding() + 7.dp).height(114.dp),
            contentAlignment = Alignment.Center,
        ) {
            Strap()
            Row(
                Modifier.fillMaxWidth().padding(horizontal = side),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                plates.take(3).forEach { SmallPlate(it) }
                PlayPlate(ready, ini, centre, onStartGame)
                plates.drop(3).forEach { SmallPlate(it) }
            }
        }
    }
}

/** Black leather with gold edges and a seam. */
@Composable
private fun Strap() {
    Box(
        Modifier.fillMaxWidth().height(84.dp).shadow(10.dp).background(Leather).drawBehind {
            val edge = 1.6.dp.toPx()
            val seam = 6.dp.toPx()
            val stitches = PathEffect.dashPathEffect(floatArrayOf(7.dp.toPx(), 5.dp.toPx()))
            for (top in listOf(true, false)) {
                drawRect(Gold, Offset(0f, if (top) 0f else size.height - edge), Size(size.width, edge))
                val y = if (top) seam else size.height - seam
                drawLine(Color(0x99E0B040), Offset(0f, y), Offset(size.width, y), 1.2.dp.toPx(), pathEffect = stitches)
            }
        },
    )
}

@Composable
private fun RowScope.SmallPlate(plate: BeltPlate) {
    val touches = remember { MutableInteractionSource() }
    val focused by touches.collectIsFocusedAsState() // with a controller
    Box(
        Modifier
            .weight(1f)
            .height(60.dp)
            .clip(NotchedShape(9.dp))
            .background(if (focused) Lit else Gold)
            .clickable(interactionSource = touches, indication = LocalIndication.current, onClick = plate.onClick)
            .padding(2.5.dp)
            .clip(NotchedShape(8.dp))
            .background(Enamel),
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(3.dp)) {
            Image(
                painterResource(plate.icon), null, Modifier.size(22.dp),
                colorFilter = ColorFilter.tint(if (focused) Cyan else Color(0xFFFFD873)),
            )
            Text(
                plate.label.uppercase(), color = Color.White, fontSize = 10.5.sp, lineHeight = 12.sp,
                fontWeight = FontWeight.Black, letterSpacing = 0.4.sp, maxLines = 1, softWrap = false, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.padding(horizontal = 4.dp),
            )
        }
    }
}

@Composable
private fun PlayPlate(ready: Boolean, ini: Map<String, String>, width: Dp, onStartGame: () -> Unit) {
    val touches = remember { MutableInteractionSource() }
    val focused by touches.collectIsFocusedAsState()
    Box(
        Modifier
            .width(width)
            .height(114.dp)
            .shadow(12.dp, CrownShape)
            .clip(CrownShape)
            .background(if (focused) Lit else GoldWide)
            .clickable(interactionSource = touches, indication = LocalIndication.current, onClick = onStartGame)
            .padding(horizontal = 11.dp, vertical = 10.dp)
            .clip(CrownShape)
            .background(Color(0xFF5A3500))
            .padding(1.2.dp)
            .clip(CrownShape)
            .background(EnamelDeep),
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.padding(bottom = 4.dp)) {
            Image(painterResource(R.drawable.ic_play), null, Modifier.size(17.dp), colorFilter = ColorFilter.tint(Cyan))
            Text(
                stringResource(R.string.wwe_play).uppercase(),
                style = TextStyle(
                    brush = Gold, fontSize = if (width < 200.dp) 34.sp else 40.sp, lineHeight = 40.sp,
                    fontWeight = FontWeight.Black, fontStyle = FontStyle.Italic, letterSpacing = 1.sp,
                ),
                maxLines = 1, softWrap = false,
            )
            Text(
                if (ready) {
                    LaunchParams.all.filter { it.key == "render_resolution" || it.key == "fps_limit" }.map { param ->
                        val option = LaunchParams.selectedOption(ini, param)
                        if (option != null) stringResource(option.labelRes) else LaunchParams.valueOf(ini, param)
                    }.joinToString("  /  ").uppercase()
                } else stringResource(R.string.wwe_missing),
                color = if (ready) Color.White else Color(0xFFFF8A80), fontSize = 9.sp, lineHeight = 11.sp,
                fontWeight = FontWeight.Bold, letterSpacing = 0.4.sp, maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.padding(horizontal = 10.dp),
            )
        }
    }
}

@Composable
private fun StatusChip(label: String, ok: Boolean) {
    Row(
        Modifier.clip(RoundedCornerShape(4.dp)).background(Color(0xD10B0906)).padding(horizontal = 9.dp, vertical = 5.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        Box(Modifier.size(7.dp).clip(CircleShape).background(if (ok) LauncherColors.ready else Color(0xFFFF4D5E)))
        Text(label, color = Color.White, fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
    }
}
