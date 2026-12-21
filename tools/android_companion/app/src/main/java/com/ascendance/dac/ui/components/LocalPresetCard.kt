package com.ascendance.dac.ui.components

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.DeleteOutline
import androidx.compose.material.icons.outlined.Edit
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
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
import com.ascendance.dac.model.LocalPreset
import com.ascendance.dac.ui.theme.AscendanceColors
import java.util.Locale

@Composable
fun LocalPresetCard(
    preset: LocalPreset,
    slotNames: List<String>,
    connected: Boolean,
    backupBusy: Boolean,
    onPreviewLive: () -> Unit,
    onOverwriteInPlace: () -> Unit,
    onPushToSlot: (Int) -> Unit,
    onRename: (String) -> Unit,
    onDelete: () -> Unit
) {
    val colors = MaterialTheme.colorScheme
    var targetSlot by remember(preset.id) { mutableIntStateOf(0) }
    var slotPickerOpen by remember { mutableStateOf(false) }
    var renameOpen by remember { mutableStateOf(false) }
    var renameDraft by remember(preset.name) { mutableStateOf(preset.name) }

    Surface(
        color = colors.surfaceVariant.copy(alpha = 0.55f),
        shape = RoundedCornerShape(8.dp),
        border = BorderStroke(1.dp, colors.outline),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = preset.name,
                        fontSize = 13.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = colors.onSurface
                    )
                    Text(
                        text = String.format(
                            Locale.US,
                            "%d bands · Pre %.1f dB · %s",
                            preset.leftBands.size,
                            preset.preampDb,
                            if (preset.linkedStereo) "Stereo" else "Dual-Mono"
                        ),
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                        color = colors.onSurfaceVariant
                    )
                }
                Row {
                    IconButton(onClick = { renameOpen = true }) {
                        Icon(Icons.Outlined.Edit, contentDescription = "Rename", tint = colors.onSurfaceVariant)
                    }
                    IconButton(onClick = onDelete) {
                        Icon(Icons.Outlined.DeleteOutline, contentDescription = "Delete", tint = AscendanceColors.AccentRed)
                    }
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                OutlinedButton(
                    onClick = onPreviewLive,
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp),
                    modifier = Modifier.height(32.dp)
                ) {
                    Text("Preview Live", fontSize = 11.sp)
                }
                OutlinedButton(
                    onClick = onOverwriteInPlace,
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp),
                    modifier = Modifier.height(32.dp)
                ) {
                    Text("Overwrite", fontSize = 11.sp)
                }
                Box {
                    OutlinedButton(
                        onClick = { slotPickerOpen = true },
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                        modifier = Modifier.height(32.dp)
                    ) {
                        Text("S${targetSlot + 1} ▾", fontSize = 11.sp, fontFamily = FontFamily.Monospace)
                    }
                    DropdownMenu(expanded = slotPickerOpen, onDismissRequest = { slotPickerOpen = false }) {
                        (0 until DspDefaults.USER_SLOT_COUNT).forEach { s ->
                            DropdownMenuItem(
                                text = { Text(DspDefaults.formatSlotLabel(s, slotNames.getOrNull(s))) },
                                onClick = {
                                    targetSlot = s
                                    slotPickerOpen = false
                                }
                            )
                        }
                    }
                }
                FilledTonalButton(
                    onClick = { onPushToSlot(targetSlot) },
                    enabled = connected && !backupBusy,
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp),
                    modifier = Modifier.height(32.dp)
                ) {
                    Text("Push", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                }
            }
        }
    }

    if (renameOpen) {
        AlertDialog(
            modifier = Modifier.imePadding(),
            onDismissRequest = { renameOpen = false },
            title = { Text("Rename Local Preset", fontSize = 16.sp, fontWeight = FontWeight.Bold) },
            text = {
                OutlinedTextField(
                    value = renameDraft,
                    onValueChange = { renameDraft = it.take(32) },
                    singleLine = true,
                    label = { Text("Preset Name") },
                    modifier = Modifier.fillMaxWidth()
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        if (renameDraft.isNotBlank()) onRename(renameDraft.trim())
                        renameOpen = false
                    }
                ) { Text("Save") }
            },
            dismissButton = {
                TextButton(onClick = { renameOpen = false }) { Text("Cancel") }
            }
        )
    }
}
