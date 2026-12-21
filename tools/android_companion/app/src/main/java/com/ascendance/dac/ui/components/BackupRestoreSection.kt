package com.ascendance.dac.ui.components

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Checkbox
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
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

@Composable
fun BackupRestoreSection(
    backupBusy: Boolean,
    onExportFullBackup: () -> Unit,
    onRestoreFullBackup: () -> Unit,
    onImportFile: () -> Unit,
    onExportApoTxt: () -> Unit,
    onExportJson: () -> Unit,
    onQuickImportAutoEq: (String, String?, Boolean) -> Unit
) {
    val colors = MaterialTheme.colorScheme
    var quickOpen by remember { mutableStateOf(false) }
    var quickText by remember { mutableStateOf("") }
    var quickSlotName by remember { mutableStateOf("") }
    var quickAutoPreamp by remember { mutableStateOf(true) }

    Surface(
        color = colors.surfaceVariant.copy(alpha = 0.45f),
        shape = RoundedCornerShape(8.dp),
        border = BorderStroke(1.dp, colors.outline),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Text(
                text = "8-Slot DAC Backup & AutoEQ / APO",
                fontSize = 13.sp,
                fontWeight = FontWeight.SemiBold,
                color = colors.onSurface
            )

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                FilledTonalButton(
                    onClick = onExportFullBackup,
                    enabled = !backupBusy,
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(34.dp)
                ) {
                    Text(if (backupBusy) "Working..." else "Backup All 8 Slots", fontSize = 11.sp)
                }
                OutlinedButton(
                    onClick = onRestoreFullBackup,
                    enabled = !backupBusy,
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(34.dp)
                ) {
                    Text("Restore 8-Slot", fontSize = 11.sp)
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                OutlinedButton(
                    onClick = onImportFile,
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(32.dp)
                ) {
                    Text("Import File", fontSize = 11.sp)
                }
                OutlinedButton(
                    onClick = onExportApoTxt,
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(32.dp)
                ) {
                    Text("Export APO", fontSize = 11.sp)
                }
                OutlinedButton(
                    onClick = onExportJson,
                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                    modifier = Modifier.weight(1f).height(32.dp)
                ) {
                    Text("Export JSON", fontSize = 11.sp)
                }
            }

            OutlinedButton(
                onClick = { quickOpen = !quickOpen },
                modifier = Modifier.fillMaxWidth().height(32.dp),
                contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp)
            ) {
                Text(if (quickOpen) "Hide AutoEQ Quick-Import" else "AutoEQ Quick-Import (Paste)", fontSize = 11.sp)
            }

            if (quickOpen) {
                OutlinedTextField(
                    value = quickText,
                    onValueChange = { quickText = it },
                    label = { Text("Paste AutoEQ ParametricEQ.txt") },
                    minLines = 3,
                    maxLines = 5,
                    modifier = Modifier.fillMaxWidth()
                )
                OutlinedTextField(
                    value = quickSlotName,
                    onValueChange = { quickSlotName = it.take(16) },
                    singleLine = true,
                    label = { Text("Optional Slot Name (16 chars)") },
                    modifier = Modifier.fillMaxWidth()
                )
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(checked = quickAutoPreamp, onCheckedChange = { quickAutoPreamp = it })
                        Text("Auto-Preamp Headroom", fontSize = 12.sp)
                    }
                    FilledTonalButton(
                        onClick = {
                            if (quickText.isNotBlank()) {
                                onQuickImportAutoEq(quickText, quickSlotName.ifBlank { null }, quickAutoPreamp)
                                quickOpen = false
                            }
                        },
                        enabled = quickText.isNotBlank(),
                        modifier = Modifier.height(34.dp)
                    ) {
                        Text("Preview Live", fontSize = 11.sp)
                    }
                }
            }
        }
    }
}
