#pragma once

#include <QString>
#include <QtGlobal>

enum class VpnProfileState {
    Disconnected,
    Connecting,
    Connected,
    Disconnecting,
    Error,
};

struct VpnProfileEntry {
    QString id;
    QString displayName;
    QString interfaceName;
    QString ipv4;
    QString source;
    QString lastError;
    VpnProfileState state = VpnProfileState::Disconnected;
    bool toggleable = true;
    quint64 rxBytes = 0;
    quint64 txBytes = 0;
    double rxBps = 0.0;
    double txBps = 0.0;

    [[nodiscard]] bool isActive() const {
        return state == VpnProfileState::Connected;
    }

    bool operator==(const VpnProfileEntry &) const = default;
};

struct VpnTrafficSample {
    quint64 rxBytes = 0;
    quint64 txBytes = 0;
    bool valid = false;
};

struct VpnCardTunnelRow {
    QString name;
    QString interfaceName;
    QString ipv4;
    double rxBps = 0.0;
    double txBps = 0.0;
};
