package com.ascendance.dac.ui

import com.ascendance.dac.dsp.EqualizerApoCodec
import com.ascendance.dac.dsp.WebHidSnapshotJson
import com.ascendance.dac.model.PeqBand
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.min

internal sealed interface ProfileImportOutcome {
    data class JsonSnapshot(val snapshot: WebHidSnapshotJson) : ProfileImportOutcome
    data class ApoBands(val bands: List<PeqBand>, val preampDb: Float) : ProfileImportOutcome
    data class Error(val message: String) : ProfileImportOutcome
}

internal object PresetImportExportUseCase {

    fun parseFirImpulseBytes(bytes: ByteArray, @Suppress("UNUSED_PARAMETER") fileName: String = ""): FloatArray {
        val isRiffWave = bytes.size >= 44 &&
            bytes[0] == 'R'.code.toByte() &&
            bytes[1] == 'I'.code.toByte() &&
            bytes[2] == 'F'.code.toByte() &&
            bytes[3] == 'F'.code.toByte() &&
            bytes[8] == 'W'.code.toByte() &&
            bytes[9] == 'A'.code.toByte() &&
            bytes[10] == 'V'.code.toByte() &&
            bytes[11] == 'E'.code.toByte()

        if (isRiffWave) {
            val bb = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
            var pos = 12
            var audioFmt = 1
            var channels = 1
            var bits = 16
            while (pos + 8 <= bytes.size) {
                val id = String(bytes, pos, 4, Charsets.US_ASCII)
                val sz = bb.getInt(pos + 4)
                if (sz < 0) break
                val dataOff = pos + 8
                if (id == "fmt " && sz >= 16 && dataOff + 16 <= bytes.size) {
                    val rawFmt = bb.getShort(dataOff).toInt() and 0xFFFF
                    channels = bb.getShort(dataOff + 2).toInt() and 0xFFFF
                    bits = bb.getShort(dataOff + 14).toInt() and 0xFFFF
                    audioFmt = if (rawFmt == 0xFFFE && sz >= 40 && dataOff + 26 <= bytes.size) {
                        bb.getShort(dataOff + 24).toInt() and 0xFFFF
                    } else {
                        rawFmt
                    }
                } else if (id == "data" && sz > 0) {
                    val bps = maxOf(1, bits shr 3)
                    val frameBytes = bps * maxOf(1, channels)
                    val avail = minOf(sz, bytes.size - dataOff)
                    if (avail <= 0) return FloatArray(0)
                    val count = avail / frameBytes
                    val out = ArrayList<Float>(count)
                    for (f in 0 until count) {
                        val off = dataOff + f * frameBytes
                        val sample = when {
                            audioFmt == 3 && bits == 32 -> bb.getFloat(off)
                            audioFmt == 1 && bits == 8 -> ((bytes[off].toInt() and 0xFF) - 128) / 128.0f
                            bits == 16 -> bb.getShort(off).toFloat() / 32768.0f
                            bits == 24 -> {
                                val b0 = bytes[off].toInt() and 0xFF
                                val b1 = bytes[off + 1].toInt() and 0xFF
                                val b2 = bytes[off + 2].toInt()
                                ((b0 or (b1 shl 8) or (b2 shl 16)).toFloat()) / 8388608.0f
                            }
                            bits == 32 -> bb.getInt(off).toFloat() / 2147483648.0f
                            else -> 0.0f
                        }
                        if (sample.isFinite()) {
                            out.add(sample)
                        }
                    }
                    return out.toFloatArray()
                }
                val nextPos = dataOff.toLong() + sz.toLong() + (sz and 1).toLong()
                if (nextPos > bytes.size || nextPos <= pos) break
                pos = nextPos.toInt()
            }
            return FloatArray(0)
        }

        val text = String(bytes, Charsets.UTF_8)
        val list = ArrayList<Float>()
        for (rawLine in text.lineSequence()) {
            val cleanLine = rawLine.substringBefore('#').substringBefore("//").trim()
            if (cleanLine.isEmpty()) continue
            cleanLine.split(Regex("""[\s,;]+""")).forEach { token ->
                val v = token.trim().toFloatOrNull()
                if (v != null && v.isFinite()) list.add(v)
            }
        }
        return list.toFloatArray()
    }

    fun parseProfileText(rawText: String, fallbackPreampDb: Float, sampleRateHz: Int): ProfileImportOutcome {
        val trimmed = rawText.trim()
        if (trimmed.startsWith("{")) {
            return try {
                ProfileImportOutcome.JsonSnapshot(EqualizerApoCodec.importSnapshotJson(trimmed))
            } catch (t: Throwable) {
                ProfileImportOutcome.Error("Invalid JSON profile: ${t.message}")
            }
        }
        val parsed = EqualizerApoCodec.parseEqualizerApoText(rawText, fallbackPreampDb)
        if (parsed.bands.isEmpty()) {
            return ProfileImportOutcome.Error("No Equalizer APO Filter lines found.")
        }
        val effectivePreamp = if (parsed.hasExplicitPreamp) {
            parsed.preampDb
        } else {
            EqualizerApoCodec.computeRecommendedPreampDb(parsed.bands, sampleRateHz)
        }
        return ProfileImportOutcome.ApoBands(parsed.bands, effectivePreamp)
    }

    fun parseAutoEqQuick(rawText: String, sampleRateHz: Int, applyAutoPreamp: Boolean): ProfileImportOutcome {
        val parsed = EqualizerApoCodec.parseEqualizerApoText(rawText, 0.0f)
        if (parsed.bands.isEmpty()) {
            return ProfileImportOutcome.Error("No Equalizer APO Filter lines found.")
        }
        val calcPreamp = EqualizerApoCodec.computeRecommendedPreampDb(parsed.bands, sampleRateHz)
        val effectivePreamp = if (applyAutoPreamp) {
            min(calcPreamp, if (parsed.hasExplicitPreamp) parsed.preampDb else 0.0f)
        } else {
            parsed.preampDb
        }
        return ProfileImportOutcome.ApoBands(parsed.bands, effectivePreamp)
    }

    fun exportApoText(state: DacUiState): String =
        EqualizerApoCodec.exportEqualizerApoText(state.preampDb, state.activeBands)

    fun exportJsonSnapshot(state: DacUiState): String =
        EqualizerApoCodec.exportSnapshotJson(
            WebHidSnapshotJson(
                version = 2,
                linkedStereo = state.linkedStereo,
                preampDb = state.preampDb,
                leftBands = state.leftBands,
                rightBands = state.rightBands,
                mixer = state.mixer
            )
        )
}
