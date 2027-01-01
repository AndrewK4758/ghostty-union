#pragma once

#include "QrCodeEncoder.h"

#include <QPointer>
#include <QString>
#include <QTimer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QPaintEvent;
class QPushButton;

namespace GhosttyUnionHandoff {

class MobileHandoffController;

/**
 * Solar Forge in-window modal overlay displaying a single-use Pairing URI v1 QR
 * code (pure-C++ QPainter rendering, 5-minute TTL countdown, zero secret logging),
 * relay URL, host name, paired devices list, and one-click Revoke Device.
 */
class MobilePairDialog final : public QWidget {
    Q_OBJECT

public:
    explicit MobilePairDialog(MobileHandoffController *controller, QWidget *parent = nullptr);
    ~MobilePairDialog() override;

    void open();
    void dismiss();
    void setPairingUriForDisplay(const QString &uri,
                                 const QString &relayUrl,
                                 const QString &hostName,
                                 int ttlSeconds);
    void refreshPairedDevices();

    [[nodiscard]] int remainingTtlSeconds() const noexcept { return m_remainingSeconds; }
    [[nodiscard]] bool hasActiveQr() const noexcept { return m_qrMatrix.isValid(); }
    [[nodiscard]] QListWidget *pairedDevicesList() const { return m_devicesList; }
    [[nodiscard]] QPushButton *revokeButton() const { return m_revokeBtn; }
    [[nodiscard]] QPushButton *generateButton() const { return m_generateBtn; }
    [[nodiscard]] QLabel *errorLabel() const { return m_errorLabel; }

Q_SIGNALS:
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    class QrDisplayWidget;

    void clearPairingDisplay() noexcept;
    void onGenerateClicked();
    void onRevokeClicked();
    void onCountdownTick();

    QPointer<MobileHandoffController> m_controller;
    QrMatrix m_qrMatrix;
    QString m_activeRelayUrl;
    QString m_activeHostName;
    int m_remainingSeconds = 0;
    bool m_pairRequested = false;
    QTimer m_ttlTimer;

    QrDisplayWidget *m_qrWidget = nullptr;
    QLabel *m_metaLabel = nullptr;
    QLabel *m_ttlLabel = nullptr;
    QLabel *m_errorLabel = nullptr;
    QListWidget *m_devicesList = nullptr;
    QLineEdit *m_deviceNameEdit = nullptr;
    QPushButton *m_generateBtn = nullptr;
    QPushButton *m_cancelPairBtn = nullptr;
    QPushButton *m_revokeBtn = nullptr;
    QPushButton *m_closeBtn = nullptr;
};

} // namespace GhosttyUnionHandoff
