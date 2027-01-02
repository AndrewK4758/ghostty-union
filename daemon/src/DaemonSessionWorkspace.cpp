#include "ghostty_union_daemon/DaemonSessionStore.h"

#include <algorithm>
#include <numeric>
#include <unordered_set>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::daemon {

namespace {

bool metaEqual(const proto::LocalPaneMetaFrame &a, const proto::LocalPaneMetaFrame &b) {
    return a.pane_id == b.pane_id && a.foreground_cwd == b.foreground_cwd &&
           a.echo_off_canonical == b.echo_off_canonical &&
           a.prompt_state == b.prompt_state &&
           a.exit_code == b.exit_code && a.exited == b.exited &&
           a.foreground_process == b.foreground_process;
}

} // namespace

PaneTabMetadata DaemonSessionStore::effectiveTabMeta(const std::string &pane_id) const {
    if (auto it = pane_tabs_.find(pane_id); it != pane_tabs_.end()) {
        return it->second;
    }
    return PaneTabMetadata{};
}

std::optional<proto::WorkspaceStateFrame> DaemonSessionStore::applyLocalWorkspaceLayout(
    const proto::LocalWorkspaceLayoutFrame &layout) {
    std::vector<size_t> tab_order(layout.tabs.size());
    std::iota(tab_order.begin(), tab_order.end(), 0u);
    std::stable_sort(tab_order.begin(), tab_order.end(), [&](size_t a, size_t b) {
        return layout.tabs[a].tab_index < layout.tabs[b].tab_index;
    });

    std::unordered_map<std::string, PaneTabMetadata> next_tabs;
    std::vector<std::string> next_order;
    next_order.reserve(pane_order_.size());
    std::unordered_set<std::string> seen;

    for (const size_t idx : tab_order) {
        const auto &tab = layout.tabs[idx];
        std::string tid = proto::sanitizeReasonText(tab.tab_id, proto::kMaxTabIdBytes);
        if (tid.empty()) tid = std::string(proto::kDefaultTabId);
        std::string ttitle = proto::sanitizeReasonText(tab.tab_title, proto::kMaxTabTitleBytes);
        const PaneTabMetadata meta{std::move(tid), std::move(ttitle), tab.tab_index};
        for (const auto &pid : tab.pane_ids) {
            if (panes_.contains(pid) && seen.insert(pid).second) {
                next_order.push_back(pid);
                next_tabs.emplace(pid, meta);
            }
        }
    }
    for (const auto &id : pane_order_) {
        if (seen.insert(id).second) next_order.push_back(id);
    }

    const bool changed = !has_scoped_layout_ || next_order != pane_order_ || next_tabs != pane_tabs_;
    if (!changed) return std::nullopt;

    has_scoped_layout_ = true;
    pane_order_ = std::move(next_order);
    pane_tabs_ = std::move(next_tabs);
    return buildWorkspaceState();
}

proto::WorkspaceStateFrame DaemonSessionStore::reorderFromLocalWorkspaceState(
    const proto::WorkspaceStateFrame &local_tree) {
    std::vector<std::string> next_order;
    next_order.reserve(pane_order_.size());
    std::unordered_set<std::string> seen;
    for (const auto &p : local_tree.panes) {
        if (panes_.contains(p.pane_id) && seen.insert(p.pane_id).second) {
            next_order.push_back(p.pane_id);
        }
    }
    for (const auto &id : pane_order_) {
        if (seen.insert(id).second) next_order.push_back(id);
    }
    pane_order_ = std::move(next_order);
    return buildWorkspaceState();
}

proto::WorkspaceStateFrame DaemonSessionStore::buildWorkspaceState() const {
    proto::WorkspaceStateFrame ws;
    ws.panes.reserve(pane_order_.size());
    for (const auto &id : pane_order_) {
        if (auto it = panes_.find(id); it != panes_.end()) {
            auto summary = it->second->buildSummary();
            const auto tab_meta = effectiveTabMeta(id);
            summary.tab_id = tab_meta.tab_id;
            summary.tab_title = tab_meta.tab_title;
            summary.tab_index = tab_meta.tab_index;
            ws.panes.push_back(std::move(summary));
        }
    }
    return ws;
}

bool DaemonSessionStore::isPaneRemoteVisible(std::string_view pane_id) const {
    return !has_scoped_layout_ || pane_tabs_.contains(std::string(pane_id));
}

proto::WorkspaceStateFrame DaemonSessionStore::buildRemoteWorkspaceState() const {
    if (!has_scoped_layout_) return buildWorkspaceState();
    proto::WorkspaceStateFrame ws;
    ws.panes.reserve(pane_tabs_.size());
    for (const auto &id : pane_order_) {
        if (!pane_tabs_.contains(id)) continue;
        if (auto it = panes_.find(id); it != panes_.end()) {
            auto summary = it->second->buildSummary();
            const auto tab_meta = effectiveTabMeta(id);
            summary.tab_id = tab_meta.tab_id;
            summary.tab_title = tab_meta.tab_title;
            summary.tab_index = tab_meta.tab_index;
            ws.panes.push_back(std::move(summary));
        }
    }
    return ws;
}

std::vector<PaneOutputEvent> DaemonSessionStore::pollAllPtys() {
    std::vector<PaneOutputEvent> events;
    for (const auto &id : pane_order_) {
        auto it = panes_.find(id);
        if (it == panes_.end()) continue;
        for (int turn = 0; turn < 8; ++turn) {
            auto ev = it->second->pollPtyRead();
            if (!ev.has_value()) break;
            events.push_back(std::move(*ev));
        }
    }
    return events;
}

void DaemonSessionStore::flushAllPtyWrites() {
    for (const auto &id : pane_order_) {
        if (auto it = panes_.find(id); it != panes_.end()) it->second->flushPtyWrites();
    }
}

MetaPollResult DaemonSessionStore::pollMetaAndWorkspaceChanges(bool force_all) {
    MetaPollResult out;
    for (const auto &id : pane_order_) {
        auto it = panes_.find(id);
        if (it == panes_.end()) continue;
        (void)it->second->pollProcessExit();
        const auto snap = it->second->snapshotMeta();
        auto prev_meta = last_meta_.find(id);
        const bool had_prev = (prev_meta != last_meta_.end());
        const bool prev_echo_off = had_prev ? prev_meta->second.echo_off_canonical : false;
        if (!prev_echo_off && snap.meta.echo_off_canonical && snap.alive &&
            snap.meta.prompt_state == proto::PromptState::Running) {
            out.notifications.push_back(proto::PaneNotificationFrame{
                id,
                proto::PaneNotificationKind::NeedsAttention,
                false,
                0,
                "Input required",
                "Terminal is waiting for secure input",
                next_notification_event_id_++,
            });
        }
        auto drained = it->second->drainNotifications();
        for (auto &n : drained) {
            n.event_id = next_notification_event_id_++;
            out.notifications.push_back(std::move(n));
        }
        if (force_all || !had_prev || !metaEqual(prev_meta->second, snap.meta)) {
            last_meta_[id] = snap.meta;
            out.meta_updates.push_back(snap.meta);
        }
        const PaneWsTrack cur_ws{snap.title, snap.meta.foreground_process, snap.alive};
        auto prev_ws = last_ws_track_.find(id);
        if (prev_ws == last_ws_track_.end() || prev_ws->second != cur_ws) {
            last_ws_track_[id] = cur_ws;
            out.workspace_state_changed = true;
            if (isPaneRemoteVisible(id)) out.remote_workspace_state_changed = true;
        }
    }
    return out;
}

void DaemonSessionStore::setMinCommandNotifyMs(uint32_t ms) noexcept {
    min_command_notify_ms_ = ms;
    for (auto &[_, pane] : panes_) {
        if (pane) pane->setMinCommandNotifyMs(ms);
    }
}

std::vector<proto::LocalPaneMetaFrame> DaemonSessionStore::pollExitedAndMeta(bool force_all) {
    return pollMetaAndWorkspaceChanges(force_all).meta_updates;
}

std::vector<DaemonSessionStore::PtyPollEntry> DaemonSessionStore::activePtyPollEntries() const {
    std::vector<PtyPollEntry> entries;
    for (const auto &id : pane_order_) {
        if (auto it = panes_.find(id); it != panes_.end()) {
            if (const int fd = it->second->pollFd(); fd >= 0) {
                entries.push_back({fd, it->second->wantPtyWrite()});
            }
        }
    }
    return entries;
}

proto::PaneDeltaFrame DaemonSessionStore::makeDeltaFrame(
    std::string_view pane_id,
    uint64_t seq,
    std::span<const uint8_t> raw_bytes,
    bool allow_zlib) {
    proto::PaneDeltaFrame f{std::string(pane_id), seq, proto::CompressionCodec::Raw, {}};
    if (allow_zlib && raw_bytes.size() >= 128) {
        auto z = proto::compressBytes(raw_bytes, proto::CompressionCodec::Zlib);
        if (z && z.value().size() < raw_bytes.size()) {
            f.codec = proto::CompressionCodec::Zlib;
            f.data = std::move(z.value());
            return f;
        }
    }
    f.data.assign(raw_bytes.begin(), raw_bytes.end());
    return f;
}

} // namespace ghostty_union::daemon
