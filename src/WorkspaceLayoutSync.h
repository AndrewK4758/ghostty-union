#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <optional>

#if GHOSTTY_UNION_HAS_HANDOFF
#include "ghostty_union_proto/WireFrames.h"
#endif

class QTabWidget;

namespace GhosttyUnionHandoff {

class DaemonIpcClient;
class MobileHandoffController;

struct TabLayoutInput {
    QString tabId;
    QString tabTitle;
    uint32_t tabIndex = 0;
    QStringList paneIds;
};

/**
 * Collects live desktop tabs in display order and pushes deduplicated
 * LocalWorkspaceLayout (0x86) snapshots to ghostty-uniond over local IPC.
 * Compiles to a clean no-op when GHOSTTY_UNION_HAS_HANDOFF=0.
 */
[[nodiscard]] QList<TabLayoutInput> collectTabLayoutInputs(const QTabWidget *tabs);

#if GHOSTTY_UNION_HAS_HANDOFF
[[nodiscard]] ghostty_union::proto::LocalWorkspaceLayoutFrame buildWorkspaceLayoutFrame(
    const QList<TabLayoutInput> &tabs);
[[nodiscard]] bool layoutFramesEqual(
    const ghostty_union::proto::LocalWorkspaceLayoutFrame &a,
    const ghostty_union::proto::LocalWorkspaceLayoutFrame &b);
#endif

class WorkspaceLayoutSync final : public QObject {
    Q_OBJECT

public:
    explicit WorkspaceLayoutSync(DaemonIpcClient *ipcClient,
                                 QTabWidget *tabs,
                                 QObject *parent = nullptr,
                                 MobileHandoffController *controller = nullptr,
                                 QObject *ownerWindow = nullptr);
    ~WorkspaceLayoutSync() override;

    void setTabs(QTabWidget *tabs);
    void resetDedup();
    bool syncNow(bool force = false);
    void scheduleSync(bool resetDedupCache = false);

private:
    [[nodiscard]] bool canSyncForOwner() const noexcept;

#if GHOSTTY_UNION_HAS_HANDOFF
    QPointer<DaemonIpcClient> m_ipc;
#endif
    QPointer<QTabWidget> m_tabs;
    QPointer<MobileHandoffController> m_controller;
    QPointer<QObject> m_ownerWindow;
    QTimer m_coalesceTimer;
    bool m_pendingResetDedup = false;
#if GHOSTTY_UNION_HAS_HANDOFF
    std::optional<ghostty_union::proto::LocalWorkspaceLayoutFrame> m_lastSent;
#endif
};

} // namespace GhosttyUnionHandoff
