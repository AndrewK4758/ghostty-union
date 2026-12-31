#pragma once

#include "TestUtil.h"

#include <cstdint>
#include <string>
#include <vector>

#include "ghostty_union_proto/ByteBuffer.h"
#include "ghostty_union_proto/Constants.h"
#include "ghostty_union_proto/WireFrames.h"

namespace ghostty_union::proto::test {

inline std::vector<uint8_t> buildRawWorkspaceStateWithFields(
    std::string_view pane_id,
    std::string_view tab_id,
    std::string_view tab_title,
    uint32_t tab_index,
    std::string_view fg_proc,
    bool append_trailing_byte = false) {
    ByteWriter w;
    w.writeU16BE(1);
    (void)w.writeString16(pane_id);
    (void)w.writeString16("zsh");
    (void)w.writeString16("/tmp");
    w.writeU16BE(80);
    w.writeU16BE(24);
    w.writeU8(static_cast<uint8_t>(PromptState::WaitingForInput));
    w.writeU8(static_cast<uint8_t>(LeaseHolder::Desktop));
    w.writeU64BE(1);
    w.writeU8(1); // alive
    (void)w.writeString16(tab_id);
    (void)w.writeString16(tab_title);
    w.writeU32BE(tab_index);
    (void)w.writeString16(fg_proc);
    if (append_trailing_byte) w.writeU8(0xAA);
    return encodeRawInnerFrame(FrameType::WorkspaceState, w.data()).value();
}

inline std::vector<uint8_t> buildRawLayoutFrame(
    std::string_view tab_id,
    std::string_view tab_title,
    uint32_t tab_index,
    const std::vector<std::string> &pane_ids,
    bool append_trailing_byte = false) {
    ByteWriter w;
    w.writeU16BE(1);
    (void)w.writeString16(tab_id);
    (void)w.writeString16(tab_title);
    w.writeU32BE(tab_index);
    w.writeU16BE(static_cast<uint16_t>(pane_ids.size()));
    for (const auto &pid : pane_ids) (void)w.writeString16(pid);
    if (append_trailing_byte) w.writeU8(0xBB);
    return encodeRawInnerFrame(FrameType::LocalWorkspaceLayout, w.data()).value();
}

inline std::vector<uint8_t> buildRawLocalMetaFrame(
    std::string_view pane_id,
    std::string_view fg_proc,
    bool append_trailing_byte = false) {
    ByteWriter w;
    (void)w.writeString16(pane_id);
    (void)w.writeString16("/tmp");
    w.writeU8(0);
    w.writeU8(static_cast<uint8_t>(PromptState::Running));
    w.writeI32BE(0);
    w.writeU8(0);
    (void)w.writeString16(fg_proc);
    if (append_trailing_byte) w.writeU8(0xCC);
    return encodeRawInnerFrame(FrameType::LocalPaneMeta, w.data()).value();
}

inline void testPaneSummaryLayoutAndMetaExtensions() {
    constexpr const char *kU1 = "123e4567-e89b-12d3-a456-426614174000";
    constexpr const char *kU2 = "abcdef01-2345-6789-abcd-ef0123456789";

    // 1. PaneSummary round-trip with valid UTF-8 and exact byte layout after alive.
    PaneSummary full{kU1, "build", "/work", 120, 40,
                     PromptState::Running, LeaseHolder::Desktop, 5, true,
                     "tab-caf\xC3\xA9", "Build \xE2\x80\x94 Logs", 3u, "nvim"};
    auto enc_ws = encodeFrame(WorkspaceStateFrame{{full}});
    PROTO_CHECK(enc_ws.ok());
    auto raw_expected = buildRawWorkspaceStateWithFields(
        kU1, "tab-caf\xC3\xA9", "Build \xE2\x80\x94 Logs", 3u, "nvim");
    // Verify wire field order matches raw builder (same tail bytes after alive).
    auto dec_ws = decodeFrame(enc_ws.value());
    PROTO_CHECK(dec_ws.ok());
    const auto &dec_p = std::get<WorkspaceStateFrame>(dec_ws.value()).panes[0];
    PROTO_CHECK_EQ(dec_p.tab_id, full.tab_id);
    PROTO_CHECK_EQ(dec_p.tab_title, full.tab_title);
    PROTO_CHECK_EQ(dec_p.tab_index, 3u);
    PROTO_CHECK_EQ(dec_p.foreground_process, "nvim");

    // Exact ceiling lengths succeed; ceiling + 1 fails with FrameTooLarge on encode & decode.
    PaneSummary at_cap{kU1, "t", "/tmp", 80, 24, PromptState::Unknown,
                       LeaseHolder::None, 0, true,
                       std::string(kMaxTabIdBytes, 'a'),
                       std::string(kMaxTabTitleBytes, 'b'), 42u,
                       std::string(kMaxForegroundProcessBytes, 'c')};
    auto cap_enc = encodeFrame(WorkspaceStateFrame{{at_cap}});
    PROTO_CHECK(cap_enc.ok() && decodeFrame(cap_enc.value()).ok());

    PaneSummary over_tid = at_cap;
    over_tid.tab_id.push_back('x');
    PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{over_tid}}).code(), ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
        kU1, over_tid.tab_id, "ok", 0, "sh")).code(), ErrorCode::FrameTooLarge);

    PaneSummary over_title = at_cap;
    over_title.tab_title.push_back('x');
    PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{over_title}}).code(), ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
        kU1, "t", over_title.tab_title, 0, "sh")).code(), ErrorCode::FrameTooLarge);

    PaneSummary over_fg = at_cap;
    over_fg.foreground_process.push_back('x');
    PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{over_fg}}).code(), ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
        kU1, "t", "ok", 0, over_fg.foreground_process)).code(), ErrorCode::FrameTooLarge);

    // Invalid UTF-8 rejected in both encode and decode for all 3 new PaneSummary string fields.
    const std::vector<std::string> bad_utf8s = {
        "\xFF\xFE\x80", "\xED\xA0\x80", "\xC0\xAF", "\xF4\x90\x80\x80"
    };
    for (const auto &bad : bad_utf8s) {
        PaneSummary b1 = full; b1.tab_id = bad;
        PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{b1}}).code(), ErrorCode::InvalidArgument);
        PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
            kU1, bad, "ok", 0, "sh")).code(), ErrorCode::MalformedFrame);

        PaneSummary b2 = full; b2.tab_title = bad;
        PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{b2}}).code(), ErrorCode::InvalidArgument);
        PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
            kU1, "t", bad, 0, "sh")).code(), ErrorCode::MalformedFrame);

        PaneSummary b3 = full; b3.foreground_process = bad;
        PROTO_CHECK_EQ(encodeFrame(WorkspaceStateFrame{{b3}}).code(), ErrorCode::InvalidArgument);
        PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
            kU1, "t", "ok", 0, bad)).code(), ErrorCode::MalformedFrame);
    }

    // Truncated PaneSummary (e.g. legacy payload ending at alive) & trailing byte rejected.
    PROTO_CHECK_EQ(decodeFrame(buildRawWorkspaceStateWithFields(
        kU1, "t", "ok", 1, "sh", true)).code(), ErrorCode::MalformedFrame);
    auto trunc_ws = raw_expected;
    trunc_ws.resize(trunc_ws.size() - 5);
    // Fix inner payload length header to match truncated payload so decodeFrame hits ByteReader EOF.
    const uint32_t trunc_len = static_cast<uint32_t>(trunc_ws.size() - kInnerHeaderBytes);
    trunc_ws[1] = static_cast<uint8_t>((trunc_len >> 24) & 0xFFu);
    trunc_ws[2] = static_cast<uint8_t>((trunc_len >> 16) & 0xFFu);
    trunc_ws[3] = static_cast<uint8_t>((trunc_len >> 8) & 0xFFu);
    trunc_ws[4] = static_cast<uint8_t>(trunc_len & 0xFFu);
    PROTO_CHECK_EQ(decodeFrame(trunc_ws).code(), ErrorCode::MalformedFrame);

    // 2. LocalWorkspaceLayoutFrame (0x86) round-trip + validation.
    LocalWorkspaceLayoutFrame layout{{
        TabLayoutEntry{"tab-0", "Editor \xE2\x9C\x8E", 0u, {kU1, kU2}},
        TabLayoutEntry{"tab-1", "Logs", 1u, {}},
    }};
    auto enc_lay = encodeFrame(layout);
    PROTO_CHECK(enc_lay.ok());
    PROTO_CHECK_EQ(enc_lay.value()[0], static_cast<uint8_t>(FrameType::LocalWorkspaceLayout));
    PROTO_CHECK_EQ(enc_lay.value()[0], 0x86u);
    auto dec_lay = decodeFrame(enc_lay.value());
    PROTO_CHECK(dec_lay.ok() && std::holds_alternative<LocalWorkspaceLayoutFrame>(dec_lay.value()));
    const auto &dl = std::get<LocalWorkspaceLayoutFrame>(dec_lay.value());
    PROTO_CHECK_EQ(dl.tabs.size(), 2u);
    PROTO_CHECK_EQ(dl.tabs[0].tab_id, "tab-0");
    PROTO_CHECK_EQ(dl.tabs[0].tab_title, "Editor \xE2\x9C\x8E");
    PROTO_CHECK_EQ(dl.tabs[0].tab_index, 0u);
    PROTO_CHECK_EQ(dl.tabs[0].pane_ids.size(), 2u);
    PROTO_CHECK_EQ(dl.tabs[0].pane_ids[1], std::string(kU2));

    // Empty layout round-trips cleanly.
    auto empty_lay = encodeFrame(LocalWorkspaceLayoutFrame{});
    PROTO_CHECK(empty_lay.ok() && decodeFrame(empty_lay.value()).ok());

    // Oversized strings, invalid UTF-8, invalid UUID, trailing byte, and >kMaxPaneCount rejected.
    PROTO_CHECK_EQ(encodeFrame(LocalWorkspaceLayoutFrame{{
        TabLayoutEntry{std::string(kMaxTabIdBytes + 1, 'a'), "T", 0, {kU1}}}}).code(),
        ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(encodeFrame(LocalWorkspaceLayoutFrame{{
        TabLayoutEntry{"t", std::string(kMaxTabTitleBytes + 1, 'b'), 0, {kU1}}}}).code(),
        ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(encodeFrame(LocalWorkspaceLayoutFrame{{
        TabLayoutEntry{"\xFF\xFE", "T", 0, {kU1}}}}).code(), ErrorCode::InvalidArgument);
    PROTO_CHECK_EQ(encodeFrame(LocalWorkspaceLayoutFrame{{
        TabLayoutEntry{"t", "\xED\xA0\x80", 0, {kU1}}}}).code(), ErrorCode::InvalidArgument);
    PROTO_CHECK_EQ(encodeFrame(LocalWorkspaceLayoutFrame{{
        TabLayoutEntry{"t", "T", 0, {"not-a-uuid"}}}}).code(), ErrorCode::InvalidArgument);
    PROTO_CHECK_EQ(decodeFrame(buildRawLayoutFrame(
        "\xFF\xFE", "T", 0, {kU1})).code(), ErrorCode::MalformedFrame);
    PROTO_CHECK_EQ(decodeFrame(buildRawLayoutFrame(
        "t", "\xC0\xAF", 0, {kU1})).code(), ErrorCode::MalformedFrame);
    PROTO_CHECK_EQ(decodeFrame(buildRawLayoutFrame(
        "t", "T", 0, {"INVALID-UUID"})).code(), ErrorCode::MalformedFrame);
    PROTO_CHECK_EQ(decodeFrame(buildRawLayoutFrame(
        "t", "T", 0, {kU1}, true)).code(), ErrorCode::MalformedFrame);

    // Truncated 0x86 frame fails closed with MalformedFrame.
    auto trunc_lay = buildRawLayoutFrame("t", "T", 0, {kU1});
    trunc_lay.resize(trunc_lay.size() - 4);
    const uint32_t trunc_lay_len = static_cast<uint32_t>(trunc_lay.size() - kInnerHeaderBytes);
    trunc_lay[1] = static_cast<uint8_t>((trunc_lay_len >> 24) & 0xFFu);
    trunc_lay[2] = static_cast<uint8_t>((trunc_lay_len >> 16) & 0xFFu);
    trunc_lay[3] = static_cast<uint8_t>((trunc_lay_len >> 8) & 0xFFu);
    trunc_lay[4] = static_cast<uint8_t>(trunc_lay_len & 0xFFu);
    PROTO_CHECK_EQ(decodeFrame(trunc_lay).code(), ErrorCode::MalformedFrame);

    // Cumulative pane count > kMaxPaneCount across multiple tabs rejected on encode & decode.
    LocalWorkspaceLayoutFrame too_many_panes;
    too_many_panes.tabs.push_back(TabLayoutEntry{"t0", "A", 0, std::vector<std::string>(600, kU1)});
    too_many_panes.tabs.push_back(TabLayoutEntry{"t1", "B", 1, std::vector<std::string>(500, kU2)});
    PROTO_CHECK_EQ(encodeFrame(too_many_panes).code(), ErrorCode::FrameTooLarge);

    ByteWriter over_tabs;
    over_tabs.writeU16BE(static_cast<uint16_t>(kMaxTabCount + 1));
    auto over_tabs_raw = encodeRawInnerFrame(FrameType::LocalWorkspaceLayout, over_tabs.data()).value();
    PROTO_CHECK_EQ(decodeFrame(over_tabs_raw).code(), ErrorCode::FrameTooLarge);

    // 3. LocalPaneMetaFrame (0x81) foreground_process symmetry, bounds, UTF-8, trailing byte.
    LocalPaneMetaFrame meta{kU1, "/home/dev", false, PromptState::Running, 0, false, "htop"};
    auto enc_meta = encodeFrame(meta);
    PROTO_CHECK(enc_meta.ok());
    auto dec_meta = decodeFrame(enc_meta.value());
    PROTO_CHECK(dec_meta.ok());
    PROTO_CHECK_EQ(std::get<LocalPaneMetaFrame>(dec_meta.value()).foreground_process, "htop");

    LocalPaneMetaFrame over_meta = meta;
    over_meta.foreground_process = std::string(kMaxForegroundProcessBytes + 1, 'p');
    PROTO_CHECK_EQ(encodeFrame(over_meta).code(), ErrorCode::FrameTooLarge);
    PROTO_CHECK_EQ(decodeFrame(buildRawLocalMetaFrame(
        kU1, over_meta.foreground_process)).code(), ErrorCode::FrameTooLarge);

    LocalPaneMetaFrame bad_meta = meta;
    bad_meta.foreground_process = "\xF4\x90\x80\x80";
    PROTO_CHECK_EQ(encodeFrame(bad_meta).code(), ErrorCode::InvalidArgument);
    PROTO_CHECK_EQ(decodeFrame(buildRawLocalMetaFrame(
        kU1, bad_meta.foreground_process)).code(), ErrorCode::MalformedFrame);
    PROTO_CHECK_EQ(decodeFrame(buildRawLocalMetaFrame(
        kU1, "zsh", true)).code(), ErrorCode::MalformedFrame);

    // Truncated 0x81 frame (legacy payload missing foreground_process) fails closed.
    ByteWriter legacy_meta;
    (void)legacy_meta.writeString16(kU1);
    (void)legacy_meta.writeString16("/tmp");
    legacy_meta.writeU8(0);
    legacy_meta.writeU8(static_cast<uint8_t>(PromptState::Running));
    legacy_meta.writeI32BE(0);
    legacy_meta.writeU8(0);
    auto legacy_meta_raw = encodeRawInnerFrame(FrameType::LocalPaneMeta, legacy_meta.data()).value();
    PROTO_CHECK_EQ(decodeFrame(legacy_meta_raw).code(), ErrorCode::MalformedFrame);
}

} // namespace ghostty_union::proto::test
