#pragma once

#include "VpnBackend.h"

class LinuxVpnBackend final : public VpnBackendBase {
    Q_OBJECT

public:
    explicit LinuxVpnBackend(QObject *parent = nullptr);

    void discoverProfilesAsync() override;
    void setProfileActiveAsync(const QString &id, bool active) override;
    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList &interfaceNames) override;
};
