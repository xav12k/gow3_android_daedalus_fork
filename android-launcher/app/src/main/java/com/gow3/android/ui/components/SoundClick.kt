package com.gow3.android.ui.components

import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import ro.cobrabm.fexdroid.UiSound

/** A button: clickable, with the button sound. Everything that is not a button uses plain clickable and stays silent. */
@Composable
internal fun Modifier.soundClick(
    enabled: Boolean = true,
    touches: MutableInteractionSource? = null,
    ripple: Boolean = true,
    onClick: () -> Unit,
): Modifier {
    val context = LocalContext.current
    return clickable(
        interactionSource = touches,
        indication = if (ripple) LocalIndication.current else null,
        enabled = enabled,
        onClick = {
            UiSound.tap(context)
            onClick()
        },
    )
}
