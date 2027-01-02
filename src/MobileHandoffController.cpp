#include "MobileHandoffController.h"
#include "AppConfigMobileParser.h"

#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonBackedSession.h"
#include "DaemonIpcClient.h"
#include "PairedDevicesWriter.h"

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"
#include "ghostty_union_proto/WireFrames.h"

#include <cstring>
#endif

namespace GhosttyUnionHandoff {

MobileHandoffController::MobileHandoffController(QString socketPathOverride,
                                                 QString pairedDevicesPathOverride,
                                                 QString relayEnvPathOverride,
                                                 bool allowLoopbackWs,
                                                 QObject *parent)
    : QObject(parent),
      m_socketPathOverride(std::move(socketPathOverride)),
      m_pairedDevicesPathOverride(std::move(pairedDevicesPathOverride)),
      m_relayEnvPathOverride(std::move(relayEnvPathOverride)),
      m_allowLoopbackWs(allowLoopbackWs) {
#if GHOSTTY_UNION_HAS_HANDOFF
    m_ipc = new DaemonIpcClient(m_socketPathOverride, this);
    m_writer = new PairedDevicesWriter(m_pairedDevicesPathOverride, m_allowLoopbackWs);

    connect(m_ipc, &DaemonIpcClient::connectedChanged, this,
            [this](bool connected) {
                if (!connected) {
                    m_handoffActive = false;
                    return;
                }
                if (m_config) {
                    const QString effUrl = activeRelayUrl();
                    (void)m_ipc->sendConfigUpdate(
                        effUrl,
                        static_cast<uint32_t>(m_config->mobile.idleTimeoutMinutes),
                        m_config->session.daemonEnabled,
                        m_config->mobile.allowRemotePaneManage,
                        m_config->mobile.directListen,
                        m_config->mobile.allowRemoteFileOpen);
                }
            });

    connect(m_ipc, &DaemonIpcClient::paneLeaseStateReceived, this,
            [this](const QString &paneId,
                   uint64_t /*leaseEpoch*/,
                   uint8_t holder,
                   const QString & /*holderDeviceId*/,
                   uint16_t /*cols*/,
                   uint16_t /*rows*/) {
                if (holder == static_cast<uint8_t>(ghostty_union::proto::LeaseHolder::Mobile)) {
                    const bool wasActive = m_handoffActive;
                    m_handoffActive = true;
                    if (!wasActive) {
                        Q_EMIT mobileSessionWoken(paneId);
                    }
                }
            });

    connect(m_ipc, &DaemonIpcClient::workspaceStateReceived, this,
            [this](const ghostty_union::proto::WorkspaceStateFrame &ws) {
                QStringList ids;
                for (const auto &p : ws.panes) {
                    if (p.alive) ids.append(QString::fromStdString(p.pane_id));
                }
                m_cachedDaemonPaneIds = std::move(ids);
            });

    connect(m_ipc, &DaemonIpcClient::errorReceived, this,
            [this](uint16_t /*code*/, const QString &reason) {
                if (m_awaitingStartPairReply || m_pairingActive) {
                    m_awaitingStartPairReply = false;
                    m_pairingActive = false;
                    m_pendingPairDeviceId.clear();
                    clearPendingPairingSecrets();
                    Q_EMIT pairingFailed(reason);
                } else {
                    Q_EMIT daemonError(reason);
                }
            });

    connect(m_ipc, &DaemonIpcClient::pairControlReceived, this,
            [this](const ghostty_union::proto::LocalPairControlFrame &pc) {
                using namespace ghostty_union::proto;
                if (pc.op == PairControlOp::StartPair && m_awaitingStartPairReply) {
                    m_awaitingStartPairReply = false;
                    auto hostPub = base64UrlDecodeNoPad(pc.static_pubkey_b64url, kDhKeyBytes);
                    auto roomSec = base64UrlDecodeNoPad(pc.room_secret_b64url, kRoomSecretBytes);
                    if (!hostPub || !roomSec || m_pendingAdmitKeyBytes.size() != static_cast<qsizetype>(kAdmitKeyBytes)) {
                        if (roomSec) secureZero(roomSec.value().data(), roomSec.value().size());
                        clearPendingPairingSecrets();
                        Q_EMIT pairingFailed(QStringLiteral("Daemon returned incomplete pairing material."));
                        return;
                    }
                    PairingUriPayload payload;
                    payload.relay_url = pc.relay_url;
                    payload.admit_key.resize(kAdmitKeyBytes);
                    std::memcpy(payload.admit_key.data(), m_pendingAdmitKeyBytes.constData(), kAdmitKeyBytes);
                    std::memcpy(payload.host_static_pubkey.data(), hostPub.value().data(), kDhKeyBytes);
                    payload.room_derivation_secret = std::move(roomSec.value());
                    payload.host_name = m_pendingHostName.toStdString();
                    if (m_config && !m_config->mobile.directAdvertise.isEmpty()) {
                        payload.direct_endpoint = m_config->mobile.directAdvertise.toStdString();
                    }

                    auto uriRes = serializePairingUri(payload, {m_allowLoopbackWs});
                    payload.admit_key.clear();
                    payload.room_derivation_secret.clear();
                    clearPendingPairingSecrets();

                    if (!uriRes) {
                        Q_EMIT pairingFailed(QString::fromStdString(uriRes.error().message));
                        return;
                    }
                    QString uri = QString::fromStdString(uriRes.value());
                    secureZero(uriRes.value().data(), uriRes.value().size());
                    m_pendingPairDeviceId = QString::fromStdString(pc.device_id);
                    m_pairingActive = !m_pendingPairDeviceId.isEmpty();
                    const QString relayUrl = QString::fromStdString(pc.relay_url);
                    const QString hostName = localHostDisplayName();
                    Q_EMIT pairingUriReady(uri, relayUrl, hostName,
                                           static_cast<int>(kPairingUriTtlSeconds));
                    secureZero(uri.data(), static_cast<size_t>(uri.size()) * sizeof(QChar));
                    return;
                }
                if (pc.op == PairControlOp::CommitPairedDevice && m_writer) {
                    if (!m_pairingActive || m_pendingPairDeviceId.isEmpty() ||
                        pc.device_id != m_pendingPairDeviceId.toStdString()) {
                        Q_EMIT daemonError(QStringLiteral("Rejected unsolicited pairing commit."));
                        return;
                    }
                    m_pairingActive = false;
                    m_pendingPairDeviceId.clear();
                    PairedDeviceEntry entry;
                    entry.deviceId = QString::fromStdString(pc.device_id);
                    entry.deviceName = QString::fromStdString(pc.device_name);
                    entry.relayUrl = QString::fromStdString(pc.relay_url);
                    entry.staticPubkeyB64url = QString::fromStdString(pc.static_pubkey_b64url);
                    entry.roomSecretB64url = QString::fromStdString(pc.room_secret_b64url);
                    const PairedStoreResult sr = m_writer->commitPairedDevice(entry, m_ipc);
                    entry.wipeSecrets();
                    if (!sr.ok) {
                        Q_EMIT pairingFailed(sr.error);
                        return;
                    }
                    m_handoffActive = true;
                    Q_EMIT pairedDevicesChanged();
                    Q_EMIT pairingCompleted(entry.deviceId, entry.deviceName);
                }
            });
#endif
}

MobileHandoffController::~MobileHandoffController() {
    clearPendingPairingSecrets();
#if GHOSTTY_UNION_HAS_HANDOFF
    delete m_writer;
    m_writer = nullptr;
#endif
}

void MobileHandoffController::clearPendingPairingSecrets() noexcept {
#if GHOSTTY_UNION_HAS_HANDOFF
    if (!m_pendingAdmitKeyBytes.isEmpty()) {
        ghostty_union::proto::secureZero(m_pendingAdmitKeyBytes.data(),
                                         static_cast<size_t>(m_pendingAdmitKeyBytes.size()));
    }
#else
    m_pendingAdmitKeyBytes.fill('\0');
#endif
    m_pendingAdmitKeyBytes.clear();
    m_pendingRelayUrl.clear();
    m_pendingHostName.clear();
}

} // namespace GhosttyUnionHandoff
