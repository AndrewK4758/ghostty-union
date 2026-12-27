package com.ghosttyunion.android.ui

import android.Manifest
import android.content.pm.PackageManager
import android.graphics.ImageFormat
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.Preview
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.view.PreviewView
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.model.PairedHostProfile
import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.MultiFormatReader
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.common.HybridBinarizer
import java.util.concurrent.Executors

@Composable
fun PairingScreen(
    savedHosts: List<PairedHostProfile>,
    errorMessage: String?,
    onPairUri: (String) -> Unit,
    onConnectHost: (PairedHostProfile) -> Unit,
    onForgetHost: (String) -> Unit,
    onOpenSettings: () -> Unit = {}
) {
    val context = LocalContext.current
    var manualUri by remember { mutableStateOf("") }
    var validationError by remember { mutableStateOf<String?>(null) }
    var scannerActive by remember { mutableStateOf(false) }
    var hasCameraPerm by remember {
        mutableStateOf(
            ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) ==
                PackageManager.PERMISSION_GRANTED
        )
    }

    val permLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        hasCameraPerm = granted
        if (granted) scannerActive = true
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Color(0xFF111318))
            .safeDrawingPadding()
            .padding(16.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text(
                text = "Ghostty Union Mobile",
                color = Color.White,
                fontSize = 22.sp,
                fontWeight = FontWeight.Bold
            )
            IconButton(onClick = onOpenSettings) {
                Icon(
                    imageVector = Icons.Rounded.Settings,
                    contentDescription = "Settings",
                    tint = Color(0xFF9AA4B2)
                )
            }
        }
        Spacer(Modifier.height(4.dp))
        Text(
            text = "Scan desktop QR or paste a ghostty-union://pair/v1 URI",
            color = Color(0xFF9AA4B2),
            fontSize = 13.sp
        )
        Spacer(Modifier.height(14.dp))

        if (scannerActive && hasCameraPerm) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(220.dp)
                    .clip(RoundedCornerShape(12.dp))
            ) {
                QrCameraPreview(
                    onQrDetected = { raw ->
                        scannerActive = false
                        val check = PairingUriValidator.parsePairingUri(raw)
                        if (check.isSuccess) {
                            check.getOrNull()?.wipeSecrets()
                            validationError = null
                            onPairUri(raw)
                        } else {
                            validationError = "Invalid QR pairing URI"
                        }
                    }
                )
            }
            Spacer(Modifier.height(8.dp))
            OutlinedButton(
                onClick = { scannerActive = false },
                modifier = Modifier.fillMaxWidth()
            ) {
                Text("Close Camera")
            }
        } else {
            Button(
                onClick = {
                    if (hasCameraPerm) scannerActive = true
                    else permLauncher.launch(Manifest.permission.CAMERA)
                },
                modifier = Modifier.fillMaxWidth()
            ) {
                Text("Scan Desktop QR Code")
            }
        }

        Spacer(Modifier.height(12.dp))
        OutlinedTextField(
            value = manualUri,
            onValueChange = {
                manualUri = it
                validationError = null
            },
            label = { Text("Manual pairing URI") },
            placeholder = { Text("ghostty-union://pair/v1?relay=wss://...") },
            singleLine = true,
            modifier = Modifier.fillMaxWidth()
        )
        Spacer(Modifier.height(8.dp))
        Button(
            onClick = {
                val res = PairingUriValidator.parsePairingUri(manualUri)
                if (res.isSuccess) {
                    res.getOrNull()?.wipeSecrets()
                    validationError = null
                    val submitted = manualUri
                    manualUri = ""
                    onPairUri(submitted)
                } else {
                    validationError = res.exceptionOrNull()?.message ?: "Invalid pairing URI"
                }
            },
            modifier = Modifier.fillMaxWidth()
        ) {
            Text("Pair via URI")
        }

        val banner = validationError ?: errorMessage
        if (!banner.isNullOrBlank()) {
            Spacer(Modifier.height(8.dp))
            Text(text = banner, color = Color(0xFFF87171), fontSize = 12.sp)
        }

        Spacer(Modifier.height(18.dp))
        Text(
            text = "Paired Desktops (${savedHosts.size})",
            color = Color(0xFFE6E9EF),
            fontSize = 15.sp,
            fontWeight = FontWeight.SemiBold
        )
        Spacer(Modifier.height(8.dp))

        LazyColumn(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            items(savedHosts, key = { it.hostId }) { host ->
                Card(
                    colors = CardDefaults.cardColors(containerColor = Color(0xFF1A1E27)),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(12.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(host.hostName, color = Color.White, fontWeight = FontWeight.SemiBold)
                            Text(host.relayUrl, color = Color(0xFF9AA4B2), fontSize = 12.sp)
                        }
                        Row {
                            Button(onClick = { onConnectHost(host) }) { Text("Connect") }
                            TextButton(onClick = { onForgetHost(host.hostId) }) {
                                Text("Forget", color = Color(0xFFF87171))
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun QrCameraPreview(onQrDetected: (String) -> Unit) {
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    val executor = remember { Executors.newSingleThreadExecutor() }
    val reader = remember {
        MultiFormatReader().apply {
            setHints(mapOf(DecodeHintType.POSSIBLE_FORMATS to listOf(BarcodeFormat.QR_CODE)))
        }
    }
    var emitted by remember { mutableStateOf(false) }

    DisposableEffect(Unit) {
        onDispose { executor.shutdown() }
    }

    AndroidView(
        modifier = Modifier.fillMaxSize(),
        factory = { ctx ->
            val previewView = PreviewView(ctx)
            val future = ProcessCameraProvider.getInstance(ctx)
            future.addListener({
                val provider = future.get()
                val preview = Preview.Builder().build().also {
                    it.surfaceProvider = previewView.surfaceProvider
                }
                val analysis = ImageAnalysis.Builder()
                    .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
                    .build()
                analysis.setAnalyzer(executor) { image ->
                    try {
                        if (!emitted && image.format == ImageFormat.YUV_420_888) {
                            val plane = image.planes[0]
                            val buf = plane.buffer
                            val bytes = ByteArray(buf.remaining()).also { buf.get(it) }
                            val src = PlanarYUVLuminanceSource(
                                bytes, image.width, image.height, 0, 0, image.width, image.height, false
                            )
                            val decoded = reader.decodeWithState(BinaryBitmap(HybridBinarizer(src)))
                            if (decoded.text.startsWith(PairingUriValidator.PAIRING_URI_PREFIX)) {
                                emitted = true
                                previewView.post { onQrDetected(decoded.text) }
                            }
                        }
                    } catch (_: Exception) {
                        // No QR code in frame.
                    } finally {
                        reader.reset()
                        image.close()
                    }
                }
                try {
                    provider.unbindAll()
                    provider.bindToLifecycle(
                        lifecycleOwner,
                        CameraSelector.DEFAULT_BACK_CAMERA,
                        preview,
                        analysis
                    )
                } catch (_: Exception) {
                }
            }, ContextCompat.getMainExecutor(ctx))
            previewView
        }
    )
}
