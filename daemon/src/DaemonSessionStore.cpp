#include "ghostty_union_daemon/DaemonSessionStore.h"

#include <algorithm>
#include <unordered_set>

#include "ghostty_union_daemon/DaemonPaths.h"
#include "ghostty_union_daemon/PairedDevicesStore.h"
#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::daemon {

namespace {

inline constexpr size_t kSnapshotChunkSliceBytes = 256u * 1024u;

bool metaEqual(const proto::LocalPaneMetaFrame &a, const proto::LocalPaneMetaFrame &b) {
    return a.pane_id == b.pane_id && a.foreground_cwd == b.foreground_cwd &&
           a.echo_off_canonical == b.echo_off_canonical &&
           a.prompt_state == b.prompt_state &&
           a.exit_code == b.exit_code && a.exited == b.exited;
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
    if (auto init = pane->initializeTerminal(); !init) return init.error();

    PtyLaunchSpec spec{req.program, req.argv, req.env, req.cwd, req.cols, req.rows};
    if (auto sp = pane->spawn(spec); !sp) return sp.error();
    pane->setLease(proto::LeaseHolder::Desktop, std::string(kReservedDesktopDeviceId), 1);

    SessionActionResult out;
    const auto lease = pane->buildLeaseState();
    const auto meta = pane->buildMetaFrame();
    last_meta_[req.pane_id] = meta;
    panes_.emplace(req.pane_id, std::move(pane));
    pane_order_.push_back(req.pane_id);

    out.broadcast_frames.push_back(buildWorkspaceState());
    out.broadcast_frames.push_back(lease);
    out.direct_replies.push_back(meta);
    return out;
}

SessionActionResult DaemonSessionStore::handlePaneAttach(
    const proto::PaneAttachFrame &req,
    std::string_view caller_device_id) {
    auto *pane = findPane(req.pane_id);
    if (!pane) return errorReply(proto::ErrorCode::InvalidArgument, "unknown_pane");

    SessionActionResult out;
    out.direct_replies.push_back(pane->buildLeaseState());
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

    if (path == proto::ResyncPath::DeltaReplay) {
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
    last_meta_.erase(req.pane_id);
    dedup_ledger_.removePane(req.pane_id);
    if (!hist.empty()) (void)unlinkSafeHistoryFiles(hist, req.pane_id);
    SessionActionResult out;
    out.broadcast_frames.push_back(buildWorkspaceState());
    return out;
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

proto::WorkspaceStateFrame DaemonSessionStore::buildWorkspaceState() const {
    proto::WorkspaceStateFrame ws;
    ws.panes.reserve(pane_order_.size());
    for (const auto &id : pane_order_) {
        if (auto it = panes_.find(id); it != panes_.end()) {
            ws.panes.push_back(it->second->buildSummary());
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

std::vector<proto::LocalPaneMetaFrame> DaemonSessionStore::pollExitedAndMeta(bool force_all) {
    std::vector<proto::LocalPaneMetaFrame> changed;
    for (const auto &id : pane_order_) {
        auto it = panes_.find(id);
        if (it == panes_.end()) continue;
        (void)it->second->pollProcessExit();
        const auto cur = it->second->buildMetaFrame();
        auto prev = last_meta_.find(id);
        if (force_all || prev == last_meta_.end() || !metaEqual(prev->second, cur)) {
            last_meta_[id] = cur;
            changed.push_back(cur);
        }
    }
    return changed;
}

DaemonPane *DaemonSessionStore::findPane(std::string_view pane_id) noexcept {
    auto it = panes_.find(std::string(pane_id));
    return it == panes_.end() ? nullptr : it->second.get();
}

const DaemonPane *DaemonSessionStore::findPane(std::string_view pane_id) const noexcept {
    auto it = panes_.find(std::string(pane_id));
    return it == panes_.end() ? nullptr : it->second.get();
}

void DaemonSessionStore::flushAllPtyWrites() {
    for (const auto &id : pane_order_) {
        if (auto it = panes_.find(id); it != panes_.end()) it->second->flushPtyWrites();
    }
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
