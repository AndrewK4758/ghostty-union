package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Edit
import androidx.compose.material3.BottomSheetDefaults
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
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
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.model.PairedHostProfile

@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun HostSwitcherSheet(
    savedHosts: List<PairedHostProfile>,
    activeHostId: String?,
    activeTransportMode: ActiveTransportMode,
    onSwitchHost: (PairedHostProfile) -> Unit,
    onUpdateDirectEndpoint: (hostId: String, endpoint: String) -> Unit,
    onForgetHost: (hostId: String) -> Unit,
    onDisconnectAndPair: () -> Unit,
    onDismiss: () -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    var editingHostId by remember { mutableStateOf<String?>(null) }
    var endpointDraft by remember { mutableStateOf("") }
    var endpointError by remember { mutableStateOf<String?>(null) }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = Color(0xFF1A1E27),
        contentColor = Color(0xFFE6E9EF),
        dragHandle = { BottomSheetDefaults.DragHandle(color = Color(0xFF4B5565)) }
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(bottom = 20.dp)
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Text(
                    text = "Paired Hosts",
                    color = Color.White,
                    fontSize = 16.sp,
                    fontWeight = FontWeight.SemiBold
                )
                OutlinedButton(
                    onClick = {
                        onDismiss()
                        onDisconnectAndPair()
                    },
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 4.dp)
                ) {
                    Text("Pair New", fontSize = 12.sp)
                }
            }
            HorizontalDivider(color = Color(0xFF2A3140))

            LazyColumn(
                contentPadding = PaddingValues(horizontal = 12.dp, vertical = 10.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                items(savedHosts, key = { it.hostId }) { host ->
                    val isActive = host.hostId == activeHostId
                    val isEditing = editingHostId == host.hostId
                    Surface(
                        color = if (isActive) Color(0xFF242D3E) else Color(0xFF202532),
                        shape = RoundedCornerShape(10.dp),
                        border = BorderStroke(
                            1.dp,
                            if (isActive) SolarAccent else Color(0xFF2D3546)
                        ),
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable(enabled = !isActive) {
                                onSwitchHost(host)
                                onDismiss()
                            }
                    ) {
                        Column(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 12.dp, vertical = 10.dp)
                        ) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                if (isActive) {
                                    Icon(
                                        imageVector = Icons.Rounded.Check,
                                        contentDescription = "Active host",
                                        tint = SolarAccent,
                                        modifier = Modifier.size(16.dp)
                                    )
                                    Spacer(Modifier.width(6.dp))
                                }
                                Column(modifier = Modifier.weight(1f)) {
                                    Row(verticalAlignment = Alignment.CenterVertically) {
                                        Text(
                                            text = host.hostName,
                                            color = Color.White,
                                            fontSize = 14.sp,
                                            fontWeight = FontWeight.SemiBold,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis
                                        )
                                        if (isActive && activeTransportMode != ActiveTransportMode.NONE) {
                                            Spacer(Modifier.width(8.dp))
                                            val direct = activeTransportMode == ActiveTransportMode.DIRECT
                                            Surface(
                                                color = if (direct) Color(0xFF1B3326) else Color(0xFF28344B),
                                                shape = RoundedCornerShape(8.dp)
                                            ) {
                                                Row(
                                                    verticalAlignment = Alignment.CenterVertically,
                                                    modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp)
                                                ) {
                                                    Box(
                                                        Modifier
                                                            .size(6.dp)
                                                            .clip(CircleShape)
                                                            .background(if (direct) Color(0xFF4ADE80) else Color(0xFF93C5FD))
                                                    )
                                                    Spacer(Modifier.width(4.dp))
                                                    Text(
                                                        text = if (direct) "Direct" else "Relay",
                                                        color = Color(0xFFE6E9EF),
                                                        fontSize = 10.sp,
                                                        fontWeight = FontWeight.SemiBold
                                                    )
                                                }
                                            }
                                        }
                                    }
                                    Text(
                                        text = if (host.directEndpoint.isNotBlank()) {
                                            "Direct: ${host.directEndpoint}"
                                        } else {
                                            host.relayUrl
                                        },
                                        color = Color(0xFF9AA4B2),
                                        fontSize = 11.sp,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                }
                                IconButton(
                                    onClick = {
                                        if (isEditing) {
                                            editingHostId = null
                                            endpointError = null
                                        } else {
                                            editingHostId = host.hostId
                                            endpointDraft = host.directEndpoint
                                            endpointError = null
                                        }
                                    },
                                    modifier = Modifier.size(32.dp)
                                ) {
                                    Icon(
                                        imageVector = Icons.Rounded.Edit,
                                        contentDescription = "Edit direct endpoint",
                                        tint = Color(0xFF9AA4B2),
                                        modifier = Modifier.size(16.dp)
                                    )
                                }
                                if (!isActive) {
                                    TextButton(
                                        onClick = { onForgetHost(host.hostId) },
                                        contentPadding = PaddingValues(horizontal = 6.dp, vertical = 0.dp)
                                    ) {
                                        Text("Forget", color = Color(0xFFF87171), fontSize = 11.sp)
                                    }
                                }
                            }

                            if (isEditing) {
                                Spacer(Modifier.height(8.dp))
                                OutlinedTextField(
                                    value = endpointDraft,
                                    onValueChange = {
                                        endpointDraft = it
                                        endpointError = null
                                    },
                                    label = { Text("LAN / WireGuard endpoint (host:port)") },
                                    placeholder = { Text("192.168.50.10:39471") },
                                    singleLine = true,
                                    modifier = Modifier.fillMaxWidth()
                                )
                                endpointError?.let { msg ->
                                    Spacer(Modifier.height(4.dp))
                                    Text(msg, color = Color(0xFFF87171), fontSize = 11.sp)
                                }
                                Spacer(Modifier.height(6.dp))
                                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    Button(
                                        onClick = {
                                            val trimmed = endpointDraft.trim()
                                            if (trimmed.isNotEmpty() &&
                                                PairingUriValidator.validateDirectEndpoint(trimmed).isFailure
                                            ) {
                                                endpointError = "Enter valid host:port or [ipv6]:port (blank clears)"
                                                return@Button
                                            }
                                            onUpdateDirectEndpoint(host.hostId, trimmed)
                                            editingHostId = null
                                            endpointError = null
                                        },
                                        contentPadding = PaddingValues(horizontal = 12.dp, vertical = 4.dp)
                                    ) {
                                        Text("Save", fontSize = 12.sp)
                                    }
                                    TextButton(onClick = {
                                        editingHostId = null
                                        endpointError = null
                                    }) {
                                        Text("Cancel", fontSize = 12.sp)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
