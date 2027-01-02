#include "ghostty_union_mobile_core/TerminalBridge.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace ghostty_union::mobile_core {

namespace {

constexpr uint32_t kVirtualCellPx = 10u;

constexpr uint8_t kActionPress = 0u;
constexpr uint8_t kActionRelease = 1u;
constexpr uint8_t kActionMotion = 2u;

constexpr uint8_t kButtonLeft = 0u;
constexpr uint8_t kButtonMiddle = 1u;
constexpr uint8_t kButtonRight = 2u;
constexpr uint8_t kButtonWheelUp = 4u;
constexpr uint8_t kButtonWheelDown = 5u;
constexpr uint8_t kButtonNone = 255u;

bool mapMouseAction(uint8_t action, GhosttyMouseAction &out) noexcept {
    switch (action) {
    case kActionPress:
        out = GHOSTTY_MOUSE_ACTION_PRESS;
        return true;
    case kActionRelease:
        out = GHOSTTY_MOUSE_ACTION_RELEASE;
        return true;
    case kActionMotion:
        out = GHOSTTY_MOUSE_ACTION_MOTION;
        return true;
    default:
        return false;
    }
}

bool mapMouseButton(uint8_t button, GhosttyMouseButton &out, bool &has_button) noexcept {
    has_button = true;
    switch (button) {
    case kButtonLeft:
        out = GHOSTTY_MOUSE_BUTTON_LEFT;
        return true;
    case kButtonMiddle:
        out = GHOSTTY_MOUSE_BUTTON_MIDDLE;
        return true;
    case kButtonRight:
        out = GHOSTTY_MOUSE_BUTTON_RIGHT;
        return true;
    case kButtonWheelUp:
        out = GHOSTTY_MOUSE_BUTTON_FOUR;
        return true;
    case kButtonWheelDown:
        out = GHOSTTY_MOUSE_BUTTON_FIVE;
        return true;
    case kButtonNone:
        has_button = false;
        out = GHOSTTY_MOUSE_BUTTON_UNKNOWN;
        return true;
    default:
        return false;
    }
}

} // namespace

proto::Result<std::vector<uint8_t>> TerminalBridge::encodeMouseEvent(uint8_t action,
                                                                     uint8_t button,
                                                                     uint16_t col,
                                                                     uint16_t row,
                                                                     uint16_t mods) {
    if (!terminal_ || !mouse_encoder_ || !mouse_event_) {
        return std::vector<uint8_t>{};
    }

    bool tracking = false;
    if (ghostty_terminal_get(terminal_.get(), GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING,
                             &tracking) != GHOSTTY_SUCCESS ||
        !tracking) {
        return std::vector<uint8_t>{};
    }

    GhosttyMouseAction ghostty_action = GHOSTTY_MOUSE_ACTION_PRESS;
    if (!mapMouseAction(action, ghostty_action)) {
        return {proto::ErrorCode::InvalidArgument, "invalid_mouse_action"};
    }

    GhosttyMouseButton ghostty_button = GHOSTTY_MOUSE_BUTTON_UNKNOWN;
    bool has_button = false;
    if (!mapMouseButton(button, ghostty_button, has_button)) {
        return {proto::ErrorCode::InvalidArgument, "invalid_mouse_button"};
    }

    if (ghostty_mouse_encoder_set_from_terminal(mouse_encoder_, terminal_.get()) !=
        GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "mouse_encoder_sync_failed"};
    }

    const uint16_t safe_cols = cols_ > 0 ? cols_ : 1u;
    const uint16_t safe_rows = rows_ > 0 ? rows_ : 1u;
    GhosttyMouseEncoderSize msize = GHOSTTY_INIT_SIZED(GhosttyMouseEncoderSize);
    msize.screen_width = static_cast<uint32_t>(safe_cols) * kVirtualCellPx;
    msize.screen_height = static_cast<uint32_t>(safe_rows) * kVirtualCellPx;
    msize.cell_width = kVirtualCellPx;
    msize.cell_height = kVirtualCellPx;
    msize.padding_top = 0;
    msize.padding_bottom = 0;
    msize.padding_right = 0;
    msize.padding_left = 0;
    if (ghostty_mouse_encoder_set(mouse_encoder_, GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &msize) !=
        GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "mouse_encoder_size_failed"};
    }

    const bool any_button_pressed = (action == kActionMotion && has_button && button <= kButtonRight);
    (void)ghostty_mouse_encoder_set(mouse_encoder_,
                                    GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED,
                                    &any_button_pressed);

    (void)ghostty_mouse_event_set_action(mouse_event_, ghostty_action);
    if (has_button) {
        (void)ghostty_mouse_event_set_button(mouse_event_, ghostty_button);
    } else {
        (void)ghostty_mouse_event_clear_button(mouse_event_);
    }
    (void)ghostty_mouse_event_set_mods(mouse_event_, static_cast<GhosttyMods>(mods));

    const uint16_t clamped_col = std::min<uint16_t>(col, static_cast<uint16_t>(safe_cols - 1u));
    const uint16_t clamped_row = std::min<uint16_t>(row, static_cast<uint16_t>(safe_rows - 1u));
    const GhosttyMousePosition pos{
        static_cast<float>(static_cast<uint32_t>(clamped_col) * kVirtualCellPx + 5u),
        static_cast<float>(static_cast<uint32_t>(clamped_row) * kVirtualCellPx + 5u),
    };
    (void)ghostty_mouse_event_set_position(mouse_event_, pos);

    uint8_t buf[128];
    size_t written = 0;
    if (ghostty_mouse_encoder_encode(mouse_encoder_, mouse_event_, buf, sizeof(buf), &written) !=
        GHOSTTY_SUCCESS) {
        return {proto::ErrorCode::InternalError, "mouse_encode_failed"};
    }
    return std::vector<uint8_t>(buf, buf + written);
}

} // namespace ghostty_union::mobile_core
