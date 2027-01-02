#include "ghostty_union_proto/WireFrames.h"

#include "ghostty_union_proto/ByteBuffer.h"

namespace ghostty_union::proto {

Result<std::vector<uint8_t>> encodeLocalPayload(const FrameVariant &frame,
                                                FrameType &out_type) {
    ByteWriter w;
    if (const auto *f = std::get_if<LocalSpawnPaneFrame>(&frame)) {
        out_type = FrameType::LocalSpawnPane;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        if (auto r = w.writeString16(f->program, kMaxPathBytes); !r) return r.error();
        if (f->argv.size() > kMaxArgvCount || f->env.size() > kMaxEnvCount) {
            return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                "spawn argv/env exceeds cap");
        }
        w.writeU16BE(static_cast<uint16_t>(f->argv.size()));
        for (const auto &arg : f->argv) {
            if (auto r = w.writeString16(arg, kMaxArgBytes); !r) return r.error();
        }
        w.writeU16BE(static_cast<uint16_t>(f->env.size()));
        for (const auto &[k, v] : f->env) {
            if (auto r = w.writeString16(k, kMaxEnvKeyBytes); !r) return r.error();
            if (auto r = w.writeString16(v, kMaxEnvValBytes); !r) return r.error();
        }
        if (auto r = w.writeString16(f->cwd, kMaxPathBytes); !r) return r.error();
        if (auto r = w.writeString16(f->history_path, kMaxPathBytes); !r) return r.error();
        w.writeU16BE(f->cols);
        w.writeU16BE(f->rows);
        return w.take();
    }
    if (const auto *f = std::get_if<LocalPaneMetaFrame>(&frame)) {
        out_type = FrameType::LocalPaneMeta;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        if (auto r = w.writeString16(f->foreground_cwd, kMaxPathBytes); !r) {
            return r.error();
        }
        w.writeU8(f->echo_off_canonical ? 1 : 0);
        w.writeU8(static_cast<uint8_t>(f->prompt_state));
        w.writeI32BE(f->exit_code);
        w.writeU8(f->exited ? 1 : 0);
        if (auto r = w.writeUtf8String16(f->foreground_process,
                                         kMaxForegroundProcessBytes); !r) {
            return r.error();
        }
        return w.take();
    }
    if (const auto *f = std::get_if<LocalConfigUpdateFrame>(&frame)) {
        out_type = FrameType::LocalConfigUpdate;
        if (auto r = w.writeString16(f->relay_url, kMaxRelayUrlBytes); !r) {
            return r.error();
        }
        w.writeU32BE(f->idle_timeout_minutes);
        w.writeU8(f->daemon_enabled ? 1 : 0);
        w.writeU8(f->allow_remote_pane_manage ? 1 : 0);
        if (auto r = w.writeString16(f->direct_listen, kMaxDirectEndpointBytes); !r) {
            return r.error();
        }
        w.writeU8(f->allow_remote_file_open ? 1 : 0);
        return w.take();
    }
    if (const auto *f = std::get_if<LocalPairControlFrame>(&frame)) {
        out_type = FrameType::LocalPairControl;
        w.writeU8(static_cast<uint8_t>(f->op));
        if (auto r = w.writeString16(f->device_id, kMaxDeviceIdBytes); !r) return r.error();
        if (auto r = w.writeString16(f->device_name, kMaxDeviceNameBytes); !r) {
            return r.error();
        }
        if (auto r = w.writeString16(f->relay_url, kMaxRelayUrlBytes); !r) return r.error();
        if (auto r = w.writeString16(f->static_pubkey_b64url, kMaxKeyB64Bytes); !r) {
            return r.error();
        }
        if (auto r = w.writeString16(f->room_secret_b64url, kMaxKeyB64Bytes); !r) {
            return r.error();
        }
        return w.take();
    }
    if (const auto *f = std::get_if<LocalDetachPaneFrame>(&frame)) {
        out_type = FrameType::LocalDetachPane;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        return w.take();
    }
    if (const auto *f = std::get_if<LocalTerminatePaneFrame>(&frame)) {
        out_type = FrameType::LocalTerminatePane;
        if (auto r = w.writeUuid(f->pane_id); !r) return r.error();
        w.writeI32BE(f->signal);
        return w.take();
    }
    if (const auto *f = std::get_if<LocalWorkspaceLayoutFrame>(&frame)) {
        out_type = FrameType::LocalWorkspaceLayout;
        if (f->tabs.size() > kMaxTabCount) {
            return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                "too many layout tabs");
        }
        w.writeU16BE(static_cast<uint16_t>(f->tabs.size()));
        size_t total_panes = 0;
        for (const auto &tab : f->tabs) {
            if (auto r = w.writeUtf8String16(tab.tab_id, kMaxTabIdBytes); !r) return r.error();
            if (auto r = w.writeUtf8String16(tab.tab_title, kMaxTabTitleBytes); !r) {
                return r.error();
            }
            w.writeU32BE(tab.tab_index);
            if (tab.pane_ids.size() > kMaxPaneCount ||
                total_panes + tab.pane_ids.size() > kMaxPaneCount) {
                return Result<std::vector<uint8_t>>(ErrorCode::FrameTooLarge,
                                                    "too many layout panes");
            }
            total_panes += tab.pane_ids.size();
            w.writeU16BE(static_cast<uint16_t>(tab.pane_ids.size()));
            for (const auto &pid : tab.pane_ids) {
                if (auto r = w.writeUuid(pid); !r) return r.error();
            }
        }
        return w.take();
    }
    if (const auto *f = std::get_if<LocalSendFileFrame>(&frame)) {
        out_type = FrameType::LocalSendFile;
        if (f->path.empty() || hasAsciiControlChar(f->path)) {
            return Result<std::vector<uint8_t>>(ErrorCode::InvalidArgument,
                                                "invalid local send file path");
        }
        if (auto r = w.writeUtf8String16(f->path, kMaxPathBytes); !r) return r.error();
        if (auto r = w.writeString16(f->target_device_id, kMaxDeviceIdBytes); !r) {
            return r.error();
        }
        return w.take();
    }
    return Result<std::vector<uint8_t>>(ErrorCode::UnknownFrameType,
                                        "unknown local IPC frame");
}

Result<FrameVariant> decodeLocalPayload(FrameType type,
                                        std::span<const uint8_t> payload) {
    ByteReader r(payload);
    switch (type) {
        case FrameType::LocalSpawnPane: {
            LocalSpawnPaneFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto prog = r.readString16(kMaxPathBytes); if (!prog) return prog.error();
            auto argc = r.readU16BE(); if (!argc) return argc.error();
            if (argc.value() > kMaxArgvCount) {
                return Result<FrameVariant>(ErrorCode::FrameTooLarge, "argv exceeds cap");
            }
            f.argv.reserve(argc.value());
            for (uint16_t i = 0; i < argc.value(); ++i) {
                auto a = r.readString16(kMaxArgBytes); if (!a) return a.error();
                f.argv.push_back(std::move(a.value()));
            }
            auto envc = r.readU16BE(); if (!envc) return envc.error();
            if (envc.value() > kMaxEnvCount) {
                return Result<FrameVariant>(ErrorCode::FrameTooLarge, "env exceeds cap");
            }
            f.env.reserve(envc.value());
            for (uint16_t i = 0; i < envc.value(); ++i) {
                auto k = r.readString16(kMaxEnvKeyBytes); if (!k) return k.error();
                auto v = r.readString16(kMaxEnvValBytes); if (!v) return v.error();
                f.env.emplace_back(std::move(k.value()), std::move(v.value()));
            }
            auto cwd = r.readString16(kMaxPathBytes); if (!cwd) return cwd.error();
            auto hist = r.readString16(kMaxPathBytes); if (!hist) return hist.error();
            auto cols = r.readU16BE(); if (!cols) return cols.error();
            auto rows = r.readU16BE(); if (!rows) return rows.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.program = std::move(prog.value());
            f.cwd = std::move(cwd.value());
            f.history_path = std::move(hist.value());
            f.cols = cols.value();
            f.rows = rows.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::LocalPaneMeta: {
            LocalPaneMetaFrame f;
            auto id = r.readUuid(); if (!id) return id.error();
            auto cwd = r.readString16(kMaxPathBytes); if (!cwd) return cwd.error();
            auto echo_off = r.readBoolByte(); if (!echo_off) return echo_off.error();
            auto ps_u8 = r.readU8(); if (!ps_u8) return ps_u8.error();
            if (ps_u8.value() > static_cast<uint8_t>(PromptState::WaitingForInput)) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid prompt_state");
            }
            auto code = r.readI32BE(); if (!code) return code.error();
            auto exited = r.readBoolByte(); if (!exited) return exited.error();
            auto fg_proc = r.readUtf8String16(kMaxForegroundProcessBytes);
            if (!fg_proc) return fg_proc.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.pane_id = std::move(id.value());
            f.foreground_cwd = std::move(cwd.value());
            f.echo_off_canonical = echo_off.value();
            f.prompt_state = static_cast<PromptState>(ps_u8.value());
            f.exit_code = code.value();
            f.exited = exited.value();
            f.foreground_process = std::move(fg_proc.value());
            return FrameVariant{std::move(f)};
        }
        case FrameType::LocalConfigUpdate: {
            LocalConfigUpdateFrame f;
            auto url = r.readString16(kMaxRelayUrlBytes); if (!url) return url.error();
            auto mins = r.readU32BE(); if (!mins) return mins.error();
            auto enabled = r.readBoolByte(); if (!enabled) return enabled.error();
            if (r.remaining() > 0) {
                auto allow_pm = r.readBoolByte(); if (!allow_pm) return allow_pm.error();
                auto direct = r.readString16(kMaxDirectEndpointBytes);
                if (!direct) return direct.error();
                f.allow_remote_pane_manage = allow_pm.value();
                f.direct_listen = std::move(direct.value());
                if (r.remaining() > 0) {
                    auto allow_fo = r.readBoolByte(); if (!allow_fo) return allow_fo.error();
                    f.allow_remote_file_open = allow_fo.value();
                } else {
                    f.allow_remote_file_open = false;
                }
            } else {
                f.allow_remote_pane_manage = true;
                f.direct_listen.clear();
                f.allow_remote_file_open = false;
            }
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.relay_url = std::move(url.value());
            f.idle_timeout_minutes = mins.value();
            f.daemon_enabled = enabled.value();
            return FrameVariant{std::move(f)};
        }
        case FrameType::LocalPairControl: {
            LocalPairControlFrame f;
            auto op = r.readU8(); if (!op) return op.error();
            if (op.value() > static_cast<uint8_t>(PairControlOp::StopHandoff)) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid pair control op");
            }
            auto dev_id = r.readString16(kMaxDeviceIdBytes); if (!dev_id) return dev_id.error();
            auto dev_name = r.readString16(kMaxDeviceNameBytes); if (!dev_name) return dev_name.error();
            auto url = r.readString16(kMaxRelayUrlBytes); if (!url) return url.error();
            auto pub = r.readString16(kMaxKeyB64Bytes); if (!pub) return pub.error();
            auto sec = r.readString16(kMaxKeyB64Bytes); if (!sec) return sec.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            f.op = static_cast<PairControlOp>(op.value());
            f.device_id = std::move(dev_id.value());
            f.device_name = std::move(dev_name.value());
            f.relay_url = std::move(url.value());
            f.static_pubkey_b64url = std::move(pub.value());
            f.room_secret_b64url = std::move(sec.value());
            return FrameVariant{std::move(f)};
        }
        case FrameType::LocalDetachPane: {
            auto id = r.readUuid(); if (!id) return id.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{LocalDetachPaneFrame{std::move(id.value())}};
        }
        case FrameType::LocalTerminatePane: {
            auto id = r.readUuid(); if (!id) return id.error();
            auto sig = r.readI32BE(); if (!sig) return sig.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{LocalTerminatePaneFrame{std::move(id.value()),
                                                        sig.value()}};
        }
        case FrameType::LocalWorkspaceLayout: {
            auto tab_count = r.readU16BE(); if (!tab_count) return tab_count.error();
            if (tab_count.value() > kMaxTabCount) {
                return Result<FrameVariant>(ErrorCode::FrameTooLarge, "too many layout tabs");
            }
            LocalWorkspaceLayoutFrame f;
            f.tabs.reserve(tab_count.value());
            size_t total_panes = 0;
            for (uint16_t i = 0; i < tab_count.value(); ++i) {
                TabLayoutEntry entry;
                auto tid = r.readUtf8String16(kMaxTabIdBytes); if (!tid) return tid.error();
                auto ttitle = r.readUtf8String16(kMaxTabTitleBytes);
                if (!ttitle) return ttitle.error();
                auto tidx = r.readU32BE(); if (!tidx) return tidx.error();
                auto pcount = r.readU16BE(); if (!pcount) return pcount.error();
                if (pcount.value() > kMaxPaneCount ||
                    total_panes + pcount.value() > kMaxPaneCount) {
                    return Result<FrameVariant>(ErrorCode::FrameTooLarge,
                                                "too many layout panes");
                }
                total_panes += pcount.value();
                entry.tab_id = std::move(tid.value());
                entry.tab_title = std::move(ttitle.value());
                entry.tab_index = tidx.value();
                entry.pane_ids.reserve(pcount.value());
                for (uint16_t j = 0; j < pcount.value(); ++j) {
                    auto pid = r.readUuid(); if (!pid) return pid.error();
                    entry.pane_ids.push_back(std::move(pid.value()));
                }
                f.tabs.push_back(std::move(entry));
            }
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{std::move(f)};
        }
        case FrameType::LocalSendFile: {
            auto path = r.readUtf8String16(kMaxPathBytes); if (!path) return path.error();
            if (path.value().empty() || hasAsciiControlChar(path.value())) {
                return Result<FrameVariant>(ErrorCode::MalformedFrame,
                                            "invalid local send file path");
            }
            auto dev = r.readString16(kMaxDeviceIdBytes); if (!dev) return dev.error();
            if (auto eof = r.expectEof(); !eof) return eof.error();
            return FrameVariant{LocalSendFileFrame{
                std::move(path.value()),
                std::move(dev.value()),
            }};
        }
        default:
            return Result<FrameVariant>(ErrorCode::UnknownFrameType,
                                        "unknown local IPC frame type");
    }
}

} // namespace ghostty_union::proto
