#include "WorkspaceLayoutSync.h"
#include "MobileHandoffController.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"

#include <QSet>
#include <QTabWidget>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonIpcClient.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#endif

namespace GhosttyUnionHandoff {

QList<TabLayoutInput> collectTabLayoutInputs(const QTabWidget *tabs) {
    QList<TabLayoutInput> out;
    if (!tabs) {
        return out;
    }
    const int count = tabs->count();
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        const auto *pane = qobject_cast<const TerminalTabPane *>(tabs->widget(i));
        if (!pane) {
            continue;
        }
        TabLayoutInput entry;
        entry.tabId = pane->tabId();
        entry.tabTitle = pane->title();
        entry.tabIndex = static_cast<uint32_t>(i);
        const QList<TerminalWidget *> terms = pane->terminals();
        entry.paneIds.reserve(terms.size());
        for (const TerminalWidget *term : terms) {
            if (term && term->isDaemonBacked()) {
                entry.paneIds.append(term->paneId());
            }
        }
        if (!entry.paneIds.isEmpty()) {
            out.append(std::move(entry));
        }
    }
    return out;
}

#if GHOSTTY_UNION_HAS_HANDOFF

ghostty_union::proto::LocalWorkspaceLayoutFrame buildWorkspaceLayoutFrame(
    const QList<TabLayoutInput> &tabs) {
    using namespace ghostty_union::proto;
    LocalWorkspaceLayoutFrame frame;
    QSet<QString> seenPanes;
    size_t totalPanes = 0;

    for (const TabLayoutInput &in : tabs) {
        if (frame.tabs.size() >= kMaxTabCount || totalPanes >= kMaxPaneCount) {
            break;
        }
        std::vector<std::string> validPaneIds;
        validPaneIds.reserve(static_cast<size_t>(in.paneIds.size()));
        for (const QString &rawPid : in.paneIds) {
            if (totalPanes >= kMaxPaneCount) {
                break;
            }
            const QString normalized = rawPid.trimmed().toLower();
            const std::string stdPid = normalized.toStdString();
            if (!isCanonicalUuid(stdPid) || seenPanes.contains(normalized)) {
                continue;
            }
            seenPanes.insert(normalized);
            validPaneIds.push_back(stdPid);
            ++totalPanes;
        }
        if (validPaneIds.empty()) {
            continue;
        }

        const QByteArray rawIdUtf8 = in.tabId.toUtf8();
        std::string tabId = sanitizeReasonText(
            std::string_view(rawIdUtf8.constData(), static_cast<size_t>(rawIdUtf8.size())),
            kMaxTabIdBytes);
        if (tabId.empty()) {
            tabId = std::string(kDefaultTabId);
        }

        const QByteArray rawTitleUtf8 = in.tabTitle.toUtf8();
        std::string tabTitle = sanitizeReasonText(
            std::string_view(rawTitleUtf8.constData(), static_cast<size_t>(rawTitleUtf8.size())),
            kMaxTabTitleBytes);
        if (tabTitle.empty()) {
            tabTitle = std::string(kDefaultTabTitle);
        }

        TabLayoutEntry entry;
        entry.tab_id = std::move(tabId);
        entry.tab_title = std::move(tabTitle);
        entry.tab_index = in.tabIndex;
        entry.pane_ids = std::move(validPaneIds);
        frame.tabs.push_back(std::move(entry));
    }
    return frame;
}

bool layoutFramesEqual(const ghostty_union::proto::LocalWorkspaceLayoutFrame &a,
                       const ghostty_union::proto::LocalWorkspaceLayoutFrame &b) {
    if (a.tabs.size() != b.tabs.size()) {
        return false;
    }
    for (size_t i = 0; i < a.tabs.size(); ++i) {
        const auto &ta = a.tabs[i];
        const auto &tb = b.tabs[i];
        if (ta.tab_id != tb.tab_id ||
            ta.tab_title != tb.tab_title ||
            ta.tab_index != tb.tab_index ||
            ta.pane_ids != tb.pane_ids) {
            return false;
        }
    }
    return true;
}

#endif

WorkspaceLayoutSync::WorkspaceLayoutSync(DaemonIpcClient *ipcClient,
                                         QTabWidget *tabs,
                                         QObject *parent,
                                         MobileHandoffController *controller,
                                         QObject *ownerWindow)
    : QObject(parent),
#if GHOSTTY_UNION_HAS_HANDOFF
      m_ipc(ipcClient),
#endif
      m_tabs(tabs),
      m_controller(controller),
      m_ownerWindow(ownerWindow) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)ipcClient;
#endif
    m_coalesceTimer.setSingleShot(true);
    m_coalesceTimer.setInterval(0);
    connect(&m_coalesceTimer, &QTimer::timeout, this, [this]() {
        const bool force = m_pendingResetDedup;
        m_pendingResetDedup = false;
        (void)syncNow(force);
    });

#if GHOSTTY_UNION_HAS_HANDOFF
    if (m_ipc) {
        connect(m_ipc, &DaemonIpcClient::connectedChanged, this, [this](bool connected) {
            if (connected) {
                resetDedup();
                (void)syncNow(/*force=*/true);
            } else {
                resetDedup();
            }
        });
        connect(m_ipc, &DaemonIpcClient::paneSpawnSent, this, [this](const QString &) {
            scheduleSync(/*resetDedupCache=*/true);
        });
        connect(m_ipc, &DaemonIpcClient::paneAttachSent, this, [this](const QString &) {
            scheduleSync(/*resetDedupCache=*/true);
        });
    }
#endif
}

WorkspaceLayoutSync::~WorkspaceLayoutSync() = default;

bool WorkspaceLayoutSync::canSyncForOwner() const noexcept {
    return !m_controller || m_controller->handoffOwner() == nullptr ||
           m_controller->handoffOwner() == m_ownerWindow.data();
}

void WorkspaceLayoutSync::setTabs(QTabWidget *tabs) {
    m_tabs = tabs;
}

void WorkspaceLayoutSync::resetDedup() {
#if GHOSTTY_UNION_HAS_HANDOFF
    m_lastSent.reset();
#endif
}

bool WorkspaceLayoutSync::syncNow(bool force) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)force;
    return false;
#else
    if (!m_ipc || !m_ipc->isConnected() || !m_tabs) {
        return false;
    }
    if (!canSyncForOwner()) {
        m_pendingResetDedup = false;
        m_coalesceTimer.stop();
        return false;
    }
    const bool effectiveForce = force || m_pendingResetDedup;
    ghostty_union::proto::LocalWorkspaceLayoutFrame frame =
        buildWorkspaceLayoutFrame(collectTabLayoutInputs(m_tabs.data()));
    if (frame.tabs.empty() && !m_lastSent.has_value()) {
        return false;
    }
    if (!effectiveForce && m_lastSent.has_value() && layoutFramesEqual(*m_lastSent, frame)) {
        m_pendingResetDedup = false;
        m_coalesceTimer.stop();
        return false;
    }
    if (!m_ipc->sendWorkspaceLayout(frame)) {
        return false;
    }
    m_pendingResetDedup = false;
    m_coalesceTimer.stop();
    m_lastSent = std::move(frame);
    return true;
#endif
}

void WorkspaceLayoutSync::scheduleSync(bool resetDedupCache) {
#if !GHOSTTY_UNION_HAS_HANDOFF
    (void)resetDedupCache;
#else
    if (resetDedupCache) {
        m_pendingResetDedup = true;
    }
    if (!m_coalesceTimer.isActive()) {
        m_coalesceTimer.start();
    }
#endif
}

} // namespace GhosttyUnionHandoff
