#pragma once

#include "ShellProfile.h"
#include "Theme.h"
#include "WorkspaceModel.h"

#include <QComboBox>
#include <QFileInfo>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QUuid>
#include <QWidget>

namespace GhosttyUnionWorkspace {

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
        combo->addItem(QStringLiteral("Custom (%1)").arg(QFileInfo(pane.shellProgram).fileName()),
                       QStringLiteral("__adhoc__"));
        combo->setCurrentIndex(combo->count() - 1);
    } else {
        combo->setCurrentIndex(0);
    }
}

inline WorkspacePreset makeDefaultWorkspaceDraft() {
    WorkspacePreset p{QUuid::createUuid().toString(QUuid::WithoutBraces), QStringLiteral("New Workspace"), 0, {}};
    WorkspaceTabSpec tab{QStringLiteral("Tab 1"), false, {}};
    tab.root.pane.active = true;
    p.tabs.append(tab);
    return p;
}

inline WorkspaceSplitNode buildWorkspaceTabLayoutNode(int layoutIdx, const QList<WorkspacePaneSpec *> &panes) {
    WorkspaceSplitNode next;
    if (layoutIdx == 0) {
        if (!panes.isEmpty()) next.pane = *panes.first();
        return next;
    }
    next.type = WorkspaceSplitNode::Type::Split;
    next.orientation = (layoutIdx == 1) ? Qt::Horizontal : Qt::Vertical;
    next.ratios = {0.5, 0.5};
    WorkspaceSplitNode a;
    WorkspaceSplitNode b;
    if (!panes.isEmpty()) a.pane = *panes[0];
    if (panes.size() > 1) b.pane = *panes[1];
    a.pane.active = true;
    next.children = {a, b};
    return next;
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

} // namespace GhosttyUnionWorkspace
