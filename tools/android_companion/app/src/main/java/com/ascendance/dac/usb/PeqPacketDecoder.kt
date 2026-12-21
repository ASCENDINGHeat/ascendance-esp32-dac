package com.ascendance.dac.usb

import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import java.nio.ByteBuffer
import java.nio.ByteOrder

internal object PeqPacketDecoder {

    fun parseReport(raw: ByteArray): HidIncomingMessage? {
        if (raw.size < 28) return null
        val bb = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN)
        val magic = bb.getShort(0).toInt() and 0xFFFF
        if (magic != PeqPacketCodec.MAGIC_16) return null

        val cmd = bb.get(2).toInt() and 0xFF
        if ((bb.get(3).toInt() and 0xFF) == PeqPacketCodec.BAND_IDX_DEBUG_SUB) {
            return DebugPacketCodec.parseDebugReport(raw, bb)
        }

        if (cmd == PeqPacketCodec.CMD_SET_MIXER) {
            val mat = List(4) { idx ->
                bb.getFloat(12 + idx * 4).takeIf { it.isFinite() }
                    ?: if (idx == 0 || idx == 3) 1.0f else 0.0f
            }
            val mixer = MixerConfig(
                mode = bb.get(3).toInt() and 0xFF,
                balance = bb.get(4).toInt(),
                widthPct = bb.get(5).toInt() and 0xFF,
                crossfeedLevel = bb.getShort(6).toInt() and 0xFFFF,
                customMatrix = mat
            ).sanitized()
            return HidIncomingMessage.MixerMatrixReport(mixer)
        }

        if (cmd == PeqPacketCodec.CMD_SET_DYNAMICS &&
            raw.size >= 32 &&
            (bb.get(3).toInt() and 0xFF) == PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY
        ) {
            return parseExtendedState(raw, bb)
        }

        if (cmd != PeqPacketCodec.CMD_GET_ACTIVE_PROFILE) return null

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
        val mixerBalance = bb.get(19).toInt()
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

    private fun parseExtendedState(
        raw: ByteArray,
        bb: ByteBuffer
    ): HidIncomingMessage.ExtendedStateReport {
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

        // v0.6.0: Auto-Preamp attenuation extended to 0..180 (0.0..-18.0 dB)
        val autoAttX10 = if (raw.size >= 40) (bb.get(39).toInt() and 0xFF).coerceIn(0, 180) else 0
        val proSchemaVer = if (raw.size >= 44) (bb.get(40).toInt() and 0xFF) else 0
        val hasDspPro = proSchemaVer >= 1
        val hasToneV2 = proSchemaVer >= 2 && raw.size >= 46
        val dspPro = if (hasDspPro) {
            val proFlags = bb.get(41).toInt() and 0xFF
            val toneBassDb = if (hasToneV2) (bb.get(44).toInt().coerceIn(-60, 60) / 10.0f) else 0.0f
            val toneTrebleDb = if (hasToneV2) (bb.get(45).toInt().coerceIn(-60, 60) / 10.0f) else 0.0f
            DspProConfig(
                tpdfDitherEnabled = (proFlags and 0x01) != 0,
                subsonicFilterEnabled = (proFlags and 0x02) != 0,
                volTaperLogEnabled = (proFlags and 0x04) != 0,
                dynamicBassEnabled = (proFlags and 0x08) != 0,
                dynamicBassAmountPct = (bb.get(42).toInt() and 0xFF).coerceIn(0, 100),
                autoPreampEnabled = (proFlags and 0x10) != 0,
                outputTrimLevel = (proFlags shr 5) and 0x03,
                toneBassDb = toneBassDb,
                toneTrebleDb = toneTrebleDb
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
}
