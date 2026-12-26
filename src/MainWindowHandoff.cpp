#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "WorkspaceLayoutSync.h"

#include <QTabWidget>

#include <algorithm>

void MainWindow::initWorkspaceLayoutSync() {
#if GHOSTTY_UNION_HAS_HANDOFF
    GhosttyUnionHandoff::DaemonIpcClient *ipc =
        m_handoffController ? m_handoffController->ipcClient() : nullptr;
#else
    GhosttyUnionHandoff::DaemonIpcClient *ipc = nullptr;
#endif
    m_layoutSync = new GhosttyUnionHandoff::WorkspaceLayoutSync(
        ipc, m_tabs, this, m_handoffController.data(), this);
    if (m_handoffController) {
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::pairingCompleted,
                this, [this](const QString &, const QString &) {
                    const bool dialogHere = m_mobilePairModal && m_mobilePairModal->isVisible();
                    if (!dialogHere) {
                        bool dialogElsewhere = false;
                        for (const MainWindow *win : openWindows()) {
                            if (win && win != this && win->m_handoffController == m_handoffController &&
                                win->mobilePairDialog() && win->mobilePairDialog()->isVisible()) {
                                dialogElsewhere = true;
                                break;
                            }
                        }
                        if (dialogElsewhere ||
                            (m_handoffController->handoffOwner() != nullptr &&
                             m_handoffController->handoffOwner() != this)) {
                            return;
                        }
                    }
                    m_handoffController->setHandoffOwner(this);
                    ensureAllDaemonPanesSpawned();
                    syncWorkspaceLayout(/*force=*/true);
                });
    }
}

void MainWindow::ensureAllDaemonPanesSpawned() {
    if (!m_tabs) {
        return;
    }
    uint16_t fallbackCols = 80;
    uint16_t fallbackRows = 24;
    if (auto *cur = currentPane()) {
        if (TerminalWidget *active = cur->activeTerminal()) {
            const QSize cell = active->cellSize();
            const QPoint off = active->activeViewportOffset();
            const int cw = std::max(1, cell.width());
            const int ch = std::max(1, cell.height());
            const int minW = off.x() + active->activeRightPad() + 8 * cw;
            const int minH = 2 * off.y() + 3 * ch;
            if (active->isVisible() && active->width() >= minW && active->height() >= minH) {
                const int availW = active->width() - off.x() - active->activeRightPad();
                const int availH = active->height() - 2 * off.y();
                fallbackCols = static_cast<uint16_t>(std::clamp(availW / cw, 80, 1000));
                fallbackRows = static_cast<uint16_t>(std::clamp(availH / ch, 24, 1000));
            }
        }
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        const auto *pane = qobject_cast<const TerminalTabPane *>(m_tabs->widget(i));
        if (!pane) {
            continue;
        }
        for (TerminalWidget *term : pane->terminals()) {
            if (term && term->isDaemonBacked()) {
                term->ensureDaemonShellSpawned(fallbackCols, fallbackRows);
            }
        }
    }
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
        m_handoffController->clearHandoffOwnerIf(this);
        if (m_handoffController->handoffOwner() == nullptr) {
            (void)m_handoffController->stopHandoff();
        }
    }
}

void MainWindow::terminateAllDaemonPanesOnClose() {
    if (m_tabs) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            const auto *pane = qobject_cast<const TerminalTabPane *>(m_tabs->widget(i));
            if (!pane) {
                continue;
            }
            for (TerminalWidget *term : pane->terminals()) {
                if (term && term->isDaemonBacked()) {
                    term->terminateDaemonBackendForClose();
                }
            }
        }
    }
    if (m_handoffController && m_handoffController->handoffOwner() == this) {
        m_handoffController->clearHandoffOwnerIf(this);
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
    m_handoffController->setHandoffOwner(this);
    ensureAllDaemonPanesSpawned();
    syncWorkspaceLayout(/*force=*/true);
    target->requestSendToMobile();
}
