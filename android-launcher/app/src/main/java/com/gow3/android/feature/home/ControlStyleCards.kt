package com.gow3.android.feature.home

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.ui.components.soundClick
import ro.cobrabm.fexdroid.ControlStyles

/** All looks of the touch controls as pictures, three in a row; the chosen one has a gold frame. */
@Composable
internal fun ControlStyleCards() {
    val context = LocalContext.current
    var chosen by remember { mutableIntStateOf(ControlStyles.chosen(context)) }
    val shape = RoundedCornerShape(14.dp)
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(9.dp)) {
        (0 until ControlStyles.count()).chunked(3).forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(9.dp)) {
                row.forEach { index ->
                    val on = index == chosen
                    Column(
                        Modifier
                            .weight(1f)
                            .clip(shape)
                            .background(if (on) Color(0xFF232A4A) else HomeColors.card)
                            .border(if (on) 2.dp else 1.dp, if (on) HomeColors.gold else HomeColors.hairline, shape)
                            .soundClick {
                                chosen = index
                                ControlStyles.choose(context, index)
                            }
                            .padding(horizontal = 8.dp, vertical = 10.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                    ) {
                        Canvas(Modifier.fillMaxWidth().height(76.dp)) {
                            drawIntoCanvas { ControlStyles.draw(it.nativeCanvas, index, size.width, size.height) }
                        }
                        Text(
                            if (on) "✓ " + ControlStyles.name(index) else ControlStyles.name(index),
                            color = if (on) HomeColors.gold else Color.White, fontSize = 12.5.sp, lineHeight = 16.sp,
                            fontWeight = FontWeight.Bold, maxLines = 1, modifier = Modifier.padding(top = 7.dp),
                        )
                    }
                }
            }
        }
    }
}
