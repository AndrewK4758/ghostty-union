#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "WorkspaceLayoutSync.h"

#include <QTabWidget>

void MainWindow::initWorkspaceLayoutSync() {
#if GHOSTTY_UNION_HAS_HANDOFF
    GhosttyUnionHandoff::DaemonIpcClient *ipc =
        m_handoffController ? m_handoffController->ipcClient() : nullptr;
#else
    GhosttyUnionHandoff::DaemonIpcClient *ipc = nullptr;
#endif
    m_layoutSync = new GhosttyUnionHandoff::WorkspaceLayoutSync(ipc, m_tabs, this);
}

void MainWindow::syncWorkspaceLayout(bool force) {
    if (m_layoutSync) {
        (void)m_layoutSync->syncNow(force);
    }
}

void MainWindow::scheduleWorkspaceLayoutSync(bool resetDedup) {
    if (m_layoutSync) {
        m_layoutSync->scheduleSync(resetDedup);
    }
}

bool MainWindow::hasAnyMobileLeasedPane() const {
    if (!m_tabs) {
        return false;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (const auto *pane = qobject_cast<const TerminalTabPane *>(m_tabs->widget(i))) {
            if (pane->hasMobileLeasedTerminal()) {
                return true;
            }
        }
    }
    return false;
}

void MainWindow::pullBackAllFromMobile() {
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            const auto *pane = qobject_cast<const TerminalTabPane *>(m_tabs->widget(i));
            if (!pane) {
                continue;
            }
            for (TerminalWidget *term : pane->terminals()) {
                if (term && term->isMobileLeased()) {
                    term->requestPullBack();
                }
            }
        }
    }
    if (m_handoffController) {
        (void)m_handoffController->stopHandoff();
    }
}

void MainWindow::sendWorkspaceToMobile() {
    TerminalWidget *target = nullptr;
    if (auto *cur = currentPane()) {
        if (TerminalWidget *active = cur->activeTerminal(); active && active->isDaemonBacked()) {
            target = active;
        }
    }
    if (!target && m_tabs) {
        for (int i = 0; i < m_tabs->count() && !target; ++i) {
            const auto *pane = qobject_cast<const TerminalTabPane *>(m_tabs->widget(i));
            if (!pane) {
                continue;
            }
            for (TerminalWidget *term : pane->terminals()) {
                if (term && term->isDaemonBacked()) {
                    target = term;
                    break;
                }
            }
        }
    }
    if (!target) {
        if (auto *cur = currentPane()) {
            if (TerminalWidget *active = cur->activeTerminal()) {
                active->requestSendToMobile();
            }
        }
        return;
    }
    if (!m_handoffController || !m_handoffController->hasPairedDevices()) {
        openMobilePairDialog();
        return;
    }
    syncWorkspaceLayout(/*force=*/false);
    target->requestSendToMobile();
}
