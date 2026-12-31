#pragma once

#include <QByteArray>
#include <QObject>
#include <QPair>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace GhosttyUnionHandoff {

struct ShellLaunchPlan {
    QString program;
    QStringList argv;
    QVector<QPair<QString, QString>> env;
    QString cwd;
};

/**
 * Abstraction separating direct in-process PTY ownership (LocalEmbeddedBackend)
 * from persistent daemon-backed sessions (DaemonBackedSession).
 */
class TerminalBackend : public QObject {
    Q_OBJECT

public:
    enum class Kind : uint8_t {
        LocalEmbedded,
        DaemonBacked,
    };

    explicit TerminalBackend(QObject *parent = nullptr) : QObject(parent) {}
    ~TerminalBackend() override = default;

    [[nodiscard]] virtual Kind kind() const noexcept = 0;
    virtual bool start(const ShellLaunchPlan &plan,
                       const QString &paneId,
                       const QString &historyPath,
                       uint16_t cols,
                       uint16_t rows) = 0;
    virtual void stop(bool detachOnly) = 0;
    [[nodiscard]] virtual bool isActive() const noexcept = 0;
    virtual void writeBytes(const uint8_t *data, size_t len) = 0;
    virtual void resize(uint16_t cols, uint16_t rows, uint32_t xpixel, uint32_t ypixel) = 0;

    [[nodiscard]] virtual QString foregroundCwd() const = 0;
    [[nodiscard]] virtual bool isEchoOffCanonical() const = 0;

    [[nodiscard]] virtual bool isMobileLeased() const noexcept { return false; }
    [[nodiscard]] virtual uint64_t leaseEpoch() const noexcept { return 0; }
    [[nodiscard]] virtual QSize leasedDimensions() const noexcept { return {}; }
    [[nodiscard]] virtual QString leaseHolderDeviceId() const { return {}; }
    virtual void requestAcquireLease(uint16_t cols, uint16_t rows, bool force = false) {
        (void)cols;
        (void)rows;
        (void)force;
    }
    virtual void requestReleaseLease() {}
    virtual void retryAttachWithFormatter() {}

Q_SIGNALS:
    void outputReceived(const QByteArray &bytes);
    void snapshotReceived(uint8_t format, const QByteArray &bytes);
    void leaseStateChanged(bool mobileLeased,
                           uint64_t epoch,
                           uint16_t cols,
                           uint16_t rows,
                           const QString &holderDeviceId);
    void metadataUpdated(const QString &cwd, bool echoOffCanonical, uint8_t promptState);
    void exited(int exitCode);
    void daemonDisconnected();
    void errorOccurred(const QString &message);
};

/**
 * Default backend delegating to TerminalWidget's existing in-process PTY handles.
 * Keeps default behavior (session.daemon_enabled = false) completely unchanged.
 */
class LocalEmbeddedBackend final : public TerminalBackend {
    Q_OBJECT

public:
    struct Callbacks {
        std::function<bool()> isActive;
        std::function<void(const uint8_t *, size_t)> writeBytes;
        std::function<QString()> foregroundCwd;
        std::function<bool()> isEchoOffCanonical;
        std::function<void()> stop;
    };

    explicit LocalEmbeddedBackend(Callbacks callbacks, QObject *parent = nullptr);
    ~LocalEmbeddedBackend() override = default;

    [[nodiscard]] Kind kind() const noexcept override { return Kind::LocalEmbedded; }
    bool start(const ShellLaunchPlan &plan,
               const QString &paneId,
               const QString &historyPath,
               uint16_t cols,
               uint16_t rows) override;
    void stop(bool detachOnly) override;
    [[nodiscard]] bool isActive() const noexcept override;
    void writeBytes(const uint8_t *data, size_t len) override;
    void resize(uint16_t cols, uint16_t rows, uint32_t xpixel, uint32_t ypixel) override;
    [[nodiscard]] QString foregroundCwd() const override;
    [[nodiscard]] bool isEchoOffCanonical() const override;

private:
    Callbacks m_cb;
};

} // namespace GhosttyUnionHandoff
