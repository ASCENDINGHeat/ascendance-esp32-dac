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

internal object PeqPacketEncoder {

    internal fun newPacket(cmd: Int): ByteBuffer =
        ByteBuffer.allocate(PeqPacketCodec.REPORT_SIZE).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, PeqPacketCodec.MAGIC_16.toShort())
            put(2, cmd.toByte())
        }

    fun buildGetBand(bandIdx: Int, channel: PeqChannel): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_GET_ACTIVE_PROFILE)
        bb.put(3, bandIdx.toByte())
        bb.put(13, channel.code.toByte())
        return bb.array()
    }

    fun buildSetBandCount(count: Int, channel: PeqChannel): ByteArray {
        val safeCount = count.coerceIn(DspDefaults.MIN_BANDS, DspDefaults.MAX_BANDS)
        val bb = newPacket(PeqPacketCodec.CMD_SET_BAND_COUNT)
        bb.put(3, safeCount.toByte())
        bb.put(13, channel.code.toByte())
        return bb.array()
    }

    fun buildSetBandLive(bandIdx: Int, channel: PeqChannel, band: PeqBand): ByteArray {
        val clamped = band.clamped()
        val bb = newPacket(PeqPacketCodec.CMD_SET_BAND_LIVE)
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
        val bb = newPacket(PeqPacketCodec.CMD_SET_PREAMP_LIVE)
        bb.putShort(8, (clamped * 10.0f).roundToInt().toShort())
        return bb.array()
    }

    fun buildSelectProfile(slot: Int): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_SELECT_PROFILE)
        bb.put(3, slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1).toByte())
        return bb.array()
    }

    fun buildSaveToPreset(): ByteArray = newPacket(PeqPacketCodec.CMD_SAVE_TO_PRESET).array()

    fun buildSetAbBypass(bypass: Boolean): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_SET_AB_BYPASS)
        bb.put(3, if (bypass) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun buildSetDualMono(linkedStereo: Boolean): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_SET_DUAL_MONO)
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
        val bb = newPacket(PeqPacketCodec.CMD_RENAME_SLOT)
        bb.put(3, slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1).toByte())
        val encoded = truncateUtf8Bytes(name, 16).toByteArray(Charsets.UTF_8)
        for (i in encoded.indices) {
            bb.put(12 + i, encoded[i])
        }
        return bb.array()
    }

    fun buildFactoryResetSlot(slot: Int): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_FACTORY_RESET_SLOT)
        bb.put(3, slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1).toByte())
        return bb.array()
    }

    fun buildSetDynamics(config: DynamicsConfig): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_SET_DYNAMICS)
        bb.put(3, config.oledView.coerceIn(0, OledViewMode.entries.lastIndex).toByte())
        bb.put(4, config.loudnessMode.coerceIn(0, LoudnessMode.entries.lastIndex).toByte())
        val flags = (if (config.limiterEnabled) 0x01 else 0x00) or
            (if (config.firEnabled) 0x02 else 0x00) or
            (if (config.autoPreampEnabled) 0x04 else 0x00)
        bb.put(5, flags.toByte())
        return bb.array()
    }

    fun buildSetPowerConfig(autoMuteSec: Int, oledDimSec: Int): ByteArray {
        val bb = newPacket(PeqPacketCodec.CMD_SET_POWER_CFG)
        bb.putShort(6, autoMuteSec.coerceIn(0, 3600).toShort())
        bb.putShort(10, oledDimSec.coerceIn(0, 3600).toShort())
        return bb.array()
    }

    fun buildUploadFirChunks(channel: PeqChannel, taps: FloatArray, commitNvs: Boolean = true): List<ByteArray> {
        val total = taps.size
        if (total == 0) {
            val bb = newPacket(PeqPacketCodec.CMD_UPLOAD_FIR_CHUNK)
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
            val bb = newPacket(PeqPacketCodec.CMD_UPLOAD_FIR_CHUNK)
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
        val bb = newPacket(PeqPacketCodec.CMD_SET_MIXER)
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
        val bb = newPacket(PeqPacketCodec.CMD_SET_HARMONICS)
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

    fun buildSetDspPro(
        config: DspProConfig,
        oledViewOverride: Int = 0xFF,
        includeTone: Boolean = (config.toneBassDb != 0.0f || config.toneTrebleDb != 0.0f)
    ): ByteArray {
        val safe = config.clamped()
        val bb = newPacket(PeqPacketCodec.CMD_SET_DSP_PRO)
        val flags = (if (safe.tpdfDitherEnabled) 0x01 else 0x00) or
            (if (safe.subsonicFilterEnabled) 0x02 else 0x00) or
            (if (safe.volTaperLogEnabled) 0x04 else 0x00) or
            (if (safe.dynamicBassEnabled) 0x08 else 0x00) or
            (if (safe.autoPreampEnabled) 0x10 else 0x00) or
            ((safe.outputTrimLevel and 0x03) shl 5) or
            (if (includeTone) 0x80 else 0x00)
        bb.put(3, flags.toByte())
        bb.put(4, safe.dynamicBassAmountPct.toByte())
        val viewByte = if (oledViewOverride == 0xFF) 0xFF else oledViewOverride.coerceIn(0, 4)
        bb.put(5, viewByte.toByte())
        if (includeTone) {
            val bassX10 = (safe.toneBassDb * 10.0f).roundToInt().coerceIn(-60, 60)
            val trebleX10 = (safe.toneTrebleDb * 10.0f).roundToInt().coerceIn(-60, 60)
            bb.put(12, bassX10.toByte())
            bb.put(13, trebleX10.toByte())
        }
        return bb.array()
    }
}
