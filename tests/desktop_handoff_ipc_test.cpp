#include "DaemonBackedSession.h"
#include "DaemonIpcClient.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "PairedDevicesWriter.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"

#include <QDir>
#include <QFile>
#include <QListWidget>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest/QtTest>

#include <cstring>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#include "ghostty_union_proto/WireFrames.h"
#include "ghostty_union_proto/ZlibCodec.h"

#ifndef Q_OS_WIN
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace GhosttyUnionHandoff;
using namespace ghostty_union::proto;

namespace {

bool writePrivate0600(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
#ifndef Q_OS_WIN
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return f.write(bytes) == bytes.size() && f.flush();
}

QString randomB64Key() {
    Key32 k{};
    for (size_t i = 0; i < k.size(); i += 4) {
        const quint32 r = QRandomGenerator::system()->generate();
        std::memcpy(k.data() + i, &r, 4);
    }
    auto enc = base64UrlEncodeNoPad(k);
    return enc ? QString::fromStdString(enc.value()) : QString();
}

} // namespace

class DesktopHandoffIpcTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(ensureCryptoInit().ok());
        QVERIFY(m_iso.activate());
        m_sockPath = resolveDaemonSocketPath();
        m_pdPath = resolvePairedDevicesPath();
        m_relayEnvPath = resolveRelayEnvPath();
    }

    void testPairedDevicesWriter0600SymlinkCorruptAndRelayEnvStrict() {
        PairedDevicesWriter writer(m_pdPath, /*allowLoopbackWs=*/false);
        const QString devA = QStringLiteral("dev-a");
        const QString devB = QStringLiteral("dev-b");
        PairedDeviceEntry a{devA, QStringLiteral("Phone A"), randomB64Key(), randomB64Key(),
                            QStringLiteral("wss://relay.example.com"), QString()};
        PairedDeviceEntry b{devB, QStringLiteral("Phone B"), randomB64Key(), randomB64Key(),
                            QStringLiteral("wss://relay.example.com"), QString()};
        const auto r1 = writer.commitPairedDevice(a);
        QVERIFY(r1.ok);
        QCOMPARE(r1.revision, uint64_t{1});
        const auto r2 = writer.commitPairedDevice(b);
        QVERIFY(r2.ok);
        QCOMPARE(r2.revision, uint64_t{2});
        QVERIFY(r2.supersededDeviceIds.isEmpty());

        // Re-pairing with matching case-insensitive deviceName supersedes old entry cleanly.
        const QString sharedKey = randomB64Key();
        PairedDeviceEntry aRe{QStringLiteral("dev-a-new"), QStringLiteral("  phone a  "),
                              sharedKey, randomB64Key(), QStringLiteral("wss://relay.example.com"), QString()};
        const auto r3 = writer.commitPairedDevice(aRe);
        QVERIFY(r3.ok);
        QCOMPARE(r3.supersededDeviceIds, QStringList{devA});
        QCOMPARE(writer.listDevicesPublic().size(), 2);

        // Re-pairing with matching static_pubkey_b64url supersedes old entry even if name changed.
        PairedDeviceEntry aKey{QStringLiteral("dev-a-key"), QStringLiteral("Phone Renamed"),
                               sharedKey, randomB64Key(), QStringLiteral("wss://relay.example.com"), QString()};
        const auto r4 = writer.commitPairedDevice(aKey);
        QVERIFY(r4.ok);
        QCOMPARE(r4.supersededDeviceIds, QStringList{QStringLiteral("dev-a-new")});
        QCOMPARE(writer.listDevicesPublic().size(), 2);

#ifndef Q_OS_WIN
        struct stat st {};
        QCOMPARE(::stat(QFile::encodeName(m_pdPath).constData(), &st), 0);
        QCOMPARE(static_cast<unsigned int>(st.st_mode & 0777), 0600u);
#endif
        QCOMPARE(writer.listDevicesPublic().size(), 2);

        // Missing relay.env fails closed.
        const auto missingEnv = loadRelayEnvStrict(m_relayEnvPath, false);
        QVERIFY(!missingEnv.ok);
        QVERIFY(missingEnv.missing);

        // 0644 relay.env fails closed.
        const QString validHexKey = QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        QVERIFY(writePrivate0600(m_relayEnvPath,
                                 QStringLiteral("RELAY_URL=wss://relay.example.com\nRELAY_ADMISSION_KEY=%1\n")
                                     .arg(validHexKey).toUtf8()));
#ifndef Q_OS_WIN
        ::chmod(QFile::encodeName(m_relayEnvPath).constData(), 0644);
        QVERIFY(!loadRelayEnvStrict(m_relayEnvPath, false).ok);
        ::chmod(QFile::encodeName(m_relayEnvPath).constData(), 0600);
#endif
        const auto okEnv = loadRelayEnvStrict(m_relayEnvPath, false);
        QVERIFY(okEnv.ok);
        QVERIFY(okEnv.secret.isValid());
        QCOMPARE(okEnv.secret.relayUrl, QStringLiteral("wss://relay.example.com"));

        // Corrupt paired-devices.json backs up once and refuses silent overwrite.
        const QString corruptPath = QDir(m_iso.rootPath()).filePath(QStringLiteral("corrupt-pd.json"));
        QVERIFY(writePrivate0600(corruptPath, QByteArrayLiteral("{not json")));
        PairedDevicesWriter corruptWriter(corruptPath, false);
        QVERIFY(!corruptWriter.commitPairedDevice(a).ok);
        QVERIFY(QFileInfo::exists(corruptPath + QStringLiteral(".corrupt")));
        QFile orig(corruptPath);
        QVERIFY(orig.open(QIODevice::ReadOnly));
        QCOMPARE(orig.readAll(), QByteArrayLiteral("{not json"));

        // Symlink paired-devices.json fails closed.
#ifndef Q_OS_WIN
        const QString linkPath = QDir(m_iso.rootPath()).filePath(QStringLiteral("link-pd.json"));
        QCOMPARE(::symlink(QFile::encodeName(m_pdPath).constData(), QFile::encodeName(linkPath).constData()), 0);
        PairedDevicesWriter linkWriter(linkPath, false);
        QVERIFY(!linkWriter.commitPairedDevice(a).ok);
        const QString linkEnv = QDir(m_iso.rootPath()).filePath(QStringLiteral("link-relay.env"));
        QCOMPARE(::symlink(QFile::encodeName(m_relayEnvPath).constData(), QFile::encodeName(linkEnv).constData()), 0);
        QVERIFY(!loadRelayEnvStrict(linkEnv, false).ok);
#endif
    }

    void testLiveDaemonRoundTripSnapshotAndRevokeDevice() {
        QVERIFY(QFileInfo::exists(QStringLiteral(GHOSTTY_UNIOND_BINARY)));
        QProcess daemon;
        daemon.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
        daemon.start(QStringLiteral(GHOSTTY_UNIOND_BINARY), {});
        QVERIFY(daemon.waitForStarted(3000));

        auto cleanup = qScopeGuard([&]() {
            daemon.terminate();
            if (!daemon.waitForFinished(2000)) {
                daemon.kill();
                daemon.waitForFinished(1000);
            }
        });

        DaemonIpcClient ipc(m_sockPath);
        QTRY_VERIFY_WITH_TIMEOUT(ipc.connectToDaemon(/*autoSpawn=*/false, 500), 3000);

        // Spawn a live /bin/sh pane via DaemonBackedSession.
        // Also test DaemonIpcClient::sendPairControl RevokeDevice against live daemon.
        const QString paneId = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
        DaemonBackedSession session(&ipc, paneId);
        ShellLaunchPlan plan;
        plan.program = QStringLiteral("/bin/sh");
        plan.cwd = m_iso.rootPath();
        const QString histPath = QDir(m_iso.historyPath()).filePath(paneId + QStringLiteral(".history"));
        QByteArray receivedOutput;
        connect(&session, &TerminalBackend::outputReceived, this, [&](const QByteArray &b) {
            receivedOutput.append(b);
        });
        QSignalSpy leaseSpy(&session, &TerminalBackend::leaseStateChanged);
        QSignalSpy snapSpy(&session, &TerminalBackend::snapshotReceived);
        QVERIFY(session.start(plan, paneId, histPath, 80, 24));
        QTRY_VERIFY_WITH_TIMEOUT(leaseSpy.count() >= 1, 2000);

        const QByteArray cmd = QByteArrayLiteral("echo DESKTOP_IPC_ROUNDTRIP_OK\n");
        session.writeBytes(reinterpret_cast<const uint8_t *>(cmd.constData()), static_cast<size_t>(cmd.size()));
        QTRY_VERIFY_WITH_TIMEOUT(receivedOutput.contains("DESKTOP_IPC_ROUNDTRIP_OK"), 3000);

        // Attach via fresh DaemonBackedSession and verify delta replay of live pane output.
        DaemonBackedSession observer(&ipc, paneId);
        QByteArray obsOutput;
        connect(&observer, &TerminalBackend::outputReceived, this, [&](const QByteArray &b) {
            obsOutput.append(b);
        });
        QVERIFY(observer.attachExisting(paneId, false));
        QTRY_VERIFY_WITH_TIMEOUT(obsOutput.contains("DESKTOP_IPC_ROUNDTRIP_OK"), 3000);

        // Verify paired-devices commit + MobilePairDialog Revoke Device dispatches RevokeDevice IPC.
        MobileHandoffController ctrl(m_sockPath, m_pdPath, m_relayEnvPath, false);
        QVERIFY(ctrl.ipcClient()->connectToDaemon(false, 2000));
        PairedDevicesWriter writer(m_pdPath, false);
        const QString revId = QStringLiteral("revoke-me");
        PairedDeviceEntry revEntry{revId, QStringLiteral("Pixel Test"), randomB64Key(), randomB64Key(),
                                   QStringLiteral("wss://relay.example.com"), QString()};
        QVERIFY(writer.commitPairedDevice(revEntry, ctrl.ipcClient()).ok);

        MobilePairDialog dlg(&ctrl);
        dlg.open();
        QVERIFY(dlg.pairedDevicesList()->count() >= 1);
        for (int i = 0; i < dlg.pairedDevicesList()->count(); ++i) {
            if (dlg.pairedDevicesList()->item(i)->data(Qt::UserRole).toString() == revId) {
                dlg.pairedDevicesList()->setCurrentRow(i);
                break;
            }
        }
        // Ensure Desktop revoking an active paired device closes daemon state cleanly.
        dlg.revokeButton()->click();
        QStringList remainingIds;
        for (const auto &d : writer.listDevicesPublic()) remainingIds.append(d.deviceId);
        QVERIFY(!remainingIds.contains(revId));
        dlg.dismiss();
        QTest::qWait(50);
        QVERIFY(daemon.state() == QProcess::Running);

        // Detach preserves pane; restart calling start(same pane_id) reattaches live output cleanly.
        session.stop(true);
        DaemonBackedSession reattached(&ipc, paneId);
        QByteArray reOut;
        connect(&reattached, &TerminalBackend::outputReceived, this, [&](const QByteArray &b) {
            reOut.append(b);
        });
        QVERIFY(reattached.start(plan, paneId, histPath, 80, 24));
        QTRY_VERIFY_WITH_TIMEOUT(reOut.contains("DESKTOP_IPC_ROUNDTRIP_OK"), 3000);
        reattached.stop(true);

        // Verify duplicate/stale delta seq is ignored idempotently.
        QByteArray dedupOut;
        DaemonBackedSession dedup(&ipc, QStringLiteral("33333333-3333-4333-8333-333333333333"));
        connect(&dedup, &TerminalBackend::outputReceived, this, [&](const QByteArray &b) { dedupOut.append(b); });
        Q_EMIT ipc.paneDeltaReceived(QStringLiteral("33333333-3333-4333-8333-333333333333"), 5, QByteArrayLiteral("ONCE"));
        Q_EMIT ipc.paneDeltaReceived(QStringLiteral("33333333-3333-4333-8333-333333333333"), 5, QByteArrayLiteral("ONCE"));
        Q_EMIT ipc.paneDeltaReceived(QStringLiteral("33333333-3333-4333-8333-333333333333"), 4, QByteArrayLiteral("STALE"));
        QCOMPARE(dedupOut, QByteArrayLiteral("ONCE"));

        // Verify resolveDefaultConfigDir() matches daemon's $XDG_CONFIG_HOME/ghostty-union (no doubled segment).
        const QString prevOrg = QCoreApplication::organizationName();
        const QString prevApp = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName(QStringLiteral("ghostty-union"));
        QCoreApplication::setApplicationName(QStringLiteral("ghostty-union"));
        const QString expectedCfg = QDir::cleanPath(qEnvironmentVariable("XDG_CONFIG_HOME") + QStringLiteral("/ghostty-union"));
        QCOMPARE(QDir::cleanPath(resolveDefaultConfigDir()), expectedCfg);
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);

        QVERIFY(ipc.sendTerminatePane(paneId, 15));
        Q_UNUSED(snapSpy);
    }

    void testSnapshotInflaterRoundTripAndRevokeIpcFrameAndBadDigest() {
        const QString fakeSock = QDir(QFileInfo(m_sockPath).absolutePath()).filePath(QStringLiteral("mock.sock"));
        QLocalServer::removeServer(fakeSock);
        QLocalServer server;
        QVERIFY(server.listen(fakeSock));

        QLocalSocket *serverConn = nullptr;
        QByteArray serverRx;
        connect(&server, &QLocalServer::newConnection, this, [&]() {
            serverConn = server.nextPendingConnection();
            connect(serverConn, &QLocalSocket::readyRead, this, [&]() {
                serverRx.append(serverConn->readAll());
            });
        });

        DaemonIpcClient ipc(fakeSock);
        QVERIFY(ipc.connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);

        auto writeFrame = [&](const FrameVariant &f) {
            auto enc = encodeFrame(f);
            QVERIFY(enc.ok());
            serverConn->write(reinterpret_cast<const char *>(enc.value().data()),
                              static_cast<qint64>(enc.value().size()));
            serverConn->flush();
        };

        const QString pid = QStringLiteral("22222222-2222-4222-8222-222222222222");
        QSignalSpy snapSpy(&ipc, &DaemonIpcClient::paneSnapshotReady);

        // 1. Valid compressed FormatterVt snapshot round-trip.
        const QByteArray payload = QByteArrayLiteral("\x1b[cHELLO_SNAP");
        StreamingSnapshotDeflater def;
        QVERIFY(def.begin(CompressionCodec::Zlib).ok());
        auto part = def.update(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t *>(payload.constData()), static_cast<size_t>(payload.size())));
        QVERIFY(part.ok());
        Sha256Digest digest{};
        uint64_t rawSize = 0;
        auto tail = def.finish(digest, rawSize);
        QVERIFY(tail.ok());
        writeFrame(PaneSnapshotBeginFrame{pid.toStdString(), 7, SnapshotFormat::FormatterVt, CompressionCodec::Zlib, GHOSTTY_VT_VERSION});
        if (!part.value().empty()) writeFrame(PaneSnapshotChunkFrame{pid.toStdString(), 7, 0, part.value()});
        if (!tail.value().empty()) writeFrame(PaneSnapshotChunkFrame{pid.toStdString(), 7, 1, tail.value()});
        writeFrame(PaneSnapshotEndFrame{pid.toStdString(), 7, digest, rawSize});
        QTRY_COMPARE_WITH_TIMEOUT(snapSpy.count(), 1, 2000);
        QCOMPARE(snapSpy.first().at(3).toByteArray(), payload);

        // 2. Bad SHA-256 digest fails closed without emitting paneSnapshotReady.
        Sha256Digest badDigest = digest;
        badDigest[0] ^= 0xFF;
        writeFrame(PaneSnapshotBeginFrame{pid.toStdString(), 8, SnapshotFormat::FormatterVt, CompressionCodec::Zlib, GHOSTTY_VT_VERSION});
        if (!part.value().empty()) writeFrame(PaneSnapshotChunkFrame{pid.toStdString(), 8, 0, part.value()});
        if (!tail.value().empty()) writeFrame(PaneSnapshotChunkFrame{pid.toStdString(), 8, 1, tail.value()});
        writeFrame(PaneSnapshotEndFrame{pid.toStdString(), 8, badDigest, rawSize});
        QTest::qWait(50);
        QCOMPARE(snapSpy.count(), 1);

        // 3. Revoking a paired device MUST transmit PairControlOp::RevokeDevice (0x83, op=3).
        PairedDevicesWriter writer(QDir(m_iso.rootPath()).filePath(QStringLiteral("revoke-ipc.json")), false);
        PairedDeviceEntry e{QStringLiteral("phone-x"), QStringLiteral("Phone X"), randomB64Key(), randomB64Key(),
                            QStringLiteral("wss://relay.example.com"), QString()};
        QVERIFY(writer.commitPairedDevice(e, &ipc).ok);
        QTRY_VERIFY_WITH_TIMEOUT(serverRx.size() >= 6, 2000);
        serverRx.clear();
        QVERIFY(writer.revokeDevice(QStringLiteral("phone-x"), &ipc).ok);
        QTRY_VERIFY_WITH_TIMEOUT(serverRx.size() >= 6, 2000);
        const auto decoded = decodeFrame(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t *>(serverRx.constData()), static_cast<size_t>(serverRx.size())));
        QVERIFY(decoded.ok());
        const auto *pc = std::get_if<LocalPairControlFrame>(&decoded.value());
        QVERIFY(pc != nullptr);
        QCOMPARE(pc->op, PairControlOp::RevokeDevice);
        QCOMPARE(QString::fromStdString(pc->device_id), QStringLiteral("phone-x"));

        // 4. Unconnected controller revokeDevice() auto-connects (no spawn) and sends RevokeDevice.
        const QString pd2 = QDir(m_iso.rootPath()).filePath(QStringLiteral("unconn-dir/paired-devices.json"));
        QDir().mkpath(QFileInfo(pd2).absolutePath());
#ifndef Q_OS_WIN
        ::chmod(QFile::encodeName(QFileInfo(pd2).absolutePath()).constData(), 0755);
#endif
        PairedDevicesWriter writer2(pd2, false);
        PairedDeviceEntry e2{QStringLiteral("phone-y"), QStringLiteral("Phone Y"), randomB64Key(), randomB64Key(),
                             QStringLiteral("wss://relay.example.com"), QString()};
        QVERIFY(writer2.commitPairedDevice(e2, nullptr).ok);
#ifndef Q_OS_WIN
        struct stat dst {};
        QCOMPARE(::stat(QFile::encodeName(QFileInfo(pd2).absolutePath()).constData(), &dst), 0);
        QCOMPARE(static_cast<unsigned int>(dst.st_mode & 0777), 0700u);
#endif
        serverRx.clear();
        MobileHandoffController unconnCtrl(fakeSock, pd2, m_relayEnvPath, false);
        QVERIFY(!unconnCtrl.ipcClient()->isConnected());
        QVERIFY(unconnCtrl.revokeDevice(QStringLiteral("phone-y")));
        QTRY_VERIFY_WITH_TIMEOUT(serverRx.size() >= 6, 2000);
        const auto dec2 = decodeFrame(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t *>(serverRx.constData()), static_cast<size_t>(serverRx.size())));
        QVERIFY(dec2.ok());
        const auto *pc2 = std::get_if<LocalPairControlFrame>(&dec2.value());
        QVERIFY(pc2 != nullptr);
        QCOMPARE(pc2->op, PairControlOp::RevokeDevice);
        QCOMPARE(QString::fromStdString(pc2->device_id), QStringLiteral("phone-y"));

        // 5. Unsolicited CommitPairedDevice rejected; hidden dialog rejects pairingUriReady.
        const QString pd3 = QDir(m_iso.rootPath()).filePath(QStringLiteral("unsolicited.json"));
        MobileHandoffController guardCtrl(fakeSock, pd3, m_relayEnvPath, false);
        QVERIFY(guardCtrl.ipcClient()->connectToDaemon(false, 2000));
        QTRY_VERIFY_WITH_TIMEOUT(serverConn != nullptr, 2000);
        writeFrame(LocalPairControlFrame{PairControlOp::CommitPairedDevice, "evil-id", "Evil",
                                         "wss://relay.example.com", randomB64Key().toStdString(),
                                         randomB64Key().toStdString()});
        QTest::qWait(50);
        QCOMPARE(PairedDevicesWriter(pd3, false).listDevicesPublic().size(), 0);
        MobilePairDialog hiddenDlg(&guardCtrl);
        hiddenDlg.setPairingUriForDisplay(QStringLiteral("ghostty-union://pair/v1?x=1"),
                                          QStringLiteral("wss://relay.example.com"),
                                          QStringLiteral("host"), 300);
        QVERIFY(!hiddenDlg.hasActiveQr());

        QLocalServer::removeServer(fakeSock);
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
    QString m_sockPath;
    QString m_pdPath;
    QString m_relayEnvPath;
};

QTEST_MAIN(DesktopHandoffIpcTest)
#include "desktop_handoff_ipc_test.moc"
