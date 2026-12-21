package com.ascendance.dac.ui.sheets

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.screens.DeviceTab
import com.ascendance.dac.ui.theme.AppThemeMode

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun DacOledSheet(
    state: DacUiState,
    onDismiss: () -> Unit,
    onConnectUsb: () -> Unit,
    onDisconnectUsb: () -> Unit,
    onSyncFromHardware: () -> Unit,
    onPushDraftLive: () -> Unit,
    onPushDraftAndSave: () -> Unit,
    onToggleOfflineDemo: (Boolean) -> Unit,
    onSetOledView: (Int) -> Unit,
    onSetLogVolumeTaper: (Boolean) -> Unit,
    onSetOutputTrimLevel: (Int) -> Unit,
    onSetPowerConfig: (Int, Int) -> Unit,
    onSelectThemeMode: (AppThemeMode) -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    val colors = MaterialTheme.colorScheme

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = colors.surface
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .imePadding()
                .padding(horizontal = 16.dp, vertical = 4.dp)
        ) {
            Text(
                text = "DAC Hardware, OLED & Power",
                fontSize = 16.sp,
                fontWeight = FontWeight.Bold,
                modifier = Modifier.padding(bottom = 8.dp)
            )
            DeviceTab(
                state = state,
                onConnectUsb = onConnectUsb,
                onDisconnectUsb = onDisconnectUsb,
                onSyncFromHardware = onSyncFromHardware,
                onPushDraftLive = onPushDraftLive,
                onPushDraftAndSave = onPushDraftAndSave,
                onToggleOfflineDemo = onToggleOfflineDemo,
                onSetOledView = onSetOledView,
                onSetLogVolumeTaper = onSetLogVolumeTaper,
                onSetOutputTrimLevel = onSetOutputTrimLevel,
                onSetPowerConfig = onSetPowerConfig,
                onSelectThemeMode = onSelectThemeMode
            )
            Spacer(Modifier.height(16.dp))
        }
    }
}
