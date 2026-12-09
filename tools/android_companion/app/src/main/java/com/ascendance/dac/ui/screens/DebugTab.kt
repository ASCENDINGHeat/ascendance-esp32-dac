package com.ascendance.dac.ui.screens

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ascendance.dac.ui.DebugSuiteState
import com.ascendance.dac.ui.theme.AscendanceColors
import com.ascendance.dac.usb.PeqPacketCodec
import java.util.Locale
import kotlin.math.roundToInt

private val RESET_REASON_LABELS = listOf(
    "Unknown", "Power-On", "External Pin", "Software Reset",
    "Kernel Panic", "Int WDT", "Task WDT", "Other WDT",
    "Deep Sleep", "Brownout", "SDIO", "USB Reset",
    "JTAG Reset", "eFuse", "Power Glitch", "CPU Lockup"
)

private val TONE_PRESET_HZ = listOf(40, 60, 80, 100, 1000, 4000, 8000)

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun DebugTab(
    connected: Boolean,
    debugState: DebugSuiteState,
    onReProbe: () -> Unit,
    onTelemetryCtrl: (enabled: Boolean, rateHz: Int, resetCounters: Boolean) -> Unit,
    onToneCtrl: (mode: Int, negDb: Int, freqHz: Int, sweepSec: Int) -> Unit,
    onLogCtrl: (enabled: Boolean, flushNow: Boolean) -> Unit,
    onRebootBootloader: () -> Unit,
    onClearLogs: () -> Unit,
    onClearTrace: () -> Unit,
    onBuildBugReportJson: () -> String
) {
    val clipboard = LocalClipboardManager.current
    var toneFreqHz by remember { mutableIntStateOf(60) }
    var toneNegDb by remember { mutableFloatStateOf(12f) }
    var sweepSec by remember { mutableFloatStateOf(8f) }
    var showBootConfirm by remember { mutableStateOf(false) }
    var copiedNotice by remember { mutableStateOf(false) }

    val probe = debugState.probe
    val telem = debugState.telemetry
    val caps = probe?.capMask ?: 0
    val hasProfiler = (caps and PeqPacketCodec.DEBUG_CAP_PROFILER) != 0
    val hasToneGen = (caps and PeqPacketCodec.DEBUG_CAP_TONE_GEN) != 0
    val hasLogStream = (caps and PeqPacketCodec.DEBUG_CAP_LOG_STREAM) != 0
    val hasBootloader = (caps and PeqPacketCodec.DEBUG_CAP_BOOTLOADER) != 0

    if (showBootConfirm) {
        AlertDialog(
            onDismissRequest = { showBootConfirm = false },
            title = { Text("Reboot to Flash Mode?") },
            text = {
                Text(
                    "Hardware mute (GPIO 7) will engage before rebooting into ESP32-S3 USB-Serial/JTAG Download Mode. Audio will stop until flashed or power-cycled."
                )
            },
            confirmButton = {
                Button(
                    onClick = {
                        showBootConfirm = false
                        onRebootBootloader()
                    },
                    colors = ButtonDefaults.buttonColors(containerColor = AscendanceColors.AccentRed)
                ) {
                    Text("Reboot Now")
                }
            },
            dismissButton = {
                TextButton(onClick = { showBootConfirm = false }) { Text("Cancel") }
            }
        )
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 12.dp, vertical = 10.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        // 1. Handshake & Compatibility Mode Card
        Card(
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
            border = BorderStroke(1.dp, AscendanceColors.AccentAmber.copy(alpha = 0.5f))
        ) {
            Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = "Debug Suite",
                        style = MaterialTheme.typography.titleMedium,
                        color = AscendanceColors.AccentAmber,
                        fontWeight = FontWeight.Bold
                    )
                    Surface(
                        shape = RoundedCornerShape(999.dp),
                        color = if (debugState.fwDebugSupported) {
                            AscendanceColors.AccentGreen.copy(alpha = 0.18f)
                        } else {
                            MaterialTheme.colorScheme.surfaceVariant
                        }
                    ) {
                        Text(
                            text = when {
                                !connected -> "Offline"
                                debugState.fwDebugSupported ->
                                    "Debug FW v${probe?.protoMajor ?: 1}.${probe?.protoMinor ?: 0} · ${probe?.fwGitSha.orEmpty()}"
                                else -> "Release FW (Compat Mode)"
                            },
                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 4.dp),
                            fontSize = 12.sp,
                            color = if (debugState.fwDebugSupported) AscendanceColors.AccentGreen else MaterialTheme.colorScheme.onSurfaceVariant
                        )
                    }
                }

                if (probe != null) {
                    val rstLabel = RESET_REASON_LABELS.getOrElse(probe.resetReason) { "Code ${probe.resetReason}" }
                    Text(
                        text = "Boot #${probe.bootCount} · Reset: $rstLabel · Uptime: ${probe.uptimeSec}s · FW: ${probe.fwVersion}",
                        fontSize = 12.sp,
                        color = if (probe.crashDetected) AscendanceColors.AccentRed else MaterialTheme.colorScheme.onSurfaceVariant
                    )
                    if (probe.crashDetected) {
                        Text(
                            text = "Warning: Previous reset was a crash/watchdog event.",
                            fontSize = 12.sp,
                            fontWeight = FontWeight.SemiBold,
                            color = AscendanceColors.AccentRed
                        )
                    }
                }

                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    OutlinedButton(onClick = onReProbe, enabled = connected) { Text("Re-Probe") }
                    OutlinedButton(onClick = {
                        clipboard.setText(AnnotatedString(onBuildBugReportJson()))
                        copiedNotice = true
                    }) {
                        Text(if (copiedNotice) "Copied JSON" else "Copy Bug Report")
                    }
                    if (hasBootloader) {
                        OutlinedButton(
                            onClick = { showBootConfirm = true },
                            enabled = connected,
                            border = BorderStroke(1.dp, AscendanceColors.AccentRed)
                        ) {
                            Text("Flash Mode", color = AscendanceColors.AccentRed)
                        }
                    }
                }
            }
        }

        // 2. Core 1 DSP Profiler Card
        Card(
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.outline)
        ) {
            Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Core 1 DSP Profiler & Health", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(
                        onClick = { onTelemetryCtrl(true, 4, false) },
                        enabled = connected && hasProfiler
                    ) { Text("Start 4Hz") }
                    OutlinedButton(
                        onClick = { onTelemetryCtrl(false, 4, false) },
                        enabled = connected && hasProfiler
                    ) { Text("Stop") }
                    OutlinedButton(
                        onClick = { onTelemetryCtrl(true, 4, true) },
                        enabled = connected && hasProfiler
                    ) { Text("Reset") }
                }
                if (telem != null) {
                    val cpuColor = when {
                        telem.cpuLoadPct > 85f -> AscendanceColors.AccentRed
                        telem.cpuLoadPct > 65f -> AscendanceColors.AccentAmber
                        else -> AscendanceColors.AccentGreen
                    }
                    Text(
                        text = String.format(
                            Locale.US,
                            "CPU: %.1f%%   Avg/Peak: %d / %d us (budget %d us)",
                            telem.cpuLoadPct, telem.avgBlockUs, telem.peakBlockUs, telem.budgetUs
                        ),
                        fontSize = 13.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = cpuColor
                    )
                    Text(
                        text = "DMA Underruns: ${telem.underrunCount}   Clips: ${telem.clipCount}   Limiter: ${telem.limiterCount}",
                        fontSize = 12.sp,
                        color = if (telem.underrunCount > 0L) AscendanceColors.AccentRed else MaterialTheme.colorScheme.onSurface
                    )
                    Text(
                        text = String.format(
                            Locale.US,
                            "Free SRAM: %.1f KB   Stack HWM C1/C0: %dB / %dB   SR: %d Hz",
                            telem.freeHeapBytes / 1024f, telem.core1StackHwm, telem.core0StackHwm, telem.sampleRateHz
                        ),
                        fontSize = 12.sp,
                        color = MaterialTheme.colorScheme.onSurfaceVariant
                    )
                } else {
                    Text(
                        text = "Tap Start 4Hz when connected to Debug Firmware.",
                        fontSize = 12.sp,
                        color = MaterialTheme.colorScheme.onSurfaceVariant
                    )
                }
            }
        }

        // 3. Test Tone & Log Sweep Generator
        Card(
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.outline)
        ) {
            Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                    text = "Test Tone & Sweep (${if (connected && debugState.fwDebugSupported && hasToneGen) "Firmware 24-bit Pre-DSP" else "Android AudioTrack Fallback"})",
                    style = MaterialTheme.typography.titleSmall,
                    fontWeight = FontWeight.SemiBold
                )
                FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    TONE_PRESET_HZ.forEach { hz ->
                        FilterChip(
                            selected = toneFreqHz == hz,
                            onClick = {
                                toneFreqHz = hz
                                if (debugState.toneMode == 1) {
                                    onToneCtrl(1, toneNegDb.roundToInt(), hz, sweepSec.roundToInt())
                                }
                            },
                            label = { Text(if (hz >= 1000) "${hz / 1000}k" else "${hz}Hz", fontSize = 12.sp) }
                        )
                    }
                }
                Text("Level: -${toneNegDb.roundToInt()} dBFS (ear-safe max -3 dBFS)", fontSize = 12.sp)
                Slider(value = toneNegDb, onValueChange = { toneNegDb = it }, valueRange = 3f..60f)
                Text("Sweep Duration: ${sweepSec.roundToInt()}s (20 Hz -> 20 kHz)", fontSize = 12.sp)
                Slider(value = sweepSec, onValueChange = { sweepSec = it }, valueRange = 1f..30f)

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(onClick = { onToneCtrl(1, toneNegDb.roundToInt(), toneFreqHz, sweepSec.roundToInt()) }) {
                        Text(if (debugState.toneMode == 1) "Sine ON" else "Play Sine")
                    }
                    OutlinedButton(onClick = { onToneCtrl(2, toneNegDb.roundToInt(), toneFreqHz, sweepSec.roundToInt()) }) {
                        Text(if (debugState.toneMode == 2) "Sweep ON" else "Log Sweep")
                    }
                    OutlinedButton(onClick = { onToneCtrl(0, toneNegDb.roundToInt(), toneFreqHz, sweepSec.roundToInt()) }) {
                        Text("Stop")
                    }
                }
            }
        }

        // 4. Live Firmware Log Console (0x73)
        Card(
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.outline)
        ) {
            Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("Live Firmware Logs (0x73)", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                    Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        TextButton(onClick = { onLogCtrl(true, true) }, enabled = connected && hasLogStream) { Text("Stream") }
                        TextButton(onClick = { onLogCtrl(false, false) }, enabled = connected && hasLogStream) { Text("Pause") }
                        TextButton(onClick = onClearLogs) { Text("Clear") }
                    }
                }
                Surface(
                    color = Color(0xFF090C10),
                    shape = RoundedCornerShape(8.dp),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Text(
                        text = debugState.fwLogs.ifBlank { "(No UART needed — tap Stream when connected to Debug FW)" },
                        fontFamily = FontFamily.Monospace,
                        fontSize = 11.sp,
                        color = Color(0xFFC9D1D9),
                        modifier = Modifier.padding(10.dp)
                    )
                }
            }
        }

        // 5. HID Packet Inspector
        Card(
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.outline)
        ) {
            Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("HID Packet Inspector (${debugState.hidTrace.size})", style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold)
                    TextButton(onClick = onClearTrace) { Text("Clear") }
                }
                Surface(
                    color = Color(0xFF090C10),
                    shape = RoundedCornerShape(8.dp),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    val traceText = if (debugState.hidTrace.isEmpty()) {
                        "(TX/RX 64-byte packets appear here when connected)"
                    } else {
                        debugState.hidTrace.takeLast(30).joinToString("\n") { entry ->
                            "${entry.time} ${entry.dir} 0x${String.format("%02x", entry.cmd)} | ${entry.hex}"
                        }
                    }
                    Text(
                        text = traceText,
                        fontFamily = FontFamily.Monospace,
                        fontSize = 11.sp,
                        color = Color(0xFF8B949E),
                        modifier = Modifier
                            .horizontalScroll(rememberScrollState())
                            .padding(10.dp)
                    )
                }
            }
        }

        Spacer(Modifier.height(16.dp))
    }
}
