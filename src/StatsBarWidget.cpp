#include "StatsBarWidget.h"
#include "StatsBarCards.h"
#include "StatsBarTelemetry.h"
#include "ThemePalette.h"
#include "VpnCardPainter.h"
#include "VpnManager.h"
#include "VpnPopupWidget.h"

#if GHOSTTY_UNION_USE_KSYSGUARD
#include <systemstats/DBusInterface.h>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#elif defined(Q_OS_WIN)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#elif defined(Q_OS_MACOS)
#include <ifaddrs.h>
#include <mach/mach.h>
#include <net/if.h>
#include <sys/sysctl.h>
#endif

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QLinearGradient>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

using namespace GhosttyUnionStatsUi;
using GhosttyUnionTelemetry::formatNetBytesPerSec;

namespace {

constexpr int kPublicIpPollMs = 300000;
constexpr int kPublicIpDebounceMs = 1500;
constexpr int kPublicIpTimeoutMs = 4000;
#if GHOSTTY_UNION_USE_KSYSGUARD
constexpr int kDbusDisconnectGraceMs = 2000;
#endif

constexpr const char *kPublicIpEndpoints[] = {
    "https://api4.ipify.org",
    "https://ipv4.icanhazip.com",
    "https://ifconfig.me/ip",
};
constexpr int kNumPublicIpEndpoints = static_cast<int>(std::size(kPublicIpEndpoints));

const QString kCpuUsageId = QStringLiteral("cpu/all/usage");
const QString kCpuTempId = QStringLiteral("cpu/all/maximumTemperature");
const QString kMemUsedId = QStringLiteral("memory/physical/used");
const QString kMemTotalId = QStringLiteral("memory/physical/total");
const QString kMemPercentId = QStringLiteral("memory/physical/usedPercent");
const QString kWlanIpId = QStringLiteral("network/wlan0/ipv4address");
const QString kNetDownId = QStringLiteral("network/all/download");
const QString kNetUpId = QStringLiteral("network/all/upload");

} // namespace

// Thin forwarders preserving the StatsBarWidget static API while delegating to GhosttyUnionTelemetry.
bool StatsBarWidget::isIntegratedGpuName(const QString &name) {
    return GhosttyUnionTelemetry::isIntegratedGpuName(name);
}

QString StatsBarWidget::formatGpuShortTag(const QString &name, int fallbackIndex) {
    return GhosttyUnionTelemetry::formatGpuShortTag(name, fallbackIndex);
}

QStringList StatsBarWidget::readConnectedNvidiaModelsFromProc(const QString &procRoot) {
    return GhosttyUnionTelemetry::readConnectedNvidiaModelsFromProc(procRoot);
}

bool StatsBarWidget::parseLinuxProcStat(const QByteArray &content, quint64 &idleTicks, quint64 &totalTicks) {
    return GhosttyUnionTelemetry::parseLinuxProcStat(content, idleTicks, totalTicks);
}

bool StatsBarWidget::parseLinuxMeminfo(const QByteArray &content, quint64 &usedBytes, quint64 &totalBytes) {
    return GhosttyUnionTelemetry::parseLinuxMeminfo(content, usedBytes, totalBytes);
}

bool StatsBarWidget::parseLinuxProcNetDev(const QByteArray &content, quint64 &rxBytes, quint64 &txBytes) {
    return GhosttyUnionTelemetry::parseLinuxProcNetDev(content, rxBytes, txBytes);
}

bool StatsBarWidget::readLinuxCpuTempCelsius(double &tempCelsius, const QString &thermalRoot) {
    return GhosttyUnionTelemetry::readLinuxCpuTempCelsius(tempCelsius, thermalRoot);
}

QList<StatsBarWidget::GpuDescriptor> StatsBarWidget::selectActiveGpus(
    const QList<GpuDescriptor> &candidates,
    const QStringList &connectedNvidiaModels,
    bool enforceNvidiaProcFilter) {
    return GhosttyUnionTelemetry::selectActiveGpus(candidates, connectedNvidiaModels, enforceNvidiaProcFilter);
}

#if GHOSTTY_UNION_USE_KSYSGUARD
StatsBarWidget::StatsBarWidget(QWidget *parent, bool startSensorsImmediately)
    : StatsBarWidget(parent, KSysGuard::SystemStats::ServiceName, startSensorsImmediately) {
}

StatsBarWidget::StatsBarWidget(QWidget *parent, const QString &dbusServiceName, bool startSensorsImmediately)
    : QWidget(parent)
    , m_dbusServiceName(dbusServiceName.isEmpty() ? KSysGuard::SystemStats::ServiceName : dbusServiceName)
    , m_baseSensorIds{kCpuUsageId, kCpuTempId,
                      kMemUsedId, kMemTotalId, kMemPercentId,
                      kWlanIpId, kNetDownId, kNetUpId} {
#else
StatsBarWidget::StatsBarWidget(QWidget *parent, bool startSensorsImmediately)
    : QWidget(parent)
    , m_baseSensorIds{kCpuUsageId, kCpuTempId,
                      kMemUsedId, kMemTotalId, kMemPercentId,
                      kWlanIpId, kNetDownId, kNetUpId} {
#endif
    setObjectName(QStringLiteral("StatsBarWidget"));
    setFixedHeight(kBarHeightPx);
    buildUi();

#if GHOSTTY_UNION_USE_KSYSGUARD
    qDBusRegisterMetaType<KSysGuard::SensorInfo>();
    qDBusRegisterMetaType<KSysGuard::SensorInfoMap>();
    qDBusRegisterMetaType<KSysGuard::SensorData>();
    qDBusRegisterMetaType<KSysGuard::SensorDataList>();

    m_dbusWatcher = new QDBusServiceWatcher(
        m_dbusServiceName,
        QDBusConnection::sessionBus(),
        QDBusServiceWatcher::WatchForOwnerChange,
        this);
    connect(m_dbusWatcher, &QDBusServiceWatcher::serviceOwnerChanged,
            this, &StatsBarWidget::onDbusServiceOwnerChanged);

    m_dbusDisconnectTimer = new QTimer(this);
    m_dbusDisconnectTimer->setSingleShot(true);
    m_dbusDisconnectTimer->setInterval(kDbusDisconnectGraceMs);
    connect(m_dbusDisconnectTimer, &QTimer::timeout,
            this, &StatsBarWidget::onDbusDisconnectGraceTimeout);

    if (startSensorsImmediately) {
        reconnectDbusInterface();
    }
#endif

    m_netAccess = new QNetworkAccessManager(this);

    m_clockTimer = new QTimer(this);
    m_clockTimer->setInterval(1000);
    connect(m_clockTimer, &QTimer::timeout, this, &StatsBarWidget::refreshVpnAndClock);

    m_publicIpTimer = new QTimer(this);
    m_publicIpTimer->setInterval(kPublicIpPollMs);
    connect(m_publicIpTimer, &QTimer::timeout, this, &StatsBarWidget::refreshPublicIp);

    m_publicIpDebounceTimer = new QTimer(this);
    m_publicIpDebounceTimer->setSingleShot(true);
    m_publicIpDebounceTimer->setInterval(kPublicIpDebounceMs);
    connect(m_publicIpDebounceTimer, &QTimer::timeout, this, &StatsBarWidget::refreshPublicIp);

    if (startSensorsImmediately) {
        refreshVpnAndClock();
        refreshDisplay();
        setSensorsEnabled(true);
    }
}

StatsBarWidget::~StatsBarWidget() {
    if (m_publicIpReply) {
        static_cast<void>(m_publicIpReply->disconnect(this));
        m_publicIpReply->abort();
        m_publicIpReply->deleteLater();
        m_publicIpReply.clear();
    }
#if GHOSTTY_UNION_USE_KSYSGUARD
    if (m_dbus && m_dbusServiceAvailable && m_dbus->isValid() && !m_subscribedSensorIds.isEmpty()) {
        m_dbus->unsubscribe(m_subscribedSensorIds);
    }
    m_subscribedSensorIds.clear();
#endif
}

void StatsBarWidget::paintEvent(QPaintEvent *event) {
    QPainter p(this);
    QLinearGradient barBg(0.0, 0.0, 0.0, static_cast<qreal>(height()));
    barBg.setColorAt(0.0, QColor(0x14, 0x13, 0x19));
    barBg.setColorAt(0.55, QColor(0x19, 0x18, 0x20));
    barBg.setColorAt(1.0, QColor(0x1E, 0x1D, 0x25));
    p.fillRect(rect(), barBg);

    // Subtle warm central Solar Forge ambient glow along the top rim
    QRadialGradient topAmbient(QPointF(width() * 0.5, 0.0), std::max(width() * 0.48, 220.0));
    topAmbient.setColorAt(0.0, QColor(255, 185, 0, 18));
    topAmbient.setColorAt(0.6, QColor(255, 120, 0, 7));
    topAmbient.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(rect(), topAmbient);

    // Subtle Solar Forge top hairline glow
    QLinearGradient topRibbon(0.0, 0.0, static_cast<qreal>(width()), 0.0);
    topRibbon.setColorAt(0.0, QColor(255, 211, 0, 14));
    topRibbon.setColorAt(0.35, QColor(255, 211, 0, 78));
    topRibbon.setColorAt(0.65, QColor(255, 152, 0, 62));
    topRibbon.setColorAt(1.0, QColor(255, 61, 0, 16));
    p.fillRect(0, 0, width(), 1, topRibbon);

    // Crisp bottom divider with warm center highlight
    QLinearGradient botLine(0.0, 0.0, static_cast<qreal>(width()), 0.0);
    botLine.setColorAt(0.0, QColor(GhosttyUnionTheme::kDividerHex));
    botLine.setColorAt(0.5, QColor(0x59, 0x4D, 0x3A));
    botLine.setColorAt(1.0, QColor(GhosttyUnionTheme::kDividerHex));
    p.fillRect(0, height() - 1, width(), 1, botLine);
    QWidget::paintEvent(event);
}

void StatsBarWidget::buildUi() {
    m_rowLayout = new EvenDeltaRowLayout(this);
    m_rowLayout->setContentsMargins(10, 5, 10, 5);
    m_rowLayout->setSpacing(8);

    m_valueFont = QFont(QStringLiteral("FiraCode Nerd Font SemBd"));
    m_valueFont.setStyleHint(QFont::Monospace);
    m_valueFont.setPointSizeF(9.0);

    m_tagFont = QFont(QStringLiteral("FiraCode Nerd Font SemBd"));
    m_tagFont.setStyleHint(QFont::Monospace);
    m_tagFont.setPointSizeF(7.8);
    m_tagFont.setBold(true);

    setFont(m_valueFont);

    m_cpuCard = new StatsCardWidget(StatsCardWidget::Mode::GaugeSpark, QStringLiteral("CPU"),
                                    m_valueFont, m_tagFont, this);
    m_cpuCard->setWidthSample(QStringLiteral("100% · 100°C"));
    m_cpuCard->setToolTip(QStringLiteral("CPU usage, max package temperature & 1Hz oscilloscope trend (ksystemstats)"));

    m_ramCard = new StatsCardWidget(StatsCardWidget::Mode::GaugeSpark, QStringLiteral("RAM"),
                                    m_valueFont, m_tagFont, this);
    m_ramCard->setWidthSample(QStringLiteral("99.9G · 100%"));
    m_ramCard->setToolTip(QStringLiteral("Physical RAM used (GiB & %) + 1Hz oscilloscope trend (ksystemstats)"));

    m_netCard = new StatsCardWidget(StatsCardWidget::Mode::NetDualSpark, QString(),
                                    m_valueFont, m_tagFont, this);
    m_netCard->setNetWidthSample(QStringLiteral("PRI 255.255.255.255"), QStringLiteral("↓999.9M/s"));
    updateNetToolTip();
    m_netCard->setOnClick([this](const QPoint &pos) -> QString {
        if (pos.y() < kNetRowSplitY) {
            if (m_lastPrivateIp.isEmpty()) {
                return {};
            }
            QApplication::clipboard()->setText(m_lastPrivateIp);
            return QStringLiteral("Copied Private IP!");
        }
        if (m_lastPublicIp.isEmpty()) {
            return {};
        }
        QApplication::clipboard()->setText(m_lastPublicIp);
        return QStringLiteral("Copied Public IP!");
    });

    m_vpnManager = new VpnManager(this);
    m_vpnPopup = new VpnPopupWidget(m_vpnManager, this);
    connectVpnManagerSignals();

    m_vpnCard = new StatsCardWidget(StatsCardWidget::Mode::VpnStatus, QString(),
                                    m_valueFont, m_tagFont, this);
    m_vpnCard->setWidthSample(QStringLiteral("192.168.100.100"));
    m_vpnCard->setToolTip(QStringLiteral("WireGuard VPN tunnels — click to open VPN menu"));
    m_vpnCard->setOnClick([this](const QPoint & /*pos*/) -> QString {
        if (!m_vpnPopup) {
            return {};
        }
        if (m_vpnPopup->isVisible()) {
            m_vpnPopup->hide();
        } else {
            if (m_vpnManager) {
                m_vpnManager->refreshProfiles();
            }
            m_vpnPopup->showAnchoredTo(m_vpnCard);
        }
        return {};
    });

    m_rowLayout->addWidget(m_cpuCard);
    m_rowLayout->addWidget(m_ramCard);
    m_rowLayout->addWidget(m_netCard);
    m_rowLayout->addWidget(m_vpnCard);

    QFont clockDateFont = m_valueFont;
    clockDateFont.setPointSizeF(8.3);

    QFont clockTimeFont = m_valueFont;
    clockTimeFont.setPointSizeF(12.8);
    clockTimeFont.setBold(true);

    m_clockPill = new ClockPillWidget(clockDateFont, clockTimeFont, this);
    m_clockPill->setToolTip(QStringLiteral("Local date & 1s clock"));
    m_rowLayout->addWidget(m_clockPill);

    m_lastProcNvidiaModels = readConnectedNvidiaModelsFromProc();
    if (!m_lastProcNvidiaModels.isEmpty()) {
        QList<GpuDescriptor> seeded;
        seeded.reserve(m_lastProcNvidiaModels.size());
        for (int i = 0; i < m_lastProcNvidiaModels.size(); ++i) {
            seeded.append(GpuDescriptor{
                QStringLiteral("gpu/gpu%1").arg(i),
                m_lastProcNvidiaModels[i],
                {},
                true,
            });
        }
        applyGpuDescriptors(selectActiveGpus(seeded, m_lastProcNvidiaModels, true));
    } else {
        applyGpuDescriptors({GpuDescriptor{QStringLiteral("gpu/gpu0"), QString(), QStringLiteral("GPU0"), false}});
    }
}

void StatsBarWidget::applyGpuDescriptors(const QList<GpuDescriptor> &gpus) {
    if (!m_rowLayout) {
        return;
    }

    QList<GpuCardEntry> oldPool = std::move(m_gpuEntries);
    m_gpuEntries.clear();
    for (const GpuCardEntry &old : oldPool) {
        if (old.card) {
            m_rowLayout->removeWidget(old.card);
        }
    }

    QList<GpuCardEntry> nextEntries;
    nextEntries.reserve(gpus.size());
    for (int i = 0; i < gpus.size(); ++i) {
        const GpuDescriptor &d = gpus[i];
        const QString tag = d.tag.isEmpty() ? formatGpuShortTag(d.name, i) : d.tag;
        const QString widthSample = d.hasPower
                                        ? QStringLiteral("100% · 100°C · 350W")
                                        : QStringLiteral("100% · 100°C");
        const QString displayName = d.name.isEmpty() ? tag : d.name;
        const QString tip = QStringLiteral("%1 — load, temperature%2 & 1Hz trend (ksystemstats)")
                                .arg(displayName, d.hasPower ? QStringLiteral(", power") : QString());

        StatsCardWidget *card = nullptr;
        for (int j = 0; j < oldPool.size(); ++j) {
            if (oldPool[j].prefix == d.prefix) {
                card = oldPool[j].card;
                oldPool.removeAt(j);
                break;
            }
        }
        if (card) {
            card->setTag(tag);
            card->setWidthSample(widthSample);
            card->setToolTip(tip);
        } else {
            card = new StatsCardWidget(StatsCardWidget::Mode::GaugeSpark, tag,
                                       m_valueFont, m_tagFont, this);
            card->setWidthSample(widthSample);
            card->setToolTip(tip);
        }
        card->show();

        GpuCardEntry entry;
        entry.prefix = d.prefix;
        entry.name = d.name;
        entry.tag = tag;
        entry.usageId = d.prefix + QStringLiteral("/usage");
        entry.tempId = d.prefix + QStringLiteral("/temperature");
        entry.powerId = d.prefix + QStringLiteral("/power");
        entry.nameId = d.prefix + QStringLiteral("/name");
        entry.hasPower = d.hasPower;
        entry.card = card;
        nextEntries.append(entry);
    }

    for (const GpuCardEntry &stale : oldPool) {
        if (stale.card) {
            stale.card->hide();
            stale.card->deleteLater();
        }
    }

    for (int i = 0; i < nextEntries.size(); ++i) {
        m_rowLayout->insertWidget(2 + i, nextEntries[i].card);
    }

    m_gpuEntries = std::move(nextEntries);
    m_rowLayout->invalidate();
    updateGeometry();
    update();
}

#if GHOSTTY_UNION_USE_KSYSGUARD
void StatsBarWidget::setDbusDisconnectGraceMsForTesting(int ms) {
    if (m_dbusDisconnectTimer) {
        m_dbusDisconnectTimer->setInterval(std::max(0, ms));
    }
}

void StatsBarWidget::reconnectDbusInterface() {
    ++m_dbusGeneration;
    if (m_dbus) {
        static_cast<void>(m_dbus->disconnect(this));
        m_dbus->deleteLater();
        m_dbus = nullptr;
    }
    m_subscribedSensorIds.clear();
    m_discoveryInFlight = false;
    m_discoveryPending = false;

    m_dbus = new KSysGuard::SystemStats::DBusInterface(
        m_dbusServiceName,
        KSysGuard::SystemStats::ObjectPath,
        QDBusConnection::sessionBus(),
        this);
    m_dbusServiceAvailable = m_dbus->isValid();
    if (m_dbusServiceAvailable) {
        m_dbusSeenAvailable = true;
        m_dbusActivationAttempted = false;
    }

    connect(m_dbus, &KSysGuard::SystemStats::DBusInterface::newSensorData,
            this, &StatsBarWidget::onNewSensorData);
    connect(m_dbus, &KSysGuard::SystemStats::DBusInterface::sensorAdded,
            this, [this](const QString &sensorId) {
                m_subscribedSensorIds.removeAll(sensorId);
                if (!m_testingGpusOverride && sensorId.startsWith(QLatin1String("gpu/gpu"))) {
                    discoverGpusFromDbus();
                    return;
                }
                if (!m_sensorsEnabled) {
                    return;
                }
                const bool isTracked =
                    m_baseSensorIds.contains(sensorId) ||
                    std::ranges::any_of(m_gpuEntries, [&sensorId](const GpuCardEntry &g) {
                        return sensorId == g.usageId ||
                               sensorId == g.tempId ||
                               (g.hasPower && sensorId == g.powerId);
                    });
                if (isTracked) {
                    syncSensorSubscriptions();
                }
            });
    connect(m_dbus, &KSysGuard::SystemStats::DBusInterface::sensorRemoved,
            this, [this](const QString &sensorId) {
                m_subscribedSensorIds.removeAll(sensorId);
                if (!m_testingGpusOverride && sensorId.startsWith(QLatin1String("gpu/gpu"))) {
                    discoverGpusFromDbus();
                }
            });
}

void StatsBarWidget::onDbusServiceOwnerChanged(const QString &serviceName,
                                               const QString & /*oldOwner*/,
                                               const QString &newOwner) {
    if (serviceName != m_dbusServiceName) {
        return;
    }
    if (newOwner.isEmpty()) {
        m_dbusServiceAvailable = false;
        ++m_dbusGeneration;
        m_subscribedSensorIds.clear();
        m_discoveryInFlight = false;
        m_discoveryPending = false;
        if (m_dbusDisconnectTimer && !m_dbusDisconnectTimer->isActive()) {
            m_dbusDisconnectTimer->start();
        }
        return;
    }

    if (m_dbusDisconnectTimer) {
        m_dbusDisconnectTimer->stop();
    }
    reconnectDbusInterface();
    if (m_sensorsEnabled) {
        syncSensorSubscriptions();
        if (!m_testingGpusOverride) {
            discoverGpusFromDbus();
        }
    }
}

void StatsBarWidget::requestDbusServiceActivationIfNeeded() {
    if (!m_sensorsEnabled || m_dbusServiceAvailable ||
        m_dbusActivationAttempted || QCoreApplication::closingDown()) {
        return;
    }
    const bool isDefaultService = (m_dbusServiceName == KSysGuard::SystemStats::ServiceName);
    if (!m_dbusSeenAvailable && !isDefaultService) {
        return;
    }
    m_dbusActivationAttempted = true;
    if (QDBusConnection bus = QDBusConnection::sessionBus(); bus.isConnected()) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("/org/freedesktop/DBus"),
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("StartServiceByName"));
        msg << m_dbusServiceName << 0u;
        bus.asyncCall(msg);
    }
}

void StatsBarWidget::onDbusDisconnectGraceTimeout() {
    if (m_dbusServiceAvailable) {
        return;
    }
    if (!m_values.isEmpty()) {
        m_values.clear();
        refreshDisplay();
    }
    requestDbusServiceActivationIfNeeded();
}
#endif

void StatsBarWidget::syncSensorSubscriptions() {
#if !GHOSTTY_UNION_USE_KSYSGUARD
    return;
#else
    QStringList desired = m_baseSensorIds;
    for (const GpuCardEntry &g : m_gpuEntries) {
        if (!g.usageId.isEmpty()) {
            desired.append(g.usageId);
        }
        if (!g.tempId.isEmpty()) {
            desired.append(g.tempId);
        }
        if (g.hasPower && !g.powerId.isEmpty()) {
            desired.append(g.powerId);
        }
    }
    desired.removeDuplicates();

    if (!m_dbus) {
        return;
    }

    if (!m_sensorsEnabled) {
        if (!m_subscribedSensorIds.isEmpty()) {
            if (m_dbusServiceAvailable && m_dbus->isValid()) {
                m_dbus->unsubscribe(m_subscribedSensorIds);
            }
            m_subscribedSensorIds.clear();
        }
        return;
    }

    if (!m_dbusServiceAvailable || !m_dbus->isValid()) {
        return;
    }

    QStringList toUnsub;
    for (const QString &id : m_subscribedSensorIds) {
        if (!desired.contains(id)) {
            toUnsub.append(id);
        }
    }
    if (!toUnsub.isEmpty()) {
        m_dbus->unsubscribe(toUnsub);
    }

    QStringList toSub;
    for (const QString &id : desired) {
        if (!m_subscribedSensorIds.contains(id)) {
            toSub.append(id);
        }
    }
    const quint64 gen = m_dbusGeneration;
    m_subscribedSensorIds = desired;

    if (!toSub.isEmpty()) {
        const auto *subWatcher = new QDBusPendingCallWatcher(m_dbus->subscribe(toSub), this);
        connect(subWatcher, &QDBusPendingCallWatcher::finished, this,
                [this, gen, toSub](QDBusPendingCallWatcher *w) {
                    const QDBusPendingReply<> subReply = *w;
                    w->deleteLater();
                    if (gen != m_dbusGeneration) {
                        return;
                    }
                    if (!subReply.isValid()) {
                        for (const QString &id : toSub) {
                            m_subscribedSensorIds.removeAll(id);
                        }
                    }
                });

        const auto *watcher = new QDBusPendingCallWatcher(m_dbus->sensorData(toSub), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, gen](QDBusPendingCallWatcher *w) {
                    const QDBusPendingReply<KSysGuard::SensorDataList> reply = *w;
                    w->deleteLater();
                    if (gen != m_dbusGeneration) {
                        return;
                    }
                    if (reply.isValid()) {
                        onNewSensorData(reply.value());
                    }
                });
    }
#endif
}

void StatsBarWidget::discoverGpusFromDbus() {
#if !GHOSTTY_UNION_USE_KSYSGUARD
#if defined(Q_OS_LINUX)
    if (m_testingGpusOverride) {
        return;
    }
    const QStringList procNvidia = readConnectedNvidiaModelsFromProc();
    m_lastProcNvidiaModels = procNvidia;
    if (!procNvidia.isEmpty()) {
        QList<GpuDescriptor> gpus;
        gpus.reserve(procNvidia.size());
        for (int i = 0; i < procNvidia.size(); ++i) {
            GpuDescriptor d;
            d.prefix = QStringLiteral("gpu/gpu%1").arg(i);
            d.name = procNvidia[i];
            d.tag = formatGpuShortTag(procNvidia[i], i);
            d.hasPower = true;
            gpus.append(d);
        }
        applyGpuDescriptors(gpus);
    }
#endif
    return;
#else
    if (!m_dbus || !m_dbusServiceAvailable || !m_dbus->isValid() || m_testingGpusOverride) {
        return;
    }
    if (m_discoveryInFlight) {
        m_discoveryPending = true;
        return;
    }
    m_discoveryInFlight = true;
    const quint64 gen = m_dbusGeneration;

    const auto *allWatcher = new QDBusPendingCallWatcher(m_dbus->allSensors(), this);
    connect(allWatcher, &QDBusPendingCallWatcher::finished, this, [this, gen](QDBusPendingCallWatcher *w) {
        const QDBusPendingReply<KSysGuard::SensorInfoMap> reply = *w;
        w->deleteLater();

        if (gen != m_dbusGeneration) {
            return;
        }

        if (!reply.isValid() || m_testingGpusOverride) {
            m_discoveryInFlight = false;
            const bool rerun = m_discoveryPending;
            m_discoveryPending = false;
            if (rerun && !m_testingGpusOverride) {
                discoverGpusFromDbus();
            }
            return;
        }

        struct GpuScan {
            QString prefix;
            bool hasName = false;
            bool hasUsage = false;
            bool hasTemp = false;
            bool hasPower = false;
        };

        static const QRegularExpression reGpu(QStringLiteral("^gpu/gpu(\\d+)/([A-Za-z0-9_]+)$"));
        QMap<int, GpuScan> byIndex;
        const KSysGuard::SensorInfoMap sensors = reply.value();
        for (auto it = sensors.cbegin(); it != sensors.cend(); ++it) {
            const QRegularExpressionMatch m = reGpu.match(it.key());
            if (!m.hasMatch()) {
                continue;
            }
            const int idx = m.captured(1).toInt();
            const QString leaf = m.captured(2);
            GpuScan &scan = byIndex[idx];
            if (scan.prefix.isEmpty()) {
                scan.prefix = QStringLiteral("gpu/gpu%1").arg(idx);
            }
            if (leaf == QLatin1String("name")) {
                scan.hasName = true;
            } else if (leaf == QLatin1String("usage")) {
                scan.hasUsage = true;
            } else if (leaf == QLatin1String("temperature")) {
                scan.hasTemp = true;
            } else if (leaf == QLatin1String("power")) {
                scan.hasPower = true;
            }
        }

        QList<GpuScan> found;
        QStringList queryIds;
        for (auto it = byIndex.cbegin(); it != byIndex.cend(); ++it) {
            const GpuScan &s = it.value();
            if (!s.hasUsage && !s.hasTemp && !s.hasName) {
                continue;
            }
            found.append(s);
            if (s.hasName) {
                queryIds.append(s.prefix + QStringLiteral("/name"));
            }
            if (s.hasUsage) {
                queryIds.append(s.prefix + QStringLiteral("/usage"));
            }
            if (s.hasTemp) {
                queryIds.append(s.prefix + QStringLiteral("/temperature"));
            }
            if (s.hasPower) {
                queryIds.append(s.prefix + QStringLiteral("/power"));
            }
        }

        if (queryIds.isEmpty() || !m_dbus || !m_dbusServiceAvailable || !m_dbus->isValid()) {
            m_discoveryInFlight = false;
            const bool rerun = m_discoveryPending;
            m_discoveryPending = false;
            if (rerun && !m_testingGpusOverride) {
                discoverGpusFromDbus();
            }
            return;
        }

        const auto *dataWatcher = new QDBusPendingCallWatcher(m_dbus->sensorData(queryIds), this);
        connect(dataWatcher, &QDBusPendingCallWatcher::finished, this, [this, gen, found](QDBusPendingCallWatcher *dw) {
            const QDBusPendingReply<KSysGuard::SensorDataList> dataReply = *dw;
            dw->deleteLater();

            if (gen != m_dbusGeneration) {
                return;
            }

            m_discoveryInFlight = false;
            const bool rerun = m_discoveryPending;
            m_discoveryPending = false;

            if (m_testingGpusOverride) {
                return;
            }

            if (dataReply.isValid()) {
                for (const KSysGuard::SensorData &item : dataReply.value()) {
                    m_values.insert(item.sensorProperty, item.payload);
                }
            }

            QList<GpuDescriptor> candidates;
            candidates.reserve(found.size());
            for (const auto &s : found) {
                GpuDescriptor desc;
                desc.prefix = s.prefix;
                desc.name = m_values.value(s.prefix + QStringLiteral("/name")).toString().trimmed();
                desc.hasPower = s.hasPower;
                candidates.append(desc);
            }

            QDir nvProcDir(QStringLiteral("/proc/driver/nvidia/gpus"));
            const bool nvDirExists = nvProcDir.exists();
            const QStringList nvSubdirs = nvDirExists
                                              ? nvProcDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)
                                              : QStringList{};
            m_lastProcNvidiaModels = nvDirExists ? readConnectedNvidiaModelsFromProc() : QStringList{};
            const bool enforceNvFilter = nvDirExists && (nvSubdirs.isEmpty() || !m_lastProcNvidiaModels.isEmpty());
            QList<GpuDescriptor> active = selectActiveGpus(candidates, m_lastProcNvidiaModels, enforceNvFilter);
            if (active.isEmpty()) {
                if (!m_lastProcNvidiaModels.isEmpty()) {
                    for (int i = 0; i < m_lastProcNvidiaModels.size(); ++i) {
                        active.append(GpuDescriptor{
                            QStringLiteral("gpu/gpu%1").arg(i),
                            m_lastProcNvidiaModels[i],
                            {},
                            true,
                        });
                    }
                    active = selectActiveGpus(active, m_lastProcNvidiaModels, true);
                } else {
                    active.append(GpuDescriptor{QStringLiteral("gpu/gpu0"), QString(), QStringLiteral("GPU0"), false});
                }
            }

            applyGpuDescriptors(active);
            syncSensorSubscriptions();
            refreshDisplay();

            if (rerun) {
                discoverGpusFromDbus();
            }
        });
    });
#endif
}

void StatsBarWidget::setGpusForTesting(const QList<GpuDescriptor> &gpus) {
    m_testingGpusOverride = true;
    applyGpuDescriptors(selectActiveGpus(gpus, {}, false));
    syncSensorSubscriptions();
    refreshDisplay();
}

int StatsBarWidget::publicIpPollIntervalMs() const {
    return m_publicIpTimer ? m_publicIpTimer->interval() : 0;
}

void StatsBarWidget::applyTelemetryConfig(const GhosttyUnionConfig::TelemetryConfig &cfg) {
    m_telemetryVisible = cfg.visible;
    m_publicIpEnabled = cfg.publicIp;
    m_configuredVpnInterface = cfg.vpnInterface.trimmed();

    if (m_publicIpTimer) {
        m_publicIpTimer->setInterval(std::clamp(cfg.publicIpIntervalSec, 30, 86400) * 1000);
    }

    if (!m_telemetryVisible || !m_publicIpEnabled) {
        if (m_publicIpTimer && m_publicIpTimer->isActive()) {
            m_publicIpTimer->stop();
        }
        if (m_publicIpDebounceTimer && m_publicIpDebounceTimer->isActive()) {
            m_publicIpDebounceTimer->stop();
        }
        if (m_publicIpReply) {
            static_cast<void>(m_publicIpReply->disconnect(this));
            m_publicIpReply->abort();
            m_publicIpReply->deleteLater();
            m_publicIpReply.clear();
        }
        if (!m_publicIpEnabled && !m_lastPublicIp.isEmpty()) {
            m_lastPublicIp.clear();
            updateNetToolTip();
        }
    }

    setVisible(m_telemetryVisible);
    if (!m_telemetryVisible) {
        setSensorsEnabled(false);
    } else if (m_sensorsEnabled) {
        if (m_publicIpEnabled && m_publicIpTimer && !m_publicIpTimer->isActive()) {
            m_publicIpTimer->start();
            if (m_lastPublicIp.isEmpty()) {
                refreshPublicIp();
            }
        }
        refreshVpnAndClock();
        refreshDisplay();
    }
}

void StatsBarWidget::setSensorsEnabled(bool enabled) {
    if (enabled && !m_telemetryVisible) {
        enabled = false;
    }
    m_sensorsEnabled = enabled;
#if GHOSTTY_UNION_USE_KSYSGUARD
    if (enabled && !m_dbus) {
        reconnectDbusInterface();
    }
#endif
    syncSensorSubscriptions();
    if (enabled && !m_testingGpusOverride) {
        discoverGpusFromDbus();
    }
#if GHOSTTY_UNION_USE_KSYSGUARD
    if (enabled && !m_dbusServiceAvailable &&
        (!m_dbusDisconnectTimer || !m_dbusDisconnectTimer->isActive())) {
        requestDbusServiceActivationIfNeeded();
    }
#endif

    if (enabled) {
        if (!m_clockTimer->isActive()) {
            m_clockTimer->start();
            refreshVpnAndClock();
            refreshDisplay();
        }
        if (m_publicIpEnabled && m_publicIpTimer && !m_publicIpTimer->isActive()) {
            m_publicIpTimer->start();
            if (m_lastPublicIp.isEmpty()) {
                refreshPublicIp();
            }
        }
    } else {
        if (m_clockTimer->isActive()) {
            m_clockTimer->stop();
        }
        if (m_publicIpTimer && m_publicIpTimer->isActive()) {
            m_publicIpTimer->stop();
        }
        if (m_publicIpDebounceTimer && m_publicIpDebounceTimer->isActive()) {
            m_publicIpDebounceTimer->stop();
        }
        if (m_publicIpReply) {
            static_cast<void>(m_publicIpReply->disconnect(this));
            m_publicIpReply->abort();
            m_publicIpReply->deleteLater();
            m_publicIpReply.clear();
        }
    }
}

#if GHOSTTY_UNION_USE_KSYSGUARD
void StatsBarWidget::onNewSensorData(const KSysGuard::SensorDataList &updates) {
    auto isTrackedSensor = [this](const QString &id) {
        if (m_baseSensorIds.contains(id) || m_subscribedSensorIds.contains(id)) {
            return true;
        }
        return std::ranges::any_of(m_gpuEntries, [&id](const GpuCardEntry &g) {
            return id == g.usageId || id == g.tempId || id == g.powerId || id == g.nameId;
        });
    };

    bool touched = false;
    for (const KSysGuard::SensorData &item : updates) {
        if (isTrackedSensor(item.sensorProperty)) {
            m_values.insert(item.sensorProperty, item.payload);
            touched = true;
        }
    }
    if (touched) {
        if (historySampleCount() == 0) {
            pushHistorySample();
        }
        refreshDisplay();
    }
}
#else
void StatsBarWidget::pollNativeSensors() {
    bool touched = false;

#if defined(Q_OS_WIN)
    // CPU utilization via GetSystemTimes delta
    FILETIME idleFt{}, kernelFt{}, userFt{};
    if (::GetSystemTimes(&idleFt, &kernelFt, &userFt)) {
        auto toU64 = [](const FILETIME &ft) -> quint64 {
            return (static_cast<quint64>(ft.dwHighDateTime) << 32) | static_cast<quint64>(ft.dwLowDateTime);
        };
        const quint64 idle = toU64(idleFt);
        const quint64 total = toU64(kernelFt) + toU64(userFt);
        if (m_hasPrevCpu && total > m_prevCpuTotal) {
            const quint64 dIdle = idle - m_prevCpuIdle;
            const quint64 dTotal = total - m_prevCpuTotal;
            const double busyPct = std::clamp(100.0 * static_cast<double>(dTotal - dIdle) / static_cast<double>(dTotal),
                                              0.0, 100.0);
            m_values.insert(kCpuUsageId, busyPct);
            touched = true;
        }
        m_prevCpuIdle = idle;
        m_prevCpuTotal = total;
        m_hasPrevCpu = true;
    }

    // RAM via GlobalMemoryStatusEx
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (::GlobalMemoryStatusEx(&mem) && mem.ullTotalPhys > 0) {
        const quint64 totalBytes = static_cast<quint64>(mem.ullTotalPhys);
        const quint64 usedBytes = totalBytes - static_cast<quint64>(mem.ullAvailPhys);
        const double pct = std::clamp(100.0 * static_cast<double>(usedBytes) / static_cast<double>(totalBytes),
                                      0.0, 100.0);
        m_values.insert(kMemTotalId, static_cast<double>(totalBytes));
        m_values.insert(kMemUsedId, static_cast<double>(usedBytes));
        m_values.insert(kMemPercentId, pct);
        touched = true;
    }

    // Network throughput via GetIfTable2
    PMIB_IF_TABLE2 ifTable = nullptr;
    if (::GetIfTable2(&ifTable) == NO_ERROR && ifTable) {
        quint64 rxBytes = 0;
        quint64 txBytes = 0;
        for (ULONG i = 0; i < ifTable->NumEntries; ++i) {
            const MIB_IF_ROW2 &row = ifTable->Table[i];
            if (row.OperStatus != IfOperStatusUp || row.Type == IF_TYPE_SOFTWARE_LOOPBACK) {
                continue;
            }
            if (!row.InterfaceAndOperStatusFlags.HardwareInterface) {
                continue;
            }
            rxBytes += static_cast<quint64>(row.InOctets);
            txBytes += static_cast<quint64>(row.OutOctets);
        }
        ::FreeMibTable(ifTable);

        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (m_hasPrevNet && nowMs > m_prevNetSampleMs) {
            const double dtSec = static_cast<double>(nowMs - m_prevNetSampleMs) / 1000.0;
            const double downBps = (rxBytes >= m_prevNetRxBytes)
                                       ? static_cast<double>(rxBytes - m_prevNetRxBytes) / dtSec
                                       : 0.0;
            const double upBps = (txBytes >= m_prevNetTxBytes)
                                     ? static_cast<double>(txBytes - m_prevNetTxBytes) / dtSec
                                     : 0.0;
            m_values.insert(kNetDownId, downBps);
            m_values.insert(kNetUpId, upBps);
            touched = true;
        }
        m_prevNetRxBytes = rxBytes;
        m_prevNetTxBytes = txBytes;
        m_prevNetSampleMs = nowMs;
        m_hasPrevNet = true;
    }
#elif defined(Q_OS_MACOS)
    // CPU utilization via Mach host_statistics delta
    host_cpu_load_info_data_t cpuInfo{};
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (::host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO,
                          reinterpret_cast<host_info_t>(&cpuInfo), &count) == KERN_SUCCESS) {
        const quint64 idle = static_cast<quint64>(cpuInfo.cpu_ticks[CPU_STATE_IDLE]);
        const quint64 total = static_cast<quint64>(cpuInfo.cpu_ticks[CPU_STATE_USER]) +
                              static_cast<quint64>(cpuInfo.cpu_ticks[CPU_STATE_SYSTEM]) +
                              static_cast<quint64>(cpuInfo.cpu_ticks[CPU_STATE_NICE]) +
                              idle;
        if (m_hasPrevCpu && total > m_prevCpuTotal) {
            const quint64 dIdle = idle - m_prevCpuIdle;
            const quint64 dTotal = total - m_prevCpuTotal;
            const double busyPct = std::clamp(100.0 * static_cast<double>(dTotal - dIdle) / static_cast<double>(dTotal),
                                              0.0, 100.0);
            m_values.insert(kCpuUsageId, busyPct);
            touched = true;
        }
        m_prevCpuIdle = idle;
        m_prevCpuTotal = total;
        m_hasPrevCpu = true;
    }

    // RAM via sysctl hw.memsize + Mach VM statistics
    uint64_t totalMem = 0;
    size_t memLen = sizeof(totalMem);
    vm_statistics64_data_t vmStats{};
    mach_msg_type_number_t vmCount = HOST_VM_INFO64_COUNT;
    if (::sysctlbyname("hw.memsize", &totalMem, &memLen, nullptr, 0) == 0 && totalMem > 0 &&
        ::host_statistics64(mach_host_self(), HOST_VM_INFO64,
                            reinterpret_cast<host_info64_t>(&vmStats), &vmCount) == KERN_SUCCESS) {
        const quint64 pageSize = static_cast<quint64>(vm_page_size);
        const quint64 usedBytes = (static_cast<quint64>(vmStats.active_count) +
                                   static_cast<quint64>(vmStats.wire_count) +
                                   static_cast<quint64>(vmStats.compressor_page_count)) * pageSize;
        const quint64 clampedUsed = std::min<quint64>(usedBytes, static_cast<quint64>(totalMem));
        const double pct = std::clamp(100.0 * static_cast<double>(clampedUsed) / static_cast<double>(totalMem),
                                      0.0, 100.0);
        m_values.insert(kMemTotalId, static_cast<double>(totalMem));
        m_values.insert(kMemUsedId, static_cast<double>(clampedUsed));
        m_values.insert(kMemPercentId, pct);
        touched = true;
    }

    // Network throughput via getifaddrs AF_LINK counters
    struct ifaddrs *ifap = nullptr;
    if (::getifaddrs(&ifap) == 0 && ifap) {
        quint64 rxBytes = 0;
        quint64 txBytes = 0;
        for (struct ifaddrs *ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_LINK || !ifa->ifa_data) {
                continue;
            }
            if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0) {
                continue;
            }
            const QString ifName = QString::fromLatin1(ifa->ifa_name);
            if (isVirtualOrTunnelInterface(ifName)) {
                continue;
            }
            const auto *ifData = static_cast<const struct if_data *>(ifa->ifa_data);
            rxBytes += static_cast<quint64>(ifData->ifi_ibytes);
            txBytes += static_cast<quint64>(ifData->ifi_obytes);
        }
        ::freeifaddrs(ifap);

        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (m_hasPrevNet && nowMs > m_prevNetSampleMs) {
            const double dtSec = static_cast<double>(nowMs - m_prevNetSampleMs) / 1000.0;
            const double downBps = (rxBytes >= m_prevNetRxBytes)
                                       ? static_cast<double>(rxBytes - m_prevNetRxBytes) / dtSec
                                       : 0.0;
            const double upBps = (txBytes >= m_prevNetTxBytes)
                                     ? static_cast<double>(txBytes - m_prevNetTxBytes) / dtSec
                                     : 0.0;
            m_values.insert(kNetDownId, downBps);
            m_values.insert(kNetUpId, upBps);
            touched = true;
        }
        m_prevNetRxBytes = rxBytes;
        m_prevNetTxBytes = txBytes;
        m_prevNetSampleMs = nowMs;
        m_hasPrevNet = true;
    }
#elif defined(Q_OS_LINUX)
    // CPU utilization via /proc/stat delta
    {
        QFile statFile(QStringLiteral("/proc/stat"));
        if (statFile.open(QIODevice::ReadOnly)) {
            quint64 idle = 0;
            quint64 total = 0;
            if (parseLinuxProcStat(statFile.readAll(), idle, total)) {
                if (m_hasPrevCpu && total > m_prevCpuTotal) {
                    const quint64 dTotal = total - m_prevCpuTotal;
                    const quint64 dIdle = (idle >= m_prevCpuIdle) ? (idle - m_prevCpuIdle) : 0;
                    const quint64 dBusy = (dTotal >= dIdle) ? (dTotal - dIdle) : 0;
                    const double busyPct = std::clamp(
                        100.0 * static_cast<double>(dBusy) / static_cast<double>(dTotal),
                        0.0, 100.0);
                    m_values.insert(kCpuUsageId, busyPct);
                    touched = true;
                }
                m_prevCpuIdle = idle;
                m_prevCpuTotal = total;
                m_hasPrevCpu = true;
            }
        }
    }

    // Best-effort CPU temperature via /sys/class/thermal
    {
        double tempC = 0.0;
        if (readLinuxCpuTempCelsius(tempC)) {
            m_values.insert(kCpuTempId, tempC);
            touched = true;
        }
    }

    // RAM via /proc/meminfo
    {
        QFile memFile(QStringLiteral("/proc/meminfo"));
        if (memFile.open(QIODevice::ReadOnly)) {
            quint64 usedBytes = 0;
            quint64 totalBytes = 0;
            if (parseLinuxMeminfo(memFile.readAll(), usedBytes, totalBytes) && totalBytes > 0) {
                const double pct = std::clamp(
                    100.0 * static_cast<double>(usedBytes) / static_cast<double>(totalBytes),
                    0.0, 100.0);
                m_values.insert(kMemTotalId, static_cast<double>(totalBytes));
                m_values.insert(kMemUsedId, static_cast<double>(usedBytes));
                m_values.insert(kMemPercentId, pct);
                touched = true;
            }
        }
    }

    // Network throughput via /proc/net/dev delta
    {
        QFile netFile(QStringLiteral("/proc/net/dev"));
        if (netFile.open(QIODevice::ReadOnly)) {
            quint64 rxBytes = 0;
            quint64 txBytes = 0;
            if (parseLinuxProcNetDev(netFile.readAll(), rxBytes, txBytes)) {
                const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
                if (m_hasPrevNet && nowMs > m_prevNetSampleMs) {
                    const double dtSec = static_cast<double>(nowMs - m_prevNetSampleMs) / 1000.0;
                    const double downBps = (rxBytes >= m_prevNetRxBytes)
                                               ? static_cast<double>(rxBytes - m_prevNetRxBytes) / dtSec
                                               : 0.0;
                    const double upBps = (txBytes >= m_prevNetTxBytes)
                                             ? static_cast<double>(txBytes - m_prevNetTxBytes) / dtSec
                                             : 0.0;
                    m_values.insert(kNetDownId, downBps);
                    m_values.insert(kNetUpId, upBps);
                    touched = true;
                }
                m_prevNetRxBytes = rxBytes;
                m_prevNetTxBytes = txBytes;
                m_prevNetSampleMs = nowMs;
                m_hasPrevNet = true;
            }
        }
    }
#endif

    if (touched) {
        refreshDisplay();
    }
}
#endif

void StatsBarWidget::pushHistorySample() {
    const double cpuPct = m_values.value(kCpuUsageId).toDouble();
    const double ramPct = m_values.value(kMemPercentId).toDouble();
    const double downBps = m_values.value(kNetDownId).isValid() ? m_values.value(kNetDownId).toDouble() : 0.0;
    const double upBps = m_values.value(kNetUpId).isValid() ? m_values.value(kNetUpId).toDouble() : 0.0;

    m_cpuCard->pushGaugeSample(cpuPct);
    m_ramCard->pushGaugeSample(ramPct);
    for (const GpuCardEntry &g : m_gpuEntries) {
        const double gpuPct = m_values.value(g.usageId).isValid() ? m_values.value(g.usageId).toDouble() : 0.0;
        g.card->pushGaugeSample(gpuPct);
    }
    m_netCard->pushNetSamples(downBps, upBps);
}

QString StatsBarWidget::formatPercentValue(const QString &sensorId) const {
    const QVariant v = m_values.value(sensorId);
    if (!v.isValid()) {
        return QStringLiteral("--%");
    }
    return QString::number(qRound(v.toDouble())) + QStringLiteral("%");
}

QString StatsBarWidget::formatTempValue(const QString &sensorId) const {
    const QVariant v = m_values.value(sensorId);
    if (!v.isValid()) {
        return QStringLiteral("--°C");
    }
    return QString::number(qRound(v.toDouble())) + QStringLiteral("°C");
}

QString StatsBarWidget::formatRateCompact(const QString &sensorId) const {
    const QVariant v = m_values.value(sensorId);
    if (!v.isValid()) {
        return QStringLiteral("0B/s");
    }
    return formatNetBytesPerSec(v.toDouble());
}

bool StatsBarWidget::isVirtualOrTunnelInterface(const QString &ifName) {
    return GhosttyUnionTelemetry::isVirtualOrTunnelInterface(ifName);
}

QString StatsBarWidget::readLinuxNetDevType(const QString &ifName, const QString &sysNetRoot) {
    return GhosttyUnionTelemetry::readLinuxNetDevType(ifName, sysNetRoot);
}

bool StatsBarWidget::isLinuxTunInterface(const QString &ifName, const QString &sysNetRoot) {
    return GhosttyUnionTelemetry::isLinuxTunInterface(ifName, sysNetRoot);
}

QList<StatsBarWidget::ActiveVpnInfo> StatsBarWidget::selectActiveVpns(
    const QList<VpnInterfaceCandidate> &candidates,
    const QString &preferredInterface) {
    return GhosttyUnionTelemetry::selectActiveVpns(candidates, preferredInterface);
}

StatsBarWidget::ActiveVpnInfo StatsBarWidget::selectActiveVpn(
    const QList<VpnInterfaceCandidate> &candidates,
    const QString &preferredInterface) {
    return GhosttyUnionTelemetry::selectActiveVpn(candidates, preferredInterface);
}

QList<StatsBarWidget::ActiveVpnInfo> StatsBarWidget::queryActiveVpns(const QString &preferredInterface) {
    return GhosttyUnionTelemetry::queryActiveVpns(preferredInterface);
}

StatsBarWidget::ActiveVpnInfo StatsBarWidget::queryActiveVpn(const QString &preferredInterface) {
    return GhosttyUnionTelemetry::queryActiveVpn(preferredInterface);
}

QString StatsBarWidget::queryIpv4ForInterface(const QString &ifName) {
    return GhosttyUnionTelemetry::queryIpv4ForInterface(ifName);
}

QString StatsBarWidget::queryPrimaryPrivateIpv4() {
    return GhosttyUnionTelemetry::queryPrimaryPrivateIpv4();
}

QString StatsBarWidget::parsePublicIpv4Response(const QByteArray &body) {
    return GhosttyUnionTelemetry::parsePublicIpv4Response(body);
}

void StatsBarWidget::setPublicIpForTesting(const QString &ip) {
    if (m_publicIpDebounceTimer) {
        m_publicIpDebounceTimer->stop();
    }
    if (m_publicIpTimer) {
        m_publicIpTimer->stop();
    }
    if (m_publicIpReply) {
        static_cast<void>(m_publicIpReply->disconnect(this));
        m_publicIpReply->abort();
        m_publicIpReply->deleteLater();
        m_publicIpReply.clear();
    }
    m_lastPublicIp = ip;
    refreshDisplay();
}

void StatsBarWidget::refreshPublicIp() {
    if (m_publicIpDebounceTimer && m_publicIpDebounceTimer->isActive()) {
        m_publicIpDebounceTimer->stop();
    }
    if (!m_publicIpEnabled || !m_telemetryVisible) {
        return;
    }
    requestPublicIpEndpoint(0);
}

void StatsBarWidget::requestPublicIpEndpoint(int endpointIndex) {
    if (m_publicIpReply) {
        static_cast<void>(m_publicIpReply->disconnect(this));
        m_publicIpReply->abort();
        m_publicIpReply->deleteLater();
        m_publicIpReply.clear();
    }
    if (!m_publicIpEnabled || !m_telemetryVisible) {
        return;
    }

    if (m_lastPrivateIp.isEmpty() && m_lastVpnIp.isEmpty()) {
        if (!m_lastPublicIp.isEmpty()) {
            m_lastPublicIp.clear();
            refreshDisplay();
        }
        return;
    }

    if (!m_netAccess || endpointIndex < 0 || endpointIndex >= kNumPublicIpEndpoints) {
        return;
    }

    QNetworkRequest req{QUrl(QString::fromLatin1(kPublicIpEndpoints[endpointIndex]))};
    req.setTransferTimeout(kPublicIpTimeoutMs);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("ghostty-union/" GHOSTTY_UNION_VERSION));

    ++m_publicIpRequestCount;
    QNetworkReply *reply = m_netAccess->get(req);
    m_publicIpReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, endpointIndex]() {
        if (m_publicIpReply == reply) {
            m_publicIpReply.clear();
        }
        QString parsed;
        if (reply->error() == QNetworkReply::NoError) {
            parsed = parsePublicIpv4Response(reply->readAll());
        }
        reply->deleteLater();

        if (!parsed.isEmpty()) {
            if (m_lastPublicIp != parsed) {
                m_lastPublicIp = parsed;
                refreshDisplay();
            } else {
                updateNetToolTip();
            }
        } else if (endpointIndex + 1 < kNumPublicIpEndpoints) {
            requestPublicIpEndpoint(endpointIndex + 1);
        }
    });
}

void StatsBarWidget::schedulePublicIpRefresh() {
    if (!m_publicIpEnabled || !m_telemetryVisible) {
        return;
    }
    if (m_lastPrivateIp != m_prevPublicIpTriggerPrivate ||
        m_lastVpnIp != m_prevPublicIpTriggerVpn ||
        m_lastVpnInterface != m_prevPublicIpTriggerVpnInterface) {
        m_prevPublicIpTriggerPrivate = m_lastPrivateIp;
        m_prevPublicIpTriggerVpn = m_lastVpnIp;
        m_prevPublicIpTriggerVpnInterface = m_lastVpnInterface;
        if (m_lastPrivateIp.isEmpty() && m_lastVpnIp.isEmpty()) {
            if (m_publicIpReply) {
                static_cast<void>(m_publicIpReply->disconnect(this));
                m_publicIpReply->abort();
                m_publicIpReply->deleteLater();
                m_publicIpReply.clear();
            }
            if (!m_lastPublicIp.isEmpty()) {
                m_lastPublicIp.clear();
                updateNetToolTip();
            }
            if (m_publicIpDebounceTimer) {
                m_publicIpDebounceTimer->stop();
            }
        } else if (m_publicIpTimer && m_publicIpTimer->isActive() && m_publicIpDebounceTimer) {
            m_publicIpDebounceTimer->start();
        }
    }
}

void StatsBarWidget::updateNetToolTip() const {
    if (!m_netCard) {
        return;
    }
    const QString pri = m_lastPrivateIp.isEmpty() ? QStringLiteral("offline") : m_lastPrivateIp;
    const QString pub = m_lastPublicIp.isEmpty() ? QStringLiteral("--") : m_lastPublicIp;
    m_netCard->setToolTip(QStringLiteral(
        "Private IPv4: %1\nPublic IPv4: %2\n"
        "DL (green) / UL (cyan) 1Hz sparklines — click top row to copy private IP, bottom row to copy public IP")
                              .arg(pri, pub));
}

void StatsBarWidget::connectVpnManagerSignals() {
    if (!m_vpnManager) {
        return;
    }
    connect(m_vpnManager, &VpnManager::profilesChanged, this, [this]() {
        if (!m_testingVpnOverride) {
            syncVpnCardFromState(queryActiveVpns(m_configuredVpnInterface));
        }
    });
    connect(m_vpnManager, &VpnManager::trafficUpdated, this, [this]() {
        if (!m_testingVpnOverride) {
            syncVpnCardFromState(queryActiveVpns(m_configuredVpnInterface));
        }
    });
}

VpnManager *StatsBarWidget::vpnManager() const {
    return m_vpnManager.data();
}

void StatsBarWidget::setVpnManager(VpnManager *manager) {
    if (m_vpnManager == manager) {
        return;
    }
    VpnManager *old = m_vpnManager.data();
    if (old) {
        disconnect(old, nullptr, this, nullptr);
    }
    m_vpnManager = manager;
    if (m_vpnPopup) {
        m_vpnPopup->setManager(manager);
    }
    if (old && old->parent() == this) {
        old->deleteLater();
    }
    connectVpnManagerSignals();
    if (!m_testingVpnOverride) {
        syncVpnCardFromState(queryActiveVpns(m_configuredVpnInterface));
    }
}

void StatsBarWidget::setVpnManagerForTesting(VpnManager *manager) {
    setVpnManager(manager);
}

StatsBarWidget::TelemetrySnapshot StatsBarWidget::telemetrySnapshot() const {
    TelemetrySnapshot snap;
    snap.cpuText = m_cpuCard ? m_cpuCard->summaryText() : QString();
    snap.ramText = m_ramCard ? m_ramCard->summaryText() : QString();
    snap.privateIp = m_lastPrivateIp;
    snap.publicIp = m_lastPublicIp;
    snap.vpnSummary = m_vpnCard ? m_vpnCard->summaryText() : QString();
    return snap;
}

void StatsBarWidget::setVpnTunnelsForTesting(const QList<VpnCardTunnelRow> &tunnels) {
    m_testingVpnOverride = true;
    if (tunnels.isEmpty()) {
        m_lastVpnIp.clear();
        m_lastVpnInterface.clear();
        m_vpnCard->setVpnTunnels({});
        m_vpnCard->setVpnData(QStringLiteral("VPN off"), false,
                              QColor(GhosttyUnionTheme::kDimTextHex));
    } else {
        m_lastVpnIp = tunnels.first().ipv4;
        m_lastVpnInterface = tunnels.first().interfaceName.isEmpty()
                                 ? tunnels.first().name
                                 : tunnels.first().interfaceName;
        m_vpnCard->setVpnTunnels(tunnels);
        m_vpnCard->setVpnData(QStringLiteral("VPN %1").arg(m_lastVpnIp), true,
                              QColor(GhosttyUnionTheme::kGreenHex), m_lastVpnInterface);
    }
}

void StatsBarWidget::syncVpnCardFromState(const QList<ActiveVpnInfo> &osVpns) {
    QList<VpnCardTunnelRow> rows;
    QStringList seenIfaces;
    const QString prefEnv = qEnvironmentVariable("GHOSTTY_UNION_VPN_INTERFACE").trimmed();
    const QString effectivePref = prefEnv.isEmpty() ? m_configuredVpnInterface.trimmed() : prefEnv;

    if (m_vpnManager) {
        for (const VpnProfileEntry &entry : m_vpnManager->activeProfiles(effectivePref)) {
            const QString key = (entry.interfaceName.isEmpty() ? entry.displayName : entry.interfaceName).toLower();
            if (!seenIfaces.contains(key)) {
                seenIfaces.append(key);
            }
            rows.append(VpnCardTunnelRow{
                entry.displayName,
                entry.interfaceName,
                entry.ipv4,
                entry.rxBps,
                entry.txBps,
            });
        }
    }

    for (const ActiveVpnInfo &info : osVpns) {
        const QString key = info.interfaceName.toLower();
        if (seenIfaces.contains(key)) {
            continue;
        }
        seenIfaces.append(key);
        rows.append(VpnCardTunnelRow{
            info.interfaceName,
            info.interfaceName,
            info.ipv4,
            m_externalVpnRxBps.value(info.interfaceName, 0.0),
            m_externalVpnTxBps.value(info.interfaceName, 0.0),
        });
    }

    if (!effectivePref.isEmpty() && rows.size() > 1) {
        std::stable_sort(rows.begin(), rows.end(),
                         [&effectivePref](const VpnCardTunnelRow &a, const VpnCardTunnelRow &b) {
                             const bool aPref =
                                 (a.interfaceName.compare(effectivePref, Qt::CaseInsensitive) == 0 ||
                                  a.name.compare(effectivePref, Qt::CaseInsensitive) == 0);
                             const bool bPref =
                                 (b.interfaceName.compare(effectivePref, Qt::CaseInsensitive) == 0 ||
                                  b.name.compare(effectivePref, Qt::CaseInsensitive) == 0);
                             return aPref && !bPref;
                         });
    }

    if (!rows.isEmpty()) {
        m_lastVpnIp = rows.first().ipv4;
        m_lastVpnInterface = !rows.first().interfaceName.isEmpty()
                                 ? rows.first().interfaceName
                                 : rows.first().name;
        m_vpnCard->setVpnTunnels(rows);
        m_vpnCard->setVpnData(QStringLiteral("VPN %1").arg(m_lastVpnIp), true,
                              QColor(GhosttyUnionTheme::kGreenHex), m_lastVpnInterface);
        QStringList tipLines;
        tipLines.append(QStringLiteral("Active VPN tunnels (%1) — click to open WireGuard menu:").arg(rows.size()));
        for (const VpnCardTunnelRow &r : rows) {
            tipLines.append(QStringLiteral("  %1 (%2): ↓%3 ↑%4")
                                .arg(r.name,
                                     r.ipv4.isEmpty() ? QStringLiteral("--") : r.ipv4,
                                     VpnCardPainter::formatRateCompact(r.rxBps),
                                     VpnCardPainter::formatRateCompact(r.txBps)));
        }
        m_vpnCard->setToolTip(tipLines.join(QLatin1Char('\n')));
    } else {
        m_lastVpnIp.clear();
        m_lastVpnInterface.clear();
        m_vpnCard->setVpnTunnels({});
        m_vpnCard->setVpnData(QStringLiteral("VPN off"), false,
                              QColor(GhosttyUnionTheme::kDimTextHex));
        m_vpnCard->setToolTip(
            QStringLiteral("WireGuard VPN — no active tunnel. Click to open VPN menu."));
    }
}

void StatsBarWidget::refreshVpnAndClock() {
    const QDateTime now = QDateTime::currentDateTime();
    m_clockPill->setDateTimeText(now.toString(QStringLiteral("ddd MMM d")),
                                 now.toString(QStringLiteral("HH:mm:ss")));

    if (!m_testingVpnOverride) {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        const double intervalSec = (m_lastVpnSampleMs > 0 && nowMs > m_lastVpnSampleMs)
                                       ? static_cast<double>(nowMs - m_lastVpnSampleMs) / 1000.0
                                       : 0.0;
        m_lastVpnSampleMs = nowMs;

        const QList<ActiveVpnInfo> osVpns = queryActiveVpns(m_configuredVpnInterface);
        if (m_vpnManager && !osVpns.isEmpty()) {
            QStringList ifaceNames;
            ifaceNames.reserve(osVpns.size());
            for (const ActiveVpnInfo &info : osVpns) {
                ifaceNames.append(info.interfaceName);
            }
            const QHash<QString, VpnTrafficSample> counters =
                m_vpnManager->sampleInterfaceCounters(ifaceNames);
            QHash<QString, VpnTrafficSample> nextSamples;
            QHash<QString, double> nextRxBps;
            QHash<QString, double> nextTxBps;
            for (const QString &ifName : ifaceNames) {
                const auto sampleIt = counters.constFind(ifName);
                if (sampleIt == counters.cend() || !sampleIt->valid) {
                    continue;
                }
                const auto prevIt = m_externalVpnSamples.constFind(ifName);
                if (prevIt != m_externalVpnSamples.cend() && prevIt->valid && intervalSec > 0.0) {
                    const quint64 rxDelta = (sampleIt->rxBytes >= prevIt->rxBytes)
                                                ? (sampleIt->rxBytes - prevIt->rxBytes)
                                                : 0ULL;
                    const quint64 txDelta = (sampleIt->txBytes >= prevIt->txBytes)
                                                ? (sampleIt->txBytes - prevIt->txBytes)
                                                : 0ULL;
                    nextRxBps.insert(ifName, static_cast<double>(rxDelta) / intervalSec);
                    nextTxBps.insert(ifName, static_cast<double>(txDelta) / intervalSec);
                } else {
                    nextRxBps.insert(ifName, 0.0);
                    nextTxBps.insert(ifName, 0.0);
                }
                nextSamples.insert(ifName, *sampleIt);
            }
            m_externalVpnSamples = std::move(nextSamples);
            m_externalVpnRxBps = std::move(nextRxBps);
            m_externalVpnTxBps = std::move(nextTxBps);
        } else {
            m_externalVpnSamples.clear();
            m_externalVpnRxBps.clear();
            m_externalVpnTxBps.clear();
        }
        if (m_vpnManager && intervalSec > 0.0 && !m_vpnManager->activeProfiles().isEmpty()) {
            m_vpnManager->sampleTraffic(intervalSec);
        }
        syncVpnCardFromState(osVpns);
    }
    schedulePublicIpRefresh();

#if GHOSTTY_UNION_USE_KSYSGUARD
    if (m_sensorsEnabled && m_dbusServiceAvailable && !m_testingGpusOverride &&
        QDir(QStringLiteral("/proc/driver/nvidia/gpus")).exists()) {
        const QStringList curNvidia = readConnectedNvidiaModelsFromProc();
        if (curNvidia != m_lastProcNvidiaModels) {
            m_lastProcNvidiaModels = curNvidia;
            discoverGpusFromDbus();
        }
    }

    if (m_dbusServiceAvailable && !m_values.isEmpty()) {
        pushHistorySample();
    }
#else
    if (m_sensorsEnabled) {
#if defined(Q_OS_LINUX)
        if (!m_testingGpusOverride && QDir(QStringLiteral("/proc/driver/nvidia/gpus")).exists()) {
            const QStringList curNvidia = readConnectedNvidiaModelsFromProc();
            if (curNvidia != m_lastProcNvidiaModels) {
                discoverGpusFromDbus();
            }
        }
#endif
        pollNativeSensors();
    }

    if (!m_values.isEmpty()) {
        pushHistorySample();
    }
#endif
}

void StatsBarWidget::refreshDisplay() {
    // CPU
    const double cpuPct = m_values.value(kCpuUsageId).isValid() ? m_values.value(kCpuUsageId).toDouble() : 0.0;
    const double cpuTemp = m_values.value(kCpuTempId).isValid() ? m_values.value(kCpuTempId).toDouble() : 0.0;
    QColor cpuAccent(GhosttyUnionTheme::kGoldHex);
    if (cpuPct >= 85.0 || cpuTemp >= 88.0) {
        cpuAccent = QColor(GhosttyUnionTheme::kRedOrangeHex);
    } else if (cpuPct >= 70.0 || cpuTemp >= 78.0) {
        cpuAccent = QColor(GhosttyUnionTheme::kAmberHex);
    }
    m_cpuCard->setGaugeData(
        QStringLiteral("%1 · %2").arg(formatPercentValue(kCpuUsageId), formatTempValue(kCpuTempId)),
        cpuPct, cpuAccent);

    // RAM (GiB used + %)
    const QVariant usedVar = m_values.value(kMemUsedId);
    const QVariant pctVar = m_values.value(kMemPercentId);
    const double ramPct = pctVar.isValid() ? pctVar.toDouble() : 0.0;
    QColor ramAccent(GhosttyUnionTheme::kTealHex);
    if (ramPct >= 88.0) {
        ramAccent = QColor(GhosttyUnionTheme::kRedOrangeHex);
    } else if (ramPct >= 75.0) {
        ramAccent = QColor(GhosttyUnionTheme::kAmberHex);
    }
    QString ramText = formatPercentValue(kMemPercentId);
    if (usedVar.isValid()) {
        const double gib = usedVar.toDouble() / (1024.0 * 1024.0 * 1024.0);
        if (std::isfinite(gib) && gib >= 0.0) {
            ramText = QStringLiteral("%1G · %2").arg(QString::number(gib, 'f', 1), formatPercentValue(kMemPercentId));
        }
    }
    m_ramCard->setGaugeData(ramText, ramPct, ramAccent);

    // GPUs (1..N dynamically enumerated)
    for (const GpuCardEntry &g : m_gpuEntries) {
        const QVariant gpuVal = m_values.value(g.usageId);
        const QVariant tempVal = m_values.value(g.tempId);
        if (gpuVal.isValid() || tempVal.isValid()) {
            const double gpuPct = gpuVal.isValid() ? gpuVal.toDouble() : 0.0;
            const double gpuTemp = tempVal.isValid() ? tempVal.toDouble() : 0.0;
            QColor gpuAccent(GhosttyUnionTheme::kGreenHex);
            if (gpuPct >= 85.0 || gpuTemp >= 88.0) {
                gpuAccent = QColor(GhosttyUnionTheme::kRedOrangeHex);
            } else if (gpuPct >= 50.0 || gpuTemp >= 78.0) {
                gpuAccent = QColor(GhosttyUnionTheme::kGoldHex);
            }
            const QVariant pwrVal = g.hasPower ? m_values.value(g.powerId) : QVariant();
            const QString pwr = pwrVal.isValid()
                                    ? QStringLiteral(" · %1W").arg(qRound(pwrVal.toDouble()))
                                    : QString();
            g.card->setGaugeData(
                QStringLiteral("%1 · %2%3").arg(formatPercentValue(g.usageId), formatTempValue(g.tempId), pwr),
                gpuPct, gpuAccent);
        } else {
            g.card->setGaugeData(QStringLiteral("idle"), 0.0, QColor(GhosttyUnionTheme::kDimTextHex));
        }
    }

    // Network
    QString privateIp = m_values.value(kWlanIpId).toString();
    if (privateIp.isEmpty()) {
        privateIp = queryPrimaryPrivateIpv4();
    }
    m_lastPrivateIp = privateIp;
    const QString priPart = privateIp.isEmpty() ? QStringLiteral("offline") : privateIp;
    const QString pubPart = m_lastPublicIp.isEmpty() ? QStringLiteral("--") : m_lastPublicIp;
    m_netCard->setNetData(priPart, pubPart,
                          QStringLiteral("↓%1").arg(formatRateCompact(kNetDownId)),
                          QStringLiteral("↑%1").arg(formatRateCompact(kNetUpId)));
    updateNetToolTip();
    schedulePublicIpRefresh();
}

QStringList StatsBarWidget::gpuTags() const {
    QStringList tags;
    tags.reserve(m_gpuEntries.size());
    for (const GpuCardEntry &g : m_gpuEntries) {
        tags.append(g.tag);
    }
    return tags;
}

QStringList StatsBarWidget::summaryTexts() const {
    QStringList out;
    out.reserve(4 + m_gpuEntries.size());
    out.append(m_cpuCard->summaryText());
    out.append(m_ramCard->summaryText());
    for (const GpuCardEntry &g : m_gpuEntries) {
        out.append(g.card->summaryText());
    }
    out.append(m_netCard->summaryText());
    out.append(m_vpnCard->summaryText());
    return out;
}

int StatsBarWidget::historySampleCount() const {
    return m_cpuCard ? m_cpuCard->sampleCount() : 0;
}
