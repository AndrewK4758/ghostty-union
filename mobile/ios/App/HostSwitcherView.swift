import SwiftUI
import GhosttyUnionCore
#if canImport(UIKit)
import UIKit
#endif
#if canImport(AVFoundation)
import AVFoundation
#endif

struct HostSwitcherView: View {
    @ObservedObject var viewModel: SessionViewModel
    let isSheet: Bool
    @Environment(\.dismiss) private var dismiss

    @State private var manualUri = ""
    @State private var editingHostId: String?
    @State private var directInput = ""
    @State private var showScanner = false

    var body: some View {
        NavigationStack {
            List {
                if let err = viewModel.pairingError ?? viewModel.snapshot.lastError {
                    Section {
                        Text(err)
                            .foregroundStyle(.red)
                            .font(.footnote)
                    }
                }

                Section("Paired Hosts") {
                    if viewModel.savedHosts.isEmpty {
                        Text("No paired hosts yet. Scan a QR code or paste a ghostty-union://pair URI below.")
                            .foregroundStyle(.secondary)
                            .font(.subheadline)
                    } else {
                        ForEach(viewModel.savedHosts) { host in
                            VStack(alignment: .leading, spacing: 6) {
                                HStack {
                                    VStack(alignment: .leading, spacing: 2) {
                                        Text(host.hostName)
                                            .font(.headline)
                                            .foregroundStyle(.white)
                                        Text(host.directEndpoint.isEmpty ? "Relay only" : "Direct: \(host.directEndpoint)")
                                            .font(.caption)
                                            .foregroundStyle(.secondary)
                                    }
                                    Spacer()
                                    if host.hostId == viewModel.snapshot.activeHostId {
                                        Text(viewModel.snapshot.activeTransportMode == .direct ? "Direct" : "Relay")
                                            .font(.caption2.weight(.semibold))
                                            .padding(.horizontal, 8)
                                            .padding(.vertical, 3)
                                            .background(Color.solarAccent.opacity(0.2))
                                            .foregroundStyle(Color.solarAccent)
                                            .clipShape(Capsule())
                                    }
                                }
                                HStack(spacing: 12) {
                                    Button("Connect") {
                                        viewModel.connect(host: host)
                                        if isSheet { dismiss() }
                                    }
                                    .buttonStyle(.borderedProminent)
                                    .tint(.solarAccent)
                                    .foregroundStyle(.black)
                                    .controlSize(.small)

                                    Button("Direct Endpoint") {
                                        editingHostId = host.hostId
                                        directInput = host.directEndpoint
                                    }
                                    .controlSize(.small)

                                    Spacer()

                                    Button("Remove", role: .destructive) {
                                        viewModel.forgetHost(host.hostId)
                                    }
                                    .controlSize(.small)
                                }
                            }
                            .padding(.vertical, 4)
                        }
                    }
                }

                Section("Pair New Host") {
                    Button {
                        showScanner = true
                    } label: {
                        Label("Scan Pairing QR Code", systemImage: "qrcode.viewfinder")
                    }
                    TextField("ghostty-union://pair?v=1&...", text: $manualUri)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .font(.system(.caption, design: .monospaced))
                    Button("Pair via URI") {
                        viewModel.pair(uri: manualUri)
                        manualUri = ""
                        if isSheet { dismiss() }
                    }
                    .disabled(manualUri.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                }

                if isSheet {
                    Section {
                        Button("Disconnect", role: .destructive) {
                            viewModel.disconnect()
                            dismiss()
                        }
                    }
                }
            }
            .navigationTitle("Ghostty Union")
            .scrollContentBackground(.hidden)
            .background(Color.bgDeep)
            .toolbar {
                if isSheet {
                    ToolbarItem(placement: .topBarTrailing) {
                        Button("Done") { dismiss() }
                    }
                }
            }
            .alert("Direct LAN / WireGuard Endpoint", isPresented: Binding(
                get: { editingHostId != nil },
                set: { if !$0 { editingHostId = nil } }
            )) {
                TextField("host:port (blank disables)", text: $directInput)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                Button("Save") {
                    if let id = editingHostId {
                        viewModel.updateDirectEndpoint(hostId: id, endpoint: directInput)
                    }
                    editingHostId = nil
                }
                Button("Cancel", role: .cancel) { editingHostId = nil }
            } message: {
                Text("Encrypted Noise_IK TCP fast-path. Automatically falls back to the blind wss:// relay when unreachable.")
            }
            .sheet(isPresented: $showScanner) {
                QrScannerSheet { scanned in
                    showScanner = false
                    viewModel.pair(uri: scanned)
                    if isSheet { dismiss() }
                }
            }
        }
    }
}

private struct QrScannerSheet: View {
    let onCode: (String) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            VStack(spacing: 16) {
                #if canImport(AVFoundation) && !targetEnvironment(simulator)
                Text("Point the camera at the desktop pairing QR code.")
                    .foregroundStyle(.secondary)
                CameraQrView(onCode: onCode)
                #else
                Image(systemName: "qrcode.viewfinder")
                    .font(.system(size: 48))
                    .foregroundStyle(Color.solarAccent)
                Text("Camera QR scanning is active on physical iOS devices. Use manual URI pairing in the simulator.")
                    .multilineTextAlignment(.center)
                    .foregroundStyle(.secondary)
                    .padding()
                #endif
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color.bgDeep)
            .navigationTitle("Scan QR")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Close") { dismiss() }
                }
            }
        }
    }
}

#if canImport(AVFoundation) && !targetEnvironment(simulator)
private struct CameraQrView: UIViewControllerRepresentable {
    let onCode: (String) -> Void

    func makeUIViewController(context: Context) -> ScannerViewController {
        let vc = ScannerViewController()
        vc.onCode = onCode
        return vc
    }

    func updateUIViewController(_ uiViewController: ScannerViewController, context: Context) {}

    final class ScannerViewController: UIViewController, AVCaptureMetadataOutputObjectsDelegate {
        var onCode: ((String) -> Void)?
        private let captureSession = AVCaptureSession()
        private var previewLayer: AVCaptureVideoPreviewLayer?
        private var delivered = false

        override func viewDidLoad() {
            super.viewDidLoad()
            guard let device = AVCaptureDevice.default(for: .video),
                  let input = try? AVCaptureDeviceInput(device: device),
                  captureSession.canAddInput(input) else { return }
            captureSession.addInput(input)
            let output = AVCaptureMetadataOutput()
            guard captureSession.canAddOutput(output) else { return }
            captureSession.addOutput(output)
            output.setMetadataObjectsDelegate(self, queue: .main)
            output.metadataObjectTypes = [.qr]
            let preview = AVCaptureVideoPreviewLayer(session: captureSession)
            preview.frame = view.layer.bounds
            preview.videoGravity = .resizeAspectFill
            view.layer.addSublayer(preview)
            previewLayer = preview
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                self?.captureSession.startRunning()
            }
        }

        override func viewDidLayoutSubviews() {
            super.viewDidLayoutSubviews()
            previewLayer?.frame = view.bounds
        }

        override func viewWillDisappear(_ animated: Bool) {
            super.viewWillDisappear(animated)
            captureSession.stopRunning()
        }

        func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput metadataObjects: [AVMetadataObject], from connection: AVCaptureConnection) {
            guard !delivered,
                  let obj = metadataObjects.first as? AVMetadataMachineReadableCodeObject,
                  let str = obj.stringValue else { return }
            delivered = true
            captureSession.stopRunning()
            onCode?(str)
        }
    }
}
#endif
