package com.ascendance.dac.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.GraphicEq
import androidx.compose.material.icons.outlined.SurroundSound
import androidx.compose.material.icons.outlined.Waves
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.components.CollapsibleRackCard
import com.ascendance.dac.ui.components.PeqCanvasCard
import com.ascendance.dac.ui.components.RackSectionLabel
import com.ascendance.dac.ui.screens.rack.EqRackCard
import com.ascendance.dac.ui.screens.rack.ToneControlRackCard
import com.ascendance.dac.ui.screens.tone.ToneDynamicsCard
import com.ascendance.dac.ui.screens.tone.ToneFirCard
import com.ascendance.dac.ui.screens.tone.ToneHarmonicsCard
import com.ascendance.dac.ui.screens.tone.ToneMatrixCrossfeedCard
import com.ascendance.dac.ui.theme.AscendanceColors

@Composable
fun EffectRackScreen(
    state: DacUiState,
    onSelectChannel: (PeqChannel) -> Unit,
    onSelectBand: (Int) -> Unit,
    onUpdateBand: (Int, PeqBand) -> Unit,
    onSendLiveBandOverride: (Int, PeqBand) -> Unit,
    onSwitchToGeq: () -> Unit,
    onAddBand: (Int?, Float) -> Unit,
    onRemoveBand: (Int) -> Unit,
    onUpdatePreamp: (Float) -> Unit,
    onTogglePhase: (Boolean) -> Unit,
    onToggleGroupDelay: (Boolean) -> Unit,
    onUpdateTone: (Float, Float) -> Unit,
    onUpdateMixer: (MixerConfig) -> Unit,
    onUpdateDynamics: (DynamicsConfig) -> Unit,
    onUpdateHarmonics: (HarmonicsConfig) -> Unit,
    onUpdateDspPro: (DspProConfig) -> Unit,
    onUploadFirFile: () -> Unit,
    onClearFir: () -> Unit,
    modifier: Modifier = Modifier
) {
    var eqExpanded by rememberSaveable { mutableStateOf(true) }
    var toneExpanded by rememberSaveable { mutableStateOf(false) }
    var firExpanded by rememberSaveable { mutableStateOf(false) }
    var harmExpanded by rememberSaveable { mutableStateOf(false) }
    var dynExpanded by rememberSaveable { mutableStateOf(false) }
    var spatialExpanded by rememberSaveable { mutableStateOf(false) }

    Column(
        modifier = modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        PeqCanvasCard(
            bands = state.activeBands,
            selectedBandIdx = state.selectedBandIdx,
            preampDb = state.preampDb,
            abBypass = state.abBypass,
            sampleRateHz = state.sampleRateHz,
            showPhase = state.showPhase,
            showGroupDelay = state.showGroupDelay,
            onSelectBand = onSelectBand,
            onUpdateBand = onUpdateBand,
            onAddBandAt = { freq, gain -> onAddBand(freq, gain) },
            onTogglePhase = onTogglePhase,
            onToggleGroupDelay = onToggleGroupDelay
        )

        RackSectionLabel("EQ & Filtering")

        EqRackCard(
            state = state,
            expanded = eqExpanded,
            onToggleExpand = { eqExpanded = !eqExpanded },
            onSelectChannel = onSelectChannel,
            onSelectBand = onSelectBand,
            onUpdateBand = onUpdateBand,
            onSendLiveBandOverride = onSendLiveBandOverride,
            onSwitchToGeq = onSwitchToGeq,
            onAddBand = { onAddBand(null, 0.0f) },
            onRemoveBand = onRemoveBand,
            onUpdatePreamp = onUpdatePreamp
        )

        ToneControlRackCard(
            dspPro = state.dspPro,
            expanded = toneExpanded,
            onToggleExpand = { toneExpanded = !toneExpanded },
            onUpdateTone = onUpdateTone
        )

        CollapsibleRackCard(
            title = "FIR Impulse Filter",
            subtitle = if (state.dynamics.firEnabled) {
                "Active (L:${state.dynamics.firTapsL} / R:${state.dynamics.firTapsR} taps)"
            } else {
                "Bypassed (${state.dynamics.firTapsL}/${state.dynamics.firTapsR} loaded)"
            },
            icon = Icons.Outlined.Waves,
            expanded = firExpanded,
            onToggleExpand = { firExpanded = !firExpanded },
            accentActive = state.dynamics.firEnabled,
            accentColor = AscendanceColors.AccentGreen
        ) {
            ToneFirCard(
                dynamics = state.dynamics,
                sampleRateHz = state.sampleRateHz,
                onUpdateDynamics = onUpdateDynamics,
                onUploadFirFile = onUploadFirFile,
                onClearFir = onClearFir
            )
        }

        RackSectionLabel("Harmonics & Dynamics")

        val harmActive = state.harmonics.bassEnabled || state.harmonics.exciterEnabled || state.dspPro.dynamicBassEnabled
        CollapsibleRackCard(
            title = "Bass Enhancer & Exciter",
            subtitle = if (harmActive) {
                "Bass:${if (state.harmonics.bassEnabled) "${state.harmonics.bassAmountPct}%" else "Off"} · Exciter:${if (state.harmonics.exciterEnabled) state.harmonics.exciterModeEnum.label else "Off"}"
            } else {
                "Off"
            },
            icon = Icons.Outlined.GraphicEq,
            expanded = harmExpanded,
            onToggleExpand = { harmExpanded = !harmExpanded },
            accentActive = harmActive,
            accentColor = AscendanceColors.AccentPurple
        ) {
            ToneHarmonicsCard(
                harmonics = state.harmonics,
                dspPro = state.dspPro,
                onUpdateHarmonics = onUpdateHarmonics,
                onUpdateDspPro = onUpdateDspPro
            )
        }

        val dynActive = state.dynamics.limiterEnabled || state.dynamics.autoPreampEnabled || state.dynamics.loudnessMode > 0
        CollapsibleRackCard(
            title = "Dynamics, Loudness & Pro",
            subtitle = "Limiter:${if (state.dynamics.limiterEnabled) "On" else "Off"} · AutoPre:${if (state.dynamics.autoPreampEnabled) String.format(java.util.Locale.US, "%.1fdB", state.dynamics.autoPreampDb) else "Off"}",
            icon = Icons.Outlined.Waves,
            expanded = dynExpanded,
            onToggleExpand = { dynExpanded = !dynExpanded },
            accentActive = dynActive,
            accentColor = AscendanceColors.AccentGreen
        ) {
            ToneDynamicsCard(
                dynamics = state.dynamics,
                dspPro = state.dspPro,
                onUpdateDynamics = onUpdateDynamics,
                onUpdateDspPro = onUpdateDspPro
            )
        }

        RackSectionLabel("Spatial & Output")

        CollapsibleRackCard(
            title = "Crossfeed, Balance & Matrix",
            subtitle = "${state.mixer.mixerMode.label} · Bal ${state.mixer.balance}%",
            icon = Icons.Outlined.SurroundSound,
            expanded = spatialExpanded,
            onToggleExpand = { spatialExpanded = !spatialExpanded },
            accentActive = state.mixer.mode != 0 || state.mixer.balance != 0,
            accentColor = AscendanceColors.AccentAmber
        ) {
            ToneMatrixCrossfeedCard(
                mixer = state.mixer,
                onUpdateMixer = onUpdateMixer
            )
        }

        Spacer(Modifier.height(12.dp))
    }
}
