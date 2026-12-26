package com.gow3.android.feature.home

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.annotation.DrawableRes
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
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
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import com.gow3.android.R
import com.gow3.android.ui.components.soundClick
import kotlinx.coroutines.launch

/** The places of the port's author, on the credits before the game and in Extras. */
internal object PortLinks {
    class Link(val kind: String, val name: String, val shown: String, val url: String, @param:DrawableRes val icon: Int)

    val all = listOf(
        Link("YOUTUBE", "Shaddow Xavier", "youtube.com/@shaddowxavier", "https://youtube.com/@shaddowxavier", R.drawable.ic_video),
        Link("TELEGRAM CHANNEL", "Xavier Gaming Emulation", "t.me/xaviergamingemulation", "https://t.me/xaviergamingemulation", R.drawable.ic_send),
        Link("TELEGRAM GROUP", "Android Ports Community", "t.me/AndroidPortsCommunity", "https://t.me/AndroidPortsCommunity", R.drawable.ic_send),
    )

    const val WEBSITE = "https://volvisionmods.com"

    fun open(context: Context, url: String) {
        try {
            context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
        } catch (_: Exception) {
            Toast.makeText(context, url, Toast.LENGTH_LONG).show()
        }
    }
}

private const val CREDITS_MS = 5000

/** Five seconds between PLAY and the game. A link stops the clock: the game then waits for the button. */
@Composable
internal fun CreditsScreen(onDone: () -> Unit) {
    val context = LocalContext.current
    val shown = remember { Animatable(0f) }
    val passed = remember { Animatable(0f) }
    var waiting by remember { mutableStateOf(false) }
    var done by remember { mutableStateOf(false) }
    fun finish() {
        if (!done) { done = true; onDone() }
    }
    BackHandler { finish() }
    LaunchedEffect(waiting) {
        launch { shown.animateTo(1f, tween(450)) }
        if (!waiting) {
            passed.animateTo(1f, tween(CREDITS_MS, easing = LinearEasing))
            finish()
        }
    }
    BoxWithConstraints(Modifier.fillMaxSize().background(HomeColors.night)) {
        val m = rememberHomeMetrics(maxWidth, maxHeight)
        val left = maxOf(m.of(110f), m.safeStart + 24.dp)
        Image(
            painterResource(R.drawable.wwe2k23_credits), null, Modifier.fillMaxSize(),
            contentScale = ContentScale.Crop, alignment = Alignment.TopEnd,
        )
        Box(
            Modifier.fillMaxSize().background(
                Brush.horizontalGradient(0f to Color(0x8C0B0E1A), 0.4f to Color(0x590B0E1A), 0.58f to Color(0x000B0E1A)),
            ),
        )
        Column(
            Modifier.align(Alignment.CenterStart).padding(start = left).width(m.of(860f)).graphicsLayer {
                alpha = shown.value
                translationX = (1f - shown.value) * -40f
            },
        ) {
            Text(
                "ANDROID PORT MADE BY", color = HomeColors.gold, fontSize = m.text(23f, 9.5f), fontWeight = FontWeight.ExtraBold,
                letterSpacing = m.text(5f),
            )
            Text(
                "SHADOW XAVIER", color = Color.White, fontFamily = TitleFont, fontSize = m.text(128f), lineHeight = 1.506.em,
                maxLines = 1, softWrap = false,
            )
            GoldLine(Modifier.width(m.of(760f)).height(m.of(8f)))
            Column(Modifier.padding(top = m.of(30f)), verticalArrangement = Arrangement.spacedBy(m.of(16f))) {
                PortLinks.all.forEach { link ->
                    LinkRow(m, link) { waiting = true; PortLinks.open(context, link.url) }
                }
            }
            Text(
                "Updates and more games: volvisionmods.com", color = HomeColors.soft, fontSize = m.text(23f, 9.5f),
                fontWeight = FontWeight.Bold,
                modifier = Modifier
                    .padding(top = m.of(14f))
                    .soundClick { waiting = true; PortLinks.open(context, PortLinks.WEBSITE) }
                    .padding(vertical = m.of(12f)),
            )
        }
        Text(
            if (waiting) "START GAME" else "SKIP", color = HomeColors.onGold, fontSize = m.text(25f, 11f), fontWeight = FontWeight.Black,
            letterSpacing = m.text(2f),
            modifier = Modifier
                .align(Alignment.TopEnd)
                .padding(end = maxOf(m.of(44f), m.safeEnd + 16.dp), top = m.of(40f))
                .clip(RoundedCornerShape(10.dp))
                .background(HomeColors.gold)
                .soundClick { finish() }
                .padding(horizontal = 18.dp, vertical = 9.dp),
        )
        if (!waiting) {
            Box(Modifier.align(Alignment.BottomStart).fillMaxWidth().height(4.dp).background(Color(0x33FFFFFF))) {
                Box(Modifier.fillMaxHeight().fillMaxWidth(passed.value).background(HomeColors.gold))
            }
        }
    }
}

@Composable
private fun LinkRow(m: HomeMetrics, link: PortLinks.Link, onClick: () -> Unit) {
    val shape = RoundedCornerShape(m.of(26f))
    Row(
        Modifier
            .width(m.of(760f))
            .clip(shape)
            .background(HomeColors.card)
            .border(1.dp, HomeColors.gold.copy(alpha = 0.45f), shape)
            .soundClick(onClick = onClick)
            .padding(horizontal = m.of(24f), vertical = m.of(15f)),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(m.of(24f)),
    ) {
        Box(
            Modifier.size(m.of(74f)).clip(RoundedCornerShape(m.of(18f))).background(HomeColors.gold),
            contentAlignment = Alignment.Center,
        ) { Image(painterResource(link.icon), null, Modifier.size(m.of(46f)), colorFilter = ColorFilter.tint(HomeColors.onGold)) }
        Column(Modifier.weight(1f)) {
            Text(
                link.kind, color = HomeColors.gold, fontSize = m.text(17f, 7.5f), lineHeight = m.text(21f, 9f),
                fontWeight = FontWeight.ExtraBold, letterSpacing = m.text(2.4f),
            )
            Text(link.name, color = Color.White, fontSize = m.text(30f, 12f), lineHeight = m.text(37f, 15f), fontWeight = FontWeight.Bold, maxLines = 1)
            Text(link.shown, color = HomeColors.soft, fontSize = m.text(21f, 9f), lineHeight = m.text(26f, 11f), maxLines = 1)
        }
    }
}
