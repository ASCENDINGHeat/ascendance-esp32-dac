package com.ascendance.dac.ui

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.usb.HidIncomingMessage
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlin.math.PI
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.pow
import kotlin.math.sin

data class DebugHidTraceEntry(
    val time: String,
    val dir: String,
    val cmd: Int,
    val hex: String
)

data class DebugSuiteState(
    val fwDebugSupported: Boolean = false,
    val probe: HidIncomingMessage.DebugProbeReport? = null,
    val telemetry: HidIncomingMessage.DebugTelemetryReport? = null,
    val fwLogs: String = "",
    val hidTrace: List<DebugHidTraceEntry> = emptyList(),
    val toneMode: Int = 0,          // 0=off, 1=sine, 2=sweep
    val toneSource: String = "client"
)

@Serializable
data class DebugReportProbe(
    val proto: String,
    val sha: String,
    val ver: String,
    val bootCount: Int,
    val resetReason: Int,
    val crash: Boolean,
    val uptimeSec: Long
)

@Serializable
data class DebugReportTelemetry(
    val cpuPct: Float,
    val avgUs: Int,
    val peakUs: Int,
    val budgetUs: Int,
    val underruns: Long,
    val clips: Long,
    val limiter: Long,
    val freeHeap: Long,
    val hwmC1: Int,
    val hwmC0: Int
)

@Serializable
data class DebugReportBand(
    val type: Int,
    val typeLabel: String,
    val freq: Int,
    val gain: Float,
    val q: Float
)

@Serializable
data class DebugReportHarmonics(
    val bassEnabled: Boolean,
    val bassAmountPct: Int,
    val bassFreqHz: Int,
    val exciterEnabled: Boolean,
    val exciterMode: Int,
    val exciterModeLabel: String,
    val exciterAmountPct: Int,
    val exciterFreqHz: Int
)

@Serializable
data class DebugReportMixer(
    val mode: Int,
    val modeLabel: String,
    val balance: Int,
    val widthPct: Int,
    val crossfeedLevel: Int,
    val customMatrix: List<Float>
)

@Serializable
data class DebugReportParameters(
    val slotName: String,
    val abBypass: Boolean,
    val linkedStereo: Boolean,
    val preampDb: Float,
    val leftBands: List<DebugReportBand>,
    val rightBands: List<DebugReportBand>,
    val dynamics: DynamicsConfig,
    val harmonics: DebugReportHarmonics,
    val dspPro: DspProConfig,
    val mixer: DebugReportMixer
)

@Serializable
data class DebugReportJson(
    val client: String = "ASCENDANCE Android Debug Suite",
    val connected: Boolean,
    val sampleRateHz: Int,
    val activeSlot: Int,
    val fwDebugSupported: Boolean,
    val probe: DebugReportProbe? = null,
    val telemetry: DebugReportTelemetry? = null,
    val parameters: DebugReportParameters,
    val fwLogs: String
)

object DebugReportFormatter {
    private val json = Json {
        prettyPrint = true
        encodeDefaults = true
    }

    private fun PeqBand.toReportBand(): DebugReportBand = DebugReportBand(
        type = type,
        typeLabel = filterType.label,
        freq = freq,
        gain = gain,
        q = q
    )

    fun buildJson(st: DacUiState, dbg: DebugSuiteState): String {
        val p = dbg.probe
        val t = dbg.telemetry
        val slotName = DspDefaults.formatSlotLabel(
            st.activePresetSlot,
            st.slotNames.getOrNull(st.activePresetSlot)
        )
        val report = DebugReportJson(
            connected = st.usbInfo.connected,
            sampleRateHz = st.sampleRateHz,
            activeSlot = st.activePresetSlot,
            fwDebugSupported = dbg.fwDebugSupported,
            probe = p?.let {
                DebugReportProbe(
                    proto = "${it.protoMajor}.${it.protoMinor}",
                    sha = it.fwGitSha,
                    ver = it.fwVersion,
                    bootCount = it.bootCount,
                    resetReason = it.resetReason,
                    crash = it.crashDetected,
                    uptimeSec = it.uptimeSec
                )
            },
            telemetry = t?.let {
                DebugReportTelemetry(
                    cpuPct = it.cpuLoadPct,
                    avgUs = it.avgBlockUs,
                    peakUs = it.peakBlockUs,
                    budgetUs = it.budgetUs,
                    underruns = it.underrunCount,
                    clips = it.clipCount,
                    limiter = it.limiterCount,
                    freeHeap = it.freeHeapBytes,
                    hwmC1 = it.core1StackHwm,
                    hwmC0 = it.core0StackHwm
                )
            },
            parameters = DebugReportParameters(
                slotName = slotName,
                abBypass = st.abBypass,
                linkedStereo = st.linkedStereo,
                preampDb = st.preampDb,
                leftBands = st.leftBands.map { it.toReportBand() },
                rightBands = st.rightBands.map { it.toReportBand() },
                dynamics = st.dynamics,
                harmonics = DebugReportHarmonics(
                    bassEnabled = st.harmonics.bassEnabled,
                    bassAmountPct = st.harmonics.bassAmountPct,
                    bassFreqHz = st.harmonics.bassFreqHz,
                    exciterEnabled = st.harmonics.exciterEnabled,
                    exciterMode = st.harmonics.exciterMode,
                    exciterModeLabel = st.harmonics.exciterModeEnum.label,
                    exciterAmountPct = st.harmonics.exciterAmountPct,
                    exciterFreqHz = st.harmonics.exciterFreqHz
                ),
                dspPro = st.dspPro,
                mixer = DebugReportMixer(
                    mode = st.mixer.mode,
                    modeLabel = st.mixer.mixerMode.label,
                    balance = st.mixer.balance,
                    widthPct = st.mixer.widthPct,
                    crossfeedLevel = st.mixer.crossfeedLevel,
                    customMatrix = st.mixer.customMatrix
                )
            ),
            fwLogs = dbg.fwLogs
        )
        return json.encodeToString(report)
    }
}

/**
 * Android AudioTrack fallback test-tone / log-sweep generator used when the
 * Debug Suite app is connected to Release / Legacy firmware (no 0x72 support).
 */
internal class AndroidFallbackTonePlayer(private val scope: CoroutineScope) {
    private var playJob: Job? = null

    fun stop() {
        playJob?.cancel()
        playJob = null
    }

    fun start(mode: Int, negDb: Int, freqHz: Int, sweepSec: Int) {
        stop()
        if (mode == 0) return

        val safeNegDb = negDb.coerceIn(3, 60)
        val safeFreq = freqHz.coerceIn(20, 20000).toDouble()
        val safeSweep = sweepSec.coerceIn(1, 30).toDouble()
        val sr = 48000
        val amp = 32767.0 * 10.0.pow(-safeNegDb / 20.0)

        playJob = scope.launch(Dispatchers.Default) {
            val minBuf = AudioTrack.getMinBufferSize(
                sr,
                AudioFormat.CHANNEL_OUT_STEREO,
                AudioFormat.ENCODING_PCM_16BIT
            ).coerceAtLeast(4096)

            val track = AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build()
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(sr)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                        .build()
                )
                .setBufferSizeInBytes(minBuf)
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build()

            val frames = 512
            val pcm = ShortArray(frames * 2)
            var phase = 0.0
            var sweepProg = 0.0
            val lnRatio = ln(20000.0 / 20.0)
            val sweepStep = 1.0 / (sr * safeSweep)

            try {
                track.play()
                while (isActive) {
                    for (i in 0 until frames) {
                        val f = if (mode == 2) {
                            val cur = 20.0 * exp(lnRatio * sweepProg)
                            sweepProg += sweepStep
                            if (sweepProg >= 1.0) sweepProg -= 1.0
                            cur
                        } else {
                            safeFreq
                        }
                        val sample = (sin(phase) * amp).toInt().coerceIn(-32767, 32767).toShort()
                        phase += (2.0 * PI * f) / sr
                        if (phase >= 2.0 * PI) phase -= 2.0 * PI
                        pcm[i * 2] = sample
                        pcm[i * 2 + 1] = sample
                    }
                    track.write(pcm, 0, pcm.size)
                }
            } finally {
                runCatching {
                    track.stop()
                    track.release()
                }
            }
        }
    }
}
