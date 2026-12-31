package com.gow3.android.feature.home

import android.content.pm.PackageManager
import androidx.annotation.DrawableRes
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.calculateEndPadding
import androidx.compose.foundation.layout.calculateStartPadding
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.paddingFromBaseline
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.CutCornerShape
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
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import com.gow3.android.R
import com.gow3.android.data.LaunchParams
import com.gow3.android.ui.components.LauncherColors
import com.gow3.android.ui.components.soundClick
import kotlinx.coroutines.delay
import java.io.File

/** The look of every launcher page (WWE 2K19): black, red, white, slanted bars. */
internal object HomeColors {
    val night = Color(0xFF0E0A0B)
    val rail = Color(0xD10D0809)
    val card = Color(0xDB1E1214)
    val gold = Color(0xFFFF2B2B)
    val onGold = Color(0xFFFFFFFF)
    val soft = Color(0xFFCDB8BA)
    val hairline = Color(0x1AFFFFFF)
}

/** The tall narrow letters of PLAY and of the page titles (Anton, SIL Open Font License). */
internal val TitleFont = FontFamily(Font(R.font.anton))

/** A page of the launcher, as the side menu shows it. */
internal class HomeEntry(val label: String, @param:DrawableRes val icon: Int, val onClick: () -> Unit)

/** Where things are: the design is 1920 x 864, the side menu goes by the height and stays clear of the camera hole. */
internal class HomeMetrics(width: Dp, height: Dp, val safeStart: Dp, val safeEnd: Dp) {
    val tall = height.value / 864f
    val unit = minOf(tall, width.value / 1920f * 1.04f)
    val railStart = maxOf((33 * tall).dp, safeStart + 8.dp)
    val railWidth = maxOf((156 * tall).dp, 66.dp)
    val contentStart = railStart + railWidth
    fun of(design: Float): Dp = (design * unit).dp
}

@Composable
internal fun rememberHomeMetrics(width: Dp, height: Dp): HomeMetrics {
    val safe = WindowInsets.safeDrawing.asPaddingValues()
    val direction = LocalLayoutDirection.current
    val start = safe.calculateStartPadding(direction)
    val end = safe.calculateEndPadding(direction)
    return remember(width, height, start, end) { HomeMetrics(width, height, start, end) }
}

/** A size of the drawing as a text size: a larger system font does not break the picture. */
@Composable
internal fun HomeMetrics.text(design: Float, least: Float = 0f): TextUnit =
    with(LocalDensity.current) { maxOf(of(design), least.dp).toSp() }

/** AJ Styles on the red cover art, slanted red bars on the left. [dim] is for the pages with text on top. */
@Composable
internal fun BoxScope.HomeArt(dim: Boolean) {
    Image(
        painter = painterResource(R.drawable.wwe2k19_home),
        contentDescription = null,
        modifier = Modifier.fillMaxSize(),
        contentScale = ContentScale.Crop,
        alignment = Alignment.TopEnd,
    )
    if (dim) {
        Box(
            Modifier.fillMaxSize().background(
                Brush.horizontalGradient(0f to Color(0xF50E0A0B), 0.55f to Color(0xED0E0A0B), 1f to Color(0xCC0E0A0B)),
            ),
        )
    }
}

/** The side menu, the same on the home screen and on every page. */
@Composable
internal fun HomeRail(metrics: HomeMetrics, entries: List<HomeEntry>, active: Int = -1) {
    // 2K19: the side menu is a slanted red-edged plate, not a rounded one.
    val shape = CutCornerShape(topEnd = (46 * metrics.tall).dp, bottomStart = (46 * metrics.tall).dp)
    val size = with(LocalDensity.current) { maxOf((15.8f * metrics.tall).dp, 7.6.dp).toSp() }
    val spacing = with(LocalDensity.current) { (1.2f * metrics.tall).dp.toSp() }
    Column(
        Modifier
            .padding(start = metrics.railStart, top = (31 * metrics.tall).dp, bottom = (28 * metrics.tall).dp)
            .width(metrics.railWidth)
            .fillMaxHeight()
            .clip(shape)
            .background(HomeColors.rail)
            .border(2.dp, HomeColors.gold.copy(alpha = 0.8f), shape),
    ) {
        entries.forEachIndexed { index, entry ->
            val touches = remember { MutableInteractionSource() }
            val focused by touches.collectIsFocusedAsState() // with a controller
            val on = index == active
            if (index > 0) Box(Modifier.fillMaxWidth().height(1.dp).background(HomeColors.hairline))
            Column(
                Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .background(if (on) HomeColors.gold else if (focused) HomeColors.gold.copy(alpha = 0.28f) else Color.Transparent)
                    .soundClick(touches = touches, onClick = entry.onClick),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center,
            ) {
                Image(
                    painterResource(entry.icon), null, Modifier.size((44 * metrics.tall).dp),
                    colorFilter = ColorFilter.tint(if (on) HomeColors.onGold else HomeColors.gold),
                )
                Text(
                    entry.label.uppercase(), color = if (on) HomeColors.onGold else Color.White, fontSize = size, lineHeight = size,
                    fontWeight = FontWeight.ExtraBold, letterSpacing = spacing, maxLines = 1, softWrap = false,
                    overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = (9 * metrics.tall).dp),
                )
            }
        }
    }
}

/** A red line that fades out to the right. */
@Composable
internal fun GoldLine(modifier: Modifier) {
    Box(modifier.background(Brush.horizontalGradient(0f to HomeColors.gold, 1f to HomeColors.gold.copy(alpha = 0f))))
}

private fun clockText(): String = java.text.SimpleDateFormat("HH:mm", java.util.Locale.getDefault()).format(java.util.Date())

/** The home screen: side menu, the name, the big PLAY, AJ Styles on the right. */
@Composable
internal fun HomeStart(ready: Boolean, ini: Map<String, String>, entries: List<HomeEntry>, onStartGame: () -> Unit) {
    val context = LocalContext.current
    val codeReady = remember { File(context.filesDir, "gow3port").isDirectory }
    val graphicsReady = remember { context.packageManager.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_LEVEL) }
    var clock by remember { mutableStateOf(clockText()) }
    LaunchedEffect(Unit) {
        while (true) { clock = clockText(); delay(20_000) }
    }
    BoxWithConstraints(Modifier.fillMaxSize().background(HomeColors.night)) {
        val m = rememberHomeMetrics(maxWidth, maxHeight)
        val left = m.contentStart + m.of(54f)
        // On a narrow screen the drawing is smaller than the height: keep it in the middle.
        val down = (maxHeight - m.of(864f)) / 2
        fun Modifier.at(y: Float) = offset(x = left, y = down + m.of(y))

        HomeArt(dim = false)
        HomeRail(m, entries)
        Image(
            painterResource(R.drawable.wwe2k19_logo), null,
            Modifier.offset(x = left - m.of(14f), y = down + m.of(93f)).width(m.of(702f)),
            contentScale = ContentScale.FillWidth,
        )

        val touches = remember { MutableInteractionSource() }
        val pressed by touches.collectIsPressedAsState()
        val focused by touches.collectIsFocusedAsState()
        val lit = pressed || focused
        Box(
            Modifier.at(313f).width(m.of(680f)).height(m.of(392f))
                // The sound of PLAY is the bell, and only when the game can start: see MainActivity.
                .clickable(interactionSource = touches, indication = null, onClick = onStartGame),
        ) {
            val word = stringResource(R.string.wwe_play).uppercase()
            Row {
                Text(
                    word, color = if (lit) Color(0xFFFFC9C4) else Color.White, fontFamily = TitleFont,
                    fontSize = m.text(if (word.length > 4) 1000f / word.length else 250f), lineHeight = 1.506.em, maxLines = 1, softWrap = false,
                    modifier = Modifier.paddingFromBaseline(top = m.of(300f)),
                )
                Image(
                    painterResource(R.drawable.home_play), null,
                    Modifier
                        .padding(start = m.of(24f), top = m.of(107f))
                        .size(m.of(184f), m.of(200f))
                        .graphicsLayer {
                            val scale = if (pressed) 0.92f else if (focused) 1.12f else 1f
                            scaleX = scale
                            scaleY = scale
                        },
                )
            }
            GoldLine(Modifier.offset(y = m.of(337f)).width(m.of(640f)).height(m.of(8f)))
        }

        Text(
            if (ready) {
                LaunchParams.all.filter { it.key == "render_resolution" || it.key == "fps_limit" }.map { param ->
                    val option = LaunchParams.selectedOption(ini, param)
                    if (option != null) stringResource(option.labelRes) else LaunchParams.valueOf(ini, param)
                }.joinToString("  ·  ").uppercase()
            } else stringResource(R.string.wwe_missing),
            color = if (ready) Color(0xFFFFB3AD) else Color(0xFFFF8A80), fontSize = m.text(22f, 9f), lineHeight = m.text(26f, 10.5f),
            fontWeight = FontWeight.ExtraBold, letterSpacing = m.text(if (ready) 3.2f else 0.8f), maxLines = 1,
            modifier = Modifier.at(673f),
        )
        Text(
            "ANDROID PORT BY SHADOW XAVIER", color = Color(0xFFCDB8BA), fontSize = m.text(18f, 7.5f), lineHeight = m.text(22f, 9f),
            fontWeight = FontWeight.ExtraBold, letterSpacing = m.text(3.6f), maxLines = 1, modifier = Modifier.at(724f),
        )
        Row(Modifier.at(765f), horizontalArrangement = Arrangement.spacedBy(m.of(13f))) {
            StatusChip(m, "GAME", ready)
            StatusChip(m, "CODE", codeReady)
            StatusChip(m, "GRAPHICS", graphicsReady)
        }
        Text(
            clock, color = Color.White, fontSize = m.text(28f, 11f), fontWeight = FontWeight.ExtraBold,
            modifier = Modifier.align(Alignment.TopEnd).padding(end = maxOf(m.of(44f), m.safeEnd + 12.dp), top = m.of(30f)),
        )
    }
}

@Composable
private fun StatusChip(m: HomeMetrics, label: String, ok: Boolean) {
    val color = if (ok) LauncherColors.ready else Color(0xFFFF4D5E)
    Row(
        Modifier.clip(CutCornerShape(topStart = m.of(14f), bottomEnd = m.of(14f))).background(Color(0xBF0A0506)).height(m.of(45f)).padding(horizontal = m.of(20f)),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(m.of(11f)),
    ) {
        Box(Modifier.size(m.of(15f)).clip(CircleShape).background(color))
        Text(
            label, color = Color.White, fontSize = m.text(18f, 7.5f), lineHeight = m.text(20f, 8.5f),
            fontWeight = FontWeight.ExtraBold, letterSpacing = m.text(1.8f), maxLines = 1,
        )
    }
}
