#pragma once

#include "VpnTypes.h"

#include <QFrame>
#include <QHash>
#include <QString>

class QCheckBox;
class QKeyEvent;
class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class VpnManager;

class VpnPopupWidget final : public QFrame {
    Q_OBJECT

public:
    explicit VpnPopupWidget(VpnManager *manager, QWidget *parent = nullptr);
    ~VpnPopupWidget() override = default;

    void setManager(VpnManager *manager);
    void showAnchoredTo(QWidget *anchor);

    [[nodiscard]] int rowCount() const { return static_cast<int>(m_rows.size()); }
    [[nodiscard]] QCheckBox *rowCheckBox(const QString &id) const;
    [[nodiscard]] QString rowRateText(const QString &id) const;
    [[nodiscard]] QPushButton *rowCopyButton(const QString &id) const;
    [[nodiscard]] QString errorBannerText() const;

protected:
    void keyPressEvent(QKeyEvent *event) override;

private Q_SLOTS:
    void syncProfiles();
    void updateTrafficLabels();
    void onErrorOccurred(const QString &error);

private:
    struct RowWidgets {
        QFrame *container = nullptr;
        QCheckBox *toggle = nullptr;
        QLabel *stateBadge = nullptr;
        QLabel *metaLabel = nullptr;
        QLabel *rateLabel = nullptr;
        QPushButton *copyBtn = nullptr;
        QString ipv4;
    };

    void buildUi();
    void connectManagerSignals();
    RowWidgets createRow(const VpnProfileEntry &entry);
    void updateRowMetadata(RowWidgets &row, const VpnProfileEntry &entry);
    void updateRowRate(RowWidgets &row, const VpnProfileEntry &entry);

    VpnManager *m_manager = nullptr;
    QLabel *m_activeBadge = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QLabel *m_errorBanner = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QWidget *m_listHost = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    QHash<QString, RowWidgets> m_rows;
    QStringList m_rowOrder;
};
