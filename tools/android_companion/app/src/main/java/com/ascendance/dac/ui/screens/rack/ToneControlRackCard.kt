package com.ascendance.dac.ui.screens.rack

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.Tune
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.ui.components.CollapsibleRackCard
import com.ascendance.dac.ui.components.NumericValueDialog
import com.ascendance.dac.ui.components.ValuePill
import com.ascendance.dac.ui.theme.AscendanceColors
import java.util.Locale
import kotlin.math.abs
import kotlin.math.roundToInt

@Composable
fun ToneControlRackCard(
    dspPro: DspProConfig,
    expanded: Boolean,
    onToggleExpand: () -> Unit,
    onUpdateTone: (Float, Float) -> Unit
) {
    val bass = dspPro.toneBassDb.coerceIn(DspDefaults.MIN_TONE_DB, DspDefaults.MAX_TONE_DB)
    val treble = dspPro.toneTrebleDb.coerceIn(DspDefaults.MIN_TONE_DB, DspDefaults.MAX_TONE_DB)
    val isActive = abs(bass) >= 0.05f || abs(treble) >= 0.05f
    var editTarget by remember { mutableStateOf<String?>(null) }

    val subtitle = if (isActive) {
        String.format(Locale.US, "Bass %+.1f dB · Treble %+.1f dB", bass, treble)
    } else {
        "Flat (0.0 dB · 100 Hz / 10 kHz)"
    }

    CollapsibleRackCard(
        title = "Tone Control",
        subtitle = subtitle,
        icon = Icons.Outlined.Tune,
        expanded = expanded,
        onToggleExpand = onToggleExpand,
        accentActive = isActive,
        accentColor = AscendanceColors.AccentBlue
    ) {
        val colors = MaterialTheme.colorScheme
        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Bass (100 Hz Low Shelf)", fontSize = 12.sp, color = colors.onSurfaceVariant)
                ValuePill(
                    text = String.format(Locale.US, "%+.1f dB", bass),
                    onClick = { editTarget = "bass" }
                )
            }
            Slider(
                value = bass,
                onValueChange = { raw ->
                    val snapped = (raw * 2.0f).roundToInt() / 2.0f
                    onUpdateTone(snapped, treble)
                },
                valueRange = DspDefaults.MIN_TONE_DB..DspDefaults.MAX_TONE_DB,
                steps = 23
            )
        }

        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Treble (10 kHz High Shelf)", fontSize = 12.sp, color = colors.onSurfaceVariant)
                ValuePill(
                    text = String.format(Locale.US, "%+.1f dB", treble),
                    onClick = { editTarget = "treble" }
                )
            }
            Slider(
                value = treble,
                onValueChange = { raw ->
                    val snapped = (raw * 2.0f).roundToInt() / 2.0f
                    onUpdateTone(bass, snapped)
                },
                valueRange = DspDefaults.MIN_TONE_DB..DspDefaults.MAX_TONE_DB,
                steps = 23
            )
        }

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
            OutlinedButton(
                onClick = { onUpdateTone(0.0f, 0.0f) },
                enabled = isActive,
                modifier = Modifier.height(34.dp)
            ) {
                Text("Reset Flat", fontSize = 12.sp)
            }
        }
    }

    if (editTarget == "bass") {
        NumericValueDialog(
            title = "Tone Bass (100 Hz)",
            unit = "dB",
            initialValue = bass,
            minValue = DspDefaults.MIN_TONE_DB,
            maxValue = DspDefaults.MAX_TONE_DB,
            decimals = 1,
            onDismiss = { editTarget = null },
            onConfirm = { valDb ->
                val snapped = (valDb * 2.0f).roundToInt() / 2.0f
                onUpdateTone(snapped, treble)
            }
        )
    } else if (editTarget == "treble") {
        NumericValueDialog(
            title = "Tone Treble (10 kHz)",
            unit = "dB",
            initialValue = treble,
            minValue = DspDefaults.MIN_TONE_DB,
            maxValue = DspDefaults.MAX_TONE_DB,
            decimals = 1,
            onDismiss = { editTarget = null },
            onConfirm = { valDb ->
                val snapped = (valDb * 2.0f).roundToInt() / 2.0f
                onUpdateTone(bass, snapped)
            }
        )
    }
}
