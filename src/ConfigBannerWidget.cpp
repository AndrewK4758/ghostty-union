#include "ConfigBannerWidget.h"

#include "Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStringList>

ConfigBannerWidget::ConfigBannerWidget(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("configBannerWidget"));
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 6, 12, 6);
    layout->setSpacing(10);

    m_badgeLabel = new QLabel(this);
    m_badgeLabel->setObjectName(QStringLiteral("configBannerBadge"));
    m_badgeLabel->setFocusPolicy(Qt::NoFocus);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("configBannerSummary"));
    m_summaryLabel->setTextFormat(Qt::PlainText);
    m_summaryLabel->setFocusPolicy(Qt::NoFocus);
    m_summaryLabel->setWordWrap(false);
    m_summaryLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto makeButton = [this](const QString &text, const QString &objName) -> QPushButton * {
        auto *btn = new QPushButton(text, this);
        btn->setObjectName(objName);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setAutoDefault(false);
        btn->setDefault(false);
        return btn;
    };

    m_openBtn = makeButton(QStringLiteral("Open Config…"), QStringLiteral("configBannerOpenButton"));
    m_reloadBtn = makeButton(QStringLiteral("Reload"), QStringLiteral("configBannerReloadButton"));
    m_dismissBtn = makeButton(QStringLiteral("Dismiss"), QStringLiteral("configBannerDismissButton"));

    connect(m_openBtn, &QPushButton::clicked, this, &ConfigBannerWidget::openConfigRequested);
    connect(m_reloadBtn, &QPushButton::clicked, this, &ConfigBannerWidget::reloadConfigRequested);
    connect(m_dismissBtn, &QPushButton::clicked, this, [this]() {
        setVisible(false);
        Q_EMIT dismissed();
    });

    layout->addWidget(m_badgeLabel);
    layout->addWidget(m_summaryLabel, 1);
    layout->addWidget(m_openBtn);
    layout->addWidget(m_reloadBtn);
    layout->addWidget(m_dismissBtn);

    applySeverityStyle(GhosttyUnionConfig::DiagnosticSeverity::Info);
    setVisible(false);
}

void ConfigBannerWidget::setDiagnostics(const QString &configPath,
                                        const QList<GhosttyUnionConfig::ConfigDiagnostic> &diagnostics) {
    if (diagnostics.isEmpty()) {
        clear();
        return;
    }

    using Sev = GhosttyUnionConfig::DiagnosticSeverity;
    Sev highest = Sev::Info;
    int firstIdx = 0;
    for (int i = 0; i < diagnostics.size(); ++i) {
        const Sev s = diagnostics.at(i).severity;
        if (static_cast<int>(s) > static_cast<int>(highest)) {
            highest = s;
            firstIdx = i;
        }
    }

    const auto &primary = diagnostics.at(firstIdx);
    QString summary;
    if (primary.line > 0) {
        summary = QStringLiteral("Line %1: %2").arg(primary.line).arg(primary.message);
    } else {
        summary = primary.message;
    }
    if (diagnostics.size() > 1) {
        summary += QStringLiteral(" (+%1 more)").arg(diagnostics.size() - 1);
    }

    QStringList details;
    if (!configPath.isEmpty()) {
        details.append(configPath);
    }
    for (const auto &d : diagnostics) {
        const QString loc = (d.line > 0)
                                ? QStringLiteral(" [line %1, col %2]").arg(d.line).arg(d.column)
                                : QString();
        details.append(QStringLiteral("• %1%2: %3").arg(d.code, loc, d.message));
    }

    m_severity = highest;
    applySeverityStyle(highest);
    m_summaryLabel->setText(summary);
    const QString tooltip = details.join(QLatin1Char('\n'));
    setToolTip(tooltip);
    m_summaryLabel->setToolTip(tooltip);
    setVisible(true);
}

void ConfigBannerWidget::showInfoNotice(const QString &message) {
    if (isVisible() && m_severity == GhosttyUnionConfig::DiagnosticSeverity::Error) {
        return;
    }
    if (message.trimmed().isEmpty()) {
        clear();
        return;
    }
    m_severity = GhosttyUnionConfig::DiagnosticSeverity::Info;
    applySeverityStyle(m_severity);
    m_summaryLabel->setText(message);
    const QString escapedTip = Qt::convertFromPlainText(message);
    setToolTip(escapedTip);
    m_summaryLabel->setToolTip(escapedTip);
    setVisible(true);
}

void ConfigBannerWidget::clear() {
    m_summaryLabel->clear();
    setToolTip({});
    m_summaryLabel->setToolTip({});
    setVisible(false);
}

QString ConfigBannerWidget::summaryText() const {
    return m_summaryLabel ? m_summaryLabel->text() : QString();
}

void ConfigBannerWidget::applySeverityStyle(GhosttyUnionConfig::DiagnosticSeverity severity) {
    using Sev = GhosttyUnionConfig::DiagnosticSeverity;
    const char *accent = GhosttyUnionTheme::kCyanHex;
    QString badge = QStringLiteral("CONFIG");
    if (severity == Sev::Error) {
        accent = GhosttyUnionTheme::kRedOrangeHex;
        badge = QStringLiteral("CONFIG ERROR");
    } else if (severity == Sev::Warning) {
        accent = GhosttyUnionTheme::kAmberHex;
        badge = QStringLiteral("CONFIG WARNING");
    }

    m_badgeLabel->setText(badge);
    setStyleSheet(QStringLiteral(
        "QWidget#configBannerWidget {"
        "  background: #232028;"
        "  border-top: 1px solid %1;"
        "  border-bottom: 1px solid %2;"
        "}"
        "QLabel#configBannerBadge {"
        "  color: %1;"
        "  font-weight: 700;"
        "  font-size: 11px;"
        "  padding: 2px 6px;"
        "  border: 1px solid %1;"
        "  border-radius: 4px;"
        "  background: rgba(255, 255, 255, 10);"
        "}"
        "QLabel#configBannerSummary {"
        "  color: %3;"
        "  font-size: 12px;"
        "}"
        "QPushButton {"
        "  background: #2C2935;"
        "  color: %3;"
        "  border: 1px solid #46424F;"
        "  border-radius: 5px;"
        "  padding: 3px 10px;"
        "  font-size: 11px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover {"
        "  background: #383444;"
        "  border-color: %1;"
        "}")
                      .arg(QString::fromLatin1(accent),
                           QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
                           QString::fromLatin1(GhosttyUnionTheme::kChromeTextHex)));
}
