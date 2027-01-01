#include "ghostty_union_daemon/DaemonSessionStore.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <sodium.h>

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::daemon {

namespace {

inline constexpr size_t kSnapshotChunkSliceBytes = 256u * 1024u;

std::string generateRandomUuidV4() {
    uint8_t b[16]{};
    randombytes_buf(b, sizeof(b));
    b[6] = static_cast<uint8_t>((b[6] & 0x0Fu) | 0x40u);
    b[8] = static_cast<uint8_t>((b[8] & 0x3Fu) | 0x80u);
    std::string out(36, '\0');
    std::snprintf(out.data(), out.size() + 1,
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                  b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return out;
}

std::string resolveSafeDefaultShell() {
#ifdef _WIN32
    if (const char *cs = std::getenv("COMSPEC"); cs != nullptr && cs[0] != '\0') {
        return std::string(cs);
    }
    return "cmd.exe";
#else
    if (const char *sh = std::getenv("SHELL"); sh != nullptr && sh[0] != '\0') {
        return std::string(sh);
    }
    return "/bin/sh";
#endif
}

std::string resolveSafeDefaultHome() {
#ifdef _WIN32
    if (const char *up = std::getenv("USERPROFILE"); up != nullptr && up[0] != '\0') {
        return std::string(up);
    }
    return ".";
#else
    if (const char *hm = std::getenv("HOME"); hm != nullptr && hm[0] != '\0') {
        return std::string(hm);
    }
    return "/tmp";
#endif
}

SessionActionResult errorReply(proto::ErrorCode code, std::string msg) {
    SessionActionResult out;
    out.direct_replies.push_back(proto::ErrorFrame{code, std::move(msg)});
    return out;
}

} // namespace

DaemonSessionStore::DaemonSessionStore(const DaemonLogger *logger,
                                       PtyHostFactory pty_factory,
                                       size_t ring_capacity_bytes)
    : logger_(logger),
      pty_factory_(std::move(pty_factory)),
      ring_capacity_bytes_(ring_capacity_bytes) {}

proto::Result<SessionActionResult> DaemonSessionStore::spawnPane(
    const proto::LocalSpawnPaneFrame &req) {
    if (!proto::isCanonicalUuid(req.pane_id)) {
        return {proto::ErrorCode::InvalidArgument, "invalid pane_id UUID"};
    }
    if (!isValidTerminalDimensions(req.cols, req.rows)) {
        return {proto::ErrorCode::InvalidArgument, "invalid terminal dimensions"};
    }
    if (!req.history_path.empty() &&
        !isSafeHistoryPathForPane(req.history_path, req.pane_id)) {
        return {proto::ErrorCode::InvalidArgument, "unsafe history_path"};
    }
    if (panes_.size() >= proto::kMaxPaneCount) {
        return {proto::ErrorCode::FrameTooLarge, "pane limit reached"};
    }
    if (panes_.contains(req.pane_id)) {
        return {proto::ErrorCode::InvalidState, "duplicate pane_id"};
    }
    auto pty = pty_factory_ ? pty_factory_() : createPlatformPtyHost();
    auto pane = std::make_unique<DaemonPane>(
        req.pane_id, req.cwd, req.history_path, req.cols, req.rows,
        ring_capacity_bytes_, std::move(pty));
    pane->setMinCommandNotifyMs(min_command_notify_ms_);
    if (auto init = pane->initializeTerminal(); !init) return init.error();

    PtyLaunchSpec spec{req.program, req.argv, req.env, req.cwd, req.cols, req.rows};
    if (auto sp = pane->spawn(spec); !sp) return sp.error();
    pane->setLease(proto::LeaseHolder::Desktop, std::string(kReservedDesktopDeviceId), 1);

    SessionActionResult out;
    const auto lease = pane->buildLeaseState();
    const auto snap = pane->snapshotMeta();
    last_meta_[req.pane_id] = snap.meta;
    last_ws_track_[req.pane_id] = PaneWsTrack{snap.title, snap.meta.foreground_process, snap.alive};
    panes_.emplace(req.pane_id, std::move(pane));
    pane_order_.push_back(req.pane_id);

    out.broadcast_frames.push_back(buildWorkspaceState());
    out.broadcast_frames.push_back(lease);
    out.direct_replies.push_back(snap.meta);
    return out;
}

proto::Result<SessionActionResult> DaemonSessionStore::spawnRemoteManagedPane(
    const proto::PaneManageFrame &req) {
    if (!isValidTerminalDimensions(req.cols, req.rows)) {
        return {proto::ErrorCode::InvalidArgument, "invalid_dimensions"};
    }
    if (panes_.size() >= proto::kMaxPaneCount) {
        return {proto::ErrorCode::FrameTooLarge, "pane_limit_reached"};
    }
    if (req.op == proto::PaneManageOp::SplitPane) {
        auto *target = findPane(req.target_pane_id);
        if (!target || !isPaneRemoteVisible(req.target_pane_id)) {
            return {proto::ErrorCode::InvalidArgument, "pane_not_in_handoff_scope"};
        }
        const std::string new_id = generateRandomUuidV4();
        const std::string shell = resolveSafeDefaultShell();
        const auto target_meta = target->snapshotMeta().meta;
        const std::string cwd = target_meta.foreground_cwd.empty()
            ? resolveSafeDefaultHome()
            : target_meta.foreground_cwd;
        proto::LocalSpawnPaneFrame sp;
        sp.pane_id = new_id;
        sp.program = shell;
        sp.argv = {shell};
        sp.cwd = cwd;
        sp.cols = req.cols;
        sp.rows = req.rows;
        const PaneTabMetadata tab_meta = effectiveTabMeta(req.target_pane_id);
        auto res = spawnPane(sp);
        if (!res) return res.error();
        pane_tabs_[new_id] = tab_meta;
        res.value().broadcast_frames.clear();
        if (auto *p = findPane(new_id)) {
            res.value().broadcast_frames.push_back(buildWorkspaceState());
            res.value().broadcast_frames.push_back(p->buildLeaseState());
        }
        return res;
    }
    if (req.op == proto::PaneManageOp::CreateTab) {
        const std::string new_id = generateRandomUuidV4();
        const std::string shell = resolveSafeDefaultShell();
        proto::LocalSpawnPaneFrame sp;
        sp.pane_id = new_id;
        sp.program = shell;
        sp.argv = {shell};
        sp.cwd = resolveSafeDefaultHome();
        sp.cols = req.cols;
        sp.rows = req.rows;
        uint32_t next_idx = 0;
        for (const auto &[_, tm] : pane_tabs_) {
            next_idx = std::max(next_idx, tm.tab_index + 1u);
        }
        auto res = spawnPane(sp);
        if (!res) return res.error();
        pane_tabs_[new_id] = PaneTabMetadata{
            "remote-" + new_id.substr(0, 8), "Remote", next_idx};
        res.value().broadcast_frames.clear();
        if (auto *p = findPane(new_id)) {
            res.value().broadcast_frames.push_back(buildWorkspaceState());
            res.value().broadcast_frames.push_back(p->buildLeaseState());
        }
        return res;
    }
    return {proto::ErrorCode::InvalidArgument, "unsupported_spawn_op"};
}

SessionActionResult DaemonSessionStore::handleRemoteCloseExitedPane(
    std::string_view pane_id) {
    auto *pane = findPane(pane_id);
    if (!pane) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");
    if (!isPaneRemoteVisible(pane_id)) {
        return errorReply(proto::ErrorCode::InvalidArgument, "pane_not_in_handoff_scope");
    }
    (void)pane->pollProcessExit();
    if (pane->isAlive()) {
        return errorReply(proto::ErrorCode::InvalidState, "pane_still_alive");
    }
    return terminatePane(proto::LocalTerminatePaneFrame{std::string(pane_id), 0});
}

SessionActionResult DaemonSessionStore::handlePaneAttach(
    const proto::PaneAttachFrame &req,
    std::string_view caller_device_id,
    bool is_local_ipc) {
    auto *pane = findPane(req.pane_id);
    if (!pane) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");
    if (!is_local_ipc && !isPaneRemoteVisible(req.pane_id)) {
        return errorReply(proto::ErrorCode::InvalidArgument, "pane_not_in_handoff_scope");
    }

    SessionActionResult out;
    out.direct_replies.push_back(pane->buildLeaseState());
    if (is_local_ipc) {
        out.direct_replies.push_back(pane->buildMetaFrame());
    }
    const proto::InputDedupKey dkey{
        std::string(caller_device_id), req.client_instance_id, req.pane_id};
    out.direct_replies.push_back(proto::InputAckFrame{
        req.pane_id, req.client_instance_id, dedup_ledger_.lastAppliedSeq(dkey)});

    const auto resync_cb = [&](const proto::ProtocolEvent &ev) {
        if (logger_ && ev.category == proto::EventCategory::ResyncPathSelected) {
            logger_->emitResyncPath(ev.detail, req.pane_id.substr(0, 8));
        }
    };
    const proto::ResyncPath path = pane->chooseResyncPath(
        req.last_seen_seq, req.ghostty_vt_version, req.force_formatter, resync_cb);
    const bool allow_zlib = (req.supported_codecs & proto::kCodecBitZlib) != 0;

    if (path == proto::ResyncPath::DeltaReplay && !(req.last_seen_seq == 0 && pane->hasResized())) {
        auto replay = pane->replaySince(req.last_seen_seq);
        if (replay.status != proto::ReplayStatus::SnapshotRequired) {
            for (const auto &chunk : replay.chunks) {
                out.direct_replies.push_back(
                    makeDeltaFrame(req.pane_id, chunk.seq, chunk.bytes, allow_zlib));
            }
            return out;
        }
    }

    const bool force_fmt = req.force_formatter || path == proto::ResyncPath::FormatterFallback;
    auto snap = pane->captureSnapshot(req.ghostty_vt_version, force_fmt);
    if (!snap) {
        out.direct_replies.push_back(proto::ErrorFrame{snap.code(), snap.error().message});
        return out;
    }

    const proto::CompressionCodec codec =
        allow_zlib ? proto::CompressionCodec::Zlib : proto::CompressionCodec::Raw;
    proto::StreamingSnapshotDeflater deflater;
    if (auto b = deflater.begin(codec); !b) {
        out.direct_replies.push_back(proto::ErrorFrame{b.code(), b.error().message});
        return out;
    }

    out.direct_replies.push_back(proto::PaneSnapshotBeginFrame{
        req.pane_id, snap.value().snapshot_seq, snap.value().format, codec, GHOSTTY_VT_VERSION});

    const auto &raw = snap.value().raw_payload;
    uint32_t chunk_index = 0;
    for (size_t offset = 0; offset < raw.size();) {
        const size_t n = std::min(kSnapshotChunkSliceBytes, raw.size() - offset);
        auto part = deflater.update(std::span<const uint8_t>(raw.data() + offset, n));
        if (!part) return errorReply(part.code(), part.error().message);
        if (!part.value().empty()) {
            out.direct_replies.push_back(proto::PaneSnapshotChunkFrame{
                req.pane_id, snap.value().snapshot_seq, chunk_index++, std::move(part.value())});
        }
        offset += n;
    }
    proto::Sha256Digest digest{};
    uint64_t uncompressed_size = 0;
    auto tail = deflater.finish(digest, uncompressed_size);
    if (!tail) return errorReply(tail.code(), tail.error().message);
    if (!tail.value().empty()) {
        out.direct_replies.push_back(proto::PaneSnapshotChunkFrame{
            req.pane_id, snap.value().snapshot_seq, chunk_index++, std::move(tail.value())});
    }
    out.direct_replies.push_back(proto::PaneSnapshotEndFrame{
        req.pane_id, snap.value().snapshot_seq, digest, uncompressed_size});
    return out;
}

SessionActionResult DaemonSessionStore::handlePaneInput(
    const proto::PaneInputFrame &req,
    proto::LeaseHolder caller_holder,
    std::string_view caller_device_id) {
    auto *pane = findPane(req.pane_id);
    if (!pane) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");
    if (caller_holder == proto::LeaseHolder::Mobile && !isPaneRemoteVisible(req.pane_id)) {
        return errorReply(proto::ErrorCode::InvalidArgument, "pane_not_in_handoff_scope");
    }
    if (pane->leaseHolder() != caller_holder || pane->holderDeviceId() != caller_device_id) {
        if (logger_) logger_->emitAuthRejected("pane_input_lease_not_held");
        return errorReply(proto::ErrorCode::AuthRejected, "lease_not_held");
    }
    const proto::InputDedupKey key{
        std::string(caller_device_id), req.client_instance_id, req.pane_id};
    if (req.client_input_seq == 0) {
        return errorReply(proto::ErrorCode::InvalidArgument, "invalid_input_seq");
    }
    const uint64_t last_seq = dedup_ledger_.lastAppliedSeq(key);
    if (req.client_input_seq <= last_seq) {
        SessionActionResult out;
        out.direct_replies.push_back(proto::InputAckFrame{
            req.pane_id, req.client_instance_id, last_seq});
        return out;
    }
    if (!req.data.empty()) {
        auto wr = pane->writeToPty(req.data);
        if (!wr) return errorReply(wr.code(), wr.error().message);
        if (wr.value() != req.data.size()) {
            return errorReply(proto::ErrorCode::InternalError, "pty_write_incomplete");
        }
    }
    (void)dedup_ledger_.checkAndRecord(key, req.client_input_seq);
    SessionActionResult out;
    out.direct_replies.push_back(proto::InputAckFrame{
        req.pane_id, req.client_instance_id, dedup_ledger_.lastAppliedSeq(key)});
    return out;
}

SessionActionResult DaemonSessionStore::handleLeaseAcquire(
    const proto::LeaseAcquireFrame &req,
    proto::LeaseHolder caller_holder,
    std::string_view caller_device_id) {
    auto *pane = findPane(req.pane_id);
    if (!pane) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");
    if (caller_holder == proto::LeaseHolder::Mobile && !isPaneRemoteVisible(req.pane_id)) {
        return errorReply(proto::ErrorCode::InvalidArgument, "pane_not_in_handoff_scope");
    }
    if (!isValidTerminalDimensions(req.cols, req.rows)) {
        return errorReply(proto::ErrorCode::InvalidArgument, "invalid_dimensions");
    }
    if (!req.force && req.expected_epoch != pane->leaseEpoch()) {
        SessionActionResult out = errorReply(proto::ErrorCode::InvalidState, "lease_epoch_mismatch");
        out.direct_replies.push_back(pane->buildLeaseState());
        return out;
    }
    if (auto rs = pane->resizeAuthoritative(req.cols, req.rows); !rs) {
        return errorReply(rs.code(), rs.error().message);
    }
    pane->setLease(caller_holder, std::string(caller_device_id), pane->leaseEpoch() + 1);
    SessionActionResult out;
    out.broadcast_frames.push_back(pane->buildLeaseState());
    out.broadcast_frames.push_back(buildWorkspaceState());
    return out;
}

SessionActionResult DaemonSessionStore::handleLeaseRelease(
    const proto::LeaseReleaseFrame &req,
    proto::LeaseHolder caller_holder,
    std::string_view caller_device_id) {
    auto *pane = findPane(req.pane_id);
    if (!pane) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");
    if (caller_holder == proto::LeaseHolder::Mobile && !isPaneRemoteVisible(req.pane_id) &&
        (pane->leaseHolder() != caller_holder || pane->holderDeviceId() != caller_device_id)) {
        return errorReply(proto::ErrorCode::InvalidArgument, "pane_not_in_handoff_scope");
    }
    if (pane->leaseHolder() != caller_holder ||
        pane->holderDeviceId() != caller_device_id ||
        pane->leaseEpoch() != req.lease_epoch) {
        SessionActionResult out = errorReply(proto::ErrorCode::InvalidState, "lease_release_mismatch");
        out.direct_replies.push_back(pane->buildLeaseState());
        return out;
    }
    pane->setLease(proto::LeaseHolder::None, {}, pane->leaseEpoch() + 1);
    SessionActionResult out;
    out.broadcast_frames.push_back(pane->buildLeaseState());
    out.broadcast_frames.push_back(buildWorkspaceState());
    return out;
}

SessionActionResult DaemonSessionStore::detachLocalPane(std::string_view pane_id) {
    SessionActionResult out;
    auto *pane = findPane(pane_id);
    if (!pane) return out;
    // Preserve PTY, history file, and any Mobile lease; release only Desktop lease.
    if (pane->leaseHolder() == proto::LeaseHolder::Desktop) {
        pane->setLease(proto::LeaseHolder::None, {}, pane->leaseEpoch() + 1);
        out.broadcast_frames.push_back(pane->buildLeaseState());
        out.broadcast_frames.push_back(buildWorkspaceState());
    }
    return out;
}

SessionActionResult DaemonSessionStore::terminatePane(
    const proto::LocalTerminatePaneFrame &req) {
    auto it = panes_.find(req.pane_id);
    if (it == panes_.end()) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");
    const std::string hist = it->second->historyPath();
    it->second->terminateProcess(req.signal);
    panes_.erase(it);
    pane_order_.erase(std::remove(pane_order_.begin(), pane_order_.end(), req.pane_id),
                      pane_order_.end());
    // Preserve has_scoped_layout_ so an emptied scoped window reports 0 panes remotely.
    pane_tabs_.erase(req.pane_id);
    last_meta_.erase(req.pane_id);
    last_ws_track_.erase(req.pane_id);
    dedup_ledger_.removePane(req.pane_id);
    if (!hist.empty()) (void)unlinkSafeHistoryFiles(hist, req.pane_id);
    SessionActionResult out;
    out.broadcast_frames.push_back(buildWorkspaceState());
    return out;
}

std::vector<proto::FrameVariant> DaemonSessionStore::releaseMobileLeases(
    std::string_view device_id) {
    std::vector<proto::FrameVariant> updates;
    bool any_released = false;
    for (const auto &id : pane_order_) {
        auto it = panes_.find(id);
        if (it == panes_.end()) continue;
        DaemonPane *p = it->second.get();
        if (p->leaseHolder() == proto::LeaseHolder::Mobile &&
            (device_id.empty() || p->holderDeviceId() == device_id)) {
            p->setLease(proto::LeaseHolder::None, {}, p->leaseEpoch() + 1);
            updates.push_back(p->buildLeaseState());
            any_released = true;
        }
    }
    if (any_released) updates.push_back(buildWorkspaceState());
    return updates;
}

std::vector<proto::FrameVariant> DaemonSessionStore::revokeDevice(std::string_view device_id) {
    dedup_ledger_.removeDevice(device_id);
    return releaseMobileLeases(device_id);
}

DaemonPane *DaemonSessionStore::findPane(std::string_view pane_id) noexcept {
    auto it = panes_.find(std::string(pane_id));
    return it == panes_.end() ? nullptr : it->second.get();
}

const DaemonPane *DaemonSessionStore::findPane(std::string_view pane_id) const noexcept {
    auto it = panes_.find(std::string(pane_id));
    return it == panes_.end() ? nullptr : it->second.get();
}

} // namespace ghostty_union::daemon
