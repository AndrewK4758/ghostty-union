#pragma once

#include "AppConfig.h"

#include <QList>
#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;

class ConfigBannerWidget final : public QWidget {
    Q_OBJECT

public:
    explicit ConfigBannerWidget(QWidget *parent = nullptr);
    ~ConfigBannerWidget() override = default;

    void setDiagnostics(const QString &configPath,
                        const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics);
    void showInfoNotice(const QString &message);
    void clear();

    [[nodiscard]] GhosttyUnionConfig::DiagnosticSeverity highestSeverity() const {
        return m_severity;
    }
    [[nodiscard]] QString summaryText() const;

Q_SIGNALS:
    void openConfigRequested();
    void reloadConfigRequested();
    void dismissed();

private:
    void applySeverityStyle(GhosttyUnionConfig::DiagnosticSeverity severity);

    QLabel *m_badgeLabel = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QPushButton *m_openBtn = nullptr;
    QPushButton *m_reloadBtn = nullptr;
    QPushButton *m_dismissBtn = nullptr;
    GhosttyUnionConfig::DiagnosticSeverity m_severity = GhosttyUnionConfig::DiagnosticSeverity::Info;
};
