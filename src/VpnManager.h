#pragma once

#include "VpnBackend.h"
#include "VpnTypes.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>

class VpnManager final : public QObject {
    Q_OBJECT

public:
    explicit VpnManager(QObject *parent = nullptr);
    explicit VpnManager(IVpnBackend *backend, QObject *parent = nullptr);
    ~VpnManager() override = default;

    void refreshProfiles();
    void toggleProfile(const QString &id, bool active);
    void sampleTraffic(double intervalSec = 1.0);
    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList &interfaceNames) const;

    [[nodiscard]] const QList<VpnProfileEntry> &profiles() const { return m_profiles; }
    [[nodiscard]] QList<VpnProfileEntry> activeProfiles(
        const QString &preferredInterface = QString()) const;
    [[nodiscard]] QString lastError() const { return m_lastError; }
    [[nodiscard]] bool isDiscovering() const { return m_discovering; }

    static bool isValidIdentifier(const QString &id);
    static void computeTrafficRates(VpnProfileEntry &entry,
                                    const VpnTrafficSample &sample,
                                    double intervalSec);

    // Cross-platform pure C++ parsers & argv builders (compiled unconditionally for tests)
    static QList<VpnProfileEntry> parseNmcliConnections(const QString &output);
    static QHash<QString, VpnTrafficSample> parseLinuxProcNetDevForInterfaces(
        const QByteArray &content,
        const QStringList &ifaces);
    static QStringList buildLinuxToggleArgs(const QString &id, bool active);

    static QList<VpnProfileEntry> parseMacScutilNcList(const QString &output);
    static QStringList parseConfFilenames(const QStringList &filePaths);
    static QStringList buildMacScutilToggleArgs(const QString &serviceName, bool active);

    static QList<VpnProfileEntry> parseWindowsScQueryServices(const QString &output);
    static QStringList buildWindowsToggleArgs(const QString &profileName, bool active);

Q_SIGNALS:
    void profilesChanged();
    void trafficUpdated();
    void errorOccurred(const QString &error);

private Q_SLOTS:
    void onProfilesDiscovered(const QList<VpnProfileEntry> &profiles, const QString &error);
    void onProfileOperationFinished(const QString &id, bool success, const QString &error);

private:
    void connectBackendSignals();

    QPointer<IVpnBackend> m_backend;
    QList<VpnProfileEntry> m_profiles;
    QHash<QString, VpnTrafficSample> m_lastSamples;
    QSet<QString> m_pendingToggles;
    QString m_lastError;
    bool m_discovering = false;
};
