package com.ascendance.dac.ui.sheets

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.LocalPreset
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.components.BackupRestoreSection
import com.ascendance.dac.ui.components.LocalPresetCard

@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
fun PresetsSlotsSheet(
    state: DacUiState,
    onDismiss: () -> Unit,
    onSelectHardwarePreset: (Int) -> Unit,
    onRenameHardwareSlot: (String) -> Unit,
    onFactoryResetSlot: () -> Unit,
    onApplyStarterCurve: (String) -> Unit,
    onSaveToDac: () -> Unit,
    onResetFlat: () -> Unit,
    onSaveLocalPreset: (String) -> Unit,
    onOverwriteLocalPreset: (String) -> Unit,
    onApplyLocalPreset: (LocalPreset, Boolean) -> Unit,
    onPushLocalPresetToSlot: (LocalPreset, Int) -> Unit,
    onRenameLocalPreset: (String, String) -> Unit,
    onDeleteLocalPreset: (String) -> Unit,
    onExportFullBackup: () -> Unit,
    onRestoreFullBackup: () -> Unit,
    onImportFile: () -> Unit,
    onQuickImportAutoEq: (String, String?, Boolean) -> Unit,
    onExportApoTxt: () -> Unit,
    onExportJson: () -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    val colors = MaterialTheme.colorScheme
    var newLocalName by remember { mutableStateOf("") }
    var renameSlotOpen by remember { mutableStateOf(false) }
    var slotNameDraft by remember(state.activePresetSlot, state.slotNames) {
        mutableStateOf(state.slotNames.getOrElse(state.activePresetSlot) { "Slot ${state.activePresetSlot + 1}" })
    }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = colors.surface
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .imePadding()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp, vertical = 4.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Text("DAC Presets (1–8)", fontSize = 16.sp, fontWeight = FontWeight.Bold)

            FlowRow(
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                (0 until DspDefaults.USER_SLOT_COUNT).forEach { slot ->
                    FilterChip(
                        selected = slot == state.activePresetSlot,
                        onClick = { onSelectHardwarePreset(slot) },
                        label = {
                            Text(
                                text = DspDefaults.formatSlotLabel(slot, state.slotNames.getOrNull(slot)),
                                fontSize = 11.sp
                            )
                        }
                    )
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                OutlinedButton(
                    onClick = { renameSlotOpen = true },
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(34.dp)
                ) { Text("Rename", fontSize = 11.sp) }
                OutlinedButton(
                    onClick = onResetFlat,
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(34.dp)
                ) { Text("Flat", fontSize = 11.sp) }
                OutlinedButton(
                    onClick = onFactoryResetSlot,
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(34.dp)
                ) { Text("Reset Slot", fontSize = 11.sp) }
                FilledTonalButton(
                    onClick = onSaveToDac,
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(34.dp)
                ) { Text("Save DAC", fontSize = 11.sp, fontWeight = FontWeight.Bold) }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Templates:", fontSize = 12.sp, color = colors.onSurfaceVariant)
                OutlinedButton(
                    onClick = { onApplyStarterCurve("flat") },
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.height(30.dp)
                ) { Text("Flat", fontSize = 11.sp) }
                OutlinedButton(
                    onClick = { onApplyStarterCurve("bass") },
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.height(30.dp)
                ) { Text("Bass", fontSize = 11.sp) }
                OutlinedButton(
                    onClick = { onApplyStarterCurve("harman") },
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.height(30.dp)
                ) { Text("Harman", fontSize = 11.sp) }
            }

            HorizontalDivider(color = colors.outline)

            Text("Local Preset Library", fontSize = 15.sp, fontWeight = FontWeight.Bold)
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                OutlinedTextField(
                    value = newLocalName,
                    onValueChange = { newLocalName = it.take(32) },
                    singleLine = true,
                    placeholder = { Text("New local preset name", fontSize = 12.sp) },
                    modifier = Modifier.weight(1f)
                )
                FilledTonalButton(
                    onClick = {
                        if (newLocalName.isNotBlank()) {
                            onSaveLocalPreset(newLocalName.trim())
                            newLocalName = ""
                        }
                    },
                    enabled = newLocalName.isNotBlank()
                ) { Text("Save") }
            }

            if (state.localPresets.isEmpty()) {
                Text(
                    text = "No local presets yet. Save your tuning to overwrite, preview, or push to any DAC Slot (1–8).",
                    fontSize = 12.sp,
                    color = colors.onSurfaceVariant
                )
            } else {
                state.localPresets.forEach { preset ->
                    LocalPresetCard(
                        preset = preset,
                        slotNames = state.slotNames,
                        connected = state.usbInfo.connected,
                        backupBusy = state.backupBusy,
                        onPreviewLive = { onApplyLocalPreset(preset, false) },
                        onOverwriteInPlace = { onOverwriteLocalPreset(preset.id) },
                        onPushToSlot = { slot -> onPushLocalPresetToSlot(preset, slot) },
                        onRename = { name -> onRenameLocalPreset(preset.id, name) },
                        onDelete = { onDeleteLocalPreset(preset.id) }
                    )
                }
            }

            HorizontalDivider(color = colors.outline)

            BackupRestoreSection(
                backupBusy = state.backupBusy,
                onExportFullBackup = onExportFullBackup,
                onRestoreFullBackup = onRestoreFullBackup,
                onImportFile = onImportFile,
                onExportApoTxt = onExportApoTxt,
                onExportJson = onExportJson,
                onQuickImportAutoEq = onQuickImportAutoEq
            )

            Spacer(Modifier.height(20.dp))
        }
    }

    if (renameSlotOpen) {
        AlertDialog(
            modifier = Modifier.imePadding(),
            onDismissRequest = { renameSlotOpen = false },
            title = { Text("Rename Slot ${state.activePresetSlot + 1}", fontSize = 16.sp, fontWeight = FontWeight.Bold) },
            text = {
                OutlinedTextField(
                    value = slotNameDraft,
                    onValueChange = { slotNameDraft = it.take(16) },
                    singleLine = true,
                    label = { Text("Slot Name (16 UTF-8 bytes)") },
                    modifier = Modifier.fillMaxWidth()
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        onRenameHardwareSlot(slotNameDraft)
                        renameSlotOpen = false
                    }
                ) { Text("Save") }
            },
            dismissButton = {
                TextButton(onClick = { renameSlotOpen = false }) { Text("Cancel") }
            }
        )
    }
}
