#include "MainWindow.h"
#include "SmokeTestCommon.h"
#include "StatsBarWidget.h"
#include "VpnPopupWidget.h"

#include <QAbstractButton>
#include <QApplication> // IWYU pragma: keep
#include <QClipboard>
#include <QDir> // IWYU pragma: keep
#include <QFile>
#include <QHash>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir> // IWYU pragma: keep
#include <QTest>
#include <QToolButton>
#include <algorithm>
#include <cmath>
#include <memory>

#if GHOSTTY_UNION_USE_KSYSGUARD
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <systemstats/DBusInterface.h>
#include <systemstats/SensorInfo.h>
#endif

namespace {

std::unique_ptr<GhosttyUnionTest::ShellTestIsolation> g_shellIsolation;

#if GHOSTTY_UNION_USE_KSYSGUARD
class FakeKSystemStatsDaemon;

class FakeKSystemStatsAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.ksystemstats1")

public:
    explicit FakeKSystemStatsAdaptor(FakeKSystemStatsDaemon *parent);

public Q_SLOTS:
    KSysGuard::SensorInfoMap allSensors();
    KSysGuard::SensorInfoMap sensors(const QStringList &sensorIds);
    void subscribe(const QStringList &sensorIds);
    void unsubscribe(const QStringList &sensorIds);
    KSysGuard::SensorDataList sensorData(const QStringList &sensorIds);

Q_SIGNALS:
    void newSensorData(const KSysGuard::SensorDataList &sensorData);
    void sensorAdded(const QString &sensorId);
    void sensorRemoved(const QString &sensorId);
    void sensorMetaDataChanged(const KSysGuard::SensorInfoMap &metaData);

private:
    FakeKSystemStatsDaemon *m_daemon = nullptr;
};

class FakeKSystemStatsDaemon final : public QObject {
    Q_OBJECT

public:
    FakeKSystemStatsDaemon(const QString &serviceName, const QString &connName,
                           QObject *parent = nullptr)
        : QObject(parent)
        , m_serviceName(serviceName)
        , m_connName(connName)
        , m_conn(QDBusConnection::connectToBus(QDBusConnection::SessionBus, connName))
        , m_adaptor(new FakeKSystemStatsAdaptor(this)) {
        qDBusRegisterMetaType<KSysGuard::SensorInfo>();
        qDBusRegisterMetaType<KSysGuard::SensorInfoMap>();
        qDBusRegisterMetaType<KSysGuard::SensorData>();
        qDBusRegisterMetaType<KSysGuard::SensorDataList>();
    }

    ~FakeKSystemStatsDaemon() override {
        stop();
    }

    bool start() {
        if (!m_conn.isConnected()) {
            return false;
        }
        if (!m_conn.registerObject(KSysGuard::SystemStats::ObjectPath, this)) {
            return false;
        }
        if (!m_conn.registerService(m_serviceName)) {
            m_conn.unregisterObject(KSysGuard::SystemStats::ObjectPath);
            return false;
        }
        m_started = true;
        return true;
    }

    void stop() {
        if (m_started) {
            m_conn.unregisterObject(KSysGuard::SystemStats::ObjectPath);
            m_conn.unregisterService(m_serviceName);
            m_started = false;
        }
        if (!m_connName.isEmpty()) {
            m_conn = QDBusConnection(QString());
            QDBusConnection::disconnectFromBus(m_connName);
            m_connName.clear();
        }
    }

    void setInitialSensor(const QString &sensorId, const QVariant &value) {
        KSysGuard::SensorInfo info;
        info.name = sensorId;
        info.shortName = sensorId;
        m_sensors.insert(sensorId, info);
        m_values.insert(sensorId, value);
    }

    void registerSensorAndNotify(const QString &sensorId, const QVariant &value) {
        setInitialSensor(sensorId, value);
        if (m_started) {
            Q_EMIT m_adaptor->sensorAdded(sensorId);
        }
    }

    void pushSensorData(const KSysGuard::SensorDataList &updates) {
        KSysGuard::SensorDataList subscribedUpdates;
        for (const KSysGuard::SensorData &item : updates) {
            if (m_sensors.contains(item.sensorProperty)) {
                m_values.insert(item.sensorProperty, item.payload);
            }
            if (m_subscribed.contains(item.sensorProperty)) {
                subscribedUpdates.append(item);
            }
        }
        if (m_started && !subscribedUpdates.isEmpty()) {
            Q_EMIT m_adaptor->newSensorData(subscribedUpdates);
        }
    }

    [[nodiscard]] KSysGuard::SensorInfoMap allSensors() const {
        return m_sensors;
    }

    [[nodiscard]] KSysGuard::SensorInfoMap sensors(const QStringList &sensorIds) const {
        KSysGuard::SensorInfoMap out;
        for (const QString &id : sensorIds) {
            if (m_sensors.contains(id)) {
                out.insert(id, m_sensors.value(id));
            }
        }
        return out;
    }

    void subscribe(const QStringList &sensorIds) {
        for (const QString &id : sensorIds) {
            if (m_sensors.contains(id)) {
                m_subscribed.insert(id);
            }
        }
    }

    void unsubscribe(const QStringList &sensorIds) {
        for (const QString &id : sensorIds) {
            m_subscribed.remove(id);
        }
    }

    [[nodiscard]] KSysGuard::SensorDataList sensorData(const QStringList &sensorIds) const {
        KSysGuard::SensorDataList out;
        for (const QString &id : sensorIds) {
            if (m_values.contains(id)) {
                out.append(KSysGuard::SensorData(id, m_values.value(id)));
            }
        }
        return out;
    }

    [[nodiscard]] QSet<QString> subscribedIds() const { return m_subscribed; }

private:
    QString m_serviceName;
    QString m_connName;
    QDBusConnection m_conn;
    FakeKSystemStatsAdaptor *m_adaptor = nullptr;
    KSysGuard::SensorInfoMap m_sensors;
    QHash<QString, QVariant> m_values;
    QSet<QString> m_subscribed;
    bool m_started = false;
};

FakeKSystemStatsAdaptor::FakeKSystemStatsAdaptor(FakeKSystemStatsDaemon *parent)
    : QDBusAbstractAdaptor(parent)
    , m_daemon(parent) {
}

KSysGuard::SensorInfoMap FakeKSystemStatsAdaptor::allSensors() {
    return m_daemon ? m_daemon->allSensors() : KSysGuard::SensorInfoMap{};
}

KSysGuard::SensorInfoMap FakeKSystemStatsAdaptor::sensors(const QStringList &sensorIds) {
    return m_daemon ? m_daemon->sensors(sensorIds) : KSysGuard::SensorInfoMap{};
}

void FakeKSystemStatsAdaptor::subscribe(const QStringList &sensorIds) {
    if (m_daemon) {
        m_daemon->subscribe(sensorIds);
    }
}

void FakeKSystemStatsAdaptor::unsubscribe(const QStringList &sensorIds) {
    if (m_daemon) {
        m_daemon->unsubscribe(sensorIds);
    }
}

KSysGuard::SensorDataList FakeKSystemStatsAdaptor::sensorData(const QStringList &sensorIds) {
    return m_daemon ? m_daemon->sensorData(sensorIds) : KSysGuard::SensorDataList{};
}
#endif
class StatsBarSmokeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    [[maybe_unused]] static void initTestCase() {
        QVERIFY(GhosttyUnionTest::initSmokeTestIsolation(g_shellIsolation));
    }

    [[maybe_unused]] static void cleanupTestCase() {
        GhosttyUnionTest::cleanupSmokeTestIsolation(g_shellIsolation);
    }

    [[maybe_unused]] static void testStatsBarLiveSensors() {
#if GHOSTTY_UNION_USE_KSYSGUARD
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) {
            QSKIP("Session D-Bus is not available in this environment");
        }
        const QString serviceName = KSysGuard::SystemStats::ServiceName;
        auto *busIface = bus.interface();
        const bool registered = busIface && busIface->isServiceRegistered(serviceName).value();
        const QDBusMessage listMsg = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("/org/freedesktop/DBus"),
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("ListActivatableNames"));
        const QDBusReply<QStringList> activatable = bus.call(listMsg);
        const bool isActivatable = activatable.isValid() && activatable.value().contains(serviceName);
        if (!registered && !isActivatable) {
            QSKIP("ksystemstats D-Bus service is not installed or activatable in this environment");
        }
#endif
        StatsBarWidget bar;
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QCOMPARE(bar.height(), 74);

        const QStringList procNvidia = StatsBarWidget::readConnectedNvidiaModelsFromProc();
        if (!procNvidia.isEmpty()) {
            QTRY_COMPARE_WITH_TIMEOUT(bar.gpuCardCount(), static_cast<int>(procNvidia.size()), 3000);
            QVERIFY(!bar.gpuTags().contains(QLatin1String("GPU0")));
        } else {
            QVERIFY(bar.gpuCardCount() >= 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts().size() == 4 + bar.gpuCardCount(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!bar.summaryTexts()[0].contains(QLatin1String("--%")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!bar.summaryTexts()[1].contains(QLatin1String("--%")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts()[1].contains(QLatin1Char('G')), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.historySampleCount() >= 1, 5000);

        qInfo() << "StatsBar GPUs:" << bar.gpuTags()
                << "sample:" << bar.summaryTexts()
                << "samples=" << bar.historySampleCount();

        bar.setSensorsEnabled(false);
        bar.setSensorsEnabled(true);
    }

#if GHOSTTY_UNION_USE_KSYSGUARD
    [[maybe_unused]] static void testStatsBarDbusServiceRestartRecovery() {
        if (!QDBusConnection::sessionBus().isConnected()) {
            QSKIP("Session D-Bus is not available in this environment");
        }

        const QString testService =
            QStringLiteral("org.kde.ksystemstats1.ghostty_union_test_%1")
                .arg(QCoreApplication::applicationPid());
        const double gib = 1024.0 * 1024.0 * 1024.0;

        // 1. Construct StatsBarWidget before daemon registers (invalid interface recovery)
        StatsBarWidget bar(nullptr, testService);
        bar.setDbusDisconnectGraceMsForTesting(300);
        bar.resize(1200, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QVERIFY(bar.summaryTexts()[0].contains(QLatin1String("--%")));

        auto daemon1 = std::make_unique<FakeKSystemStatsDaemon>(
            testService, QStringLiteral("ghostty_union_test_conn_1"));
        daemon1->setInitialSensor(QStringLiteral("cpu/all/usage"), 23.0);
        daemon1->setInitialSensor(QStringLiteral("cpu/all/maximumTemperature"), 51.0);
        daemon1->setInitialSensor(QStringLiteral("memory/physical/used"), 8.0 * gib);
        daemon1->setInitialSensor(QStringLiteral("memory/physical/total"), 32.0 * gib);
        daemon1->setInitialSensor(QStringLiteral("memory/physical/usedPercent"), 25.0);
        QVERIFY(daemon1->start());

        QTRY_VERIFY_WITH_TIMEOUT(daemon1->subscribedIds().contains(QStringLiteral("cpu/all/usage")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU 23% · 51°C"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[1], QStringLiteral("RAM 8.0G · 25%"), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.historySampleCount() >= 1, 3000);

        // 2. Fast restart within Option A grace window (no flicker + auto re-subscribe)
        daemon1.reset();
        QTest::qWait(80);
        QCOMPARE(bar.summaryTexts()[0], QStringLiteral("CPU 23% · 51°C"));

        auto daemon2 = std::make_unique<FakeKSystemStatsDaemon>(
            testService, QStringLiteral("ghostty_union_test_conn_2"));
        daemon2->setInitialSensor(QStringLiteral("cpu/all/usage"), 67.0);
        // Intentionally omit cpu/all/maximumTemperature initially to test late sensorAdded recovery
        daemon2->setInitialSensor(QStringLiteral("memory/physical/used"), 16.0 * gib);
        daemon2->setInitialSensor(QStringLiteral("memory/physical/total"), 32.0 * gib);
        daemon2->setInitialSensor(QStringLiteral("memory/physical/usedPercent"), 50.0);
        QVERIFY(daemon2->start());

        QTRY_VERIFY_WITH_TIMEOUT(daemon2->subscribedIds().contains(QStringLiteral("cpu/all/usage")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(daemon2->subscribedIds().contains(QStringLiteral("memory/physical/usedPercent")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts()[0].startsWith(QStringLiteral("CPU 67% · ")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[1], QStringLiteral("RAM 16.0G · 50%"), 3000);

        daemon2->pushSensorData({
            {QStringLiteral("cpu/all/usage"), 82.0},
        });
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts()[0].startsWith(QStringLiteral("CPU 82% · ")), 3000);

        // 3. Late sensorAdded after restart triggers re-subscription and display update
        daemon2->registerSensorAndNotify(QStringLiteral("cpu/all/maximumTemperature"), 91.0);
        QTRY_VERIFY_WITH_TIMEOUT(
            daemon2->subscribedIds().contains(QStringLiteral("cpu/all/maximumTemperature")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU 82% · 91°C"), 3000);

        // 4. Disconnect exceeding Option A grace period clears stale readings and stops history flatline
        daemon2.reset();
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU --% · --°C"), 3000);
        const int samplesAtDisconnect = bar.historySampleCount();
        QTest::qWait(1200);
        QCOMPARE(bar.historySampleCount(), samplesAtDisconnect);

        // 5. Restart while hidden/minimized stays unsubscribed until re-enabled
        bar.setSensorsEnabled(false);
        auto daemon3 = std::make_unique<FakeKSystemStatsDaemon>(
            testService, QStringLiteral("ghostty_union_test_conn_3"));
        daemon3->setInitialSensor(QStringLiteral("cpu/all/usage"), 44.0);
        daemon3->setInitialSensor(QStringLiteral("cpu/all/maximumTemperature"), 61.0);
        QVERIFY(daemon3->start());

        QTest::qWait(150);
        QVERIFY(daemon3->subscribedIds().isEmpty());

        bar.setSensorsEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(daemon3->subscribedIds().contains(QStringLiteral("cpu/all/usage")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU 44% · 61°C"), 3000);
    }
#endif

    [[maybe_unused]] static void testStatsBarLinuxProcParsers() {
        // 1. /proc/stat (excludes guest/guest_nice already counted in user/nice)
        quint64 idle = 0;
        quint64 total = 0;
        const QByteArray procStatSample =
            "cpu  100 20 30 800 50 10 5 5 999 888\n"
            "cpu0 50 10 15 400 25 5 2 2 0 0\n";
        QVERIFY(StatsBarWidget::parseLinuxProcStat(procStatSample, idle, total));
        QCOMPARE(idle, quint64{850});   // idle(800) + iowait(50)
        QCOMPARE(total, quint64{1020}); // 100+20+30+800+50+10+5+5

        QVERIFY(!StatsBarWidget::parseLinuxProcStat(QByteArray("cpu0 1 2 3 4\n"), idle, total));
        QVERIFY(!StatsBarWidget::parseLinuxProcStat(QByteArray("cpu 1 2 3\n"), idle, total));
        QVERIFY(!StatsBarWidget::parseLinuxProcStat(QByteArray("cpu 0 0 0 0\n"), idle, total));

        // 2. /proc/meminfo (MemAvailable preferred, fallback to MemFree+Buffers+Cached)
        quint64 usedBytes = 0;
        quint64 totalBytes = 0;
        const QByteArray meminfoSample =
            "MemTotal:       16384000 kB\n"
            "MemFree:         2000000 kB\n"
            "MemAvailable:    6144000 kB\n"
            "Buffers:          500000 kB\n"
            "Cached:          3000000 kB\n";
        QVERIFY(StatsBarWidget::parseLinuxMeminfo(meminfoSample, usedBytes, totalBytes));
        QCOMPARE(totalBytes, quint64{16384000} * 1024ULL);
        QCOMPARE(usedBytes, quint64{10240000} * 1024ULL);

        const QByteArray meminfoFallback =
            "MemTotal:       8000000 kB\n"
            "MemFree:        1000000 kB\n"
            "Buffers:         500000 kB\n"
            "Cached:         1500000 kB\n";
        QVERIFY(StatsBarWidget::parseLinuxMeminfo(meminfoFallback, usedBytes, totalBytes));
        QCOMPARE(totalBytes, quint64{8000000} * 1024ULL);
        QCOMPARE(usedBytes, quint64{5000000} * 1024ULL);

        QVERIFY(!StatsBarWidget::parseLinuxMeminfo(QByteArray("MemFree: 100 kB\n"), usedBytes, totalBytes));

        // 3. /proc/net/dev (sums physical interfaces, skips loopback/virtual/VPN, handles no space after colon)
        quint64 rxBytes = 0;
        quint64 txBytes = 0;
        const QByteArray netDevSample =
            "Inter-|   Receive                                                |  Transmit\n"
            " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
            "    lo: 9999999 100 0 0 0 0 0 0 9999999 100 0 0 0 0 0 0\n"
            "docker0: 555555 10 0 0 0 0 0 0 555555 10 0 0 0 0 0 0\n"
            "   wg0: 777777 10 0 0 0 0 0 0 777777 10 0 0 0 0 0 0\n"
            "enp3s0:123456789012 500 0 0 0 0 0 0 98765432109 400 0 0 0 0 0 0\n"
            " wlan0: 1000 5 0 0 0 0 0 0 2000 6 0 0 0 0 0 0\n";
        QVERIFY(StatsBarWidget::parseLinuxProcNetDev(netDevSample, rxBytes, txBytes));
        QCOMPARE(rxBytes, quint64{123456789012ULL + 1000ULL});
        QCOMPARE(txBytes, quint64{98765432109ULL + 2000ULL});
        QVERIFY(!StatsBarWidget::parseLinuxProcNetDev(QByteArray("lo: 1 0 0 0 0 0 0 0 2 0 0 0 0 0 0 0\n"),
                                                      rxBytes, txBytes));

        // 4. /sys/class/thermal CPU temperature preference + bounds filtering
        QTemporaryDir tmpThermal;
        QVERIFY(tmpThermal.isValid());
        auto writeZone = [&](const QString &name, const QByteArray &type, const QByteArray &temp) {
            QDir(tmpThermal.path()).mkpath(name);
            QFile tf(tmpThermal.filePath(name + QStringLiteral("/type")));
            QVERIFY(tf.open(QIODevice::WriteOnly));
            tf.write(type);
            QFile vf(tmpThermal.filePath(name + QStringLiteral("/temp")));
            QVERIFY(vf.open(QIODevice::WriteOnly));
            vf.write(temp);
        };
        writeZone(QStringLiteral("thermal_zone0"), "acpitz\n", "71000\n");
        writeZone(QStringLiteral("thermal_zone1"), "x86_pkg_temp\n", "54250\n");
        writeZone(QStringLiteral("thermal_zone2"), "cpu-bad\n", "999000\n");
        double tempC = 0.0;
        QVERIFY(StatsBarWidget::readLinuxCpuTempCelsius(tempC, tmpThermal.path()));
        QCOMPARE(tempC, 54.25);

        QTemporaryDir emptyThermal;
        QVERIFY(emptyThermal.isValid());
        QVERIFY(!StatsBarWidget::readLinuxCpuTempCelsius(tempC, emptyThermal.path()));
    }

    [[maybe_unused]] static void testStatsBarPrivateAndPublicIps() {
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("203.0.113.42\n")),
                 QStringLiteral("203.0.113.42"));
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray(" 1.1.1.1 ")),
                 QStringLiteral("1.1.1.1"));
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("192.168.1.10")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("10.0.0.1")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("172.20.20.20")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("127.0.0.1")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("2001:db8::1")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("<html>502</html>")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray(128, '1')), QString());

        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("lo")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("docker0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("br-154dd75b2740")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("veth123")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("home-lan")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wg0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wg-andrew")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("tun0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("utun0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("ppp0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("tailscale0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wlan0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wlp2s0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("eth0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("enp3s0")));

        StatsBarWidget bar;
        bar.resize(1200, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QCOMPARE(bar.height(), 74);

        bar.setPublicIpForTesting(QStringLiteral("203.0.113.42"));
        QCOMPARE(bar.publicIp(), QStringLiteral("203.0.113.42"));

        const int gpuCount = bar.gpuCardCount();
        QVERIFY(gpuCount >= 1);
        const QStringList summaries = bar.summaryTexts();
        QCOMPARE(summaries.size(), 4 + gpuCount);
        const int netIdx = 2 + gpuCount;
        const int vpnIdx = 3 + gpuCount;
        QVERIFY(summaries[netIdx].contains(QLatin1String("PRI ")));
        QVERIFY(summaries[netIdx].contains(QLatin1String("PUB 203.0.113.42")));

        QVERIFY(bar.layout() != nullptr);
        QWidget *netCard = bar.layout()->itemAt(netIdx) ? bar.layout()->itemAt(netIdx)->widget() : nullptr;
        QVERIFY(netCard != nullptr);
        QCOMPARE(netCard->height(), 64);

        QWidget *vpnCard = bar.layout()->itemAt(vpnIdx) ? bar.layout()->itemAt(vpnIdx)->widget() : nullptr;
        QVERIFY(vpnCard != nullptr);
        QCOMPARE(vpnCard->height(), 64);

        if (!bar.privateIp().isEmpty()) {
            QApplication::clipboard()->setText(QStringLiteral("stale"));
            QTest::mouseClick(netCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 6));
            QCOMPARE(QApplication::clipboard()->text(), bar.privateIp());
        } else {
            QVERIFY(summaries[netIdx].contains(QLatin1String("PRI offline")));
        }

        QApplication::clipboard()->setText(QStringLiteral("stale"));
        QTest::mouseClick(netCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("203.0.113.42"));

        if (!bar.vpnIp().isEmpty()) {
            QVERIFY(!bar.vpnInterface().isEmpty());
            QCOMPARE(summaries[vpnIdx], QStringLiteral("VPN %1").arg(bar.vpnIp()));
        } else {
            QCOMPARE(summaries[vpnIdx], QStringLiteral("VPN off"));
        }
        QVERIFY(bar.vpnPopup() != nullptr);
        QTest::mouseClick(vpnCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QVERIFY(bar.vpnPopup()->isVisible());
        bar.vpnPopup()->hide();
    }

    [[maybe_unused]] static void testStatsBarDynamicVpnDetection() {
        QTemporaryDir sysfsDir;
        QVERIFY(sysfsDir.isValid());
        const QDir root(sysfsDir.path());

        auto writeMockFile = [&](const QString &relPath, const QByteArray &content) {
            const QString fullPath = root.filePath(relPath);
            QVERIFY(QDir().mkpath(QFileInfo(fullPath).absolutePath()));
            QFile f(fullPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(f.write(content), content.size());
        };

        writeMockFile(QStringLiteral("wg-andrew/uevent"), "DEVTYPE=wireguard\nINTERFACE=wg-andrew\nIFINDEX=17\n");
        writeMockFile(QStringLiteral("btg/uevent"), "DEVTYPE=wireguard\nINTERFACE=btg\nIFINDEX=18\n");
        writeMockFile(QStringLiteral("wlan0/uevent"), "DEVTYPE=wlan\nINTERFACE=wlan0\nIFINDEX=4\n");
        writeMockFile(QStringLiteral("corp-vpn/tun_flags"), "0x1001\n");

        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("wg-andrew"), sysfsDir.path()),
                 QStringLiteral("wireguard"));
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("btg"), sysfsDir.path()),
                 QStringLiteral("wireguard"));
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("wlan0"), sysfsDir.path()),
                 QStringLiteral("wlan"));
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("missing"), sysfsDir.path()),
                 QString());
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("../etc"), sysfsDir.path()),
                 QString());
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("a/b"), sysfsDir.path()),
                 QString());

        QVERIFY(StatsBarWidget::isLinuxTunInterface(QStringLiteral("corp-vpn"), sysfsDir.path()));
        QVERIFY(!StatsBarWidget::isLinuxTunInterface(QStringLiteral("wlan0"), sysfsDir.path()));
        QVERIFY(!StatsBarWidget::isLinuxTunInterface(QStringLiteral("../etc"), sysfsDir.path()));
        QVERIFY(!StatsBarWidget::isLinuxTunInterface(QStringLiteral("a/b"), sysfsDir.path()));

        using Cand = StatsBarWidget::VpnInterfaceCandidate;
        using Info = StatsBarWidget::ActiveVpnInfo;

        // 1. Custom-named Linux WireGuard interfaces (wg-andrew, btg) and priority over generic tun/tailscale
        {
            const QList<Cand> cands = {
                {QStringLiteral("wlan0"), QStringLiteral("wlan0"), QStringLiteral("wlan"), QStringLiteral("10.0.0.50"), true, true, false, false},
                {QStringLiteral("docker0"), QStringLiteral("docker0"), QStringLiteral("bridge"), QStringLiteral("172.17.0.1"), true, true, false, false},
                {QStringLiteral("tun0"), QStringLiteral("tun0"), QStringLiteral("tun"), QStringLiteral("10.8.0.2"), true, true, true, false},
                {QStringLiteral("tailscale0"), QStringLiteral("tailscale0"), QStringLiteral("tun"), QStringLiteral("100.64.0.10"), true, true, true, false},
                {QStringLiteral("wg-andrew"), QStringLiteral("wg-andrew"), QStringLiteral("wireguard"), QStringLiteral("192.168.2.3"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QVERIFY(picked.isActive());
            QCOMPARE(picked.interfaceName, QStringLiteral("wg-andrew"));
            QCOMPARE(picked.ipv4, QStringLiteral("192.168.2.3"));

            // Explicit preferredInterface overrides Tier 1 WireGuard
            const Info prefPicked = StatsBarWidget::selectActiveVpn(cands, QStringLiteral("tailscale0"));
            QCOMPARE(prefPicked.interfaceName, QStringLiteral("tailscale0"));
            QCOMPARE(prefPicked.ipv4, QStringLiteral("100.64.0.10"));
        }

        // 2. Arbitrary Linux WireGuard interface without "wg" prefix (btg with DEVTYPE=wireguard)
        {
            const QList<Cand> cands = {
                {QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("wireguard"), QStringLiteral("10.99.0.5"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QCOMPARE(picked.interfaceName, QStringLiteral("btg"));
            QCOMPARE(picked.ipv4, QStringLiteral("10.99.0.5"));
        }

        // 3. London-wg is not blocked by loopback prefix filter
        {
            const QList<Cand> cands = {
                {QStringLiteral("london-wg"), QStringLiteral("london-wg"), QStringLiteral("wireguard"), QStringLiteral("10.44.0.2"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QCOMPARE(picked.interfaceName, QStringLiteral("london-wg"));
            QCOMPARE(picked.ipv4, QStringLiteral("10.44.0.2"));
        }

        // 4. macOS utun3 with valid IPv4 selected; utun0 with link-local or empty IPv4 rejected
        {
            const QList<Cand> cands = {
                {QStringLiteral("lo0"), QStringLiteral("lo0"), QString(), QStringLiteral("127.0.0.1"), true, true, false, true},
                {QStringLiteral("utun0"), QStringLiteral("utun0"), QString(), QString(), true, true, true, false},
                {QStringLiteral("utun1"), QStringLiteral("utun1"), QString(), QStringLiteral("169.254.1.2"), true, true, true, false},
                {QStringLiteral("utun3"), QStringLiteral("utun3"), QString(), QStringLiteral("10.77.0.4"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QCOMPARE(picked.interfaceName, QStringLiteral("utun3"));
            QCOMPARE(picked.ipv4, QStringLiteral("10.77.0.4"));
        }

        // 5. Windows adapters (WireGuard Tunnel, OpenVPN, Tailscale) & exclusions (Hyper-V WSL, Teredo, Docker)
        {
            const QList<Cand> excludedOnly = {
                {QStringLiteral("lo"), QStringLiteral("Loopback Pseudo-Interface 1"), QStringLiteral("Software Loopback Interface"), QStringLiteral("127.0.0.1"), true, true, false, true},
                {QStringLiteral("docker0"), QStringLiteral("docker0"), QString(), QStringLiteral("172.17.0.1"), true, true, false, false},
                {QStringLiteral("br-154dd75b2740"), QStringLiteral("br-154dd75b2740"), QString(), QStringLiteral("172.18.0.1"), true, true, false, false},
                {QStringLiteral("veth123"), QStringLiteral("veth123"), QString(), QStringLiteral("10.0.1.2"), true, true, false, false},
                {QStringLiteral("wlan0"), QStringLiteral("Wi-Fi"), QStringLiteral("Intel Wi-Fi 6E"), QStringLiteral("192.168.1.40"), true, true, false, false},
                {QStringLiteral("{WSL-GUID}"), QStringLiteral("vEthernet (WSL (Hyper-V firewall))"), QStringLiteral("Hyper-V Virtual Ethernet Adapter"), QStringLiteral("172.25.16.1"), true, true, false, false},
                {QStringLiteral("{TEREDO-GUID}"), QStringLiteral("Teredo Tunneling Pseudo-Interface"), QStringLiteral("Microsoft Teredo Tunneling Adapter"), QStringLiteral("203.0.113.99"), true, true, true, false},
            };
            QVERIFY(!StatsBarWidget::selectActiveVpn(excludedOnly).isActive());

            QList<Cand> withWinWg = excludedOnly;
            withWinWg.append({QStringLiteral("{WG-GUID}"), QStringLiteral("Wireguard-Andrew"), QStringLiteral("WireGuard Tunnel"), QStringLiteral("192.168.2.3"), true, true, true, false});
            const Info wgPicked = StatsBarWidget::selectActiveVpn(withWinWg);
            QCOMPARE(wgPicked.interfaceName, QStringLiteral("Wireguard-Andrew"));
            QCOMPARE(wgPicked.ipv4, QStringLiteral("192.168.2.3"));

            QList<Cand> withOvpn = excludedOnly;
            withOvpn.append({QStringLiteral("{OVPN-GUID}"), QStringLiteral("Corp OpenVPN"), QStringLiteral("OpenVPN Data Channel Offload"), QStringLiteral("10.9.0.14"), true, true, true, false});
            const Info ovpnPicked = StatsBarWidget::selectActiveVpn(withOvpn);
            QCOMPARE(ovpnPicked.interfaceName, QStringLiteral("Corp OpenVPN"));
            QCOMPARE(ovpnPicked.ipv4, QStringLiteral("10.9.0.14"));

            QList<Cand> withTailscale = excludedOnly;
            withTailscale.append({QStringLiteral("{TS-GUID}"), QStringLiteral("Tailscale"), QStringLiteral("Tailscale Tunnel"), QStringLiteral("100.88.1.9"), true, true, true, false});
            const Info tsPicked = StatsBarWidget::selectActiveVpn(withTailscale);
            QCOMPARE(tsPicked.interfaceName, QStringLiteral("Tailscale"));
            QCOMPARE(tsPicked.ipv4, QStringLiteral("100.88.1.9"));
        }

        // 6. Deterministic tie-breaking: isRunning preferred, then home-lan, then lexical order
        {
            const QList<Cand> runningTie = {
                {QStringLiteral("wg-alpha"), QStringLiteral("wg-alpha"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.1"), true, false, true, false},
                {QStringLiteral("wg-zeta"), QStringLiteral("wg-zeta"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.2"), true, true, true, false},
            };
            QCOMPARE(StatsBarWidget::selectActiveVpn(runningTie).interfaceName, QStringLiteral("wg-zeta"));

            const QList<Cand> homeLanTie = {
                {QStringLiteral("wg-alpha"), QStringLiteral("wg-alpha"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.1"), true, true, true, false},
                {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.9"), true, true, true, false},
            };
            QCOMPARE(StatsBarWidget::selectActiveVpn(homeLanTie).interfaceName, QStringLiteral("home-lan"));

            const QList<Cand> lexicalTie = {
                {QStringLiteral("wg-beta"), QStringLiteral("wg-beta"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.2"), true, true, true, false},
                {QStringLiteral("wg-alpha"), QStringLiteral("wg-alpha"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.1"), true, true, true, false},
            };
            QCOMPARE(StatsBarWidget::selectActiveVpn(lexicalTie).interfaceName, QStringLiteral("wg-alpha"));
        }
    }

    [[maybe_unused]] static void testStatsBarFullWidthEvenGrowthAndShrink() {
        StatsBarWidget bar;
        bar.resize(1220, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        bar.setGpusForTesting({
            {QStringLiteral("gpu/gpu0"), QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU"), {}, true},
            {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 5080"), {}, true},
        });
        QVERIFY(bar.layout() != nullptr);
        const int itemCount = bar.layout()->count();
        QCOMPARE(itemCount, 7);

        std::vector<int> hintWidths(static_cast<size_t>(itemCount), 0);
        int sumHints = 0;
        for (int i = 0; i < itemCount; ++i) {
            QLayoutItem *li = bar.layout()->itemAt(i);
            QVERIFY(li != nullptr);
            QVERIFY(li->widget() != nullptr);
            hintWidths[static_cast<size_t>(i)] = li->sizeHint().width();
            QVERIFY(hintWidths[static_cast<size_t>(i)] > 0);
            sumHints += hintWidths[static_cast<size_t>(i)];
        }
        QCOMPARE(bar.layout()->itemAt(itemCount - 1)->widget()->objectName(), QStringLiteral("ClockPill"));

        auto snapshotWidths = [&](int targetW) -> std::vector<int> {
            bar.resize(targetW, 74);
            bar.layout()->invalidate();
            bar.layout()->activate();
            QApplication::processEvents();
            std::vector<int> widths(static_cast<size_t>(itemCount), 0);
            if (bar.width() != targetW) {
                QTest::qFail(qPrintable(QStringLiteral("bar width %1 != target %2").arg(bar.width()).arg(targetW)),
                             __FILE__, __LINE__);
                return widths;
            }
            if (bar.layout()->count() != itemCount) {
                QTest::qFail("unexpected layout item count", __FILE__, __LINE__);
                return widths;
            }
            std::vector<QWidget *> cur(static_cast<size_t>(itemCount), nullptr);
            for (int i = 0; i < itemCount; ++i) {
                QWidget *w = bar.layout()->itemAt(i)->widget();
                if (!w || w->height() != 64 || w->width() <= 0) {
                    QTest::qFail("invalid item geometry", __FILE__, __LINE__);
                    return widths;
                }
                cur[static_cast<size_t>(i)] = w;
                widths[static_cast<size_t>(i)] = w->width();
            }
            if (cur.front()->x() != 10) {
                QTest::qFail(qPrintable(QStringLiteral("left margin x=%1").arg(cur.front()->x())), __FILE__, __LINE__);
            }
            if (cur.back()->x() + cur.back()->width() != targetW - 10) {
                QTest::qFail(qPrintable(QStringLiteral("right edge=%1 expected=%2")
                                            .arg(cur.back()->x() + cur.back()->width())
                                            .arg(targetW - 10)),
                             __FILE__, __LINE__);
            }
            for (int i = 0; i < itemCount - 1; ++i) {
                const auto nextIdx = static_cast<size_t>(i) + 1;
                const int gap = cur[nextIdx]->x() -
                                (cur[static_cast<size_t>(i)]->x() + cur[static_cast<size_t>(i)]->width());
                if (gap != 8) {
                    QTest::qFail(qPrintable(QStringLiteral("gap[%1]=%2").arg(i).arg(gap)), __FILE__, __LINE__);
                }
            }
            return widths;
        };

        for (const int w : {360, 600, 900, 1220, 1600, 2200}) {
            const auto widths = snapshotWidths(w);
            QVERIFY(widths[0] > 0);
        }

        const int growBaseW = 20 + 8 * (itemCount - 1) + sumHints + 17;
        const auto wGrowBase = snapshotWidths(growBaseW);
        const auto wGrown = snapshotWidths(growBaseW + itemCount * 100);
        std::vector<int> delta1600;
        std::vector<int> delta2200;
        const auto w1600 = snapshotWidths(1600);
        const auto w2200 = snapshotWidths(2200);
        for (int i = 0; i < itemCount; ++i) {
            const auto idx = static_cast<size_t>(i);
            QCOMPARE(wGrown[idx] - wGrowBase[idx], 100);
            delta1600.push_back(w1600[idx] - hintWidths[idx]);
            delta2200.push_back(w2200[idx] - hintWidths[idx]);
            QVERIFY(delta2200.back() > 0);
        }
        QVERIFY(*std::ranges::max_element(delta1600) -
                    *std::ranges::min_element(delta1600) <= 1);
        QVERIFY(*std::ranges::max_element(delta2200) -
                    *std::ranges::min_element(delta2200) <= 1);

        const int shrinkTargetW = 20 + 8 * (itemCount - 1) + sumHints - itemCount * 40;
        const auto wShrink = snapshotWidths(shrinkTargetW);
        for (int i = 0; i < itemCount; ++i) {
            const auto idx = static_cast<size_t>(i);
            QCOMPARE(wShrink[idx] - hintWidths[idx], -40);
        }

        auto assertUnclampedEven = [&](const std::vector<int> &widths) {
            bool hasUnclamped = false;
            int minDelta = 0;
            int maxDelta = 0;
            for (int i = 0; i < itemCount; ++i) {
                const auto idx = static_cast<size_t>(i);
                QVERIFY(widths[idx] >= 72);
                if (widths[idx] > 72) {
                    const int d = widths[idx] - hintWidths[idx];
                    if (!hasUnclamped) {
                        minDelta = maxDelta = d;
                        hasUnclamped = true;
                    } else {
                        minDelta = std::min(minDelta, d);
                        maxDelta = std::max(maxDelta, d);
                    }
                }
            }
            QVERIFY(hasUnclamped);
            QVERIFY(maxDelta - minDelta <= 1);
        };

        const auto w900 = snapshotWidths(900);
        const auto w1220 = snapshotWidths(1220);
        assertUnclampedEven(w900);
        assertUnclampedEven(w1220);

        bar.setPublicIpForTesting(QStringLiteral("203.0.113.42"));
        for (const int w : {900, 1220, 2000}) {
            bar.resize(w, 74);
            bar.layout()->invalidate();
            bar.layout()->activate();
            QApplication::processEvents();
            const QImage img = bar.grab().toImage();
            QVERIFY(!img.isNull());
            QCOMPARE(img.width(), qRound(w * img.devicePixelRatio()));
            QCOMPARE(img.height(), qRound(74 * img.devicePixelRatio()));
        }

        QApplication::clipboard()->setText(QStringLiteral("stale"));
        QTest::mouseClick(bar.layout()->itemAt(2 + bar.gpuCardCount())->widget(),
                          Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("203.0.113.42"));

        MainWindow win;
        win.resize(1100, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *winBar = win.findChild<StatsBarWidget *>();
        QVERIFY(winBar != nullptr);
        QCOMPARE(winBar->width(), win.width());
        QVERIFY(winBar->layout() != nullptr);
        const int winCount = winBar->layout()->count();
        QCOMPARE(winCount, 5 + winBar->gpuCardCount());
        winBar->layout()->invalidate();
        winBar->layout()->activate();
        QApplication::processEvents();

        std::vector<int> winW1100(static_cast<size_t>(winCount), 0);
        for (int i = 0; i < winCount; ++i) {
            winW1100[static_cast<size_t>(i)] = winBar->layout()->itemAt(i)->widget()->width();
        }

        const int grownWinW = 1100 + winCount * 100;
        win.resize(grownWinW, 700);
        QTRY_COMPARE(winBar->width(), grownWinW);
        winBar->layout()->invalidate();
        winBar->layout()->activate();
        QApplication::processEvents();

        for (int i = 0; i < winCount; ++i) {
            const int grown = winBar->layout()->itemAt(i)->widget()->width() - winW1100[static_cast<size_t>(i)];
            QVERIFY(std::abs(grown - 100) <= 1);
        }
    }

    [[maybe_unused]] static void testStatsBarMultiGpuEnumerationAndHotplug() {
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU")),
                 QStringLiteral("5070Ti"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 5080")),
                 QStringLiteral("5080"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 4090 SUPER")),
                 QStringLiteral("4090S"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("AMD Radeon RX 7900 XTX")),
                 QStringLiteral("7900XTX"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("Intel(R) Arc(TM) A770 Graphics")),
                 QStringLiteral("A770"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("Granite Ridge [Radeon 610M]")),
                 QStringLiteral("610M"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QString(), 2), QStringLiteral("GPU2"));

        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU")));
        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("NVIDIA GeForce RTX 5080")));
        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("AMD Radeon RX 7900 XTX")));
        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("Intel(R) Arc(TM) A770 Graphics")));
        QVERIFY(StatsBarWidget::isIntegratedGpuName(QStringLiteral("Granite Ridge [Radeon 610M]")));
        QVERIFY(StatsBarWidget::isIntegratedGpuName(QStringLiteral("AMD Radeon 780M Graphics")));
        QVERIFY(StatsBarWidget::isIntegratedGpuName(QStringLiteral("Intel(R) UHD Graphics")));

        QTemporaryDir tmpProc;
        QVERIFY(tmpProc.isValid());
        auto writeProcGpu = [&](const QString &busId, const QString &modelName) {
            const QString busDir = tmpProc.filePath(busId);
            QVERIFY(QDir().mkpath(busDir));
            QFile f(busDir + QStringLiteral("/information"));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(QStringLiteral("Model: \t\t %1\nIRQ: \t\t 100\n").arg(modelName).toUtf8());
        };
#ifdef Q_OS_WIN
        const QString bus1 = QStringLiteral("0000_01_00.0");
        const QString bus2 = QStringLiteral("0000_09_00.0");
#else
        const QString bus1 = QStringLiteral("0000:01:00.0");
        const QString bus2 = QStringLiteral("0000:09:00.0");
#endif
        writeProcGpu(bus1, QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU"));

        const QList<StatsBarWidget::GpuDescriptor> mixedCandidates{
            {QStringLiteral("gpu/gpu0"), QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU"), {}, true},
            {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 5080"), {}, true},
            {QStringLiteral("gpu/gpu2"), QStringLiteral("Granite Ridge [Radeon 610M]"), {}, false},
        };

        // Unplugged RTX 5080 and integrated Radeon 610M are both filtered out
        const QStringList procSingle = StatsBarWidget::readConnectedNvidiaModelsFromProc(tmpProc.path());
        QCOMPARE(procSingle, QStringList{QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU")});
        const auto activeSingle = StatsBarWidget::selectActiveGpus(mixedCandidates, procSingle, true);
        QCOMPARE(activeSingle.size(), 1);
        QCOMPARE(activeSingle[0].tag, QStringLiteral("5070Ti"));

        // Docked RTX 5080 appears alongside RTX 5070 Ti while Radeon 610M stays hidden
        writeProcGpu(bus2, QStringLiteral("NVIDIA GeForce RTX 5080"));
        const QStringList procDual = StatsBarWidget::readConnectedNvidiaModelsFromProc(tmpProc.path());
        QCOMPARE(procDual.size(), 2);
        const auto activeDual = StatsBarWidget::selectActiveGpus(mixedCandidates, procDual, true);
        QCOMPARE(activeDual.size(), 2);
        QCOMPARE(activeDual[0].tag, QStringLiteral("5070Ti"));
        QCOMPARE(activeDual[1].tag, QStringLiteral("5080"));

        // iGPU-only fallback & duplicate model disambiguation
        const auto activeIntegratedOnly = StatsBarWidget::selectActiveGpus(
            {{QStringLiteral("gpu/gpu0"), QStringLiteral("Granite Ridge [Radeon 610M]"), {}, false}},
            {}, false);
        QCOMPARE(activeIntegratedOnly.size(), 1);
        QCOMPARE(activeIntegratedOnly[0].tag, QStringLiteral("610M"));

        const auto activeDup = StatsBarWidget::selectActiveGpus(
            {{QStringLiteral("gpu/gpu0"), QStringLiteral("NVIDIA GeForce RTX 5090"), {}, true},
             {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 5090"), {}, true}},
            {}, false);
        QCOMPARE(activeDup.size(), 2);
        QCOMPARE(activeDup[0].tag, QStringLiteral("5090#0"));
        QCOMPARE(activeDup[1].tag, QStringLiteral("5090#1"));

        // Live UI reconciliation across 1 -> 2 -> 3 -> 1 GPUs
        StatsBarWidget bar;
        bar.resize(1600, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));

        auto verifyBarCount = [&](int expectedGpus, const QStringList &expectedTags) {
            QCOMPARE(bar.gpuCardCount(), expectedGpus);
            QCOMPARE(bar.gpuTags(), expectedTags);
            QCOMPARE(bar.layout()->count(), 5 + expectedGpus);
            QCOMPARE(bar.summaryTexts().size(), 4 + expectedGpus);
            bar.layout()->invalidate();
            bar.layout()->activate();
            QApplication::processEvents();
            QWidget *last = bar.layout()->itemAt(bar.layout()->count() - 1)->widget();
            QVERIFY(last != nullptr);
            QCOMPARE(last->objectName(), QStringLiteral("ClockPill"));
            QCOMPARE(last->x() + last->width(), bar.width() - 10);
            QVERIFY(!bar.grab().toImage().isNull());
        };

        bar.setGpusForTesting({mixedCandidates[0]});
        verifyBarCount(1, {QStringLiteral("5070Ti")});

        bar.setGpusForTesting({mixedCandidates[0], mixedCandidates[1]});
        verifyBarCount(2, {QStringLiteral("5070Ti"), QStringLiteral("5080")});

        bar.setGpusForTesting({
            mixedCandidates[0],
            mixedCandidates[1],
            {QStringLiteral("gpu/gpu2"), QStringLiteral("AMD Radeon RX 7900 XTX"), {}, true},
        });
        verifyBarCount(3, {QStringLiteral("5070Ti"), QStringLiteral("5080"), QStringLiteral("7900XTX")});

        bar.setGpusForTesting({mixedCandidates[0]});
        verifyBarCount(1, {QStringLiteral("5070Ti")});
    }

};

#include "stats_bar_smoke_test.moc"

} // namespace

QTEST_MAIN(StatsBarSmokeTest)
