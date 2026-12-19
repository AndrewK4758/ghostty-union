#include "StatsBarWidget.h"
#include "Theme.h"
#include "VpnBackend.h"
#include "VpnCardPainter.h"
#include "VpnManager.h"
#include "VpnPopupWidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QImage>
#include <QLayout>
#include <QPainter>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>

namespace {

class MockVpnBackend final : public IVpnBackend {
    Q_OBJECT

public:
    explicit MockVpnBackend(QObject *parent = nullptr) : IVpnBackend(parent) {}

    QList<VpnProfileEntry> nextDiscovery;
    QString nextDiscoveryError;
    QHash<QString, VpnTrafficSample> nextCounters;
    int discoverCount = 0;
    QList<QPair<QString, bool>> toggleCalls;

    void discoverProfilesAsync() override {
        ++discoverCount;
        Q_EMIT profilesDiscovered(nextDiscovery, nextDiscoveryError);
    }

    void setProfileActiveAsync(const QString &id, bool active) override {
        toggleCalls.append({id, active});
    }

    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList &interfaceNames) override {
        QHash<QString, VpnTrafficSample> filtered;
        for (const QString &iface : interfaceNames) {
            const auto it = nextCounters.constFind(iface);
            if (it != nextCounters.cend()) {
                filtered.insert(iface, it.value());
            }
        }
        return filtered;
    }

    void completeToggle(const QString &id, bool success, const QString &error = QString()) {
        Q_EMIT profileOperationFinished(id, success, error);
    }
};

class AsyncProbeBackend final : public VpnBackendBase {
    Q_OBJECT

public:
    explicit AsyncProbeBackend(QObject *parent = nullptr) : VpnBackendBase(parent) {}

    int callbackCount = 0;
    int lastExitCode = 0;
    QString lastErr;

    void runMissingBinary() {
        runCommandAsync(QStringLiteral("ghostty-union-definitely-nonexistent-bin-999"),
                        {},
                        [this](const QString & /*stdOut*/, const QString &stdErr, int exitCode) {
                            ++callbackCount;
                            lastExitCode = exitCode;
                            lastErr = stdErr;
                        },
                        2000);
    }

    void discoverProfilesAsync() override {}
    void setProfileActiveAsync(const QString & /*id*/, bool /*active*/) override {}
    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList & /*interfaceNames*/) override {
        return {};
    }
};

QImage renderCardSnapshot(const QList<VpnCardTunnelRow> &tunnels, int width = 180) {
    QImage img(width, 64, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(GhosttyUnionTheme::kChromeCardBotHex));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    VpnCardPaintParams params;
    params.width = width;
    params.height = 64;
    params.online = !tunnels.isEmpty();
    params.accent = tunnels.isEmpty() ? QColor(GhosttyUnionTheme::kDimTextHex)
                                      : QColor(GhosttyUnionTheme::kGreenHex);
    params.pulsePhase = 0.5;
    params.valueFont = QFont(QStringLiteral("Monospace"));
    params.valueFont.setPointSizeF(9.0);
    params.tagFont = QFont(QStringLiteral("Monospace"));
    params.tagFont.setPointSizeF(7.8);
    params.tagFont.setBold(true);
    params.microFont = QFont(QStringLiteral("Monospace"));
    params.microFont.setPointSizeF(6.7);
    params.tunnels = tunnels;
    VpnCardPainter::paint(p, params);
    return img;
}

VpnProfileEntry makeProfile(const QString &id,
                            const QString &iface,
                            const QString &ipv4,
                            VpnProfileState state) {
    VpnProfileEntry e;
    e.id = id;
    e.displayName = id;
    e.interfaceName = iface;
    e.ipv4 = ipv4;
    e.state = state;
    e.source = QStringLiteral("nmcli");
    return e;
}

} // namespace

class VpnManagerTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testIsValidIdentifier() {
        QVERIFY(VpnManager::isValidIdentifier(QStringLiteral("wg0")));
        QVERIFY(VpnManager::isValidIdentifier(QStringLiteral("home-lan")));
        QVERIFY(VpnManager::isValidIdentifier(QStringLiteral("office:east")));
        QVERIFY(VpnManager::isValidIdentifier(QStringLiteral("us.east_01")));

        QVERIFY(!VpnManager::isValidIdentifier(QString()));
        QVERIFY(!VpnManager::isValidIdentifier(QStringLiteral("-up")));
        QVERIFY(!VpnManager::isValidIdentifier(QStringLiteral("/etc/wg0")));
        QVERIFY(!VpnManager::isValidIdentifier(QStringLiteral("\\wg0")));
        QVERIFY(!VpnManager::isValidIdentifier(QStringLiteral("a..b")));
        QVERIFY(!VpnManager::isValidIdentifier(QString::fromLatin1("invalid\0control", 15)));
        QVERIFY(!VpnManager::isValidIdentifier(QStringLiteral("bad\x7fname")));
        QVERIFY(!VpnManager::isValidIdentifier(QStringLiteral("bad\nname")));
    }

    void testComputeTrafficRates() {
        VpnProfileEntry entry;
        entry.rxBytes = 1000;
        entry.txBytes = 2000;

        VpnManager::computeTrafficRates(entry, VpnTrafficSample{3048, 2000, true}, 2.0);
        QCOMPARE(entry.rxBps, 1024.0);
        QCOMPARE(entry.txBps, 0.0);
        QCOMPARE(entry.rxBytes, quint64{3048});
        QCOMPARE(entry.txBytes, quint64{2000});

        // TX-only movement
        VpnManager::computeTrafficRates(entry, VpnTrafficSample{3048, 6096, true}, 1.0);
        QCOMPARE(entry.rxBps, 0.0);
        QCOMPARE(entry.txBps, 4096.0);

        // Zero interval must be a no-op
        VpnManager::computeTrafficRates(entry, VpnTrafficSample{9999, 9999, true}, 0.0);
        QCOMPARE(entry.rxBps, 0.0);
        QCOMPARE(entry.txBps, 4096.0);

        // Counter reset clamps negative delta to 0.0
        VpnManager::computeTrafficRates(entry, VpnTrafficSample{10, 20, true}, 1.0);
        QCOMPARE(entry.rxBps, 0.0);
        QCOMPARE(entry.txBps, 0.0);
        QCOMPARE(entry.rxBytes, quint64{10});
        QCOMPARE(entry.txBytes, quint64{20});
    }

    void testLinuxParsersAndArgs() {
        const QString nmcliOut = QStringLiteral(
            "office\\:east\\\\1:u1:wireguard:activated:btg\n"
            "home-lan:u2:wireguard::\n"
            "corp-vpn:u3:vpn:activated:tun0\n"
            "eth0:u4:802-3-ethernet:activated:enp0s1\n");
        const QList<VpnProfileEntry> profiles = VpnManager::parseNmcliConnections(nmcliOut);
        QCOMPARE(profiles.size(), 2);
        QCOMPARE(profiles[0].id, QStringLiteral("office:east\\1"));
        QCOMPARE(profiles[0].interfaceName, QStringLiteral("btg"));
        QCOMPARE(profiles[0].state, VpnProfileState::Connected);
        QCOMPARE(profiles[1].id, QStringLiteral("home-lan"));
        QVERIFY(profiles[1].interfaceName.isEmpty());
        QCOMPARE(profiles[1].state, VpnProfileState::Disconnected);

        const QByteArray procNetDev(
            "Inter-|   Receive                                                |  Transmit\n"
            " btg: 4096 0 0 0 0 0 0 0 8192 0 0 0 0 0 0 0\n"
            " home-lan: 100 0 0 0 0 0 0 0 200 0 0 0 0 0 0 0\n"
            " eth0: 9999 0 0 0 0 0 0 0 9999 0 0 0 0 0 0 0\n");
        const auto counters = VpnManager::parseLinuxProcNetDevForInterfaces(
            procNetDev, {QStringLiteral("btg"), QStringLiteral("home-lan")});
        QCOMPARE(counters.size(), 2);
        QVERIFY(counters[QStringLiteral("btg")].valid);
        QCOMPARE(counters[QStringLiteral("btg")].rxBytes, quint64{4096});
        QCOMPARE(counters[QStringLiteral("btg")].txBytes, quint64{8192});
        QCOMPARE(counters[QStringLiteral("home-lan")].rxBytes, quint64{100});

        QCOMPARE(VpnManager::buildLinuxToggleArgs(QStringLiteral("btg"), true),
                 (QStringList{QStringLiteral("connection"), QStringLiteral("up"), QStringLiteral("btg")}));
        QCOMPARE(VpnManager::buildLinuxToggleArgs(QStringLiteral("btg"), false),
                 (QStringList{QStringLiteral("connection"), QStringLiteral("down"), QStringLiteral("btg")}));
    }

    void testMacOsParsersAndArgs() {
        const QString scutilOut = QStringLiteral(
            "* (Connected)      12345678-1234 VPN (com.wireguard.macos) \"Office WG\" [VPN:com.wireguard.macos]\n"
            "* (Disconnected)   ABCDEF01-2345 VPN (WireGuard) \"Home\"\n"
            "* (Connecting)     22222222-3333 VPN (WireGuard) \"Lab\"\n"
            "* (Disconnecting)  44444444-5555 VPN (WireGuard) \"Edge\"\n"
            "* (Connected)      99999999-0000 VPN (com.cisco.anyconnect) \"Corp SSL\"\n");
        const QList<VpnProfileEntry> entries = VpnManager::parseMacScutilNcList(scutilOut);
        QCOMPARE(entries.size(), 4);
        QCOMPARE(entries[0].displayName, QStringLiteral("Office WG"));
        QCOMPARE(entries[0].state, VpnProfileState::Connected);
        QCOMPARE(entries[1].displayName, QStringLiteral("Home"));
        QCOMPARE(entries[1].state, VpnProfileState::Disconnected);
        QCOMPARE(entries[2].state, VpnProfileState::Connecting);
        QCOMPARE(entries[3].state, VpnProfileState::Disconnecting);

        const QStringList confNames = VpnManager::parseConfFilenames({
            QStringLiteral("/opt/homebrew/etc/wireguard/us.east.conf"),
            QStringLiteral("/Users/test/.config/wireguard/us.east.conf"),
            QStringLiteral("C:/Program Files/WireGuard/Data/Configurations/corp.conf.dpapi"),
            QStringLiteral("/tmp/ignore.txt"),
            QStringLiteral("/tmp/-bad.conf"),
        });
        QCOMPARE(confNames, (QStringList{QStringLiteral("us.east"), QStringLiteral("corp")}));

        QCOMPARE(VpnManager::buildMacScutilToggleArgs(QStringLiteral("Office WG"), true),
                 (QStringList{QStringLiteral("--nc"), QStringLiteral("start"), QStringLiteral("Office WG")}));
        QCOMPARE(VpnManager::buildMacScutilToggleArgs(QStringLiteral("Office WG"), false),
                 (QStringList{QStringLiteral("--nc"), QStringLiteral("stop"), QStringLiteral("Office WG")}));
    }

    void testWindowsParsersAndArgs() {
        const QString scOut = QStringLiteral(
            "SERVICE_NAME: WireGuardTunnel$corp\r\n"
            "        TYPE               : 10  WIN32_OWN_PROCESS\r\n"
            "        STATE              : 4  RUNNING\r\n"
            "\r\n"
            "SERVICE_NAME: Spooler\r\n"
            "        STATE              : 4  RUNNING\r\n"
            "\r\n"
            "SERVICE_NAME: WireGuardTunnel$lab-east\r\n"
            "        STATE              : 2  START_PENDING\r\n"
            "\r\n"
            "SERVICE_NAME: WireGuardTunnel$home\r\n"
            "        STATE              : 1  STOPPED\r\n");
        const QList<VpnProfileEntry> entries = VpnManager::parseWindowsScQueryServices(scOut);
        QCOMPARE(entries.size(), 3);
        QCOMPARE(entries[0].id, QStringLiteral("corp"));
        QCOMPARE(entries[0].state, VpnProfileState::Connected);
        QCOMPARE(entries[1].id, QStringLiteral("lab-east"));
        QCOMPARE(entries[1].state, VpnProfileState::Connecting);
        QCOMPARE(entries[2].id, QStringLiteral("home"));
        QCOMPARE(entries[2].state, VpnProfileState::Disconnected);

        QCOMPARE(VpnManager::buildWindowsToggleArgs(QStringLiteral("corp"), true),
                 (QStringList{QStringLiteral("start"), QStringLiteral("WireGuardTunnel$corp")}));
        QCOMPARE(VpnManager::buildWindowsToggleArgs(QStringLiteral("corp"), false),
                 (QStringList{QStringLiteral("stop"), QStringLiteral("WireGuardTunnel$corp")}));
    }

    void testConcurrentTogglesErrorRecoveryAndTrafficSeeding() {
        MockVpnBackend mock;
        VpnManager mgr(&mock);
        QSignalSpy changedSpy(&mgr, &VpnManager::profilesChanged);
        QSignalSpy trafficSpy(&mgr, &VpnManager::trafficUpdated);
        QSignalSpy errSpy(&mgr, &VpnManager::errorOccurred);

        mock.nextDiscovery = {
            makeProfile(QStringLiteral("alpha"), QStringLiteral("wg-a"), QStringLiteral("10.0.0.1"), VpnProfileState::Disconnected),
            makeProfile(QStringLiteral("beta"), QStringLiteral("btg"), QStringLiteral("10.0.0.2"), VpnProfileState::Disconnected),
        };
        mgr.refreshProfiles();
        QCOMPARE(mgr.profiles().size(), 2);
        QCOMPARE(changedSpy.count(), 1);

        // Invalid identifier rejected without calling backend
        mgr.toggleProfile(QStringLiteral("-evil"), true);
        QCOMPARE(mock.toggleCalls.size(), 0);
        QCOMPARE(errSpy.count(), 1);

        // Toggle both concurrently
        mgr.toggleProfile(QStringLiteral("alpha"), true);
        mgr.toggleProfile(QStringLiteral("beta"), true);
        QCOMPARE(mock.toggleCalls.size(), 2);
        QCOMPARE(mgr.profiles()[0].state, VpnProfileState::Connecting);
        QCOMPARE(mgr.profiles()[1].state, VpnProfileState::Connecting);

        // alpha fails, beta must remain Connecting (never wedged)
        mock.completeToggle(QStringLiteral("alpha"), false, QStringLiteral("Permission denied"));
        QCOMPARE(mgr.profiles()[0].state, VpnProfileState::Error);
        QCOMPARE(mgr.profiles()[1].state, VpnProfileState::Connecting);

        // beta succeeds and discovery shows beta active
        mock.nextDiscovery = {
            makeProfile(QStringLiteral("alpha"), QStringLiteral("wg-a"), QString(), VpnProfileState::Disconnected),
            makeProfile(QStringLiteral("beta"), QStringLiteral("btg"), QStringLiteral("10.0.0.2"), VpnProfileState::Connected),
        };
        mock.completeToggle(QStringLiteral("beta"), true);
        QCOMPARE(mgr.activeProfiles().size(), 1);
        QCOMPARE(mgr.activeProfiles().first().id, QStringLiteral("beta"));

        // First traffic sample seeds counters with 0 B/s (no startup spike)
        mock.nextCounters.insert(QStringLiteral("btg"), VpnTrafficSample{50000, 10000, true});
        mgr.sampleTraffic(1.0);
        QCOMPARE(mgr.profiles()[1].rxBps, 0.0);
        QCOMPARE(mgr.profiles()[1].txBps, 0.0);

        // Second sample computes independent RX-only delta
        mock.nextCounters.insert(QStringLiteral("btg"), VpnTrafficSample{54096, 10000, true});
        mgr.sampleTraffic(1.0);
        QCOMPARE(mgr.profiles()[1].rxBps, 4096.0);
        QCOMPARE(mgr.profiles()[1].txBps, 0.0);
        QCOMPARE(trafficSpy.count(), 2);
    }

    void testAsyncMissingBinaryFiresOnce() {
        AsyncProbeBackend probe;
        probe.runMissingBinary();
        QTRY_VERIFY_WITH_TIMEOUT(probe.callbackCount >= 1, 3000);
        QTest::qWait(50);
        QCOMPARE(probe.callbackCount, 1);
        QVERIFY(probe.lastExitCode != 0);
        QVERIFY(!probe.lastErr.isEmpty());
    }

    void testSelectActiveVpnsOrdering() {
        using Cand = StatsBarWidget::VpnInterfaceCandidate;
        const QList<Cand> cands = {
            {QStringLiteral("tun0"), QStringLiteral("tun0"), QStringLiteral("tun"), QStringLiteral("10.8.0.2"), true, true, true, false},
            {QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("wireguard"), QStringLiteral("10.99.0.5"), true, true, true, false},
            {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("wireguard"), QStringLiteral("10.10.0.1"), true, true, true, false},
        };
        const auto ordered = StatsBarWidget::selectActiveVpns(cands, QStringLiteral("btg"));
        QCOMPARE(ordered.size(), 3);
        QCOMPARE(ordered[0].interfaceName, QStringLiteral("btg"));
        QCOMPARE(ordered[1].interfaceName, QStringLiteral("home-lan"));
        QCOMPARE(ordered[2].interfaceName, QStringLiteral("tun0"));

        const auto single = StatsBarWidget::selectActiveVpn(cands, QStringLiteral("btg"));
        QCOMPARE(single.interfaceName, QStringLiteral("btg"));
        QCOMPARE(single.ipv4, QStringLiteral("10.99.0.5"));
    }

    void testPopupStayOpenInPlaceUpdatesAndCardClicks() {
        MockVpnBackend mock;
        VpnManager mgr(&mock);
        mock.nextDiscovery = {
            makeProfile(QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("10.10.0.2"), VpnProfileState::Connected),
            makeProfile(QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("10.20.0.3"), VpnProfileState::Disconnected),
        };

        StatsBarWidget bar(nullptr, false);
        bar.setVpnManagerForTesting(&mgr);
        bar.setPublicIpForTesting(QStringLiteral("203.0.113.42"));
        bar.resize(1100, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));

        const int gpuCount = bar.gpuCardCount();
        const int netIdx = 2 + gpuCount;
        const int vpnIdx = 3 + gpuCount;
        QWidget *netCard = bar.layout()->itemAt(netIdx)->widget();
        QWidget *vpnCard = bar.layout()->itemAt(vpnIdx)->widget();
        QVERIFY(netCard && vpnCard);
        QVERIFY(!netCard->testAttribute(Qt::WA_TransparentForMouseEvents));
        QVERIFY(!vpnCard->testAttribute(Qt::WA_TransparentForMouseEvents));

        // NET card click-to-copy remains intact
        QApplication::clipboard()->setText(QStringLiteral("stale"));
        QTest::mouseClick(netCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("203.0.113.42"));

        // Clicking VPN card opens popup
        QTest::mouseClick(vpnCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        VpnPopupWidget *popup = bar.vpnPopup();
        QVERIFY(popup && popup->isVisible());
        QCOMPARE(popup->rowCount(), 2);

        QCheckBox *cbHome = popup->rowCheckBox(QStringLiteral("home-lan"));
        QCheckBox *cbBtg = popup->rowCheckBox(QStringLiteral("btg"));
        QVERIFY(cbHome && cbBtg);

        // Toggling btg keeps popup open
        cbBtg->click();
        QVERIFY(popup->isVisible());
        QCOMPARE(mock.toggleCalls.size(), 1);
        QCOMPARE(mock.toggleCalls.first().first, QStringLiteral("btg"));

        // 1 Hz traffic updates mutate labels in-place without recreating QCheckBox pointers
        mock.nextCounters.insert(QStringLiteral("home-lan"), VpnTrafficSample{1000, 500, true});
        mgr.sampleTraffic(1.0);
        mock.nextCounters.insert(QStringLiteral("home-lan"), VpnTrafficSample{1000 + 2048, 500 + 512, true});
        mgr.sampleTraffic(1.0);
        QCOMPARE(popup->rowCheckBox(QStringLiteral("home-lan")), cbHome);
        QCOMPARE(popup->rowCheckBox(QStringLiteral("btg")), cbBtg);
        QVERIFY(popup->rowRateText(QStringLiteral("home-lan")).contains(QLatin1String("2.0K/s")));

        // Inline Copy IP button works for active tunnel
        QPushButton *copyBtn = popup->rowCopyButton(QStringLiteral("home-lan"));
        QVERIFY(copyBtn && copyBtn->isVisible());
        QApplication::clipboard()->setText(QStringLiteral("stale"));
        copyBtn->click();
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("10.10.0.2"));

        // Error banner updates cleanly
        mock.completeToggle(QStringLiteral("btg"), false, QStringLiteral("Auth failed"));
        QVERIFY(popup->errorBannerText().contains(QLatin1String("Auth failed")));

        // Escape dismisses popup
        QTest::keyClick(popup, Qt::Key_Escape);
        QVERIFY(!popup->isVisible());
    }

    void testVpnCardPainterAllDensities() {
        const QImage img0 = renderCardSnapshot({});
        const QImage img1Idle = renderCardSnapshot({
            {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("10.10.0.2"), 0.0, 0.0},
        });
        const QImage img1Active = renderCardSnapshot({
            {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("10.10.0.2"), 128000.0, 64000.0},
        });
        const QImage img2 = renderCardSnapshot({
            {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("10.10.0.2"), 80000.0, 0.0},
            {QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("10.20.0.3"), 0.0, 40000.0},
        });
        const QImage img3 = renderCardSnapshot({
            {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("10.10.0.2"), 10000.0, 5000.0},
            {QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("10.20.0.3"), 2000.0, 0.0},
            {QStringLiteral("corp"), QStringLiteral("wg0"), QStringLiteral("10.30.0.4"), 0.0, 3000.0},
        });
        const QImage img4 = renderCardSnapshot({
            {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("10.10.0.2"), 10000.0, 5000.0},
            {QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("10.20.0.3"), 2000.0, 0.0},
            {QStringLiteral("corp"), QStringLiteral("wg0"), QStringLiteral("10.30.0.4"), 0.0, 3000.0},
            {QStringLiteral("lab"), QStringLiteral("wg1"), QStringLiteral("10.40.0.5"), 1024.0, 1024.0},
        });

        QVERIFY(img0 != img1Idle);
        QVERIFY(img1Idle != img1Active);
        QVERIFY(img1Active != img2);
        QVERIFY(img2 != img3);
        QVERIFY(img3 != img4);
        QVERIFY(VpnCardPainter::normalizeTrafficLevel(0.0) == 0.0);
        QVERIFY(VpnCardPainter::normalizeTrafficLevel(1024.0) > 0.0);
        QVERIFY(VpnCardPainter::normalizeTrafficLevel(1024.0 * 1024.0) >
                VpnCardPainter::normalizeTrafficLevel(1024.0));
    }
};

QTEST_MAIN(VpnManagerTest)
#include "vpn_manager_test.moc"
