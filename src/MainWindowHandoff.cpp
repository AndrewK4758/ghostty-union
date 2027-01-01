#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "WorkspaceLayoutSync.h"

#include <QTabWidget>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonIpcClient.h"
#include "ghostty_union_proto/Constants.h"
#endif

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
        connect(m_handoffController, &GhosttyUnionHandoff::MobileHandoffController::mobileSessionWoken,
                this, [this](const QString &paneId) {
                    bool ownsPane = false;
                    if (m_tabs) {
                        for (int i = 0; i < m_tabs->count() && !ownsPane; ++i) {
                            const auto *pane = qobject_cast<const TerminalTabPane *>(m_tabs->widget(i));
                            if (!pane) {
                                continue;
                            }
                            for (const TerminalWidget *term : pane->terminals()) {
                                if (term && term->paneId() == paneId) {
                                    ownsPane = true;
                                    break;
                                }
                            }
                        }
                    }
                    if (!ownsPane) {
                        return;
                    }
                    if (m_handoffController->handoffOwner() == nullptr) {
                        m_handoffController->setHandoffOwner(this);
                    }
                    if (m_handoffController->handoffOwner() == this) {
                        ensureAllDaemonPanesSpawned();
                        syncWorkspaceLayout(/*force=*/true);
                    }
                });
#if GHOSTTY_UNION_HAS_HANDOFF
        if (ipc) {
            connect(ipc, &GhosttyUnionHandoff::DaemonIpcClient::remotePaneManageRequested,
                    this, [this](uint8_t op,
                                 const QString &targetPaneId,
                                 uint16_t /*cols*/,
                                 uint16_t /*rows*/,
                                 bool splitVertical) {
                        if (!m_handoffController ||
                            m_handoffController->handoffOwner() != this ||
                            !m_tabs) {
                            return;
                        }
                        using ghostty_union::proto::PaneManageOp;
                        const auto manageOp = static_cast<PaneManageOp>(op);
                        if (manageOp == PaneManageOp::CreateTab) {
                            addNewTab();
                            ensureAllDaemonPanesSpawned();
                            syncWorkspaceLayout(/*force=*/true);
                            return;
                        }
                        for (int i = 0; i < m_tabs->count(); ++i) {
                            auto *pane = qobject_cast<TerminalTabPane *>(m_tabs->widget(i));
                            if (!pane) continue;
                            for (TerminalWidget *term : pane->terminals()) {
                                if (!term || term->paneId() != targetPaneId) continue;
                                if (manageOp == PaneManageOp::SplitPane) {
                                    const Qt::Orientation orient =
                                        splitVertical ? Qt::Vertical : Qt::Horizontal;
                                    if (pane->splitTerminal(term, orient)) {
                                        ensureAllDaemonPanesSpawned();
                                        syncWorkspaceLayout(/*force=*/true);
                                    }
                                    return;
                                }
                                if (manageOp == PaneManageOp::CloseExitedPane) {
                                    // Daemon already verified !pane->isAlive() before broadcasting.
                                    if (!term->isDaemonBacked() && !term->hasExited()) {
                                        return;
                                    }
                                    if (pane->terminalCount() > 1) {
                                        pane->closeTerminal(term);
                                    } else {
                                        closeTabAt(i);
                                    }
                                    syncWorkspaceLayout(/*force=*/true);
                                    return;
                                }
                            }
                        }
                    });
        }
#endif
    }
}

void MainWindow::ensureAllDaemonPanesSpawned() {
    if (!m_tabs) {
        return;
    }
    // Spawn unvisited background tabs at a portrait-safe baseline; visible
    // desktop tabs resize to their actual geometry when spawned or shown.
    constexpr uint16_t fallbackCols = 80;
    constexpr uint16_t fallbackRows = 24;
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
