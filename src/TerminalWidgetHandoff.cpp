#include "TerminalWidget.h"
#include "HandoffBannerWidget.h"
#include "MobileHandoffController.h"
#include "TerminalBackend.h"

#include <QMessageBox>
#include <QPointer>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <memory>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonBackedSession.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#endif

void TerminalWidget::setHandoffController(GhosttyUnionHandoff::MobileHandoffController *controller) {
    m_handoffController = controller;
}

bool TerminalWidget::isDaemonBacked() const noexcept {
    return m_backend && m_backend->kind() == GhosttyUnionHandoff::TerminalBackend::Kind::DaemonBacked;
}

bool TerminalWidget::isMobileLeased() const noexcept {
    return m_backend && m_backend->isMobileLeased();
}

QSize TerminalWidget::leasedMobileDimensions() const noexcept {
    return m_backend ? m_backend->leasedDimensions() : QSize();
}

QString TerminalWidget::leaseHolderDeviceId() const {
    return m_backend ? m_backend->leaseHolderDeviceId() : QString();
}

void TerminalWidget::attachDaemonBackend(GhosttyUnionHandoff::TerminalBackend *backend) {
    if (!backend || backend == m_backend) {
        return;
    }
    stopPty();
    if (m_backend) {
        m_backend->disconnect(this);
        m_backend->deleteLater();
    }
    m_backend = backend;
    if (m_backend->parent() == nullptr) {
        m_backend->setParent(this);
    }

    connect(m_backend, &GhosttyUnionHandoff::TerminalBackend::outputReceived,
            this, [this](const QByteArray &bytes) {
                feedVtBytes(bytes);
            });
    connect(m_backend, &GhosttyUnionHandoff::TerminalBackend::snapshotReceived,
            this, [this](uint8_t format, const QByteArray &bytes) {
                applySnapshotSwap(format, bytes);
            });
    auto wasMobileLeased = std::make_shared<bool>(m_backend->isMobileLeased());
    connect(m_backend, &GhosttyUnionHandoff::TerminalBackend::leaseStateChanged,
            this, [this, wasMobileLeased](bool leased, uint64_t /*epoch*/, uint16_t cols, uint16_t rows, const QString &devId) {
                const bool wasLeased = *wasMobileLeased;
                *wasMobileLeased = leased;
                if (cols > 0 && rows > 0) {
                    // LeaseState carries the authoritative daemon PTY size.
                    m_appliedPtyCols = cols;
                    m_appliedPtyRows = rows;
                }
                if (m_handoffBanner) {
                    const QString name = m_handoffController ? m_handoffController->deviceNameForId(devId) : QString();
                    m_handoffBanner->setLeasedState(leased, name, cols, rows);
                }
                if (leased && cols > 0 && rows > 0) {
                    m_cols = cols;
                    m_rows = rows;
                    if (m_terminal) {
                        ghostty_terminal_resize(m_terminal, m_cols, m_rows,
                                                static_cast<uint32_t>(deviceCellWidth()),
                                                static_cast<uint32_t>(deviceCellHeight()));
                        m_appliedVtCols = m_cols;
                        m_appliedVtRows = m_rows;
                    }
                    m_rowCache.clear();
                    updateRenderState(true);
                } else if (wasLeased && !leased) {
                    m_resizeCoalesceTimer.start();
                }
                update();
            });
    connect(m_backend, &GhosttyUnionHandoff::TerminalBackend::metadataUpdated,
            this, [this](const QString &cwd, bool /*echoOff*/, uint8_t /*promptState*/) {
                if (!cwd.isEmpty() && m_pwd != cwd) {
                    m_pwd = cwd;
                    Q_EMIT pwdChanged(m_pwd);
                }
            });
    connect(m_backend, &GhosttyUnionHandoff::TerminalBackend::exited,
            this, [this](int code) {
                if (!m_exitedEmitted) {
                    m_exitedEmitted = true;
                    Q_EMIT exited(this, code);
                }
            });
    connect(m_backend, &GhosttyUnionHandoff::TerminalBackend::daemonDisconnected,
            this, [this]() {
                Q_EMIT daemonDisconnected(this);
            });
}

void TerminalWidget::requestSendToMobile() {
    if (!isDaemonBacked()) {
        QMessageBox::information(
            this,
            QStringLiteral("Enable Daemon Mode"),
            QStringLiteral("This pane uses the in-process terminal backend.\n\n"
                           "Set [session].daemon_enabled = true in config.toml and open a new pane "
                           "to hand live sessions off to Mobile."));
        return;
    }
    if (!m_handoffController) {
        return;
    }
    if (!m_handoffController->hasPairedDevices()) {
        Q_EMIT pairMobileRequested();
        return;
    }
    // Emit before StartHandoff so the owning MainWindow claims ownership, spawns
    // lazy background tabs, and flushes LocalWorkspaceLayout in FIFO order first.
    Q_EMIT sendToMobileRequested(this);
    QString err;
    if (!m_handoffController->startHandoff({}, &err)) {
        QMessageBox::warning(
            this,
            QStringLiteral("Send to Mobile Failed"),
            err.isEmpty() ? QStringLiteral("Unable to contact session daemon.") : err);
        return;
    }
}

void TerminalWidget::requestPullBack() {
    if (!isDaemonBacked() || !m_backend) {
        return;
    }
    const int availW = std::max(m_cellWidth, width() - m_padX - activeRightPad());
    const int availH = std::max(m_cellHeight, height() - 2 * m_padY);
    const auto cols = static_cast<uint16_t>(std::clamp(availW / std::max(1, m_cellWidth), 8, 1000));
    const auto rows = static_cast<uint16_t>(std::clamp(availH / std::max(1, m_cellHeight), 3, 1000));
    m_backend->requestAcquireLease(cols, rows, /*force=*/true);
}

void TerminalWidget::ensureDaemonShellSpawned(uint16_t fallbackCols, uint16_t fallbackRows) {
    if (!m_startShellPending || hasActivePty() || !isDaemonBacked() || !m_terminal) {
        return;
    }
    m_startShellPending = false;
    const bool hasValidGeometry =
        isVisible() &&
        width() >= m_padX + activeRightPad() + 8 * std::max(1, m_cellWidth) &&
        height() >= 2 * m_padY + 3 * std::max(1, m_cellHeight);
    if (hasValidGeometry) {
        resizeTerminalToWidget();
    } else {
        m_cols = std::clamp<uint16_t>(fallbackCols, 8, 1000);
        m_rows = std::clamp<uint16_t>(fallbackRows, 3, 1000);
        const int devCw = deviceCellWidth();
        const int devCh = deviceCellHeight();
        ghostty_terminal_resize(m_terminal, m_cols, m_rows,
                                static_cast<uint32_t>(devCw),
                                static_cast<uint32_t>(devCh));
        m_appliedVtCols = m_cols;
        m_appliedVtRows = m_rows;
        m_appliedVtCellWidth = devCw;
        m_appliedVtCellHeight = devCh;
        m_rowCache.clear();
    }
    if (!spawnShell(m_pwd)) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION "
                               "event_name=shell.spawn.failed id="
                            << m_shellProfile.id << " program=" << m_shellProfile.program << "\n";
        if (!m_exitedEmitted) {
            m_exitedEmitted = true;
            const QPointer<TerminalWidget> guard(this);
            const uint64_t failGen = m_ptyGeneration;
            QTimer::singleShot(0, this, [guard, failGen]() {
                if (guard && guard->m_ptyGeneration == failGen) {
                    Q_EMIT guard->exited(guard.data(), 127);
                }
            });
        }
    }
}

void TerminalWidget::detachForWindowClose() {
    m_detachOnDestroy = true;
    m_preserveHistoryOnDestroy = true;
}

void TerminalWidget::setTerminateOnDestroy() {
    m_detachOnDestroy = false;
    m_preserveHistoryOnDestroy = false;
}

void TerminalWidget::terminateDaemonBackendForClose() {
    setTerminateOnDestroy();
    if (isDaemonBacked() && m_backend) {
        m_backend->stop(/*detachOnly=*/false);
    }
}

void TerminalWidget::applySnapshotSwap(uint8_t format, const QByteArray &bytes) {
    if (!m_terminal) {
        return;
    }
    const bool prevSuppress = m_suppressWritePty;
    m_suppressWritePty = true;
    struct SuppressGuard {
        bool &flag;
        bool prev;
        ~SuppressGuard() { flag = prev; }
    } guard{m_suppressWritePty, prevSuppress};

    GhosttyTerminal nextTerminal = nullptr;
    if (format == 0) {
#if GHOSTTY_UNION_HAS_HANDOFF
        ghostty_union::proto::SnapshotDecodeOptions opts;
        opts.max_continuation_bytes = ghostty_union::proto::kContinuationMaxBytes;
        opts.compress_history = true;
        const std::span<const uint8_t> span(
            reinterpret_cast<const uint8_t *>(bytes.constData()),
            static_cast<size_t>(bytes.size()));
        auto decoded = ghostty_union::proto::decodeTerminalSnapshot(span, opts);
        if (!decoded) {
            QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT"
                                << " event_name=handoff.codec.limit_exceeded"
                                << " reason=snapshot_decode_rejected\n";
            if (!m_retryingFormatter && m_backend) {
                m_retryingFormatter = true;
                m_backend->retryAttachWithFormatter();
            }
            return;
        }
        nextTerminal = decoded.value().terminal.release();
        m_retryingFormatter = false;
#else
        return;
#endif
    } else if (format == 1) {
        if (ghostty_terminal_new(nullptr, &nextTerminal, m_cols, m_rows) != GHOSTTY_SUCCESS || !nextTerminal) {
            return;
        }
        m_retryingFormatter = false;
    } else {
        return;
    }

    if (m_gesture) {
        ghostty_selection_gesture_free(m_gesture, m_terminal);
        m_gesture = nullptr;
    }
    ghostty_terminal_free(m_terminal);
    m_terminal = nextTerminal;

    ghostty_selection_gesture_new(nullptr, &m_gesture);
    bindTerminalCallbacksAndOptions();

    m_rowCache.clear();
    m_textureCache.clear();
    m_visiblePlacements.clear();
    m_pendingOsc1337Seqs.clear();
    if (m_commandTracker) {
        m_commandTracker->clearTrackedRows();
    }
    if (format == 1 && !bytes.isEmpty()) {
        feedVtStream(reinterpret_cast<const uint8_t *>(bytes.constData()),
                     static_cast<size_t>(bytes.size()));
    }
    ghostty_terminal_resize(m_terminal, m_cols, m_rows,
                            static_cast<uint32_t>(deviceCellWidth()),
                            static_cast<uint32_t>(deviceCellHeight()));
    m_appliedVtCols = m_cols;
    m_appliedVtRows = m_rows;
    updateRenderState(true);
    update();
}
