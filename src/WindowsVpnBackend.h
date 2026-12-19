#pragma once

#include "VpnBackend.h"

class WindowsVpnBackend final : public VpnBackendBase {
    Q_OBJECT

public:
    explicit WindowsVpnBackend(QObject *parent = nullptr);

    void discoverProfilesAsync() override;
    void setProfileActiveAsync(const QString &id, bool active) override;
    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList &interfaceNames) override;
};
