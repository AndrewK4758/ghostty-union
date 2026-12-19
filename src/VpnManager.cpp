#include "VpnManager.h"

#if defined(Q_OS_LINUX)
#include "LinuxVpnBackend.h"
#elif defined(Q_OS_MACOS)
#include "MacOsVpnBackend.h"
#elif defined(Q_OS_WIN)
#include "WindowsVpnBackend.h"
#endif

#include <algorithm>

namespace {

IVpnBackend *createPlatformBackend(QObject *parent) {
#if defined(Q_OS_LINUX)
    return new LinuxVpnBackend(parent);
#elif defined(Q_OS_MACOS)
    return new MacOsVpnBackend(parent);
#elif defined(Q_OS_WIN)
    return new WindowsVpnBackend(parent);
#else
    return new NullVpnBackend(parent);
#endif
}

} // namespace

VpnManager::VpnManager(QObject *parent)
    : QObject(parent)
    , m_backend(createPlatformBackend(this)) {
    connectBackendSignals();
}

VpnManager::VpnManager(IVpnBackend *backend, QObject *parent)
    : QObject(parent)
    , m_backend(backend) {
    connectBackendSignals();
}

void VpnManager::connectBackendSignals() {
    if (!m_backend) {
        return;
    }
    connect(m_backend.data(), &IVpnBackend::profilesDiscovered,
            this, &VpnManager::onProfilesDiscovered);
    connect(m_backend.data(), &IVpnBackend::profileOperationFinished,
            this, &VpnManager::onProfileOperationFinished);
}

void VpnManager::refreshProfiles() {
    if (!m_backend) {
        return;
    }
    m_discovering = true;
    m_backend->discoverProfilesAsync();
}

void VpnManager::toggleProfile(const QString &id, bool active) {
    if (!isValidIdentifier(id)) {
        const QString msg = QStringLiteral("Invalid VPN profile identifier: %1").arg(id);
        m_lastError = msg;
        Q_EMIT errorOccurred(msg);
        return;
    }
    if (!m_backend) {
        return;
    }

    m_pendingToggles.insert(id);
    for (VpnProfileEntry &entry : m_profiles) {
        if (entry.id == id) {
            entry.state = active ? VpnProfileState::Connecting : VpnProfileState::Disconnecting;
            entry.lastError.clear();
            break;
        }
    }
    Q_EMIT profilesChanged();
    m_backend->setProfileActiveAsync(id, active);
}

void VpnManager::sampleTraffic(double intervalSec) {
    if (!m_backend) {
        return;
    }

    QStringList activeIfaces;
    QSet<QString> activeIds;
    for (const VpnProfileEntry &entry : m_profiles) {
        if (entry.isActive()) {
            activeIds.insert(entry.id);
            if (!entry.interfaceName.isEmpty() && !activeIfaces.contains(entry.interfaceName)) {
                activeIfaces.append(entry.interfaceName);
            }
        }
    }

    const QHash<QString, VpnTrafficSample> counters =
        activeIfaces.isEmpty() ? QHash<QString, VpnTrafficSample>{}
                               : m_backend->sampleInterfaceCounters(activeIfaces);

    for (auto it = m_lastSamples.begin(); it != m_lastSamples.end();) {
        if (!activeIds.contains(it.key())) {
            it = m_lastSamples.erase(it);
        } else {
            ++it;
        }
    }

    for (VpnProfileEntry &entry : m_profiles) {
        if (!entry.isActive() || entry.interfaceName.isEmpty()) {
            entry.rxBps = 0.0;
            entry.txBps = 0.0;
            continue;
        }
        const auto sampleIt = counters.constFind(entry.interfaceName);
        if (sampleIt == counters.cend() || !sampleIt->valid) {
            continue;
        }
        if (!m_lastSamples.contains(entry.id)) {
            entry.rxBytes = sampleIt->rxBytes;
            entry.txBytes = sampleIt->txBytes;
            entry.rxBps = 0.0;
            entry.txBps = 0.0;
            m_lastSamples.insert(entry.id, *sampleIt);
        } else {
            computeTrafficRates(entry, *sampleIt, intervalSec);
            m_lastSamples.insert(entry.id, *sampleIt);
        }
    }

    Q_EMIT trafficUpdated();
}

QHash<QString, VpnTrafficSample> VpnManager::sampleInterfaceCounters(
    const QStringList &interfaceNames) const {
    if (!m_backend || interfaceNames.isEmpty()) {
        return {};
    }
    return m_backend->sampleInterfaceCounters(interfaceNames);
}

QList<VpnProfileEntry> VpnManager::activeProfiles(const QString &preferredInterface) const {
    QList<VpnProfileEntry> active;
    for (const VpnProfileEntry &entry : m_profiles) {
        if (entry.isActive()) {
            active.append(entry);
        }
    }
    const QString pref = preferredInterface.trimmed();
    std::sort(active.begin(), active.end(),
              [&pref](const VpnProfileEntry &a, const VpnProfileEntry &b) {
                  if (!pref.isEmpty()) {
                      const bool aPref =
                          (a.interfaceName.compare(pref, Qt::CaseInsensitive) == 0 ||
                           a.displayName.compare(pref, Qt::CaseInsensitive) == 0 ||
                           a.id.compare(pref, Qt::CaseInsensitive) == 0);
                      const bool bPref =
                          (b.interfaceName.compare(pref, Qt::CaseInsensitive) == 0 ||
                           b.displayName.compare(pref, Qt::CaseInsensitive) == 0 ||
                           b.id.compare(pref, Qt::CaseInsensitive) == 0);
                      if (aPref != bPref) {
                          return aPref && !bPref;
                      }
                  }
                  const int cmp = QString::compare(a.displayName, b.displayName, Qt::CaseInsensitive);
                  if (cmp != 0) {
                      return cmp < 0;
                  }
                  return a.id < b.id;
              });
    return active;
}

void VpnManager::onProfilesDiscovered(const QList<VpnProfileEntry> &profiles,
                                      const QString &error) {
    m_discovering = false;
    QHash<QString, VpnProfileEntry> priorById;
    priorById.reserve(m_profiles.size());
    for (const VpnProfileEntry &entry : m_profiles) {
        priorById.insert(entry.id, entry);
    }

    QList<VpnProfileEntry> merged;
    merged.reserve(profiles.size());
    for (VpnProfileEntry next : profiles) {
        const auto priorIt = priorById.constFind(next.id);
        if (priorIt != priorById.cend()) {
            if (next.isActive() && priorIt->isActive()) {
                next.rxBytes = priorIt->rxBytes;
                next.txBytes = priorIt->txBytes;
                next.rxBps = priorIt->rxBps;
                next.txBps = priorIt->txBps;
            }
            if (m_pendingToggles.contains(next.id) &&
                (priorIt->state == VpnProfileState::Connecting ||
                 priorIt->state == VpnProfileState::Disconnecting)) {
                next.state = priorIt->state;
            }
        }
        merged.append(std::move(next));
    }

    m_profiles = std::move(merged);
    m_lastError = error.trimmed();
    if (!m_lastError.isEmpty()) {
        Q_EMIT errorOccurred(m_lastError);
    }
    Q_EMIT profilesChanged();
}

void VpnManager::onProfileOperationFinished(const QString &id,
                                            bool success,
                                            const QString &error) {
    m_pendingToggles.remove(id);
    if (!success) {
        const QString detail = error.trimmed().isEmpty()
                                   ? QStringLiteral("Operation failed")
                                   : error.trimmed();
        for (VpnProfileEntry &entry : m_profiles) {
            if (entry.id == id) {
                entry.state = VpnProfileState::Error;
                entry.lastError = detail;
                break;
            }
        }
        m_lastError = QStringLiteral("%1: %2").arg(id, detail);
        Q_EMIT profilesChanged();
        Q_EMIT errorOccurred(m_lastError);
        return;
    }

    m_lastError.clear();
    refreshProfiles();
}
