#include "MobilePairDialog.h"
#include "MobileHandoffController.h"
#include "WorkspaceModalTheme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "ghostty_union_proto/CryptoUtil.h"
#endif

namespace GhosttyUnionHandoff {

class MobilePairDialog::QrDisplayWidget final : public QWidget {
public:
    explicit QrDisplayWidget(QWidget *parent = nullptr) : QWidget(parent) {
        setMinimumSize(228, 228);
        setMaximumSize(268, 268);
        setObjectName(QStringLiteral("mobilePairQrCanvas"));
    }

    void setMatrix(const QrMatrix &m) {
        m_matrix = m;
        update();
    }

    void clear() {
        m_matrix.wipe();
        update();
    }
    ~QrDisplayWidget() override { m_matrix.wipe(); }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x14, 0x13, 0x1A));
        if (m_matrix.isValid()) {
            paintQrCode(p, rect().adjusted(6, 6, -6, -6), m_matrix);
        } else {
            p.setPen(QColor(0x9C, 0x99, 0xAD));
            p.drawRect(rect().adjusted(6, 6, -7, -7));
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("No active pairing code"));
        }
    }

private:
    QrMatrix m_matrix;
};

MobilePairDialog::MobilePairDialog(MobileHandoffController *controller, QWidget *parent)
    : QWidget(parent), m_controller(controller) {
    setObjectName(QStringLiteral("mobilePairModalOverlay"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_StyledBackground, false);
    hide();

    auto *outer = new QVBoxLayout(this);
    outer->setAlignment(Qt::AlignCenter);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("mobilePairCard"));
    card->setMinimumWidth(560);
    card->setMaximumWidth(640);
    card->setStyleSheet(GhosttyUnionWorkspace::workspaceModalStyleSheet(
        "mobilePairCard", "mobilePairTitle", "mobilePairError",
        "QPushButton#mobilePairGenerateButton", "QPushButton#mobilePairRevokeButton"));
    outer->addWidget(card);

    auto *root = new QVBoxLayout(card);
    root->setContentsMargins(20, 18, 20, 18);
    root->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("Pair Mobile Device"), card);
    title->setObjectName(QStringLiteral("mobilePairTitle"));
    root->addWidget(title);

    auto *body = new QHBoxLayout();
    body->setSpacing(16);

    auto *qrCol = new QVBoxLayout();
    m_qrWidget = new QrDisplayWidget(card);
    qrCol->addWidget(m_qrWidget, 0, Qt::AlignHCenter);

    m_ttlLabel = new QLabel(QStringLiteral("Click \"Generate QR\" to start a 5-minute pairing."), card);
    m_ttlLabel->setObjectName(QStringLiteral("mobilePairTtlLabel"));
    m_ttlLabel->setWordWrap(true);
    m_ttlLabel->setAlignment(Qt::AlignCenter);
    qrCol->addWidget(m_ttlLabel);

    m_metaLabel = new QLabel(card);
    m_metaLabel->setObjectName(QStringLiteral("mobilePairMetaLabel"));
    m_metaLabel->setWordWrap(true);
    qrCol->addWidget(m_metaLabel);
    body->addLayout(qrCol, 0);

    auto *devCol = new QVBoxLayout();
    auto *devHdr = new QLabel(QStringLiteral("Paired Devices"), card);
    devCol->addWidget(devHdr);
    m_devicesList = new QListWidget(card);
    m_devicesList->setObjectName(QStringLiteral("mobilePairedDevicesList"));
    m_devicesList->setMinimumHeight(180);
    devCol->addWidget(m_devicesList, 1);

    m_revokeBtn = GhosttyUnionWorkspace::makeModalButton("Revoke Device", "mobilePairRevokeButton", card);
    m_revokeBtn->setEnabled(false);
    connect(m_revokeBtn, &QPushButton::clicked, this, &MobilePairDialog::onRevokeClicked);
    connect(m_devicesList, &QListWidget::currentRowChanged, this,
            [this](int row) { m_revokeBtn->setEnabled(row >= 0); });
    devCol->addWidget(m_revokeBtn);
    body->addLayout(devCol, 1);
    root->addLayout(body);

    auto *nameRow = new QHBoxLayout();
    auto *nameLbl = new QLabel(QStringLiteral("Device name:"), card);
    m_deviceNameEdit = new QLineEdit(card);
    m_deviceNameEdit->setObjectName(QStringLiteral("mobilePairDeviceNameEdit"));
    m_deviceNameEdit->setPlaceholderText(QStringLiteral("Android Phone"));
    m_deviceNameEdit->setText(QStringLiteral("Android Phone"));
    nameRow->addWidget(nameLbl);
    nameRow->addWidget(m_deviceNameEdit, 1);
    root->addLayout(nameRow);

    m_errorLabel = new QLabel(card);
    m_errorLabel->setObjectName(QStringLiteral("mobilePairError"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->hide();
    root->addWidget(m_errorLabel);

    m_generateBtn = GhosttyUnionWorkspace::makeModalButton("Generate QR", "mobilePairGenerateButton", card);
    m_cancelPairBtn = GhosttyUnionWorkspace::makeModalButton("Cancel Pairing", "mobilePairCancelButton", card);
    m_closeBtn = GhosttyUnionWorkspace::makeModalButton("Close", "mobilePairCloseButton", card);
    m_cancelPairBtn->setEnabled(false);
    connect(m_generateBtn, &QPushButton::clicked, this, &MobilePairDialog::onGenerateClicked);
    connect(m_cancelPairBtn, &QPushButton::clicked, this, [this]() {
        if (m_controller) m_controller->cancelPairing();
        clearPairingDisplay();
    });
    connect(m_closeBtn, &QPushButton::clicked, this, &MobilePairDialog::dismiss);
    GhosttyUnionWorkspace::addModalButtonRow(root, {m_generateBtn, m_cancelPairBtn, m_closeBtn}, 8);

    m_ttlTimer.setInterval(1000);
    connect(&m_ttlTimer, &QTimer::timeout, this, &MobilePairDialog::onCountdownTick);

    if (m_controller) {
        connect(m_controller, &MobileHandoffController::pairingUriReady,
                this, &MobilePairDialog::setPairingUriForDisplay);
        connect(m_controller, &MobileHandoffController::pairingFailed, this, [this](const QString &msg) {
            clearPairingDisplay();
            m_errorLabel->setText(msg);
            m_errorLabel->show();
        });
        connect(m_controller, &MobileHandoffController::pairingCompleted, this,
                [this](const QString & /*id*/, const QString &name) {
                    clearPairingDisplay();
                    refreshPairedDevices();
                    m_ttlLabel->setText(QStringLiteral("Paired \"%1\".").arg(name));
                });
        connect(m_controller, &MobileHandoffController::pairedDevicesChanged,
                this, &MobilePairDialog::refreshPairedDevices);
    }
}

MobilePairDialog::~MobilePairDialog() {
    clearPairingDisplay();
}

void MobilePairDialog::open() {
    m_errorLabel->hide();
    m_errorLabel->clear();
    refreshPairedDevices();
    if (m_controller) {
        const QString url = m_controller->activeRelayUrl();
        const QString host = m_controller->localHostDisplayName();
        m_metaLabel->setText(
            QStringLiteral("Host: %1\nRelay: %2")
                .arg(host, url.isEmpty() ? QStringLiteral("(unconfigured)") : url));
    }
    show();
    raise();
    setFocus();
}

void MobilePairDialog::dismiss() {
    if (m_pairRequested || m_ttlTimer.isActive() || m_qrMatrix.isValid()) {
        if (m_controller) m_controller->cancelPairing();
    }
    clearPairingDisplay();
    hide();
    Q_EMIT closed();
}

void MobilePairDialog::clearPairingDisplay() noexcept {
    m_ttlTimer.stop();
    m_remainingSeconds = 0;
    m_pairRequested = false;
    m_qrMatrix.wipe();
    if (m_qrWidget) m_qrWidget->clear();
    m_activeRelayUrl.clear();
    m_activeHostName.clear();
    if (m_cancelPairBtn) m_cancelPairBtn->setEnabled(false);
    if (m_ttlLabel) {
        m_ttlLabel->setText(QStringLiteral("Click \"Generate QR\" to start a 5-minute pairing."));
    }
}

void MobilePairDialog::setPairingUriForDisplay(const QString &uri,
                                               const QString &relayUrl,
                                               const QString &hostName,
                                               int ttlSeconds) {
    if (!isVisible()) {
        if (m_controller) m_controller->cancelPairing();
        clearPairingDisplay();
        return;
    }
    QByteArray utf8 = uri.toUtf8();
    const QrMatrix matrix = encodeQrByteMode(utf8);
#if GHOSTTY_UNION_HAS_HANDOFF
    if (!utf8.isEmpty()) {
        ghostty_union::proto::secureZero(utf8.data(), static_cast<size_t>(utf8.size()));
    }
#else
    utf8.fill('\0');
#endif
    if (!matrix.isValid()) {
        clearPairingDisplay();
        m_errorLabel->setText(QStringLiteral("Pairing URI exceeds supported QR capacity."));
        m_errorLabel->show();
        return;
    }
    m_errorLabel->hide();
    m_qrMatrix = matrix;
    m_activeRelayUrl = relayUrl;
    m_activeHostName = hostName;
    m_remainingSeconds = std::max(1, ttlSeconds);
    m_qrWidget->setMatrix(m_qrMatrix);
    m_metaLabel->setText(QStringLiteral("Host: %1\nRelay: %2").arg(hostName, relayUrl));
    m_cancelPairBtn->setEnabled(true);
    m_ttlLabel->setText(QStringLiteral("Expires in %1:%2")
                            .arg(m_remainingSeconds / 60)
                            .arg(m_remainingSeconds % 60, 2, 10, QLatin1Char('0')));
    m_ttlTimer.start();
}

void MobilePairDialog::refreshPairedDevices() {
    m_devicesList->clear();
    if (!m_controller) return;
    QString err;
    const auto devices = m_controller->listPairedDevices(&err);
    if (!err.isEmpty()) {
        m_errorLabel->setText(err);
        m_errorLabel->show();
    }
    for (const auto &d : devices) {
        auto *item = new QListWidgetItem(
            QStringLiteral("%1\n%2").arg(d.deviceName, d.relayUrl), m_devicesList);
        item->setData(Qt::UserRole, d.deviceId);
        item->setToolTip(d.pairedAtUtc.isEmpty() ? d.relayUrl
                                                 : QStringLiteral("%1 (%2)").arg(d.relayUrl, d.pairedAtUtc));
    }
    m_revokeBtn->setEnabled(m_devicesList->currentRow() >= 0);
}

void MobilePairDialog::onGenerateClicked() {
    m_errorLabel->hide();
    if (!m_controller) return;
    const QString devName = m_deviceNameEdit ? m_deviceNameEdit->text().trimmed() : QString();
    const auto res = m_controller->startPairing(devName);
    if (!res.ok) {
        m_errorLabel->setText(res.error);
        m_errorLabel->show();
        return;
    }
    m_pairRequested = true;
    m_ttlLabel->setText(QStringLiteral("Requesting single-use pairing code\u2026"));
    m_cancelPairBtn->setEnabled(true);
}

void MobilePairDialog::onRevokeClicked() {
    auto *item = m_devicesList->currentItem();
    if (!item || !m_controller) return;
    const QString devId = item->data(Qt::UserRole).toString();
    QString err;
    if (!m_controller->revokeDevice(devId, &err)) {
        m_errorLabel->setText(err.isEmpty() ? QStringLiteral("Failed to revoke device.") : err);
        m_errorLabel->show();
        return;
    }
    m_errorLabel->hide();
    refreshPairedDevices();
}

void MobilePairDialog::onCountdownTick() {
    if (m_remainingSeconds <= 1) {
        if (m_controller) m_controller->cancelPairing();
        clearPairingDisplay();
        m_ttlLabel->setText(QStringLiteral("Pairing code expired. Generate a new QR code."));
        return;
    }
    --m_remainingSeconds;
    m_ttlLabel->setText(QStringLiteral("Expires in %1:%2")
                            .arg(m_remainingSeconds / 60)
                            .arg(m_remainingSeconds % 60, 2, 10, QLatin1Char('0')));
}

void MobilePairDialog::paintEvent(QPaintEvent * /*event*/) {
    QPainter p(this);
    p.fillRect(rect(), QColor(12, 11, 16, 178));
}

void MobilePairDialog::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace GhosttyUnionHandoff
