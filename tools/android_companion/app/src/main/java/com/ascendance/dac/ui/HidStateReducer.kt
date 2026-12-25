package com.ascendance.dac.ui

import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.usb.HidIncomingMessage

internal object HidStateReducer {

    fun reduce(state: DacUiState, msg: HidIncomingMessage): DacUiState = when (msg) {
        is HidIncomingMessage.DebugProbeReport,
        is HidIncomingMessage.DebugTelemetryReport,
        is HidIncomingMessage.DebugLogChunkReport -> state

        is HidIncomingMessage.MixerMatrixReport -> state.copy(mixer = msg.mixer)

        is HidIncomingMessage.ExtendedStateReport -> {
            val safeSlot = if (msg.activeSlot in 0 until DspDefaults.USER_SLOT_COUNT) {
                msg.activeSlot
            } else {
                state.activePresetSlot
            }
            val updatedNames = state.slotNames.toMutableList()
            if (msg.activeSlot in updatedNames.indices) {
                updatedNames[msg.activeSlot] = msg.slotName
            }
            val unifiedAutoPreamp = msg.dynamics.autoPreampEnabled || msg.dspPro.autoPreampEnabled
            state.copy(
                activePresetSlot = safeSlot,
                slotNames = updatedNames,
                dynamics = msg.dynamics.copy(autoPreampEnabled = unifiedAutoPreamp),
                harmonics = msg.harmonics,
                dspPro = msg.dspPro.copy(autoPreampEnabled = unifiedAutoPreamp)
            )
        }

        is HidIncomingMessage.BandProfileReport -> {
            val newRate = if (msg.sampleRateHz in DspDefaults.SUPPORTED_SAMPLE_RATES) {
                msg.sampleRateHz
            } else {
                state.sampleRateHz
            }
            val updatedTarget = resizeOrUpdateBand(
                existing = if (msg.channel == PeqChannel.RIGHT && !msg.linkedStereo) state.rightBands else state.leftBands,
                targetCount = msg.numBands,
                bandIdx = msg.bandIdx,
                band = msg.band
            )
            val nextLeft = if (msg.channel == PeqChannel.RIGHT && !msg.linkedStereo) state.leftBands else updatedTarget
            val nextRight = if (msg.linkedStereo) nextLeft else if (msg.channel == PeqChannel.RIGHT) updatedTarget else state.rightBands
            val nextChannel = when {
                msg.linkedStereo -> PeqChannel.LINKED
                state.selectedChannel == PeqChannel.LINKED -> PeqChannel.LEFT
                else -> state.selectedChannel
            }
            val activeTarget = if (nextChannel == PeqChannel.RIGHT && !msg.linkedStereo) nextRight else nextLeft
            state.copy(
                sampleRateHz = newRate,
                linkedStereo = msg.linkedStereo,
                abBypass = msg.abBypass,
                activePresetSlot = msg.activePresetSlot,
                preampDb = msg.preampDb,
                leftBands = nextLeft,
                rightBands = nextRight,
                selectedChannel = nextChannel,
                selectedBandIdx = state.selectedBandIdx.coerceIn(0, maxOf(0, activeTarget.lastIndex)),
                mixer = state.mixer.copy(
                    mode = msg.mixerMode,
                    balance = msg.mixerBalance,
                    widthPct = msg.mixerWidthPct,
                    crossfeedLevel = msg.mixerCrossfeedLevel
                ).sanitized()
            )
        }
    }

    private fun resizeOrUpdateBand(
        existing: List<PeqBand>,
        targetCount: Int,
        bandIdx: Int,
        band: PeqBand
    ): List<PeqBand> {
        val base = if (existing.size != targetCount) {
            DspDefaults.createDefaultBands(targetCount).toMutableList().also { fresh ->
                for (i in 0 until minOf(existing.size, fresh.size)) {
                    fresh[i] = existing[i]
                }
            }
        } else {
            existing.toMutableList()
        }
        if (bandIdx in base.indices) {
            base[bandIdx] = band
        }
        return base
    }
}
