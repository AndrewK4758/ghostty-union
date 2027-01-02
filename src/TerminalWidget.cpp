#include "TerminalWidget.h"
#include "GhosttyThemeLoader.h"
#include "HandoffBannerWidget.h"
#include "MobileHandoffController.h"
#include "PaneCommandOverlay.h"
#include "TerminalBackend.h"
#include "TerminalSearchBar.h"
#include "TerminalVtConfig.h"
#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonBackedSession.h"
#include "ghostty_union_proto/SnapshotCodec.h"
#endif
#include "CommandFilter.h"
#include "PaneHistory.h"
#include "SessionState.h"
#include "ShellIntegrationScripts.h"
#include "ThemePalette.h"
#include "WorkspaceRegistry.h"

#if GHOSTTY_UNION_USE_DBUS
#include <QDBusInterface>
#endif
#include <QApplication>
#include <QDir>
#include <QEasingCurve>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QVariantAnimation>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>
#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <fcntl.h>
#if defined(Q_OS_MACOS)
#include <libproc.h>
#include <util.h>
#else
#include <pty.h>
#endif
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

QString sanitizeNotificationText(const QString &s) {
    QString out;
    out.reserve(s.size());
    for (const QChar ch : s) {
        const ushort uc = ch.unicode();
        if (uc < 0x20U || uc == 0x7fU) {
            if (uc == '\n' || uc == '\t') {
                out.append(QLatin1Char(' '));
            }
            continue;
        }
        // Strip directional override / isolate formatting characters
        if ((uc >= 0x202AU && uc <= 0x202EU) ||
            (uc >= 0x2066U && uc <= 0x2069U) ||
            uc == 0x200EU || uc == 0x200FU) {
            continue;
        }
        out.append(ch);
    }
    return out;
}

} // namespace

TerminalWidget::TerminalWidget(const QString &workingDirectory,
                               QWidget *parent,
                               bool startShell,
                               const QString &paneId,
                               const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile,
                               const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config)
    : QWidget(parent)
    , m_startShellPending(startShell)
    , m_paneId(GhosttyUnionHistory::isValidPaneId(paneId) ? paneId : GhosttyUnionHistory::generatePaneId())
    , m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults())
    , m_shellProfile((shellProfile.has_value() && shellProfile->isValid())
                         ? *shellProfile
                         : GhosttyUnionShell::resolveDefaultProfile(
                               GhosttyUnionShell::discoverProfiles(
                                   GhosttyUnionConfig::buildShellDiscoveryContext(*m_config))))
    , m_cwdPolicy(GhosttyUnionShell::cwdPolicyForProfile(m_shellProfile))
    , m_themeId(m_config->theme.name) {
    m_configPointSize = m_config->font.size;
    m_basePointSize = std::clamp(m_configPointSize, m_config->font.zoomMin, m_config->font.zoomMax);
    m_padX = m_config->terminal.paddingX;
    m_padY = m_config->terminal.paddingY;
    m_title = m_shellProfile.fallbackTitle();
    if (m_shellProfile.kind == GhosttyUnionShell::ShellKind::WindowsWsl) {
        m_pwd = workingDirectory.trimmed();
    } else {
        m_pwd = workingDirectory.isEmpty() ? QDir::homePath() : workingDirectory;
    }
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled, false);
    setMouseTracking(true);
    setAcceptDrops(true);

    m_clock.start();

    m_renderHoldTimer.setSingleShot(true);
    m_renderHoldTimer.setInterval(1000);
    connect(&m_renderHoldTimer, &QTimer::timeout, this, &TerminalWidget::onRenderHoldTimeout);

    m_blinkTimer.setInterval(m_config->terminal.cursorBlinkIntervalMs);
    connect(&m_blinkTimer, &QTimer::timeout, this, &TerminalWidget::onCursorBlink);
    m_blinkTimer.start();

    m_resizeCoalesceTimer.setSingleShot(true);
    m_resizeCoalesceTimer.setInterval(20);
    connect(&m_resizeCoalesceTimer, &QTimer::timeout, this, &TerminalWidget::resizeTerminalToWidget);

    m_kittyAnimTimer.setSingleShot(true);
    connect(&m_kittyAnimTimer, &QTimer::timeout, this, &TerminalWidget::onKittyAnimationTimer);

    m_scrollbarHoverAnim = new QVariantAnimation(this);
    m_scrollbarHoverAnim->setDuration(140);
    m_scrollbarHoverAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_scrollbarHoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_scrollbarHoverProgress = v.toReal();
        update();
    });

    m_splitGripAnim = new QVariantAnimation(this);
    m_splitGripAnim->setDuration(150);
    m_splitGripAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_splitGripAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_splitGripProgress = v.toReal();
        update();
    });

    ensureKittyImageDecoderInstalled();
    m_commandTracker = std::make_unique<GhosttyUnionWorkspace::CommandTracker>();
    m_commandOverlay = new PaneCommandOverlay(this, m_workspaceRegistry.data());
    m_handoffBanner = new HandoffBannerWidget(this);
    connect(m_handoffBanner, &HandoffBannerWidget::pullBackRequested, this, &TerminalWidget::requestPullBack);
    connect(this, &TerminalWidget::commandSuggestionRequested, this, [this](const QString &cmd) {
        if (m_commandOverlay) {
            m_commandOverlay->showSuggestion(cmd);
        }
    });
    m_backend = new GhosttyUnionHandoff::LocalEmbeddedBackend(
        {
            [this]() { return hasActivePty(); },
            [this](const uint8_t *d, size_t l) { flushPtyBytes(d, l); },
            [this]() { return liveWorkingDirectory(); },
            [this]() {
#ifndef Q_OS_WIN
                if (m_ptyMasterFd >= 0) {
                    struct termios tio{};
                    if (::tcgetattr(m_ptyMasterFd, &tio) != 0) return true;
                    return GhosttyUnionWorkspace::isPosixTermiosEchoOffCanonical(
                        static_cast<unsigned long>(tio.c_lflag));
                }
#endif
                return false;
            },
            [this]() { stopPty(); },
        },
        this);
    updateFontMetrics();
    if (!initGhostty()) {
        return;
    }
    updateRenderState(true);
    refreshMouseCursor();
}

void TerminalWidget::stopPty() {
    ++m_ptyGeneration;
#ifdef Q_OS_WIN
    m_ptyStopRequested.store(true, std::memory_order_release);
    if (m_ptyStopEvent) {
        ::SetEvent(static_cast<HANDLE>(m_ptyStopEvent));
    }
    if (m_ptyWaitThread.joinable()) {
        m_ptyWaitThread.join();
    }
    if (m_ptyInWrite) {
        ::CloseHandle(static_cast<HANDLE>(m_ptyInWrite));
        m_ptyInWrite = nullptr;
    }
    if (m_childProcess) {
        // Terminate any still-running (or still-initializing) child shell BEFORE closing ConPTY
        // so Windows does not fail kernelbase.dll console attach with 0xC0000142.
        if (::WaitForSingleObject(static_cast<HANDLE>(m_childProcess), 0) == WAIT_TIMEOUT) {
            ::TerminateProcess(static_cast<HANDLE>(m_childProcess), 0);
            ::WaitForSingleObject(static_cast<HANDLE>(m_childProcess), 500);
        }
    }
    if (m_conpty) {
        // m_ptyReadThread continues draining m_ptyOutRead until EOF while ClosePseudoConsole tears down.
        ::ClosePseudoConsole(static_cast<HPCON>(m_conpty));
        m_conpty = nullptr;
    }
    m_ptyDrainStop.store(true, std::memory_order_release);
    if (m_ptyOutRead) {
        ::CancelIoEx(static_cast<HANDLE>(m_ptyOutRead), nullptr);
    }
    if (m_ptyReadThread.joinable()) {
        m_ptyReadThread.join();
    }
    if (m_ptyOutRead) {
        ::CloseHandle(static_cast<HANDLE>(m_ptyOutRead));
        m_ptyOutRead = nullptr;
    }
    if (m_childProcess) {
        ::CloseHandle(static_cast<HANDLE>(m_childProcess));
        m_childProcess = nullptr;
    }
    if (m_ptyStopEvent) {
        ::CloseHandle(static_cast<HANDLE>(m_ptyStopEvent));
        m_ptyStopEvent = nullptr;
    }
#else
    if (m_ptyNotifier) {
        m_ptyNotifier->setEnabled(false);
        delete m_ptyNotifier;
        m_ptyNotifier = nullptr;
    }
    if (m_ptyMasterFd >= 0) {
        ::close(m_ptyMasterFd);
        m_ptyMasterFd = -1;
    }
    if (m_childPid > 0) {
        ::kill(-m_childPid, SIGHUP);
        ::kill(m_childPid, SIGHUP);
        int status = 0;
        bool reaped = false;
        for (int i = 0; i < 100; ++i) {
            const pid_t w = ::waitpid(m_childPid, &status, WNOHANG);
            if (w > 0 || (w < 0 && errno != EINTR)) {
                reaped = true;
                break;
            }
            ::usleep(1500);
        }
        if (!reaped) {
            ::kill(-m_childPid, SIGKILL);
            ::kill(m_childPid, SIGKILL);
            while (::waitpid(m_childPid, &status, 0) < 0 && errno == EINTR) {
            }
        }
        m_childPid = -1;
    }
#endif
}

TerminalWidget::~TerminalWidget() {
    if (isDaemonBacked() && m_backend) {
        m_backend->stop(m_detachOnDestroy);
    }
    stopPty();
    if (m_commandTracker) {
        m_commandTracker->clearTrackedRows();
    }
    if (!isDaemonBacked() && m_historyFileCreated && !m_preserveHistoryOnDestroy && !m_paneId.isEmpty() &&
        !GhosttyUnionSession::savedSessionPaneIds().contains(m_paneId)) {
        GhosttyUnionHistory::removePaneHistory(m_paneId);
    }
    destroyGhostty();
}

bool TerminalWidget::switchShellProfile(const GhosttyUnionShell::ShellProfile &profile) {
    if (!profile.isValid() || !m_terminal || isMobileLeased()) {
        return false;
    }

    const QString prevLiveCwd = liveWorkingDirectory();
    const GhosttyUnionShell::ShellKind prevKind = m_shellProfile.kind;
    const QString newCwd = GhosttyUnionShell::resolveInitialCwd(
        profile, QString(), prevLiveCwd, prevKind);

    // Snapshot current pane state so any spawn failure (missing binary, bad shebang/ENOEXEC,
    // CreateProcessW failure) rolls back cleanly without terminating the running shell.
    const GhosttyUnionShell::ShellProfile oldProfile = m_shellProfile;
    const GhosttyUnionShell::CwdPolicy oldCwdPolicy = m_cwdPolicy;
    const QString oldPwd = m_pwd;
    const bool oldHasOsc7Pwd = m_hasOsc7Pwd;
    const QString oldPaneId = m_paneId;
    const bool oldHistoryFileCreated = m_historyFileCreated;
    const bool oldPreserveHistory = m_preserveHistoryOnDestroy;
    const bool oldExitedEmitted = m_exitedEmitted;
    const bool oldStartShellPending = m_startShellPending;

    const QString newPaneId = GhosttyUnionHistory::generatePaneId();
    m_paneId = newPaneId;
    m_historyFileCreated = false;
    m_preserveHistoryOnDestroy = false;
    m_shellProfile = profile;
    m_cwdPolicy = GhosttyUnionShell::cwdPolicyForProfile(m_shellProfile);
    m_pwd = newCwd;
    m_hasOsc7Pwd = false;
    m_exitedEmitted = false;
    m_startShellPending = false;

    resizeTerminalToWidget();
    if (!spawnShell(m_pwd, /*replaceExisting=*/true)) {
        if (m_historyFileCreated && !m_paneId.isEmpty() &&
            !GhosttyUnionSession::savedSessionPaneIds().contains(m_paneId)) {
            GhosttyUnionHistory::removePaneHistory(m_paneId);
        }
        m_shellProfile = oldProfile;
        m_cwdPolicy = oldCwdPolicy;
        m_pwd = oldPwd;
        m_hasOsc7Pwd = oldHasOsc7Pwd;
        m_paneId = oldPaneId;
        m_historyFileCreated = oldHistoryFileCreated;
        m_preserveHistoryOnDestroy = oldPreserveHistory;
        m_exitedEmitted = oldExitedEmitted;
        m_startShellPending = oldStartShellPending;

        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION "
                               "event_name=shell.spawn.failed id="
                            << profile.id << " program=" << profile.program << "\n";
        return false;
    }

    if (oldHistoryFileCreated && !oldPreserveHistory && !oldPaneId.isEmpty() &&
        !GhosttyUnionSession::savedSessionPaneIds().contains(oldPaneId)) {
        GhosttyUnionHistory::removePaneHistory(oldPaneId);
    }

    if (m_commandTracker) {
        m_commandTracker->resetSessionTracking();
    }
    if (m_commandOverlay) {
        m_commandOverlay->hideSuggestion();
        m_commandOverlay->updateHoverRow(std::nullopt, true);
    }
    resetTerminal();
    m_title = m_shellProfile.fallbackTitle();
    Q_EMIT titleChanged(m_title);
    Q_EMIT shellProfileChanged(m_shellProfile);
    return true;
}

QString TerminalWidget::historyFilePath() const {
    return GhosttyUnionHistory::historyFilePath(m_paneId);
}

bool TerminalWidget::initGhostty() {
    if (ghostty_terminal_new(nullptr, &m_terminal, m_cols, m_rows) != GHOSTTY_SUCCESS) {
        return false;
    }
    m_appliedVtCols = m_cols;
    m_appliedVtRows = m_rows;
    m_appliedCellWidth = m_cellWidth;
    m_appliedCellHeight = m_cellHeight;
    m_appliedVtCellWidth = deviceCellWidth();
    m_appliedVtCellHeight = deviceCellHeight();
    ghostty_terminal_resize(m_terminal, m_cols, m_rows,
                            static_cast<uint32_t>(m_appliedVtCellWidth),
                            static_cast<uint32_t>(m_appliedVtCellHeight));
    if (ghostty_render_state_new(nullptr, &m_renderState) != GHOSTTY_SUCCESS ||
        ghostty_render_state_row_iterator_new(nullptr, &m_rowIter) != GHOSTTY_SUCCESS ||
        ghostty_render_state_row_cells_new(nullptr, &m_cellsIter) != GHOSTTY_SUCCESS ||
        ghostty_render_state_image_iterator_new(nullptr, &m_imageIter) != GHOSTTY_SUCCESS ||
        ghostty_key_encoder_new(nullptr, &m_keyEncoder) != GHOSTTY_SUCCESS ||
        ghostty_key_event_new(nullptr, &m_keyEvent) != GHOSTTY_SUCCESS ||
        ghostty_mouse_encoder_new(nullptr, &m_mouseEncoder) != GHOSTTY_SUCCESS ||
        ghostty_mouse_event_new(nullptr, &m_mouseEvent) != GHOSTTY_SUCCESS ||
        ghostty_selection_gesture_new(nullptr, &m_gesture) != GHOSTTY_SUCCESS ||
        ghostty_selection_gesture_event_new(nullptr, &m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_PRESS) != GHOSTTY_SUCCESS ||
        ghostty_selection_gesture_event_new(nullptr, &m_dragEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_DRAG) != GHOSTTY_SUCCESS ||
        ghostty_selection_gesture_event_new(nullptr, &m_releaseEvent, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_RELEASE) != GHOSTTY_SUCCESS) {
        destroyGhostty();
        return false;
    }

    bindTerminalCallbacksAndOptions();
    return true;
}

void TerminalWidget::bindTerminalCallbacksAndOptions() {
    if (!m_terminal) {
        return;
    }
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_USERDATA, this);
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_WRITE_PTY, reinterpret_cast<const void *>(&TerminalWidget::onWritePty));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED, reinterpret_cast<const void *>(&TerminalWidget::onTitleChanged));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_PWD_CHANGED, reinterpret_cast<const void *>(&TerminalWidget::onPwdChanged));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_BELL, reinterpret_cast<const void *>(&TerminalWidget::onBell));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SIZE, reinterpret_cast<const void *>(&TerminalWidget::onSizeQuery));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_COLOR_SCHEME, reinterpret_cast<const void *>(&TerminalWidget::onColorSchemeQuery));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_DEVICE_ATTRIBUTES, reinterpret_cast<const void *>(&TerminalWidget::onDeviceAttributesQuery));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_XTVERSION, reinterpret_cast<const void *>(&TerminalWidget::onXtversionQuery));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_RENDER_HOLD, reinterpret_cast<const void *>(&TerminalWidget::onRenderHold));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_RESET, reinterpret_cast<const void *>(&TerminalWidget::onReset));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SEMANTIC_PROMPT, reinterpret_cast<const void *>(&TerminalWidget::onSemanticPrompt));

    constexpr size_t maxKittyApcBytes = 128ULL * 1024ULL * 1024ULL;
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_APC_MAX_BYTES_KITTY, &maxKittyApcBytes);
    constexpr size_t maxContinuationBytes = 1024ULL * 1024ULL;
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_CONTINUATION_MAX_BYTES, &maxContinuationBytes);

    GhosttyUnionVtConfig::applyVtOptions(
        m_terminal, m_config->terminal, nullptr, this,
        &TerminalWidget::onClipboardWrite,
        &TerminalWidget::onClipboardRead,
        &TerminalWidget::onDesktopNotification,
        nullptr,
        &m_appliedVtLimits);

    if (m_mouseEncoder) {
        constexpr bool trackLastCell = true;
        ghostty_mouse_encoder_set(m_mouseEncoder, GHOSTTY_MOUSE_ENCODER_OPT_TRACK_LAST_CELL, &trackLastCell);
    }
    applyTerminalPalette();
}

void TerminalWidget::applyTerminalPalette() const {
    GhosttyUnionVtConfig::applyVtPalette(m_terminal, effectivePalette());
}

void TerminalWidget::applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config, bool isInitial) {
    const std::shared_ptr<const GhosttyUnionConfig::AppConfig> prev = m_config;
    m_config = config ? config : GhosttyUnionConfig::AppConfig::defaults();

    const QString prevFamily = prev ? prev->font.family : QString();
    const qreal prevPointSize = m_basePointSize;
    const int prevHeightAdj = prev ? prev->font.cellHeightAdjust : 0;
    const int prevPadX = m_padX;
    const int prevPadY = m_padY;

    m_configPointSize = m_config->font.size;
    m_basePointSize = std::clamp(m_configPointSize + m_zoomDelta, m_config->font.zoomMin, m_config->font.zoomMax);
    m_padX = m_config->terminal.paddingX;
    m_padY = m_config->terminal.paddingY;

    if (m_blinkTimer.interval() != m_config->terminal.cursorBlinkIntervalMs) {
        m_blinkTimer.setInterval(m_config->terminal.cursorBlinkIntervalMs);
    }

    const bool fontChanged = isInitial || (prevFamily != m_config->font.family)
                             || (std::abs(prevPointSize - m_basePointSize) > 0.001)
                             || (prevHeightAdj != m_config->font.cellHeightAdjust);
    const bool padChanged = isInitial || (prevPadX != m_padX) || (prevPadY != m_padY);

    if (fontChanged) {
        updateFontMetrics();
    }
    if (m_terminal) {
        const GhosttyUnionConfig::TerminalConfig *prevTerm = (!isInitial && prev) ? &prev->terminal : nullptr;
        GhosttyUnionVtConfig::applyVtOptions(
            m_terminal, m_config->terminal, prevTerm, this,
            &TerminalWidget::onClipboardWrite,
            &TerminalWidget::onClipboardRead,
            &TerminalWidget::onDesktopNotification,
            nullptr,
            &m_appliedVtLimits);
        applyTerminalPalette();
        for (CachedRow &row : m_rowCache) {
            row.valid = false;
        }
        if (fontChanged || padChanged) {
            m_resizeCoalesceTimer.stop();
            resizeTerminalToWidget();
        } else {
            updateRenderState(true);
            update();
        }
    }
}

void TerminalWidget::setTerminalTheme(GhosttyUnionTheme::TerminalThemeId id) {
    if (m_themeId == id && !m_customPalette.has_value() && m_customThemeName.isEmpty()) {
        return;
    }
    m_themeId = id;
    m_customThemeName.clear();
    m_customPalette.reset();
    if (m_terminal) {
        applyTerminalPalette();
        for (CachedRow &row : m_rowCache) {
            row.valid = false;
        }
        updateRenderState(true);
        update();
    }
}

void TerminalWidget::setCustomTerminalTheme(const QString &name,
                                            const GhosttyUnionTheme::TerminalPalette &palette) {
    m_customThemeName = name;
    m_customPalette = palette;
    if (m_terminal) {
        applyTerminalPalette();
        for (CachedRow &row : m_rowCache) {
            row.valid = false;
        }
        updateRenderState(true);
        update();
    }
}

void TerminalWidget::destroyGhostty() {
    if (m_search) {
        ghostty_search_free(m_search);
        m_search = nullptr;
    }
    if (m_gesture) {
        ghostty_selection_gesture_free(m_gesture, m_terminal);
        m_gesture = nullptr;
    }
    ghostty_selection_gesture_event_free(m_pressEvent);
    ghostty_selection_gesture_event_free(m_dragEvent);
    ghostty_selection_gesture_event_free(m_releaseEvent);
    m_pressEvent = m_dragEvent = m_releaseEvent = nullptr;

    ghostty_mouse_event_free(m_mouseEvent);
    ghostty_mouse_encoder_free(m_mouseEncoder);
    m_mouseEvent = nullptr;
    m_mouseEncoder = nullptr;

    ghostty_key_event_free(m_keyEvent);
    ghostty_key_encoder_free(m_keyEncoder);
    m_keyEvent = nullptr;
    m_keyEncoder = nullptr;

    ghostty_render_state_image_iterator_free(m_imageIter);
    ghostty_render_state_row_cells_free(m_cellsIter);
    ghostty_render_state_row_iterator_free(m_rowIter);
    ghostty_render_state_free(m_renderState);
    m_imageIter = nullptr;
    m_cellsIter = nullptr;
    m_rowIter = nullptr;
    m_renderState = nullptr;

    m_kittyAnimTimer.stop();
    m_visiblePlacements.clear();
    m_textureCache.clear();
    m_pendingOsc1337Seqs.clear();

    ghostty_terminal_free(m_terminal);
    m_terminal = nullptr;
}

bool TerminalWidget::hasActivePty() const {
    if (isDaemonBacked()) {
        return m_backend && m_backend->isActive();
    }
#ifdef Q_OS_WIN
    return m_conpty != nullptr && m_ptyInWrite != nullptr;
#else
    return m_ptyMasterFd >= 0;
#endif
}

bool TerminalWidget::spawnShell(const QString &workingDirectory, bool replaceExisting) {
    GhosttyUnionShell::ShellLaunchRequest launchReq;
    launchReq.profile = m_shellProfile;
    launchReq.workingDirectory = workingDirectory;
    launchReq.targetOs = GhosttyUnionShell::currentTargetOs();
    launchReq.enablePaneHistory = true;
    launchReq.paneHistoryPath = GhosttyUnionHistory::historyFilePath(m_paneId);

    const Qt::CaseSensitivity envCase =
        (launchReq.targetOs == GhosttyUnionShell::TargetOs::Windows) ? Qt::CaseInsensitive : Qt::CaseSensitive;
    QString osc133OptOut;
    bool hasProfileOsc133 = false;
    for (auto it = m_shellProfile.env.constBegin(); it != m_shellProfile.env.constEnd(); ++it) {
        if (it.key().compare(QLatin1String("GHOSTTY_UNION_NO_OSC133"), envCase) == 0) {
            osc133OptOut = it.value().trimmed();
            hasProfileOsc133 = true;
            break;
        }
    }
    if (!hasProfileOsc133) {
        osc133OptOut = qEnvironmentVariable("GHOSTTY_UNION_NO_OSC133").trimmed();
    }
    launchReq.disableOsc133Integration = (osc133OptOut == QLatin1String("1"));

#ifndef Q_OS_WIN
    const auto tiDetect = GhosttyUnionVtConfig::detectGhosttyTerminfo();
    launchReq.hasGhosttyTerminfo = tiDetect.hasGhostty;
    launchReq.ghosttyTerminfoDir = tiDetect.dir;
    if (m_config) {
        launchReq.terminfoOverride = m_config->terminal.terminfo;
    }
    const auto ghosttyRes = GhosttyUnionHistory::detectGhosttyResources();
    launchReq.hasGhosttyResources = ghosttyRes.found;
    launchReq.ghosttyResourcesDir = ghosttyRes.resourcesDir;
    launchReq.ghosttyBinDir = ghosttyRes.binDir;
    if (m_shellProfile.kind == GhosttyUnionShell::ShellKind::PosixZsh) {
        launchReq.zshWrapperDir = GhosttyUnionHistory::ensureZshWrapperDir();
        launchReq.ghosttyZshEnvPath = GhosttyUnionHistory::detectGhosttyZshEnvPath();
        if (!launchReq.ghosttyZshEnvPath.isEmpty()) {
            launchReq.ghosttyZshDir = QFileInfo(launchReq.ghosttyZshEnvPath).absolutePath();
        }
        const QString profileZdot = m_shellProfile.env.value(QStringLiteral("ZDOTDIR")).trimmed();
        const QString existingZdot = profileZdot.isEmpty() ? qEnvironmentVariable("ZDOTDIR").trimmed() : profileZdot;
        if (!existingZdot.isEmpty() &&
            existingZdot != launchReq.zshWrapperDir &&
            (launchReq.ghosttyZshDir.isEmpty() || existingZdot != launchReq.ghosttyZshDir)) {
            launchReq.origZdotDir = existingZdot;
        }
    } else if (m_shellProfile.kind == GhosttyUnionShell::ShellKind::PosixBash &&
               !launchReq.paneHistoryPath.isEmpty()) {
        launchReq.bashRcPath = GhosttyUnionHistory::ensureBashRcFile();
    }
#endif

    GhosttyUnionShell::ShellLaunchPlan plan = GhosttyUnionShell::compileLaunchPlan(launchReq);
    if (!plan.valid) {
        if (!plan.diagnosticMessage.isEmpty()) {
            QTextStream(stderr) << "ghostty-union: " << plan.diagnosticMessage << "\n";
        }
        return false;
    }

    if (plan.historyMode != GhosttyUnionShell::HistoryMode::None) {
        const QString createdPath = GhosttyUnionHistory::ensureHistoryFile(m_paneId);
        m_historyFileCreated = !createdPath.isEmpty();
        if (!m_historyFileCreated) {
            launchReq.enablePaneHistory = false;
            launchReq.paneHistoryPath.clear();
            plan = GhosttyUnionShell::compileLaunchPlan(launchReq);
        }
    } else {
        m_historyFileCreated = false;
    }
    if (!plan.diagnosticMessage.isEmpty()) {
        const QStringList diagLines = plan.diagnosticMessage.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &diagLine : diagLines) {
            QTextStream(stderr) << "ghostty-union: " << diagLine << "\n";
        }
    }

    if (isDaemonBacked() && m_backend) {
        GhosttyUnionHandoff::ShellLaunchPlan dplan;
        dplan.program = plan.program;
        dplan.argv = plan.posixArgv;
        for (auto it = plan.envSet.constBegin(); it != plan.envSet.constEnd(); ++it) {
            dplan.env.append({it.key(), it.value()});
        }
        dplan.cwd = workingDirectory;
        if (!m_backend->start(dplan, m_paneId, launchReq.paneHistoryPath, m_cols, m_rows)) {
            return false;
        }
        m_appliedPtyCols = m_cols;
        m_appliedPtyRows = m_rows;
        m_appliedCellWidth = m_cellWidth;
        m_appliedCellHeight = m_cellHeight;
        return true;
    }

#ifdef Q_OS_WIN
    HANDLE ptyInRead = INVALID_HANDLE_VALUE;
    HANDLE ptyInWrite = INVALID_HANDLE_VALUE;
    HANDLE ptyOutRead = INVALID_HANDLE_VALUE;
    HANDLE ptyOutWrite = INVALID_HANDLE_VALUE;

    if (!::CreatePipe(&ptyInRead, &ptyInWrite, nullptr, 0)) {
        return false;
    }
    if (!::CreatePipe(&ptyOutRead, &ptyOutWrite, nullptr, 0)) {
        ::CloseHandle(ptyInRead);
        ::CloseHandle(ptyInWrite);
        return false;
    }

    COORD conSize{};
    conSize.X = static_cast<SHORT>(std::clamp<int>(m_cols, 1, 32767));
    conSize.Y = static_cast<SHORT>(std::clamp<int>(m_rows, 1, 32767));
    HPCON hPC = nullptr;
    const HRESULT hr = ::CreatePseudoConsole(conSize, ptyInRead, ptyOutWrite, 0, &hPC);
    ::CloseHandle(ptyInRead);
    ::CloseHandle(ptyOutWrite);
    if (FAILED(hr) || !hPC) {
        ::CloseHandle(ptyInWrite);
        ::CloseHandle(ptyOutRead);
        return false;
    }

    std::wstring cmdLineW = plan.win32CommandLine.toStdWString();
    cmdLineW.push_back(L'\0');

    // Build child-only UTF-16 environment block (sorted case-insensitively per CreateProcessW contract)
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const QString &key : plan.envUnset) {
        env.remove(key);
    }
    for (auto it = plan.envSet.constBegin(); it != plan.envSet.constEnd(); ++it) {
        env.insert(it.key(), it.value());
    }
    QStringList envList = env.toStringList();
    std::sort(envList.begin(), envList.end(), [](const QString &a, const QString &b) {
        const qsizetype eqA = a.indexOf(QLatin1Char('='));
        const qsizetype eqB = b.indexOf(QLatin1Char('='));
        const QStringView keyA = (eqA >= 0) ? QStringView(a).left(eqA) : QStringView(a);
        const QStringView keyB = (eqB >= 0) ? QStringView(b).left(eqB) : QStringView(b);
        return keyA.compare(keyB, Qt::CaseInsensitive) < 0;
    });
    std::vector<wchar_t> envBlock;
    for (const QString &entry : envList) {
        const std::wstring w = entry.toStdWString();
        envBlock.insert(envBlock.end(), w.begin(), w.end());
        envBlock.push_back(L'\0');
    }
    if (envBlock.empty()) {
        envBlock.push_back(L'\0');
    }
    envBlock.push_back(L'\0');

    SIZE_T attrListSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrListSize);
    std::vector<uint8_t> attrStorage(attrListSize);
    auto *attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrStorage.data());
    if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrListSize) ||
        !::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                     hPC, sizeof(hPC), nullptr, nullptr)) {
        ::ClosePseudoConsole(hPC);
        ::CloseHandle(ptyInWrite);
        ::CloseHandle(ptyOutRead);
        return false;
    }

    HANDLE stopEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent) {
        ::DeleteProcThreadAttributeList(attrList);
        ::ClosePseudoConsole(hPC);
        ::CloseHandle(ptyInWrite);
        ::CloseHandle(ptyOutRead);
        return false;
    }

    // Isolate standard handles from parent redirection so Windows binds stdio strictly to ConPTY.
    STARTUPINFOEXW siEx{};
    siEx.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    siEx.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    siEx.StartupInfo.hStdInput = nullptr;
    siEx.StartupInfo.hStdOutput = nullptr;
    siEx.StartupInfo.hStdError = nullptr;
    siEx.lpAttributeList = attrList;

    std::wstring cwdW;
    LPCWSTR cwdPtr = nullptr;
    if (!plan.win32CurrentDirectory.isEmpty() && QDir(plan.win32CurrentDirectory).exists()) {
        cwdW = QDir::toNativeSeparators(plan.win32CurrentDirectory).toStdWString();
        cwdPtr = cwdW.c_str();
    }

    PROCESS_INFORMATION pi{};
    const BOOL created = ::CreateProcessW(
        nullptr,
        cmdLineW.data(),
        nullptr,
        nullptr,
        FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
        envBlock.data(),
        cwdPtr,
        &siEx.StartupInfo,
        &pi);
    ::DeleteProcThreadAttributeList(attrList);

    if (!created) {
        ::CloseHandle(stopEvent);
        ::ClosePseudoConsole(hPC);
        ::CloseHandle(ptyInWrite);
        ::CloseHandle(ptyOutRead);
        return false;
    }

    ::CloseHandle(pi.hThread);
    if (replaceExisting) {
        stopPty();
    }
    m_conpty = hPC;
    m_ptyInWrite = ptyInWrite;
    m_ptyOutRead = ptyOutRead;
    m_childProcess = pi.hProcess;
    m_ptyStopEvent = stopEvent;
    m_appliedPtyCols = m_cols;
    m_appliedPtyRows = m_rows;
    m_appliedCellWidth = m_cellWidth;
    m_appliedCellHeight = m_cellHeight;
    m_ptyStopRequested.store(false);
    m_ptyDrainStop.store(false);

    const QPointer<TerminalWidget> guard(this);
    const uint64_t ptyGen = m_ptyGeneration;
    HANDLE outReadHandle = ptyOutRead;
    HANDLE childProcHandle = pi.hProcess;
    m_ptyReadThread = std::thread([this, guard, ptyGen, outReadHandle, childProcHandle]() {
        char buf[32768];
        DWORD bytesRead = 0;
        while (!m_ptyDrainStop.load(std::memory_order_acquire)) {
            if (!::ReadFile(outReadHandle, buf, sizeof(buf), &bytesRead, nullptr) || bytesRead == 0) {
                break;
            }
            if (m_ptyStopRequested.load(std::memory_order_acquire)) {
                continue;
            }
            QByteArray chunk(buf, static_cast<qsizetype>(bytesRead));
            QMetaObject::invokeMethod(
                this,
                [guard, ptyGen, chunk = std::move(chunk)]() {
                    if (guard) {
                        guard->onWindowsPtyData(ptyGen, chunk);
                    }
                },
                Qt::QueuedConnection);
        }
        if (!m_ptyStopRequested.load(std::memory_order_acquire)) {
            DWORD exitCode = 0;
            ::WaitForSingleObject(childProcHandle, 250);
            ::GetExitCodeProcess(childProcHandle, &exitCode);
            QMetaObject::invokeMethod(
                this,
                [guard, ptyGen, code = static_cast<int>(exitCode)]() {
                    if (guard) {
                        guard->onWindowsPtyExited(ptyGen, code);
                    }
                },
                Qt::QueuedConnection);
        }
    });
    // ConPTY keeps ptyOutWrite open until ClosePseudoConsole, so watch hProcess directly for shell exit.
    m_ptyWaitThread = std::thread([this, guard, ptyGen, childProcHandle, stopEvent]() {
        HANDLE waitHandles[2] = {childProcHandle, stopEvent};
        const DWORD waitRes = ::WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        if (waitRes == WAIT_OBJECT_0 && !m_ptyStopRequested.load(std::memory_order_acquire)) {
            DWORD exitCode = 0;
            ::GetExitCodeProcess(childProcHandle, &exitCode);
            QMetaObject::invokeMethod(
                this,
                [guard, ptyGen, code = static_cast<int>(exitCode)]() {
                    if (guard) {
                        guard->onWindowsPtyExited(ptyGen, code);
                    }
                },
                Qt::QueuedConnection);
        }
    });
    return true;
#else
    QString execProgram = plan.program;
    if (execProgram.contains(QLatin1Char('/'))) {
        const QFileInfo progInfo(execProgram);
        if (!progInfo.exists() || progInfo.isDir() || !progInfo.isExecutable()) {
            return false;
        }
    } else {
        const QString found = QStandardPaths::findExecutable(execProgram);
        if (found.isEmpty()) {
            return false;
        }
        const QFileInfo progInfo(found);
        if (progInfo.isDir() || !progInfo.isExecutable()) {
            return false;
        }
        execProgram = found;
    }

    const int devCw = deviceCellWidth();
    const int devCh = deviceCellHeight();
    winsize ws{
        .ws_row = m_rows,
        .ws_col = m_cols,
        .ws_xpixel = static_cast<unsigned short>(std::min<int>(65535, static_cast<int>(m_cols) * devCw)),
        .ws_ypixel = static_cast<unsigned short>(std::min<int>(65535, static_cast<int>(m_rows) * devCh)),
    };

    int masterFd = -1;
    int slaveFd = -1;
    if (::openpty(&masterFd, &slaveFd, nullptr, nullptr, &ws) != 0) {
        return false;
    }
    ::fcntl(masterFd, F_SETFD, FD_CLOEXEC);
    ::fcntl(slaveFd, F_SETFD, FD_CLOEXEC);

    int execErrPipe[2] = {-1, -1};
    if (::pipe(execErrPipe) != 0) {
        ::close(masterFd);
        ::close(slaveFd);
        return false;
    }
    ::fcntl(execErrPipe[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(execErrPipe[1], F_SETFD, FD_CLOEXEC);

    // Materialize full argv and envp strictly BEFORE fork() so the child calls only
    // POSIX async-signal-safe syscalls and execve() (no post-fork setenv/malloc).
    const QByteArray cwdBytes = workingDirectory.toUtf8();
    const QByteArray execProgBytes = execProgram.toLocal8Bit();
    std::vector<QByteArray> argvStorage;
    argvStorage.reserve(static_cast<size_t>(plan.posixArgv.size()));
    for (int i = 0; i < plan.posixArgv.size(); ++i) {
        argvStorage.push_back((i == 0) ? execProgBytes : plan.posixArgv[i].toLocal8Bit());
    }
    if (argvStorage.empty()) {
        argvStorage.push_back(execProgBytes);
    }
    std::vector<char *> argvPtrs;
    argvPtrs.reserve(argvStorage.size() + 1);
    for (QByteArray &arg : argvStorage) {
        argvPtrs.push_back(arg.data());
    }
    argvPtrs.push_back(nullptr);

    QProcessEnvironment childEnv = QProcessEnvironment::systemEnvironment();
    for (const QString &key : plan.envUnset) {
        childEnv.remove(key);
    }
    for (auto it = plan.envSet.constBegin(); it != plan.envSet.constEnd(); ++it) {
        if (it.key() == QLatin1String("TERMINFO") && childEnv.contains(QStringLiteral("TERMINFO"))) {
            continue;
        }
        childEnv.insert(it.key(), it.value());
    }
    const QStringList envEntries = childEnv.toStringList();
    std::vector<QByteArray> envpStorage;
    envpStorage.reserve(static_cast<size_t>(envEntries.size()));
    for (const QString &entry : envEntries) {
        envpStorage.push_back(entry.toLocal8Bit());
    }
    std::vector<char *> envpPtrs;
    envpPtrs.reserve(envpStorage.size() + 1);
    for (QByteArray &entry : envpStorage) {
        envpPtrs.push_back(entry.data());
    }
    envpPtrs.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(execErrPipe[0]);
        ::close(execErrPipe[1]);
        ::close(masterFd);
        ::close(slaveFd);
        return false;
    }

    if (pid == 0) {
        ::close(masterFd);
        ::close(execErrPipe[0]);
        ::signal(SIGINT, SIG_DFL);
        ::signal(SIGQUIT, SIG_DFL);
        ::signal(SIGTERM, SIG_DFL);
        ::signal(SIGCHLD, SIG_DFL);
        ::signal(SIGPIPE, SIG_DFL);

        ::setsid();
        ::ioctl(slaveFd, TIOCSCTTY, 0);

        ::dup2(slaveFd, STDIN_FILENO);
        ::dup2(slaveFd, STDOUT_FILENO);
        ::dup2(slaveFd, STDERR_FILENO);
        if (slaveFd > STDERR_FILENO) {
            ::close(slaveFd);
        }

        if (!cwdBytes.isEmpty()) {
            const int chdirIgnored = ::chdir(cwdBytes.constData());
            (void)chdirIgnored;
        }

        ::execve(execProgBytes.constData(), argvPtrs.data(), envpPtrs.data());
        const int err = errno;
        const ssize_t ignored = ::write(execErrPipe[1], &err, sizeof(err));
        (void)ignored;
        ::close(execErrPipe[1]);
        ::_exit(127);
    }

    ::close(slaveFd);
    ::close(execErrPipe[1]);
    int childExecErrno = 0;
    ssize_t errRead = 0;
    do {
        errRead = ::read(execErrPipe[0], &childExecErrno, sizeof(childExecErrno));
    } while (errRead < 0 && errno == EINTR);
    ::close(execErrPipe[0]);
    if (errRead > 0) {
        while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        ::close(masterFd);
        return false;
    }

    if (replaceExisting) {
        stopPty();
    }
    m_childPid = pid;
    m_ptyMasterFd = masterFd;
    m_appliedPtyCols = m_cols;
    m_appliedPtyRows = m_rows;
    m_appliedCellWidth = m_cellWidth;
    m_appliedCellHeight = m_cellHeight;
    const int flags = ::fcntl(m_ptyMasterFd, F_GETFL, 0);
    ::fcntl(m_ptyMasterFd, F_SETFL, flags | O_NONBLOCK);

    m_ptyNotifier = new QSocketNotifier(m_ptyMasterFd, QSocketNotifier::Read, this);
    connect(m_ptyNotifier, &QSocketNotifier::activated, this, &TerminalWidget::onPtyReadable);
    return true;
#endif
}

#ifdef Q_OS_WIN
void TerminalWidget::onWindowsPtyData(uint64_t generation, const QByteArray &data) {
    if (generation != m_ptyGeneration || !m_terminal || data.isEmpty()) {
        return;
    }
    feedVtStream(reinterpret_cast<const uint8_t *>(data.constData()), static_cast<size_t>(data.size()));
    m_blinkVisible = true;
    if (!m_renderHeld) {
        updateRenderState(false);
    }
    update();
}

void TerminalWidget::onWindowsPtyExited(uint64_t generation, int exitCode) {
    if (generation != m_ptyGeneration) {
        return;
    }
    if (!m_exitedEmitted) {
        m_exitedEmitted = true;
        Q_EMIT exited(this, exitCode);
    }
}
#else
void TerminalWidget::onPtyReadable() {
    if (m_ptyMasterFd < 0 || !m_terminal) {
        return;
    }

    uint8_t buf[32768];
    bool hadData = false;
    for (;;) {
        const ssize_t n = ::read(m_ptyMasterFd, buf, sizeof(buf));
        if (n > 0) {
            hadData = true;
            feedVtStream(buf, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) {
            // Child closed PTY (shell exited)
            if (m_ptyNotifier) {
                m_ptyNotifier->setEnabled(false);
            }
            if (!m_exitedEmitted) {
                m_exitedEmitted = true;
                int status = 0;
                if (m_childPid > 0) {
                    ::waitpid(m_childPid, &status, WNOHANG);
                    m_childPid = -1;
                }
                Q_EMIT exited(this, WIFEXITED(status) ? WEXITSTATUS(status) : 0);
            }
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }
        // EIO when slave closed
        if (m_ptyNotifier) {
            m_ptyNotifier->setEnabled(false);
        }
        if (!m_exitedEmitted) {
            m_exitedEmitted = true;
            int status = 0;
            if (m_childPid > 0) {
                ::waitpid(m_childPid, &status, WNOHANG);
                m_childPid = -1;
            }
            Q_EMIT exited(this, WIFEXITED(status) ? WEXITSTATUS(status) : 0);
        }
        return;
    }

    if (hadData) {
        m_blinkVisible = true;
        if (!m_renderHeld) {
            updateRenderState(false);
        }
        update();
    }
}
#endif

void TerminalWidget::flushPtyBytes(const uint8_t *data, size_t len) const {
    if (!data || len == 0) {
        return;
    }
    if (m_ptyOutputSpy) {
        m_ptyOutputSpy(QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(len)));
    }
    if (isDaemonBacked()) {
        if (!m_suppressWritePty && !isMobileLeased() && m_backend) {
            m_backend->writeBytes(data, len);
        }
        return;
    }
#ifdef Q_OS_WIN
    if (!m_ptyInWrite) {
        return;
    }
    size_t sent = 0;
    while (sent < len) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - sent, 65536));
        if (!::WriteFile(static_cast<HANDLE>(m_ptyInWrite), data + sent, chunk, &written, nullptr) || written == 0) {
            break;
        }
        sent += static_cast<size_t>(written);
    }
#else
    if (m_ptyMasterFd < 0) {
        return;
    }
    size_t sent = 0;
    while (sent < len) {
        const ssize_t w = ::write(m_ptyMasterFd, data + sent, len - sent);
        if (w > 0) {
            sent += static_cast<size_t>(w);
        } else if (w < 0 && errno == EINTR) {
            continue;
        } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            ::usleep(1000);
        } else {
            break;
        }
    }
#endif
}

void TerminalWidget::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (m_startShellPending && !hasActivePty()) {
        QTimer::singleShot(0, this, &TerminalWidget::ensureShellSpawned);
    } else if (hasActivePty()) {
        m_resizeCoalesceTimer.start();
    }
}

void TerminalWidget::ensureShellSpawned() {
    if (!m_startShellPending || hasActivePty() || !m_terminal) {
        return;
    }
    m_startShellPending = false;
    resizeTerminalToWidget();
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

void TerminalWidget::feedVtStream(const uint8_t *data, size_t len) {
    if (!m_terminal || !data || len == 0) {
        return;
    }

    auto hasPendingGroundWork = [this]() {
        return m_pendingCommandEndSanitize || !m_pendingOsc1337Seqs.isEmpty();
    };

    auto tryFlushAtGround = [this, &hasPendingGroundWork]() {
        if (!hasPendingGroundWork()) {
            return;
        }
        bool atGround = false;
        if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_VT_GROUND, &atGround) != GHOSTTY_SUCCESS || !atGround) {
            return;
        }
        if (!m_pendingOsc1337Seqs.isEmpty()) {
            const QVector<QByteArray> queued = std::move(m_pendingOsc1337Seqs);
            m_pendingOsc1337Seqs.clear();
            for (const QByteArray &seq : queued) {
                if (!seq.isEmpty()) {
                    ghostty_terminal_vt_write(m_terminal,
                                              reinterpret_cast<const uint8_t *>(seq.constData()),
                                              static_cast<size_t>(seq.size()));
                }
            }
        }
        if (m_pendingCommandEndSanitize) {
            m_pendingCommandEndSanitize = false;
            applySoftModeSanitization();
        }
    };

    size_t off = 0;
    GhosttyTerminalWriteStop stop = GHOSTTY_INIT_SIZED(GhosttyTerminalWriteStop);
    while (off < len) {
        tryFlushAtGround();
        const uint32_t boundaries = (hasPendingGroundWork() && m_oscCaptureState == OscCaptureState::Idle)
                                        ? GHOSTTY_TERMINAL_BOUNDARY_GROUND
                                        : (GHOSTTY_TERMINAL_BOUNDARY_OSC_START | GHOSTTY_TERMINAL_BOUNDARY_OSC_END);
        const GhosttyResult res = ghostty_terminal_vt_write_until(
            m_terminal, data + off, len - off, boundaries, &stop);
        if (res == GHOSTTY_NO_VALUE) {
            if (m_oscCaptureState != OscCaptureState::Idle) {
                appendOscCaptureBytes(data + off, len - off);
            }
            break;
        }
        if (res != GHOSTTY_SUCCESS) {
            m_oscCaptureState = OscCaptureState::Idle;
            m_osc1337Buffer.clear();
            ghostty_terminal_vt_write(m_terminal, data + off, len - off);
            break;
        }
        if (stop.consumed == 0) {
            if ((stop.reached & GHOSTTY_TERMINAL_BOUNDARY_GROUND) != 0 && hasPendingGroundWork()) {
                tryFlushAtGround();
                continue;
            }
            m_oscCaptureState = OscCaptureState::Idle;
            m_osc1337Buffer.clear();
            ghostty_terminal_vt_write(m_terminal, data + off, len - off);
            break;
        }

        if (m_oscCaptureState != OscCaptureState::Idle) {
            if ((stop.reached & GHOSTTY_TERMINAL_BOUNDARY_OSC_END) != 0) {
                if (stop.consumed > 1) {
                    appendOscCaptureBytes(data + off, stop.consumed - 1);
                }
                if ((stop.end == GHOSTTY_TERMINAL_STRING_END_BEL ||
                     stop.end == GHOSTTY_TERMINAL_STRING_END_ST_ESC) &&
                    m_oscCaptureState == OscCaptureState::Capturing1337File) {
                    enqueueOsc1337ImageSequence(
                        reinterpret_cast<const uint8_t *>(m_osc1337Buffer.constData()),
                        static_cast<size_t>(m_osc1337Buffer.size()));
                }
                m_oscCaptureState = OscCaptureState::Idle;
                m_osc1337Buffer.clear();
            } else {
                appendOscCaptureBytes(data + off, stop.consumed);
            }
        }
        if ((stop.reached & GHOSTTY_TERMINAL_BOUNDARY_OSC_START) != 0) {
            m_oscCaptureState = OscCaptureState::CheckingPrefix;
            m_osc1337Buffer.clear();
        }

        off += stop.consumed;
        tryFlushAtGround();
    }
    tryFlushAtGround();
}

void TerminalWidget::applySoftModeSanitization() {
    if (!m_terminal) {
        return;
    }
    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) == GHOSTTY_SUCCESS &&
        screen == GHOSTTY_TERMINAL_SCREEN_ALTERNATE) {
        static constexpr char kExitAltSeq[] =
            "\x1b[<99u\x1b[=0u"
            "\x1b[?1049l\x1b[?1047l\x1b[?47l";
        ghostty_terminal_vt_write(m_terminal,
                                  reinterpret_cast<const uint8_t *>(kExitAltSeq),
                                  sizeof(kExitAltSeq) - 1);
    }

    static constexpr char kSanitizePrimarySeq[] =
        "\x1b[<99u\x1b[=0u"
        "\x1b[>4m"
        "\x1b[2l"
        "\x1b[?1l\x1b>"
        "\x1b[?9l\x1b[?1000l\x1b[?1002l\x1b[?1003l"
        "\x1b[?1005l\x1b[?1006l\x1b[?1015l\x1b[?1016l"
        "\x1b[?1004l"
        "\x1b[?2004l"
        "\x1b[?2026l"
        "\x1b[?25h";
    ghostty_terminal_vt_write(m_terminal,
                              reinterpret_cast<const uint8_t *>(kSanitizePrimarySeq),
                              sizeof(kSanitizePrimarySeq) - 1);

    m_hoveredLink = {};
    m_pressedLink = {};
    m_hoveredImage = {};
    m_pressedImage = {};
    m_linkClickPending = false;
    m_imageClickPending = false;
    m_renderHeld = false;
    m_renderHoldTimer.stop();
    m_blinkVisible = true;
    refreshMouseCursor();
}

void TerminalWidget::feedVtBytes(const QByteArray &bytes) {
    if (!m_terminal || bytes.isEmpty()) {
        return;
    }
    const bool prevSuppress = m_suppressWritePty;
    if (isDaemonBacked()) {
        m_suppressWritePty = true;
    }
    feedVtStream(reinterpret_cast<const uint8_t *>(bytes.constData()),
                 static_cast<size_t>(bytes.size()));
    m_suppressWritePty = prevSuppress;
    if (!m_renderHeld) {
        updateRenderState(false);
    }
    update();
}

void TerminalWidget::softResetTerminalModes() {
    if (!m_terminal) {
        return;
    }
    bool atGround = true;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_VT_GROUND, &atGround) == GHOSTTY_SUCCESS && !atGround) {
        constexpr uint8_t canByte = 0x18;
        ghostty_terminal_vt_write(m_terminal, &canByte, 1);
    }
    m_pendingCommandEndSanitize = false;
    m_oscCaptureState = OscCaptureState::Idle;
    m_osc1337Buffer.clear();
    m_selecting = false;
    applySoftModeSanitization();
    updateRenderState(true);
    update();
}

void TerminalWidget::resetTerminal() {
    if (!m_terminal) {
        return;
    }
    m_hoveredLink = {};
    m_pressedLink = {};
    m_hoveredImage = {};
    m_pressedImage = {};
    m_linkClickPending = false;
    m_imageClickPending = false;
    m_selecting = false;
    m_renderHeld = false;
    m_pendingCommandEndSanitize = false;
    m_oscCaptureState = OscCaptureState::Idle;
    m_osc1337Buffer.clear();
    m_pendingOsc1337Seqs.clear();
    m_visiblePlacements.clear();
    m_textureCache.clear();
    m_lastPlacementsGen = 0;
    m_lastKittyStorageGen = 0;
    m_placementsInitialized = false;
    m_kittyAnimTimer.stop();
    m_renderHoldTimer.stop();
    if (m_commandTracker) {
        m_commandTracker->clearTrackedRows();
    }
    if (m_commandOverlay) {
        m_commandOverlay->updateHoverRow(std::nullopt, true);
    }
    ghostty_terminal_reset(m_terminal);
    updateRenderState(true);
    update();
}

QString TerminalWidget::liveWorkingDirectory() const {
    if (isDaemonBacked() && m_backend) {
        return m_backend->foregroundCwd();
    }
#ifdef Q_OS_WIN
    return GhosttyUnionShell::resolveLiveCwd(m_cwdPolicy, m_pwd, m_hasOsc7Pwd, QString());
#else
    auto readProcCwd = [](pid_t pid) -> QString {
        if (pid <= 0) {
            return {};
        }
#if defined(Q_OS_MACOS)
        proc_vnodepathinfo vpi{};
        if (::proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vpi, sizeof(vpi)) == static_cast<int>(sizeof(vpi))) {
            const QString target = QString::fromUtf8(vpi.pvi_cdir.vip_path);
            if (!target.isEmpty()) {
                const QFileInfo fi(target);
                if (fi.exists() && fi.isDir()) {
                    return fi.absoluteFilePath();
                }
            }
        }
        return {};
#else
        const QString target = QFileInfo(QStringLiteral("/proc/%1/cwd").arg(pid)).symLinkTarget();
        if (!target.isEmpty()) {
            const QFileInfo fi(target);
            if (fi.exists() && fi.isDir()) {
                return fi.absoluteFilePath();
            }
        }
        return {};
#endif
    };

    QString procCwd;
    if (m_ptyMasterFd >= 0) {
        const pid_t fgPid = ::tcgetpgrp(m_ptyMasterFd);
        if (fgPid > 0) {
            procCwd = readProcCwd(fgPid);
        }
    }
    if (procCwd.isEmpty() && m_childPid > 0) {
        procCwd = readProcCwd(m_childPid);
    }

    return GhosttyUnionShell::resolveLiveCwd(m_cwdPolicy, m_pwd, m_hasOsc7Pwd, procCwd);
#endif
}

// --- Static libghostty-vt C callbacks ---

void TerminalWidget::onWritePty(GhosttyTerminal /*terminal*/, void *userdata, const uint8_t *data, size_t len) {
    const auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self || self->m_suppressWritePty || self->isMobileLeased()) {
        return;
    }
    if (self->isDaemonBacked() && !self->m_inPasteText) {
        return;
    }
    self->flushPtyBytes(data, len);
    if (self->m_inPasteText && len > 0) {
        Q_EMIT const_cast<TerminalWidget *>(self)->userInputProduced(
            QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(len)));
    }
}

void TerminalWidget::onTitleChanged(GhosttyTerminal terminal, void *userdata) {
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self) {
        return;
    }
    GhosttyString s{};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_TITLE, &s) == GHOSTTY_SUCCESS && s.len > 0) {
        self->m_title = QString::fromUtf8(reinterpret_cast<const char *>(s.ptr), static_cast<qsizetype>(s.len));
        Q_EMIT self->titleChanged(self->m_title);
    }
}

void TerminalWidget::onPwdChanged(GhosttyTerminal terminal, void *userdata) {
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self) {
        return;
    }
    GhosttyString s{};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_PWD, &s) == GHOSTTY_SUCCESS && s.len > 0) {
        const QString raw = QString::fromUtf8(reinterpret_cast<const char *>(s.ptr), static_cast<qsizetype>(s.len));
        const bool allowAnyHost = GhosttyUnionShell::shouldAcceptOsc7Host(self->m_cwdPolicy);
        const QString parsed = GhosttyUnionLink::parseOsc7Pwd(raw, QSysInfo::machineHostName(), allowAnyHost);
        if (!parsed.isEmpty()) {
            self->m_pwd = parsed;
            self->m_hasOsc7Pwd = true;
            Q_EMIT self->pwdChanged(self->m_pwd);
        }
    }
}

void TerminalWidget::onBell(GhosttyTerminal /*terminal*/, void *userdata) {
    if (const auto *self = static_cast<TerminalWidget *>(userdata)) {
        if (self->m_config && self->m_config->terminal.bell == GhosttyUnionConfig::BellMode::None) {
            return;
        }
        QApplication::beep();
    }
}

bool TerminalWidget::onSizeQuery(GhosttyTerminal /*terminal*/, void *userdata, GhosttySizeReportSize *outSize) {
    const auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self || !outSize) {
        return false;
    }
    outSize->rows = self->m_rows;
    outSize->columns = self->m_cols;
    outSize->cell_width = static_cast<uint32_t>(self->deviceCellWidth());
    outSize->cell_height = static_cast<uint32_t>(self->deviceCellHeight());
    return true;
}

bool TerminalWidget::onColorSchemeQuery(GhosttyTerminal /*terminal*/, void * /*userdata*/, GhosttyColorScheme *outScheme) {
    if (!outScheme) {
        return false;
    }
    *outScheme = GHOSTTY_COLOR_SCHEME_DARK;
    return true;
}

bool TerminalWidget::onDeviceAttributesQuery(GhosttyTerminal /*terminal*/, void *userdata, GhosttyDeviceAttributes *outAttrs) {
    if (!outAttrs) {
        return false;
    }
    const auto *self = static_cast<const TerminalWidget *>(userdata);
    *outAttrs = {};
    outAttrs->primary.conformance_level = GHOSTTY_DA_CONFORMANCE_VT220;
    outAttrs->primary.features[0] = GHOSTTY_DA_FEATURE_ANSI_COLOR;
    outAttrs->primary.features[1] = GHOSTTY_DA_FEATURE_ANSI_TEXT_LOCATOR;
    outAttrs->primary.num_features = 2;
    if (!self || !self->m_config
        || GhosttyUnionVtConfig::shouldAdvertiseClipboardFeature(self->m_config->terminal)) {
        outAttrs->primary.features[outAttrs->primary.num_features++] = GHOSTTY_DA_FEATURE_CLIPBOARD;
    }

    outAttrs->secondary.device_type = GHOSTTY_DA_DEVICE_TYPE_VT220;
    outAttrs->secondary.firmware_version = 100;
    outAttrs->secondary.rom_cartridge = 0;

    outAttrs->tertiary.unit_id = 0;
    return true;
}

GhosttyString TerminalWidget::onXtversionQuery(GhosttyTerminal /*terminal*/, void * /*userdata*/) {
    static constexpr const char kVer[] = "ghostty-union " GHOSTTY_UNION_VERSION;
    return GhosttyString{reinterpret_cast<const uint8_t *>(kVer), sizeof(kVer) - 1};
}

void TerminalWidget::onClipboardWrite(GhosttyTerminal /*terminal*/, void *userdata, const GhosttyClipboardWrite *write) {
    const auto *self = static_cast<const TerminalWidget *>(userdata);
    const GhosttyUnionConfig::TerminalConfig cfg =
        (self && self->m_config) ? self->m_config->terminal : GhosttyUnionConfig::TerminalConfig{};
    GhosttyUnionVtConfig::handleClipboardWrite(cfg, write);
}

void TerminalWidget::onClipboardRead(GhosttyTerminal /*terminal*/, void *userdata, const GhosttyClipboardRead *read) {
    const auto *self = static_cast<const TerminalWidget *>(userdata);
    const GhosttyUnionConfig::TerminalConfig cfg =
        (self && self->m_config) ? self->m_config->terminal : GhosttyUnionConfig::TerminalConfig{};
    GhosttyUnionVtConfig::handleClipboardRead(cfg, read);
}

void TerminalWidget::onRenderHold(GhosttyTerminal terminal, void *userdata, bool held) {
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self) {
        return;
    }
    if (held) {
        ghostty_render_state_update(self->m_renderState, terminal);
        self->m_renderHeld = true;
        self->m_renderHoldTimer.start();
    } else {
        self->m_renderHeld = false;
        self->m_renderHoldTimer.stop();
    }
}

void TerminalWidget::onReset(GhosttyTerminal /*terminal*/, void *userdata) {
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self) {
        return;
    }
    self->m_hoveredLink = {};
    self->m_pressedLink = {};
    self->m_hoveredImage = {};
    self->m_pressedImage = {};
    self->m_linkClickPending = false;
    self->m_imageClickPending = false;
    self->m_renderHeld = false;
    self->m_pendingCommandEndSanitize = false;
    self->m_oscCaptureState = OscCaptureState::Idle;
    self->m_osc1337Buffer.clear();
    self->m_pendingOsc1337Seqs.clear();
    self->m_visiblePlacements.clear();
    self->m_textureCache.clear();
    self->m_lastPlacementsGen = 0;
    self->m_lastKittyStorageGen = 0;
    self->m_placementsInitialized = false;
    self->m_kittyAnimTimer.stop();
    self->m_renderHoldTimer.stop();
    self->m_blinkVisible = true;
    self->m_rowCache.clear();
    if (self->m_commandTracker) {
        self->m_commandTracker->clearTrackedRows();
    }
    if (self->m_commandOverlay) {
        self->m_commandOverlay->updateHoverRow(std::nullopt, true);
    }
}

void TerminalWidget::onSemanticPrompt(GhosttyTerminal terminal,
                                      void *userdata,
                                      const GhosttyTerminalSemanticPrompt *event) {
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self || !event) {
        return;
    }
    if (event->kind == GHOSTTY_SEMANTIC_PROMPT_COMMAND_END) {
        self->m_pendingCommandEndSanitize = true;
    }
    if (!self->m_commandTracker) {
        return;
    }

    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
    const bool isPrimary =
        terminal &&
        ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) == GHOSTTY_SUCCESS &&
        screen == GHOSTTY_TERMINAL_SCREEN_PRIMARY;

    bool echoOffCanonical = false;
    if (self->isDaemonBacked() && self->m_backend) {
        echoOffCanonical = self->m_backend->isEchoOffCanonical();
    } else {
#ifndef Q_OS_WIN
    if (self->m_ptyMasterFd >= 0) {
        struct termios tio{};
        if (::tcgetattr(self->m_ptyMasterFd, &tio) != 0) {
            echoOffCanonical = true;
        } else {
            echoOffCanonical = GhosttyUnionWorkspace::isPosixTermiosEchoOffCanonical(
                static_cast<unsigned long>(tio.c_lflag));
        }
    }
#endif
    }

    self->m_commandTracker->onSemanticPrompt(
        terminal,
        event,
        isPrimary,
        echoOffCanonical,
        [self](const QString &normalized) {
            return self->m_workspaceRegistry &&
                   self->m_workspaceRegistry->isCommandSaved(normalized, self->m_presetId, self->m_paneLabel);
        },
        [self](const QString &normalized) {
            Q_EMIT self->commandSuggestionRequested(normalized);
        });
}

void TerminalWidget::onDesktopNotification(GhosttyTerminal /*terminal*/,
                                           void * /*userdata*/,
                                           const GhosttyTerminalDesktopNotification *notification) {
    if (!notification) {
        return;
    }
    const QString title = sanitizeNotificationText(
        notification->title.len > 0
            ? QString::fromUtf8(reinterpret_cast<const char *>(notification->title.ptr),
                                static_cast<qsizetype>(notification->title.len))
            : QStringLiteral("ghostty-union"));
    const QString body = sanitizeNotificationText(
        notification->body.len > 0
            ? QString::fromUtf8(reinterpret_cast<const char *>(notification->body.ptr),
                                static_cast<qsizetype>(notification->body.len))
            : QString());
    if (body.isEmpty() && title.isEmpty()) {
        return;
    }

#if GHOSTTY_UNION_USE_DBUS
    QDBusInterface notifyInterface(QStringLiteral("org.freedesktop.Notifications"),
                                   QStringLiteral("/org/freedesktop/Notifications"),
                                   QStringLiteral("org.freedesktop.Notifications"),
                                   QDBusConnection::sessionBus());
    if (!notifyInterface.isValid()) {
        return;
    }
    notifyInterface.call(QDBus::NoBlock,
                         QStringLiteral("Notify"),
                         QStringLiteral("ghostty-union"),
                         static_cast<quint32>(0),
                         QStringLiteral("com.mitchellh.ghostty"),
                         title,
                         body,
                         QStringList{},
                         QVariantMap{},
                         static_cast<qint32>(-1));
#elif defined(Q_OS_MACOS)
    auto escapeAppleScript = [](QString s) {
        s.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        s.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        return s;
    };
    const QString script = QStringLiteral("display notification \"%1\" with title \"%2\"")
                               .arg(escapeAppleScript(body), escapeAppleScript(title));
    QProcess::startDetached(QStringLiteral("/usr/bin/osascript"), {QStringLiteral("-e"), script});
#else
    QApplication::beep();
#endif
}
