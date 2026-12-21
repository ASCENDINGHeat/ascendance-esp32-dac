package com.ascendance.dac.usb

import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel

sealed interface HidIncomingMessage {
    data class BandProfileReport(
        val bandIdx: Int,
        val band: PeqBand,
        val numBands: Int,
        val channel: PeqChannel,
        val linkedStereo: Boolean,
        val abBypass: Boolean,
        val activePresetSlot: Int,
        val preampDb: Float,
        val mixerMode: Int,
        val mixerBalance: Int,
        val mixerWidthPct: Int,
        val mixerCrossfeedLevel: Int,
        val sampleRateHz: Int
    ) : HidIncomingMessage

    data class MixerMatrixReport(
        val mixer: MixerConfig
    ) : HidIncomingMessage

    data class ExtendedStateReport(
        val activeSlot: Int,
        val slotName: String,
        val dynamics: DynamicsConfig,
        val harmonics: HarmonicsConfig = HarmonicsConfig(),
        val dspPro: DspProConfig = DspProConfig()
    ) : HidIncomingMessage

    data class DebugProbeReport(
        val protoMajor: Int,
        val protoMinor: Int,
        val capMask: Int,
        val resetReason: Int,
        val telemetryActive: Boolean,
        val logActive: Boolean,
        val toneActive: Boolean,
        val crashDetected: Boolean,
        val bootCount: Int,
        val fwGitSha: String,
        val fwVersion: String,
        val uptimeSec: Long
    ) : HidIncomingMessage

    data class DebugTelemetryReport(
        val protoMajor: Int,
        val protoMinor: Int,
        val cpuLoadPct: Float,
        val avgBlockUs: Int,
        val peakBlockUs: Int,
        val budgetUs: Int,
        val underrunCount: Long,
        val clipCount: Long,
        val limiterCount: Long,
        val freeHeapBytes: Long,
        val core1StackHwm: Int,
        val core0StackHwm: Int,
        val sampleRateHz: Int,
        val toneMode: Int,
        val logDropped: Int,
        val toneFreqHz: Int
    ) : HidIncomingMessage

    data class DebugLogChunkReport(
        val protoMajor: Int,
        val protoMinor: Int,
        val seq: Int,
        val droppedTotal: Int,
        val text: String
    ) : HidIncomingMessage
}

object PeqPacketCodec {
    const val REPORT_SIZE = 64
    const val MAGIC_16 = 0x4551

    const val USB_VENDOR_ID = 0x303A
    const val USB_PRODUCT_ID = 0x4002

    const val CMD_GET_ACTIVE_PROFILE = 0x01
    const val CMD_SET_BAND_LIVE = 0x02
    const val CMD_SET_PREAMP_LIVE = 0x03
    const val CMD_SELECT_PROFILE = 0x04
    const val CMD_SAVE_TO_PRESET = 0x05
    const val CMD_RESET_TO_PRESET = 0x06
    const val CMD_SET_BAND_COUNT = 0x07
    const val CMD_SET_AB_BYPASS = 0x08
    const val CMD_SET_DUAL_MONO = 0x09
    const val CMD_RENAME_SLOT = 0x0A
    const val CMD_SET_DYNAMICS = 0x0B
    const val CMD_SET_POWER_CFG = 0x0C
    const val CMD_FACTORY_RESET_SLOT = 0x0D
    const val CMD_SET_HARMONICS = 0x0E
    const val CMD_SET_DSP_PRO = 0x0F
    const val CMD_SET_MIXER = 0x13
    const val CMD_UPLOAD_FIR_CHUNK = 0x14

    const val CMD_DEBUG_PROBE = 0x70
    const val CMD_DEBUG_TELEMETRY = 0x71
    const val CMD_DEBUG_TONE = 0x72
    const val CMD_DEBUG_LOG_CTRL = 0x73
    const val CMD_DEBUG_BOOTLOADER = 0x74

    const val BAND_IDX_DEBUG_SUB = 0xFC
    const val BAND_IDX_EXT_STATE_QUERY = 0xFD
    const val BAND_IDX_CUSTOM_MATRIX_QUERY = 0xFE

    const val DEBUG_SUB_PROBE_RESP = 0x01
    const val DEBUG_SUB_TELEMETRY = 0x02
    const val DEBUG_SUB_LOG_CHUNK = 0x03

    const val DEBUG_CAP_PROFILER = 0x0001
    const val DEBUG_CAP_TONE_GEN = 0x0002
    const val DEBUG_CAP_LOG_STREAM = 0x0004
    const val DEBUG_CAP_BOOTLOADER = 0x0008
    const val DEBUG_BOOTLOADER_MAGIC: Int = 0xB00710AD.toInt()

    fun buildGetBand(bandIdx: Int, channel: PeqChannel): ByteArray =
        PeqPacketEncoder.buildGetBand(bandIdx, channel)

    fun buildSetBandCount(count: Int, channel: PeqChannel): ByteArray =
        PeqPacketEncoder.buildSetBandCount(count, channel)

    fun buildSetBandLive(bandIdx: Int, channel: PeqChannel, band: PeqBand): ByteArray =
        PeqPacketEncoder.buildSetBandLive(bandIdx, channel, band)

    fun buildSetPreampLive(preampDb: Float): ByteArray =
        PeqPacketEncoder.buildSetPreampLive(preampDb)

    fun buildSelectProfile(slot: Int): ByteArray =
        PeqPacketEncoder.buildSelectProfile(slot)

    fun buildSaveToPreset(): ByteArray = PeqPacketEncoder.buildSaveToPreset()

    fun buildSetAbBypass(bypass: Boolean): ByteArray = PeqPacketEncoder.buildSetAbBypass(bypass)

    fun buildSetDualMono(linkedStereo: Boolean): ByteArray =
        PeqPacketEncoder.buildSetDualMono(linkedStereo)

    fun truncateUtf8Bytes(input: String, maxBytes: Int = 16): String =
        PeqPacketEncoder.truncateUtf8Bytes(input, maxBytes)

    fun buildRenameSlot(slot: Int, name: String): ByteArray =
        PeqPacketEncoder.buildRenameSlot(slot, name)

    fun buildFactoryResetSlot(slot: Int): ByteArray =
        PeqPacketEncoder.buildFactoryResetSlot(slot)

    fun buildSetDynamics(config: DynamicsConfig): ByteArray =
        PeqPacketEncoder.buildSetDynamics(config)

    fun buildSetPowerConfig(autoMuteSec: Int, oledDimSec: Int): ByteArray =
        PeqPacketEncoder.buildSetPowerConfig(autoMuteSec, oledDimSec)

    fun buildUploadFirChunks(channel: PeqChannel, taps: FloatArray, commitNvs: Boolean = true): List<ByteArray> =
        PeqPacketEncoder.buildUploadFirChunks(channel, taps, commitNvs)

    fun buildSetMixer(config: MixerConfig): ByteArray =
        PeqPacketEncoder.buildSetMixer(config)

    fun buildSetHarmonics(config: HarmonicsConfig): ByteArray =
        PeqPacketEncoder.buildSetHarmonics(config)

    fun buildSetDspPro(
        config: DspProConfig,
        oledViewOverride: Int = 0xFF,
        includeTone: Boolean = (config.toneBassDb != 0.0f || config.toneTrebleDb != 0.0f)
    ): ByteArray = PeqPacketEncoder.buildSetDspPro(config, oledViewOverride, includeTone)

    fun buildDebugProbe(): ByteArray = DebugPacketCodec.buildDebugProbe()

    fun buildDebugTelemetry(mode: Int = 1, rateHz: Int = 4, resetCounters: Boolean = false): ByteArray =
        DebugPacketCodec.buildDebugTelemetry(mode, rateHz, resetCounters)

    fun buildDebugTone(mode: Int = 0, negDb: Int = 12, freqHz: Int = 1000, sweepSec: Int = 8): ByteArray =
        DebugPacketCodec.buildDebugTone(mode, negDb, freqHz, sweepSec)

    fun buildDebugLogCtrl(enabled: Boolean, minLevel: Int = 0, flushNow: Boolean = false): ByteArray =
        DebugPacketCodec.buildDebugLogCtrl(enabled, minLevel, flushNow)

    fun buildDebugBootloader(): ByteArray = DebugPacketCodec.buildDebugBootloader()

    fun formatHexPreview(raw: ByteArray, limit: Int = 16): String =
        DebugPacketCodec.formatHexPreview(raw, limit)

    fun parseReport(raw: ByteArray): HidIncomingMessage? = PeqPacketDecoder.parseReport(raw)
}
