#include "ghostty_union_mobile_core/TerminalBridge.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ghostty_union::mobile_core {

namespace {

constexpr uint32_t kKittyUnicodePlaceholder = 0x10EEEEu;

constexpr uint16_t kModeFlagAltScreen = 0x0001u;
constexpr uint16_t kModeFlagMouseTracking = 0x0002u;
constexpr uint16_t kModeFlagAppCursorKeys = 0x0004u;
constexpr uint16_t kModeFlagHasScrollback = 0x0008u;
constexpr uint16_t kModeFlagViewportScrolledUp = 0x0010u;

uint16_t queryTerminalModeFlags(GhosttyTerminal term) noexcept {
    uint16_t flags = 0;
    if (term == nullptr) return flags;

    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) ==
            GHOSTTY_SUCCESS &&
        screen == GHOSTTY_TERMINAL_SCREEN_ALTERNATE) {
        flags |= kModeFlagAltScreen;
    }

    bool mouse_tracking = false;
    if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &mouse_tracking) ==
            GHOSTTY_SUCCESS &&
        mouse_tracking) {
        flags |= kModeFlagMouseTracking;
    }

    GhosttyTerminalModeConfig ckm_cfg{};
    ckm_cfg.mode = GHOSTTY_MODE_CURSOR_KEYS;
    ckm_cfg.value = false;
    if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_MODE, &ckm_cfg) == GHOSTTY_SUCCESS &&
        ckm_cfg.value) {
        flags |= kModeFlagAppCursorKeys;
    }

    GhosttyTerminalScrollbar sb{};
    if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_SCROLLBAR, &sb) == GHOSTTY_SUCCESS) {
        if (sb.total > sb.len) {
            flags |= kModeFlagHasScrollback;
            if (sb.offset < sb.total - sb.len) {
                flags |= kModeFlagViewportScrolledUp;
            }
        }
    }
    return flags;
}

inline uint32_t packArgb(const GhosttyColorRgb &rgb) noexcept {
    return (0xFFu << 24) |
           (static_cast<uint32_t>(rgb.r) << 16) |
           (static_cast<uint32_t>(rgb.g) << 8) |
           static_cast<uint32_t>(rgb.b);
}

inline void appendU8(std::vector<uint8_t> &out, uint8_t v) { out.push_back(v); }

inline void appendU16Le(std::vector<uint8_t> &out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

inline void appendU32Le(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void encodeCodepointUtf8(uint32_t cp, std::string &out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

void extractCellUtf8(GhosttyRenderStateRowCells cells_iter,
                     GhosttyCellContentTag tag,
                     uint32_t cp,
                     std::string &utf8,
                     std::vector<uint8_t> &heap_utf8) {
    utf8.clear();
    if (tag == GHOSTTY_CELL_CONTENT_CODEPOINT_GRAPHEME) {
        uint8_t stack_buf[128];
        GhosttyBuffer gbuf{stack_buf, sizeof(stack_buf), 0};
        GhosttyResult gr = ghostty_render_state_row_cells_get(
            cells_iter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &gbuf);
        if (gr == GHOSTTY_OUT_OF_SPACE && gbuf.len > 0) {
            heap_utf8.resize(gbuf.len);
            gbuf = GhosttyBuffer{heap_utf8.data(), heap_utf8.size(), 0};
            gr = ghostty_render_state_row_cells_get(
                cells_iter, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &gbuf);
        }
        if (gr == GHOSTTY_SUCCESS && gbuf.len > 0) {
            utf8.assign(reinterpret_cast<const char *>(gbuf.ptr), gbuf.len);
        }
    } else if (tag == GHOSTTY_CELL_CONTENT_CODEPOINT && cp != 0 && cp != 0x20u) {
        encodeCodepointUtf8(cp, utf8);
    }
}

} // namespace

proto::Result<std::vector<uint8_t>> TerminalBridge::packRenderFrame() {
    if (!terminal_ || !render_state_ || !row_iter_ || !cells_iter_) {
        return {proto::ErrorCode::InvalidState, "terminal_not_initialized"};
    }
    if (ghostty_render_state_update(render_state_, terminal_.get()) != GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "render_state_update_failed"};
    }

    uint16_t rs_cols = cols_;
    uint16_t rs_rows = rows_;
    (void)ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_COLS, &rs_cols);
    (void)ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_ROWS, &rs_rows);
    cols_ = rs_cols;
    rows_ = rs_rows;

    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    (void)ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors);
    GhosttyRenderStateCursor cursor = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    (void)ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cursor);

    const uint32_t def_bg = packArgb(colors.background);
    const uint32_t def_fg = packArgb(colors.foreground);
    const uint32_t cur_col = colors.cursor_has_value ? packArgb(colors.cursor) : def_fg;

    std::vector<uint8_t> cells_buf;
    cells_buf.reserve(static_cast<size_t>(rs_cols) * rs_rows * 12);
    uint32_t cell_count = 0;

    if (ghostty_render_state_get(render_state_, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR,
                                 &row_iter_) == GHOSTTY_SUCCESS) {
        uint16_t row = 0;
        std::string utf8;
        std::vector<uint8_t> heap_utf8;

        while (ghostty_render_state_row_iterator_next(row_iter_) && row < rs_rows) {
            if (ghostty_render_state_row_get(row_iter_, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS,
                                             &cells_iter_) == GHOSTTY_SUCCESS) {
                uint16_t col = 0;
                while (ghostty_render_state_row_cells_next(cells_iter_) && col < rs_cols) {
                    GhosttyCell raw{};
                    (void)ghostty_render_state_row_cells_get(
                        cells_iter_, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &raw);
                    GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
                    (void)ghostty_cell_get(raw, GHOSTTY_CELL_DATA_WIDE, &wide);
                    if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL) {
                        ++col;
                        continue;
                    }

                    bool has_style = false;
                    (void)ghostty_render_state_row_cells_get(
                        cells_iter_, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_HAS_STYLING, &has_style);
                    GhosttyStyle style{};
                    if (has_style) {
                        (void)ghostty_render_state_row_cells_get(
                            cells_iter_, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);
                    } else {
                        ghostty_style_default(&style);
                    }

                    GhosttyColorRgb bg_rgb{};
                    const bool has_bg = ghostty_render_state_row_cells_get(
                                            cells_iter_, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR,
                                            &bg_rgb) == GHOSTTY_SUCCESS;
                    GhosttyColorRgb fg_rgb{};
                    const bool has_fg = ghostty_render_state_row_cells_get(
                                            cells_iter_, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR,
                                            &fg_rgb) == GHOSTTY_SUCCESS;

                    uint32_t bg = has_bg ? packArgb(bg_rgb) : def_bg;
                    uint32_t fg = has_fg ? packArgb(fg_rgb) : def_fg;
                    if ((style.flags & GHOSTTY_STYLE_FLAG_INVERSE) != 0) std::swap(bg, fg);

                    GhosttyCellContentTag tag = GHOSTTY_CELL_CONTENT_CODEPOINT;
                    (void)ghostty_cell_get(raw, GHOSTTY_CELL_DATA_CONTENT_TAG, &tag);
                    uint32_t cp = 0;
                    if (tag == GHOSTTY_CELL_CONTENT_CODEPOINT ||
                        tag == GHOSTTY_CELL_CONTENT_CODEPOINT_GRAPHEME) {
                        (void)ghostty_cell_get(raw, GHOSTTY_CELL_DATA_CODEPOINT, &cp);
                    }
                    if (cp == kKittyUnicodePlaceholder) {
                        ++col;
                        continue;
                    }

                    utf8.clear();
                    if ((style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE) == 0 &&
                        wide != GHOSTTY_CELL_WIDE_SPACER_HEAD) {
                        extractCellUtf8(cells_iter_, tag, cp, utf8, heap_utf8);
                    }

                    const uint8_t ul = static_cast<uint8_t>(GHOSTTY_STYLE_UNDERLINE(style) != 0 ? 1 : 0);
                    const bool has_dec = ul != 0 || (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH) != 0;
                    if (bg != def_bg || !utf8.empty() || has_dec) {
                        const uint8_t span = (wide == GHOSTTY_CELL_WIDE_WIDE) ? 2u : 1u;
                        uint8_t flags = 0;
                        if (style.flags & GHOSTTY_STYLE_FLAG_BOLD) flags |= 0x01u;
                        if (style.flags & GHOSTTY_STYLE_FLAG_ITALIC) flags |= 0x02u;
                        if (style.flags & GHOSTTY_STYLE_FLAG_FAINT) flags |= 0x04u;
                        if (ul) flags |= 0x08u;
                        if (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH) flags |= 0x10u;

                        const uint16_t ulen = static_cast<uint16_t>(
                            std::min<size_t>(utf8.size(), 65535u));
                        appendU16Le(cells_buf, row);
                        appendU16Le(cells_buf, col);
                        appendU8(cells_buf, span);
                        appendU8(cells_buf, flags);
                        appendU32Le(cells_buf, fg);
                        appendU32Le(cells_buf, bg);
                        appendU16Le(cells_buf, ulen);
                        if (ulen > 0) {
                            cells_buf.insert(cells_buf.end(),
                                             reinterpret_cast<const uint8_t *>(utf8.data()),
                                             reinterpret_cast<const uint8_t *>(utf8.data()) + ulen);
                        }
                        ++cell_count;
                    }
                    ++col;
                }
            }
            ++row;
        }
    }

    ghostty_render_state_clean(render_state_);

    const uint16_t mode_flags = queryTerminalModeFlags(terminal_.get());

    std::vector<uint8_t> out;
    out.reserve(28 + cells_buf.size());
    appendU16Le(out, rs_cols);
    appendU16Le(out, rs_rows);
    appendU32Le(out, def_bg);
    appendU32Le(out, def_fg);
    appendU32Le(out, cur_col);
    appendU16Le(out, cursor.viewport_has_value ? cursor.viewport_x : 0);
    appendU16Le(out, cursor.viewport_has_value ? cursor.viewport_y : 0);
    appendU8(out, (cursor.visible && cursor.viewport_has_value) ? 1u : 0u);
    appendU8(out, static_cast<uint8_t>(cursor.visual_style));
    appendU16Le(out, mode_flags);
    appendU32Le(out, cell_count);
    out.insert(out.end(), cells_buf.begin(), cells_buf.end());
    return out;
}

} // namespace ghostty_union::mobile_core
