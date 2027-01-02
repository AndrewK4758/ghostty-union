#include "StatsBarTelemetry.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace GhosttyUnionTelemetry;

class TelemetryTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testLinuxProcParsers() {
        quint64 idle = 0;
        quint64 total = 0;
        const QByteArray statSample =
            "cpu  100 20 30 400 50 10 5 5 12 3\n"
            "cpu0 50 10 15 200 25 5 2 2 0 0\n";
        QVERIFY(parseLinuxProcStat(statSample, idle, total));
        QCOMPARE(idle, quint64(450));
        QCOMPARE(total, quint64(620));
        QVERIFY(!parseLinuxProcStat("intr 1 2 3\n", idle, total));

        quint64 usedBytes = 0;
        quint64 totalBytes = 0;
        const QByteArray memSample =
            "MemTotal:       16384000 kB\n"
            "MemFree:         2048000 kB\n"
            "MemAvailable:    6144000 kB\n";
        QVERIFY(parseLinuxMeminfo(memSample, usedBytes, totalBytes));
        QCOMPARE(totalBytes, quint64(16384000) * 1024ULL);
        QCOMPARE(usedBytes, quint64(10240000) * 1024ULL);
        QVERIFY(!parseLinuxMeminfo("MemFree: 100 kB\n", usedBytes, totalBytes));

        quint64 rx = 0;
        quint64 tx = 0;
        const QByteArray netSample =
            "Inter-|   Receive\n"
            " face |bytes\n"
            "    lo: 9999 0 0 0 0 0 0 0 9999 0\n"
            "  wg0: 5000 0 0 0 0 0 0 0 5000 0\n"
            "wlan0: 1000 0 0 0 0 0 0 0 2000 0\n"
            " eth0:  500 0 0 0 0 0 0 0  300 0\n";
        QVERIFY(parseLinuxProcNetDev(netSample, rx, tx));
        QCOMPARE(rx, quint64(1500));
        QCOMPARE(tx, quint64(2300));
        QVERIFY(!parseLinuxProcNetDev("    lo: 100 0 0 0 0 0 0 0 100 0\n", rx, tx));
    }

    void testGpuClassificationAndSelection() {
        QVERIFY(isIntegratedGpuName(QStringLiteral("AMD Radeon 780M")));
        QVERIFY(isIntegratedGpuName(QStringLiteral("Intel(R) UHD Graphics 770")));
        QVERIFY(!isIntegratedGpuName(QStringLiteral("NVIDIA GeForce RTX 4090")));
        QVERIFY(!isIntegratedGpuName(QStringLiteral("AMD Radeon RX 7900 XTX")));

        QCOMPARE(formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 4070 Ti SUPER")),
                 QStringLiteral("4070TiS"));
        QCOMPARE(formatGpuShortTag(QStringLiteral("AMD Radeon RX 7900 XTX")),
                 QStringLiteral("7900XTX"));
        QCOMPARE(formatGpuShortTag(QStringLiteral("Unknown Device"), 2),
                 QStringLiteral("GPU2"));

        const QList<GpuDescriptor> candidates{
            {QStringLiteral("gpu/gpu0"), QStringLiteral("AMD Radeon 780M"), {}, true},
            {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 4090"), {}, true},
            {QStringLiteral("gpu/gpu2"), QStringLiteral("NVIDIA GeForce RTX 4090"), {}, true},
        };
        const auto chosen = selectActiveGpus(
            candidates,
            {QStringLiteral("NVIDIA GeForce RTX 4090")},
            /*enforceNvidiaProcFilter=*/true);
        QCOMPARE(chosen.size(), 1);
        QCOMPARE(chosen[0].prefix, QStringLiteral("gpu/gpu1"));
        QCOMPARE(chosen[0].tag, QStringLiteral("4090"));

        const auto fallbackIgpu = selectActiveGpus(
            {candidates[0]}, {}, /*enforceNvidiaProcFilter=*/true);
        QCOMPARE(fallbackIgpu.size(), 1);
        QCOMPARE(fallbackIgpu[0].prefix, QStringLiteral("gpu/gpu0"));
    }

    void testVpnSelectionAndPublicIpParsing() {
        const QList<VpnInterfaceCandidate> candidates{
            {QStringLiteral("lo"), QStringLiteral("lo"), {}, QStringLiteral("127.0.0.1"), true, true, false, true},
            {QStringLiteral("docker0"), QStringLiteral("docker0"), {}, QStringLiteral("172.17.0.1"), true, true, false, false},
            {QStringLiteral("tun0"), QStringLiteral("tun0"), QStringLiteral("tun"), QStringLiteral("10.9.0.2"), true, true, true, false},
            {QStringLiteral("wg0"), QStringLiteral("wg0"), QStringLiteral("wireguard"), QStringLiteral("10.8.0.5"), true, true, true, false},
        };
        const auto ranked = selectActiveVpns(candidates);
        QCOMPARE(ranked.size(), 2);
        QCOMPARE(ranked[0].interfaceName, QStringLiteral("wg0"));
        QCOMPARE(ranked[0].ipv4, QStringLiteral("10.8.0.5"));
        QCOMPARE(ranked[1].interfaceName, QStringLiteral("tun0"));

        const auto preferred = selectActiveVpn(candidates, QStringLiteral("tun0"));
        QCOMPARE(preferred.interfaceName, QStringLiteral("tun0"));

        QCOMPARE(parsePublicIpv4Response("203.0.113.42\n"), QStringLiteral("203.0.113.42"));
        QCOMPARE(parsePublicIpv4Response("192.168.1.10\n"), QString());
        QCOMPARE(parsePublicIpv4Response("127.0.0.1\n"), QString());
        QCOMPARE(parsePublicIpv4Response("not-an-ip\n"), QString());
        QCOMPARE(parsePublicIpv4Response("203.0.113.1 extra\n"), QString());
    }

    void testLinuxCpuTempAndNetDevType() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString zone0 = dir.filePath(QStringLiteral("thermal_zone0"));
        const QString zone1 = dir.filePath(QStringLiteral("thermal_zone1"));
        QVERIFY(QDir().mkpath(zone0));
        QVERIFY(QDir().mkpath(zone1));

        auto writeFile = [](const QString &path, const QByteArray &data) {
            QFile f(path);
            return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size();
        };
        QVERIFY(writeFile(zone0 + QStringLiteral("/type"), "acpitz\n"));
        QVERIFY(writeFile(zone0 + QStringLiteral("/temp"), "85000\n"));
        QVERIFY(writeFile(zone1 + QStringLiteral("/type"), "x86_pkg_temp\n"));
        QVERIFY(writeFile(zone1 + QStringLiteral("/temp"), "62500\n"));

        double tempC = 0.0;
        QVERIFY(readLinuxCpuTempCelsius(tempC, dir.path()));
        QCOMPARE(tempC, 62.5);

        const QString wgDir = dir.filePath(QStringLiteral("wg0"));
        QVERIFY(QDir().mkpath(wgDir));
        QVERIFY(writeFile(wgDir + QStringLiteral("/uevent"), "DEVTYPE=wireguard\nINTERFACE=wg0\n"));
        QCOMPARE(readLinuxNetDevType(QStringLiteral("wg0"), dir.path()), QStringLiteral("wireguard"));
        QCOMPARE(readLinuxNetDevType(QStringLiteral("../wg0"), dir.path()), QString());
    }
};

QTEST_GUILESS_MAIN(TelemetryTest)
#include "telemetry_test.moc"
