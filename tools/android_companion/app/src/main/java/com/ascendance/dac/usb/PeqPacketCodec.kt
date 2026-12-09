package com.ascendance.dac.usb

import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.LoudnessMode
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.OledViewMode
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.roundToInt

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

    private fun newPacket(cmd: Int): ByteBuffer =
        ByteBuffer.allocate(REPORT_SIZE).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, MAGIC_16.toShort())
            put(2, cmd.toByte())
        }

    fun buildGetBand(bandIdx: Int, channel: PeqChannel): ByteArray {
        val bb = newPacket(CMD_GET_ACTIVE_PROFILE)
        bb.put(3, bandIdx.toByte())
        bb.put(13, channel.code.toByte())
        return bb.array()
    }

    fun buildSetBandCount(count: Int, channel: PeqChannel): ByteArray {
        val safeCount = count.coerceIn(DspDefaults.MIN_BANDS, DspDefaults.MAX_BANDS)
        val bb = newPacket(CMD_SET_BAND_COUNT)
        bb.put(3, safeCount.toByte())
        bb.put(13, channel.code.toByte())
        return bb.array()
    }

    fun buildSetBandLive(bandIdx: Int, channel: PeqChannel, band: PeqBand): ByteArray {
        val clamped = band.clamped()
        val bb = newPacket(CMD_SET_BAND_LIVE)
        bb.put(3, bandIdx.coerceIn(0, DspDefaults.MAX_BANDS - 1).toByte())
        bb.put(4, clamped.type.toByte())
        bb.put(5, if (clamped.type != 0) 1.toByte() else 0.toByte())
        bb.putShort(6, clamped.freq.toShort())
        bb.putShort(8, (clamped.gain * 10.0f).roundToInt().toShort())
        bb.putShort(10, (clamped.q * 100.0f).roundToInt().toShort())
        bb.put(13, channel.code.toByte())
        return bb.array()
    }

    fun buildSetPreampLive(preampDb: Float): ByteArray {
        val safePreamp = if (preampDb.isFinite()) preampDb else 0.0f
        val clamped = safePreamp.coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB)
        val bb = newPacket(CMD_SET_PREAMP_LIVE)
        bb.putShort(8, (clamped * 10.0f).roundToInt().toShort())
        return bb.array()
    }

    fun buildSelectProfile(slot: Int): ByteArray {
        val bb = newPacket(CMD_SELECT_PROFILE)
        bb.put(3, slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1).toByte())
        return bb.array()
    }

    fun buildSaveToPreset(): ByteArray = newPacket(CMD_SAVE_TO_PRESET).array()

    fun buildSetAbBypass(bypass: Boolean): ByteArray {
        val bb = newPacket(CMD_SET_AB_BYPASS)
        bb.put(3, if (bypass) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun buildSetDualMono(linkedStereo: Boolean): ByteArray {
        val bb = newPacket(CMD_SET_DUAL_MONO)
        bb.put(3, if (linkedStereo) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun truncateUtf8Bytes(input: String, maxBytes: Int = 16): String {
        val trimmed = input.trim()
        if (trimmed.toByteArray(Charsets.UTF_8).size <= maxBytes) return trimmed
        val sb = StringBuilder()
        var usedBytes = 0
        var i = 0
        while (i < trimmed.length) {
            val cp = trimmed.codePointAt(i)
            val charCount = Character.charCount(cp)
            val cpStr = String(Character.toChars(cp))
            val cpBytes = cpStr.toByteArray(Charsets.UTF_8).size
            if (usedBytes + cpBytes > maxBytes) break
            sb.append(cpStr)
            usedBytes += cpBytes
            i += charCount
        }
        return sb.toString()
    }

    fun buildRenameSlot(slot: Int, name: String): ByteArray {
        val bb = newPacket(CMD_RENAME_SLOT)
        bb.put(3, slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1).toByte())
        val encoded = truncateUtf8Bytes(name, 16).toByteArray(Charsets.UTF_8)
        for (i in encoded.indices) {
            bb.put(12 + i, encoded[i])
        }
        return bb.array()
    }

    fun buildFactoryResetSlot(slot: Int): ByteArray {
        val bb = newPacket(CMD_FACTORY_RESET_SLOT)
        bb.put(3, slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1).toByte())
        return bb.array()
    }

    fun buildSetDynamics(config: DynamicsConfig): ByteArray {
        val bb = newPacket(CMD_SET_DYNAMICS)
        bb.put(3, config.oledView.coerceIn(0, OledViewMode.entries.lastIndex).toByte())
        bb.put(4, config.loudnessMode.coerceIn(0, LoudnessMode.entries.lastIndex).toByte())
        val flags = (if (config.limiterEnabled) 0x01 else 0x00) or
                    (if (config.firEnabled) 0x02 else 0x00) or
                    (if (config.autoPreampEnabled) 0x04 else 0x00)
        bb.put(5, flags.toByte())
        return bb.array()
    }

    fun buildSetPowerConfig(autoMuteSec: Int, oledDimSec: Int): ByteArray {
        val bb = newPacket(CMD_SET_POWER_CFG)
        bb.putShort(6, autoMuteSec.coerceIn(0, 3600).toShort())
        bb.putShort(10, oledDimSec.coerceIn(0, 3600).toShort())
        return bb.array()
    }

    fun buildUploadFirChunks(channel: PeqChannel, taps: FloatArray, commitNvs: Boolean = true): List<ByteArray> {
        val total = taps.size
        if (total == 0) {
            val bb = newPacket(CMD_UPLOAD_FIR_CHUNK)
            bb.put(3, channel.code.toByte())
            bb.put(4, 0)
            bb.put(5, if (commitNvs) 1.toByte() else 0.toByte())
            bb.putShort(6, 0)
            bb.putShort(10, 0)
            return listOf(bb.array())
        }
        val chunks = ArrayList<ByteArray>((total + 11) / 12)
        var offset = 0
        while (offset < total) {
            val count = minOf(12, total - offset)
            val isLast = (offset + count >= total)
            val bb = newPacket(CMD_UPLOAD_FIR_CHUNK)
            bb.put(3, channel.code.toByte())
            bb.put(4, count.toByte())
            bb.put(5, if (commitNvs && isLast) 1.toByte() else 0.toByte())
            bb.putShort(6, total.toShort())
            bb.putShort(10, offset.toShort())
            for (k in 0 until count) {
                val sample = taps[offset + k]
                bb.putFloat(12 + k * 4, if (sample.isFinite()) sample else 0.0f)
            }
            chunks.add(bb.array())
            offset += count
        }
        return chunks
    }

    fun buildSetMixer(config: MixerConfig): ByteArray {
        val safe = config.sanitized()
        val bb = newPacket(CMD_SET_MIXER)
        bb.put(3, safe.mode.toByte())
        bb.put(4, safe.balance.toByte())
        bb.put(5, safe.widthPct.toByte())
        bb.putShort(6, safe.crossfeedLevel.toShort())
        for (i in 0 until 4) {
            bb.putFloat(12 + i * 4, safe.customMatrix[i])
        }
        return bb.array()
    }

    fun buildSetHarmonics(config: HarmonicsConfig): ByteArray {
        val safe = config.clamped()
        val bb = newPacket(CMD_SET_HARMONICS)
        val flags = (if (safe.bassEnabled) 0x01 else 0x00) or
            (if (safe.exciterEnabled) 0x02 else 0x00) or
            ((safe.exciterMode and 0x03) shl 2)
        bb.put(3, flags.toByte())
        bb.put(4, safe.bassAmountPct.toByte())
        bb.put(5, safe.exciterAmountPct.toByte())
        bb.putShort(6, safe.bassFreqHz.toShort())
        bb.putShort(10, safe.exciterFreqHz.toShort())
        return bb.array()
    }

    fun buildSetDspPro(config: DspProConfig, oledViewOverride: Int = 0xFF): ByteArray {
        val safe = config.clamped()
        val bb = newPacket(CMD_SET_DSP_PRO)
        val flags = (if (safe.tpdfDitherEnabled) 0x01 else 0x00) or
            (if (safe.subsonicFilterEnabled) 0x02 else 0x00) or
            (if (safe.volTaperLogEnabled) 0x04 else 0x00) or
            (if (safe.dynamicBassEnabled) 0x08 else 0x00) or
            (if (safe.autoPreampEnabled) 0x10 else 0x00) or
            ((safe.outputTrimLevel and 0x03) shl 5)
        bb.put(3, flags.toByte())
        bb.put(4, safe.dynamicBassAmountPct.toByte())
        val viewByte = if (oledViewOverride == 0xFF) 0xFF else oledViewOverride.coerceIn(0, 4)
        bb.put(5, viewByte.toByte())
        return bb.array()
    }

    fun buildDebugProbe(): ByteArray {
        val bb = newPacket(CMD_DEBUG_PROBE)
        bb.put(3, 0x00)
        return bb.array()
    }

    fun buildDebugTelemetry(mode: Int = 1, rateHz: Int = 4, resetCounters: Boolean = false): ByteArray {
        val bb = newPacket(CMD_DEBUG_TELEMETRY)
        bb.put(3, mode.coerceIn(0, 2).toByte())
        bb.put(4, rateHz.coerceIn(1, 10).toByte())
        bb.put(5, if (resetCounters) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun buildDebugTone(mode: Int = 0, negDb: Int = 12, freqHz: Int = 1000, sweepSec: Int = 8): ByteArray {
        val bb = newPacket(CMD_DEBUG_TONE)
        bb.put(3, mode.coerceIn(0, 2).toByte())
        bb.put(4, negDb.coerceIn(3, 60).toByte())
        bb.putShort(6, freqHz.coerceIn(20, 20000).toShort())
        bb.putShort(8, (sweepSec.coerceIn(1, 30) * 10).toShort())
        return bb.array()
    }

    fun buildDebugLogCtrl(enabled: Boolean, minLevel: Int = 0, flushNow: Boolean = false): ByteArray {
        val bb = newPacket(CMD_DEBUG_LOG_CTRL)
        bb.put(3, if (enabled) 1.toByte() else 0.toByte())
        bb.put(4, minLevel.coerceIn(0, 4).toByte())
        bb.put(5, if (flushNow) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun buildDebugBootloader(): ByteArray {
        val bb = newPacket(CMD_DEBUG_BOOTLOADER)
        bb.put(3, 0x01)
        bb.putInt(12, DEBUG_BOOTLOADER_MAGIC)
        return bb.array()
    }

    fun formatHexPreview(raw: ByteArray, limit: Int = 16): String {
        val n = raw.size.coerceAtMost(limit)
        val sb = StringBuilder(n * 3)
        for (i in 0 until n) {
            if (i > 0) sb.append(' ')
            val v = raw[i].toInt() and 0xFF
            sb.append(String.format("%02x", v))
        }
        return sb.toString()
    }

    fun parseReport(raw: ByteArray): HidIncomingMessage? {
        if (raw.size < 28) return null
        val bb = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN)
        val magic = bb.getShort(0).toInt() and 0xFFFF
        if (magic != MAGIC_16) return null

        val cmd = bb.get(2).toInt() and 0xFF
        if ((bb.get(3).toInt() and 0xFF) == BAND_IDX_DEBUG_SUB) {
            val subType = bb.get(4).toInt() and 0xFF
            val protoVer = bb.get(5).toInt() and 0xFF
            val protoMajor = (protoVer shr 4) and 0x0F
            val protoMinor = protoVer and 0x0F

            if (subType == DEBUG_SUB_PROBE_RESP && raw.size >= 32) {
                fun readAscii(start: Int, len: Int): String {
                    val slice = raw.copyOfRange(start, start + len)
                    val nul = slice.indexOf(0.toByte())
                    return String(slice, 0, if (nul >= 0) nul else slice.size, Charsets.UTF_8).trim()
                }
                val flags = bb.get(9).toInt() and 0xFF
                return HidIncomingMessage.DebugProbeReport(
                    protoMajor = protoMajor,
                    protoMinor = protoMinor,
                    capMask = bb.getShort(6).toInt() and 0xFFFF,
                    resetReason = bb.get(8).toInt() and 0xFF,
                    telemetryActive = (flags and 0x01) != 0,
                    logActive = (flags and 0x02) != 0,
                    toneActive = (flags and 0x04) != 0,
                    crashDetected = (flags and 0x08) != 0,
                    bootCount = bb.getShort(10).toInt() and 0xFFFF,
                    fwGitSha = readAscii(12, 8),
                    fwVersion = readAscii(20, 8),
                    uptimeSec = bb.getInt(28).toLong() and 0xFFFFFFFFL
                )
            }
            if (subType == DEBUG_SUB_TELEMETRY && raw.size >= 42) {
                return HidIncomingMessage.DebugTelemetryReport(
                    protoMajor = protoMajor,
                    protoMinor = protoMinor,
                    cpuLoadPct = (bb.getShort(6).toInt() and 0xFFFF) / 10.0f,
                    avgBlockUs = bb.getShort(8).toInt() and 0xFFFF,
                    peakBlockUs = bb.getShort(10).toInt() and 0xFFFF,
                    budgetUs = bb.getShort(12).toInt() and 0xFFFF,
                    underrunCount = bb.getInt(14).toLong() and 0xFFFFFFFFL,
                    clipCount = bb.getInt(18).toLong() and 0xFFFFFFFFL,
                    limiterCount = bb.getInt(22).toLong() and 0xFFFFFFFFL,
                    freeHeapBytes = bb.getInt(26).toLong() and 0xFFFFFFFFL,
                    core1StackHwm = bb.getShort(30).toInt() and 0xFFFF,
                    core0StackHwm = bb.getShort(32).toInt() and 0xFFFF,
                    sampleRateHz = bb.getInt(34),
                    toneMode = bb.get(38).toInt() and 0xFF,
                    logDropped = bb.get(39).toInt() and 0xFF,
                    toneFreqHz = bb.getShort(40).toInt() and 0xFFFF
                )
            }
            if (subType == DEBUG_SUB_LOG_CHUNK && raw.size >= 10) {
                val seq = bb.get(6).toInt() and 0xFF
                val len = (bb.get(7).toInt() and 0xFF).coerceAtMost((raw.size - 9).coerceAtLeast(0))
                val dropped = bb.get(8).toInt() and 0xFF
                val text = String(raw, 9, len, Charsets.UTF_8)
                return HidIncomingMessage.DebugLogChunkReport(
                    protoMajor = protoMajor,
                    protoMinor = protoMinor,
                    seq = seq,
                    droppedTotal = dropped,
                    text = text
                )
            }
            return null
        }

        if (cmd == CMD_SET_MIXER) {
            val mat = List(4) { idx ->
                bb.getFloat(12 + idx * 4).takeIf { it.isFinite() } ?: if (idx == 0 || idx == 3) 1.0f else 0.0f
            }
            val mixer = MixerConfig(
                mode = bb.get(3).toInt() and 0xFF,
                balance = bb.get(4).toInt(), // signed int8
                widthPct = bb.get(5).toInt() and 0xFF,
                crossfeedLevel = bb.getShort(6).toInt() and 0xFFFF,
                customMatrix = mat
            ).sanitized()
            return HidIncomingMessage.MixerMatrixReport(mixer)
        }

        if (cmd == CMD_SET_DYNAMICS && raw.size >= 32 && (bb.get(3).toInt() and 0xFF) == BAND_IDX_EXT_STATE_QUERY) {
            val activeSlot = (bb.get(4).toInt() and 0xFF).coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
            val dynFlags = bb.get(5).toInt() and 0xFF
            val autoMuteSec = bb.getShort(6).toInt() and 0xFFFF
            val oledDimSec = bb.getShort(8).toInt() and 0xFFFF
            val firTapsL = bb.getShort(10).toInt() and 0xFFFF
            val firTapsR = bb.getShort(28).toInt() and 0xFFFF
            val firMaxTaps = bb.getShort(30).toInt() and 0xFFFF
            val nameBytes = raw.copyOfRange(12, 28)
            val nulIdx = nameBytes.indexOf(0.toByte())
            val slotName = String(
                nameBytes,
                0,
                if (nulIdx >= 0) nulIdx else nameBytes.size,
                Charsets.UTF_8
            ).ifBlank { "Slot ${activeSlot + 1}" }
            val autoAttX10 = if (raw.size >= 40) (bb.get(39).toInt() and 0xFF).coerceIn(0, 120) else 0
            val hasDspPro = raw.size >= 44 && (bb.get(40).toInt() and 0xFF) >= 1
            val dspPro = if (hasDspPro) {
                val proFlags = bb.get(41).toInt() and 0xFF
                DspProConfig(
                    tpdfDitherEnabled = (proFlags and 0x01) != 0,
                    subsonicFilterEnabled = (proFlags and 0x02) != 0,
                    volTaperLogEnabled = (proFlags and 0x04) != 0,
                    dynamicBassEnabled = (proFlags and 0x08) != 0,
                    dynamicBassAmountPct = (bb.get(42).toInt() and 0xFF).coerceIn(0, 100),
                    autoPreampEnabled = (proFlags and 0x10) != 0,
                    outputTrimLevel = (proFlags shr 5) and 0x03
                ).clamped()
            } else {
                DspProConfig(autoPreampEnabled = (dynFlags and 0x40) != 0)
            }
            val oledView = if (hasDspPro) {
                (bb.get(43).toInt() and 0xFF).coerceIn(0, 4)
            } else {
                (dynFlags shr 4) and 0x03
            }
            val cfg = DynamicsConfig(
                limiterEnabled = (dynFlags and 0x01) != 0,
                loudnessMode = (dynFlags shr 1) and 0x03,
                firEnabled = (dynFlags and 0x08) != 0,
                oledView = oledView,
                autoPreampEnabled = (dynFlags and 0x40) != 0,
                autoPreampDb = -autoAttX10 / 10.0f,
                autoMuteSec = autoMuteSec,
                oledDimSec = oledDimSec,
                firTapsL = firTapsL,
                firTapsR = firTapsR,
                firMaxTaps = if (firMaxTaps > 0) firMaxTaps else 256
            )
            val harmonics = if (raw.size >= 39) {
                val harmFlags = bb.get(32).toInt() and 0xFF
                val bassFreqRaw = bb.getShort(35).toInt() and 0xFFFF
                val exciterFreqRaw = bb.getShort(37).toInt() and 0xFFFF
                HarmonicsConfig(
                    bassEnabled = (harmFlags and 0x01) != 0,
                    bassAmountPct = bb.get(33).toInt() and 0xFF,
                    bassFreqHz = if (bassFreqRaw > 0) bassFreqRaw else HarmonicsConfig().bassFreqHz,
                    exciterEnabled = (harmFlags and 0x02) != 0,
                    exciterMode = (harmFlags shr 2) and 0x03,
                    exciterAmountPct = bb.get(34).toInt() and 0xFF,
                    exciterFreqHz = if (exciterFreqRaw > 0) exciterFreqRaw else HarmonicsConfig().exciterFreqHz
                ).clamped()
            } else {
                HarmonicsConfig()
            }
            return HidIncomingMessage.ExtendedStateReport(
                activeSlot = activeSlot,
                slotName = slotName,
                dynamics = cfg,
                harmonics = harmonics,
                dspPro = dspPro
            )
        }

        if (cmd != CMD_GET_ACTIVE_PROFILE) return null

        val bandIdx = bb.get(3).toInt() and 0xFF
        val filterType = bb.get(4).toInt() and 0xFF
        val freqHz = bb.getShort(6).toInt() and 0xFFFF
        val gainDb = bb.getShort(8).toFloat() / 10.0f
        val qVal = (bb.getShort(10).toInt() and 0xFFFF).toFloat() / 100.0f

        val numBands = bb.get(12).toInt() and 0xFF
        val repCh = PeqChannel.fromCode(bb.get(13).toInt() and 0xFF)
        val flags = bb.get(14).toInt() and 0xFF
        val activeSlot = (bb.get(15).toInt() and 0xFF).coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        val preampDb = bb.getShort(16).toFloat() / 10.0f
        val mixerMode = bb.get(18).toInt() and 0xFF
        val mixerBalance = bb.get(19).toInt() // signed int8
        val mixerWidthPct = bb.get(20).toInt() and 0xFF
        val mixerCrossfeedLevel = bb.get(21).toInt() and 0xFF
        val sampleRateHz = bb.getInt(22)

        return HidIncomingMessage.BandProfileReport(
            bandIdx = bandIdx,
            band = PeqBand(type = filterType, freq = freqHz, gain = gainDb, q = qVal).clamped(),
            numBands = numBands.coerceIn(DspDefaults.MIN_BANDS, DspDefaults.MAX_BANDS),
            channel = repCh,
            linkedStereo = (flags and 0x01) != 0,
            abBypass = (flags and 0x02) != 0,
            activePresetSlot = activeSlot,
            preampDb = preampDb.coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB),
            mixerMode = mixerMode,
            mixerBalance = mixerBalance.coerceIn(-100, 100),
            mixerWidthPct = mixerWidthPct.coerceIn(0, 200),
            mixerCrossfeedLevel = mixerCrossfeedLevel.coerceIn(0, 3),
            sampleRateHz = sampleRateHz
        )
    }
}
