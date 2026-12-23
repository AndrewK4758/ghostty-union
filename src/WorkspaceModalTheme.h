#pragma once

#include "ShellProfile.h"
#include "Theme.h"
#include "WorkspaceModel.h"

#include <QComboBox>
#include <QFont>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QUuid>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace GhosttyUnionWorkspace {

inline QString extractCrossOsBaseName(const QString &rawPath) {
    QString trimmed = rawPath.trimmed();
    if (trimmed.size() >= 2 &&
        ((trimmed.front() == QLatin1Char('"') && trimmed.back() == QLatin1Char('"')) ||
         (trimmed.front() == QLatin1Char('\'') && trimmed.back() == QLatin1Char('\'')))) {
        trimmed = trimmed.mid(1, trimmed.size() - 2);
    }
    while (trimmed.size() > 1 &&
           (trimmed.endsWith(QLatin1Char('/')) || trimmed.endsWith(QLatin1Char('\\')))) {
        trimmed.chop(1);
    }
    const qsizetype slashIdx = std::max(trimmed.lastIndexOf(QLatin1Char('/')),
                                        trimmed.lastIndexOf(QLatin1Char('\\')));
    return (slashIdx >= 0) ? trimmed.mid(slashIdx + 1) : trimmed;
}

inline QFont makeScaledUiFont(const QFont &base,
                              double scaleFactor,
                              double minPointSize,
                              int minPixelSize,
                              bool bold = false) {
    QFont f = base;
    if (f.pixelSize() > 0) {
        f.setPixelSize(std::max(
            minPixelSize,
            static_cast<int>(std::lround(static_cast<double>(f.pixelSize()) * scaleFactor))));
    } else if (f.pointSizeF() > 0.0) {
        f.setPointSizeF(std::max(minPointSize, f.pointSizeF() * scaleFactor));
    } else {
        f.setPointSizeF(minPointSize);
    }
    f.setBold(bold);
    return f;
}

inline void populateWorkspacePaneProfileCombo(QComboBox *combo,
                                              const GhosttyUnionShell::ShellCatalog &catalog,
                                              const WorkspacePaneSpec &pane) {
    combo->clear();
    combo->addItem(QStringLiteral("(Default Shell)"), QString());
    for (const auto &prof : catalog.visibleProfiles) {
        combo->addItem(prof.displayName, prof.id);
    }
    if (!pane.shellProfileId.isEmpty()) {
        int idx = combo->findData(pane.shellProfileId);
        if (idx < 0) {
            combo->addItem(QStringLiteral("Unavailable (%1)").arg(pane.shellProfileId), pane.shellProfileId);
            idx = combo->count() - 1;
        }
        combo->setCurrentIndex(idx);
    } else if (!pane.shellProgram.isEmpty()) {
        combo->addItem(QStringLiteral("Custom (%1)").arg(extractCrossOsBaseName(pane.shellProgram)),
                       QStringLiteral("__adhoc__"));
        combo->setCurrentIndex(combo->count() - 1);
    } else {
        combo->setCurrentIndex(0);
    }
}

inline WorkspaceTabSpec makeDefaultWorkspaceTab(const QString &title) {
    WorkspaceTabSpec tab{title, false, {}};
    tab.root.pane.active = true;
    return tab;
}

inline WorkspacePreset makeDefaultWorkspaceDraft() {
    WorkspacePreset p{QUuid::createUuid().toString(QUuid::WithoutBraces), QStringLiteral("New Workspace"), 0, {}};
    p.tabs.append(makeDefaultWorkspaceTab(QStringLiteral("Tab 1")));
    return p;
}

inline QPushButton *makeModalButton(const char *text, const char *objName, QWidget *parent) {
    auto *btn = new QPushButton(QString::fromUtf8(text), parent);
    btn->setObjectName(QString::fromLatin1(objName));
    btn->setAutoDefault(false);
    btn->setDefault(false);
    btn->setCursor(Qt::PointingHandCursor);
    return btn;
}

inline QLineEdit *makeModalLineEdit(const char *objName,
                                    QWidget *parent,
                                    const char *placeholder = nullptr) {
    auto *ed = new QLineEdit(parent);
    ed->setObjectName(QString::fromLatin1(objName));
    if (placeholder) {
        ed->setPlaceholderText(QString::fromUtf8(placeholder));
    }
    return ed;
}

inline QComboBox *makeModalComboBox(const char *objName, QWidget *parent) {
    auto *cb = new QComboBox(parent);
    cb->setObjectName(QString::fromLatin1(objName));
    return cb;
}

inline QString workspaceModalStyleSheet(const char *cardObjectName,
                                        const char *titleObjectName,
                                        const char *errorObjectName,
                                        const char *primaryButtonSelector,
                                        const char *dangerButtonSelector = nullptr) {
    QString css = QStringLiteral(
                      "QFrame#%1 { background: #1D1B25; border: 1px solid #3F3B4D; border-radius: 12px; }"
                      "QLabel { color: #D9D8E4; background: transparent; font-size: 12px; }"
                      "QLabel#%2 { color: #F7F6FB; font-size: 16px; font-weight: 700; }"
                      "QLabel#%3 { color: %4; font-size: 12px; }"
                      "QListWidget, QLineEdit, QComboBox { background: #14131A; color: #F2F1F8;"
                      "  border: 1px solid #3C384A; border-radius: 6px; padding: 5px 8px; font-size: 12.5px; }"
                      "QListWidget::item:selected { background: rgba(255,211,0,50); color: #FFFFFF; }"
                      "QPushButton { background: #2C2A37; color: #F0EFF6; border: 1px solid #474356;"
                      "  border-radius: 7px; padding: 6px 12px; font-size: 12px; font-weight: 600; }"
                      "QPushButton:hover { background: #383546; border-color: %5; }"
                      "%6 { background: %5; color: #16151C; border: none; }")
                      .arg(QString::fromLatin1(cardObjectName),
                           QString::fromLatin1(titleObjectName),
                           QString::fromLatin1(errorObjectName),
                           QString::fromLatin1(GhosttyUnionTheme::kRedOrangeHex),
                           QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
                           QString::fromLatin1(primaryButtonSelector));
    if (dangerButtonSelector) {
        css += QStringLiteral("%1 { background: %2; color: #FFFFFF; border: none; }")
                   .arg(QString::fromLatin1(dangerButtonSelector),
                        QString::fromLatin1(GhosttyUnionTheme::kRedOrangeHex));
    }
    return css;
}

inline void addModalButtonRow(QVBoxLayout *parent, std::initializer_list<QWidget *> widgets, int spacing = 6) {
    auto *hb = new QHBoxLayout();
    hb->setSpacing(spacing);
    for (QWidget *w : widgets) hb->addWidget(w);
    parent->addLayout(hb);
}

inline QString workspaceOrganizerToolbarStyleSheet() {
    return QStringLiteral(
        "QPushButton#workspaceMoveTabLeftButton, QPushButton#workspaceMoveTabRightButton,"
        "QPushButton#workspaceAddTabButton, QPushButton#workspaceRemoveTabButton,"
        "QPushButton#workspaceSetStartupTabButton, QPushButton#workspaceSplitRightButton,"
        "QPushButton#workspaceSplitDownButton, QPushButton#workspaceFlipSplitButton,"
        "QPushButton#workspaceEqualizeButton, QPushButton#workspaceSetActivePaneButton,"
        "QPushButton#workspaceRemovePaneButton { padding: 4px 8px; font-size: 11px; }");
}

} // namespace GhosttyUnionWorkspace
