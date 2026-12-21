package com.ascendance.dac.ui.screens.rack

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.Add
import androidx.compose.material.icons.outlined.DeleteOutline
import androidx.compose.material.icons.outlined.Equalizer
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.components.CollapsibleRackCard
import com.ascendance.dac.ui.components.NumericValueDialog
import com.ascendance.dac.ui.components.ValuePill
import com.ascendance.dac.ui.theme.AscendanceColors
import java.util.Locale
import kotlin.math.ln
import kotlin.math.exp
import kotlin.math.roundToInt

private enum class EqNumericField { PREAMP, FREQ, GAIN, Q }

@Composable
fun EqRackCard(
    state: DacUiState,
    expanded: Boolean,
    onToggleExpand: () -> Unit,
    onSelectChannel: (PeqChannel) -> Unit,
    onSelectBand: (Int) -> Unit,
    onUpdateBand: (Int, PeqBand) -> Unit,
    onSendLiveBandOverride: (Int, PeqBand) -> Unit,
    onSwitchToGeq: () -> Unit,
    onAddBand: () -> Unit,
    onRemoveBand: (Int) -> Unit,
    onUpdatePreamp: (Float) -> Unit
) {
    val colors = MaterialTheme.colorScheme
    val bands = state.activeBands
    val selIdx = state.selectedBandIdx.coerceIn(0, maxOf(0, bands.lastIndex))
    val activeBand = bands.getOrElse(selIdx) { PeqBand() }
    var geqMode by remember { mutableStateOf(false) }
    var bypassedSet by remember { mutableStateOf(emptySet<Int>()) }
    var soloIdx by remember { mutableIntStateOf(-1) }
    var editField by remember { mutableStateOf<EqNumericField?>(null) }

    LaunchedEffect(bands.size, state.selectedChannel, state.activePresetSlot) {
        bypassedSet = bypassedSet.filter { it < bands.size }.toSet()
        if (soloIdx >= bands.size) soloIdx = -1
    }

    fun syncMuteMask(nextBypass: Set<Int>, nextSolo: Int) {
        bands.forEachIndexed { i, b ->
            val muted = i in nextBypass || (nextSolo != -1 && nextSolo != i)
            onSendLiveBandOverride(i, if (muted) b.copy(type = FilterType.BYPASS.code) else b)
        }
    }

    val subtitle = buildString {
        append(if (geqMode) "10-Band GEQ" else "PEQ (${bands.size} bands)")
        append(" · Pre ")
        append(String.format(Locale.US, "%.1f dB", state.preampDb))
        if (!state.linkedStereo) append(" · ${state.selectedChannel.label}")
    }

    CollapsibleRackCard(
        title = "Parametric / Graphic EQ",
        subtitle = subtitle,
        icon = Icons.Outlined.Equalizer,
        expanded = expanded,
        onToggleExpand = onToggleExpand,
        accentActive = !state.abBypass,
        accentColor = AscendanceColors.AccentBlue
    ) {
        // Mode & Channel switcher row
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            FilterChip(
                selected = !geqMode,
                onClick = { geqMode = false },
                label = { Text("PEQ", fontSize = 11.sp) }
            )
            FilterChip(
                selected = geqMode,
                onClick = {
                    if (!DspDefaults.isGeqLayout(bands)) onSwitchToGeq()
                    bypassedSet = emptySet()
                    soloIdx = -1
                    geqMode = true
                },
                label = { Text("10-Band GEQ", fontSize = 11.sp) }
            )
            PeqChannel.entries.forEach { ch ->
                FilterChip(
                    selected = state.selectedChannel == ch,
                    onClick = { onSelectChannel(ch) },
                    label = { Text(ch.label, fontSize = 11.sp) }
                )
            }
        }

        // Preamp slider + tap-value-pill
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text("Preamp Headroom", fontSize = 12.sp, color = colors.onSurfaceVariant)
            ValuePill(
                text = String.format(Locale.US, "%.1f dB", state.preampDb),
                onClick = { editField = EqNumericField.PREAMP }
            )
        }
        Slider(
            value = state.preampDb,
            onValueChange = { v -> onUpdatePreamp((v * 10f).roundToInt() / 10f) },
            valueRange = DspDefaults.MIN_PREAMP_DB..DspDefaults.MAX_PREAMP_DB
        )

        if (geqMode) {
            // Compact 10-Band GEQ sliders
            bands.forEachIndexed { idx, band ->
                val lbl = if (band.freq >= 1000) "${band.freq / 1000}k" else "${band.freq}"
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    Text(
                        text = "${lbl}Hz",
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                        color = colors.onSurfaceVariant,
                        modifier = Modifier.weight(0.18f)
                    )
                    Slider(
                        value = band.gain,
                        onValueChange = { g ->
                            onUpdateBand(idx, band.copy(gain = (g * 10f).roundToInt() / 10f))
                        },
                        valueRange = DspDefaults.MIN_GAIN_DB..DspDefaults.MAX_GAIN_DB,
                        modifier = Modifier.weight(0.60f)
                    )
                    ValuePill(
                        text = String.format(Locale.US, "%+.1f", band.gain),
                        onClick = {
                            onSelectBand(idx)
                            editField = EqNumericField.GAIN
                        }
                    )
                }
            }
        } else {
            // PEQ Band Selector Strip + Add/Remove
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                bands.forEachIndexed { idx, band ->
                    val isByp = idx in bypassedSet || band.type == FilterType.BYPASS.code
                    val isSolo = soloIdx == idx
                    FilterChip(
                        selected = idx == selIdx,
                        onClick = { onSelectBand(idx) },
                        label = {
                            Text(
                                text = "B${idx + 1}${if (isSolo) " S" else if (isByp) " B" else ""}",
                                fontSize = 11.sp,
                                fontWeight = if (idx == selIdx) FontWeight.Bold else FontWeight.Normal
                            )
                        }
                    )
                }
                if (bands.size < DspDefaults.MAX_BANDS) {
                    OutlinedButton(
                        onClick = onAddBand,
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                        modifier = Modifier.height(32.dp)
                    ) {
                        Icon(Icons.Outlined.Add, contentDescription = "Add Band")
                        Text("Band", fontSize = 11.sp)
                    }
                }
            }

            // Filter type chips + Bypass / Solo / Delete
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                FilterChip(
                    selected = selIdx in bypassedSet,
                    onClick = {
                        val next = if (selIdx in bypassedSet) bypassedSet - selIdx else bypassedSet + selIdx
                        bypassedSet = next
                        syncMuteMask(next, soloIdx)
                    },
                    label = { Text("Bypass", fontSize = 11.sp) }
                )
                FilterChip(
                    selected = soloIdx == selIdx,
                    onClick = {
                        val nextSolo = if (soloIdx == selIdx) -1 else selIdx
                        soloIdx = nextSolo
                        syncMuteMask(bypassedSet, nextSolo)
                    },
                    label = { Text("Solo", fontSize = 11.sp) }
                )
                FilterType.entries.forEach { ft ->
                    FilterChip(
                        selected = activeBand.type == ft.code,
                        onClick = { onUpdateBand(selIdx, activeBand.copy(type = ft.code)) },
                        label = { Text(ft.shortLabel, fontSize = 11.sp) }
                    )
                }
                if (bands.size > DspDefaults.MIN_BANDS) {
                    IconButton(onClick = { onRemoveBand(selIdx) }) {
                        Icon(Icons.Outlined.DeleteOutline, contentDescription = "Delete Band", tint = AscendanceColors.AccentRed)
                    }
                }
            }

            // Frequency (log slider) + tap-value-pill
            val logMin = ln(DspDefaults.MIN_FREQ_HZ.toDouble())
            val logMax = ln(DspDefaults.MAX_FREQ_HZ.toDouble())
            val freqNorm = ((ln(activeBand.freq.coerceIn(20, 20000).toDouble()) - logMin) / (logMax - logMin)).toFloat()
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text("Frequency", fontSize = 12.sp, color = colors.onSurfaceVariant)
                ValuePill(text = "${activeBand.freq} Hz", onClick = { editField = EqNumericField.FREQ })
            }
            Slider(
                value = freqNorm.coerceIn(0f, 1f),
                onValueChange = { t ->
                    val hz = exp(logMin + t * (logMax - logMin)).roundToInt().coerceIn(20, 20000)
                    onUpdateBand(selIdx, activeBand.copy(freq = hz))
                }
            )

            // Gain slider + tap-value-pill
            val usesGain = activeBand.filterType.usesGain
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text("Gain", fontSize = 12.sp, color = colors.onSurfaceVariant)
                ValuePill(
                    text = String.format(Locale.US, "%+.1f dB", activeBand.gain),
                    enabled = usesGain,
                    onClick = { editField = EqNumericField.GAIN }
                )
            }
            Slider(
                value = activeBand.gain,
                enabled = usesGain,
                onValueChange = { g -> onUpdateBand(selIdx, activeBand.copy(gain = (g * 10f).roundToInt() / 10f)) },
                valueRange = DspDefaults.MIN_GAIN_DB..DspDefaults.MAX_GAIN_DB
            )

            // Q Factor slider + tap-value-pill
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text("Q Factor", fontSize = 12.sp, color = colors.onSurfaceVariant)
                ValuePill(
                    text = String.format(Locale.US, "%.2f", activeBand.q),
                    onClick = { editField = EqNumericField.Q }
                )
            }
            Slider(
                value = activeBand.q,
                onValueChange = { q -> onUpdateBand(selIdx, activeBand.copy(q = (q * 100f).roundToInt() / 100f)) },
                valueRange = DspDefaults.MIN_Q..DspDefaults.MAX_Q
            )
        }
    }

    when (editField) {
        EqNumericField.PREAMP -> NumericValueDialog(
            title = "Preamp Headroom",
            unit = "dB",
            initialValue = state.preampDb,
            minValue = DspDefaults.MIN_PREAMP_DB,
            maxValue = DspDefaults.MAX_PREAMP_DB,
            decimals = 1,
            onDismiss = { editField = null },
            onConfirm = { onUpdatePreamp((it * 10f).roundToInt() / 10f) }
        )
        EqNumericField.FREQ -> NumericValueDialog(
            title = "Band ${selIdx + 1} Frequency",
            unit = "Hz",
            initialValue = activeBand.freq.toFloat(),
            minValue = DspDefaults.MIN_FREQ_HZ.toFloat(),
            maxValue = DspDefaults.MAX_FREQ_HZ.toFloat(),
            decimals = 0,
            onDismiss = { editField = null },
            onConfirm = { onUpdateBand(selIdx, activeBand.copy(freq = it.roundToInt())) }
        )
        EqNumericField.GAIN -> NumericValueDialog(
            title = "Band ${selIdx + 1} Gain",
            unit = "dB",
            initialValue = activeBand.gain,
            minValue = DspDefaults.MIN_GAIN_DB,
            maxValue = DspDefaults.MAX_GAIN_DB,
            decimals = 1,
            onDismiss = { editField = null },
            onConfirm = { onUpdateBand(selIdx, activeBand.copy(gain = (it * 10f).roundToInt() / 10f)) }
        )
        EqNumericField.Q -> NumericValueDialog(
            title = "Band ${selIdx + 1} Q Factor",
            unit = "",
            initialValue = activeBand.q,
            minValue = DspDefaults.MIN_Q,
            maxValue = DspDefaults.MAX_Q,
            decimals = 2,
            onDismiss = { editField = null },
            onConfirm = { onUpdateBand(selIdx, activeBand.copy(q = (it * 100f).roundToInt() / 100f)) }
        )
        null -> Unit
    }
}
