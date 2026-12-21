package com.ascendance.dac.ui.components

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

@Composable
fun ValuePill(
    text: String,
    enabled: Boolean = true,
    onClick: () -> Unit,
    modifier: Modifier = Modifier
) {
    val colors = MaterialTheme.colorScheme
    Surface(
        color = colors.background,
        shape = RoundedCornerShape(6.dp),
        border = BorderStroke(1.dp, if (enabled) colors.outline else colors.outline.copy(alpha = 0.4f)),
        modifier = modifier
            .clip(RoundedCornerShape(6.dp))
            .clickable(enabled = enabled, onClick = onClick)
    ) {
        Text(
            text = text,
            fontSize = 12.sp,
            fontFamily = FontFamily.Monospace,
            fontWeight = FontWeight.SemiBold,
            color = if (enabled) colors.primary else colors.onSurfaceVariant.copy(alpha = 0.5f),
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
        )
    }
}

@Composable
fun NumericValueDialog(
    title: String,
    unit: String,
    initialValue: Float,
    minValue: Float,
    maxValue: Float,
    decimals: Int = 1,
    onDismiss: () -> Unit,
    onConfirm: (Float) -> Unit
) {
    val fmt = "%.${decimals}f"
    var draft by remember(initialValue) {
        mutableStateOf(
            if (decimals == 0) initialValue.toInt().toString()
            else String.format(java.util.Locale.US, fmt, initialValue)
        )
    }
    var errorText by remember { mutableStateOf<String?>(null) }

    fun submit() {
        val parsed = draft.trim().replace(',', '.').toFloatOrNull()
        if (parsed == null || !parsed.isFinite()) {
            errorText = "Enter a valid number"
            return
        }
        onConfirm(parsed.coerceIn(minValue, maxValue))
        onDismiss()
    }

    AlertDialog(
        modifier = Modifier.imePadding(),
        onDismissRequest = onDismiss,
        title = { Text(text = title, fontWeight = FontWeight.Bold, fontSize = 16.sp) },
        text = {
            Column {
                OutlinedTextField(
                    value = draft,
                    onValueChange = {
                        draft = it
                        errorText = null
                    },
                    singleLine = true,
                    suffix = if (unit.isNotEmpty()) { { Text(unit) } } else null,
                    isError = errorText != null,
                    supportingText = {
                        Text(
                            text = errorText ?: "Range: ${
                                if (decimals == 0) "${minValue.toInt()}..${maxValue.toInt()}"
                                else "${String.format(java.util.Locale.US, fmt, minValue)}..${String.format(java.util.Locale.US, fmt, maxValue)}"
                            } $unit"
                        )
                    },
                    keyboardOptions = KeyboardOptions(
                        keyboardType = KeyboardType.Decimal,
                        imeAction = ImeAction.Done
                    ),
                    keyboardActions = KeyboardActions(onDone = { submit() }),
                    modifier = Modifier.fillMaxWidth()
                )
                Spacer(Modifier.height(4.dp))
            }
        },
        confirmButton = {
            TextButton(onClick = { submit() }) {
                Text("Apply")
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss) {
                Text("Cancel")
            }
        }
    )
}
