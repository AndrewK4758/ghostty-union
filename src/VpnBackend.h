#pragma once

#include "VpnTypes.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>

class IVpnBackend : public QObject {
    Q_OBJECT

public:
    explicit IVpnBackend(QObject *parent = nullptr) : QObject(parent) {}
    ~IVpnBackend() override = default;

    virtual void discoverProfilesAsync() = 0;
    virtual void setProfileActiveAsync(const QString &id, bool active) = 0;
    virtual QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList &interfaceNames) = 0;

Q_SIGNALS:
    void profilesDiscovered(const QList<VpnProfileEntry> &profiles, const QString &error);
    void profileOperationFinished(const QString &id, bool success, const QString &error);
};

class VpnBackendBase : public IVpnBackend {
    Q_OBJECT

public:
    explicit VpnBackendBase(QObject *parent = nullptr) : IVpnBackend(parent) {}

protected:
    using CommandCallback =
        std::function<void(const QString &stdOut, const QString &stdErr, int exitCode)>;

    void runCommandAsync(const QString &program,
                         const QStringList &arguments,
                         CommandCallback callback,
                         int timeoutMs = 20000) {
        auto *process = new QProcess(this);
        process->setProcessChannelMode(QProcess::SeparateChannels);

        auto *timer = new QTimer(process);
        timer->setSingleShot(true);

        auto completed = std::make_shared<bool>(false);
        const QPointer<QProcess> procPtr(process);
        const QPointer<QTimer> timerPtr(timer);

        auto finishOnce = [completed, procPtr, timerPtr, cb = std::move(callback)](
                              int exitCode, const QString &fallbackErr) {
            if (*completed) {
                return;
            }
            *completed = true;
            if (timerPtr) {
                timerPtr->stop();
            }
            QString out;
            QString err;
            if (procPtr) {
                out = QString::fromUtf8(procPtr->readAllStandardOutput());
                err = QString::fromUtf8(procPtr->readAllStandardError()).trimmed();
                if (exitCode != 0 && err.isEmpty()) {
                    err = fallbackErr.isEmpty() ? procPtr->errorString() : fallbackErr;
                }
                procPtr->deleteLater();
            } else if (exitCode != 0 && err.isEmpty()) {
                err = fallbackErr;
            }
            if (cb) {
                cb(out, err, exitCode);
            }
        };

        connect(process, &QProcess::finished, process,
                [finishOnce, procPtr](int exitCode, QProcess::ExitStatus exitStatus) {
                    const bool crashed = (exitStatus != QProcess::NormalExit);
                    const int normalized = crashed ? (exitCode == 0 ? -1 : exitCode) : exitCode;
                    const QString fallback = crashed && procPtr
                                                 ? procPtr->errorString()
                                                 : QString();
                    finishOnce(normalized, fallback);
                });

        connect(process, &QProcess::errorOccurred, process,
                [finishOnce, procPtr](QProcess::ProcessError /*error*/) {
                    const QString fallback = procPtr ? procPtr->errorString()
                                                     : QStringLiteral("Process error");
                    finishOnce(-1, fallback);
                });

        connect(timer, &QTimer::timeout, process,
                [finishOnce, procPtr, timeoutMs]() {
                    if (procPtr && procPtr->state() != QProcess::NotRunning) {
                        procPtr->kill();
                    }
                    finishOnce(-1, QStringLiteral("Command timed out after %1 ms").arg(timeoutMs));
                });

        timer->start(timeoutMs > 0 ? timeoutMs : 20000);
        process->start(program, arguments);
    }
};

class NullVpnBackend final : public VpnBackendBase {
    Q_OBJECT

public:
    explicit NullVpnBackend(QObject *parent = nullptr) : VpnBackendBase(parent) {}

    void discoverProfilesAsync() override {
        Q_EMIT profilesDiscovered({}, QStringLiteral("VPN management is unavailable on this platform."));
    }

    void setProfileActiveAsync(const QString &id, bool /*active*/) override {
        Q_EMIT profileOperationFinished(id, false, QStringLiteral("VPN management is unavailable on this platform."));
    }

    QHash<QString, VpnTrafficSample> sampleInterfaceCounters(
        const QStringList & /*interfaceNames*/) override {
        return {};
    }
};
