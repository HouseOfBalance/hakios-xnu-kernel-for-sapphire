/*
 * Touchless Input & Remote SSH/USB HID Fallback for Redmi Note 13 (sapphire).
 *
 * Designed specifically for operating iOS 27.2 on sapphire while the physical touchscreen
 * IC (1-0038/1-0020/1-0062) is disconnected/broken:
 *   1. Hardware-button state machine over real /dev/darwin-buttons (Power=PON 116,
 *      VolUp=PM6125 GPIO 5, VolDown=PON 114) with 30ms debounce, chord Home/Unlock,
 *      focus navigation, and 5-second Power+VolDown emergency safe reboot trigger.
 *   2. Remote SSH/USB HID command parser translating human commands ("unlock", "home",
 *      "tap X Y", "swipe X1 Y1 X2 Y2", "key POWER|VOLUP|VOLDOWN") into bounds-checked
 *      normalized 0..65535 /dev/darwin-touch & IOHIDEvent packets.
 */
#ifndef SAPPHIRE_TOUCHLESS_H
#define SAPPHIRE_TOUCHLESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	SAPPHIRE_BTN_POWER        = (1u << 0), /* PM6125 PON 116 */
	SAPPHIRE_BTN_VOL_UP       = (1u << 1), /* PM6125 GPIO 5 */
	SAPPHIRE_BTN_VOL_DOWN     = (1u << 2), /* PM6125 PON 114 */
	SAPPHIRE_BTN_DEBOUNCE_MS  = 30u,
	SAPPHIRE_EMERG_HOLD_MS    = 5000u,
	SAPPHIRE_HID_MAX_COORD    = 65535u,
};

enum touchless_action {
	TL_ACT_NONE          = 0,
	TL_ACT_WAKE_SLEEP    = 1,
	TL_ACT_FOCUS_NEXT    = 2,
	TL_ACT_FOCUS_PREV    = 3,
	TL_ACT_HOME_UNLOCK   = 4, /* Vol+ + Vol- chord */
	TL_ACT_ACTIVATE      = 5, /* Double-tap Power or Vol+ long */
	TL_ACT_EMERG_REBOOT  = 6, /* Power + Vol- held >= 5000ms -> safe reboot to Android */
};

enum {
	/* Matches include/board/input.h:18-28 & drivers/board/buttons.c:214-271 EXACTLY */
	TL_DARWIN_TOUCH_DOWN     = 1u,
	TL_DARWIN_TOUCH_MOVE     = 2u,
	TL_DARWIN_TOUCH_UP       = 3u,
	TL_DARWIN_BTN_DOWN       = 4u,
	TL_DARWIN_BTN_UP         = 5u,
	TL_DARWIN_REC_LOCK       = 1u,
	TL_DARWIN_REC_VOL_UP     = 2u,
	TL_DARWIN_REC_VOL_DOWN   = 3u,
	TL_DARWIN_REC_HOME       = 4u,
};

struct touchless_btn_state {
	uint32_t stable_mask;
	uint32_t pending_mask;
	uint32_t pending_since_ms;
	uint32_t chord_start_ms;
	bool     emerg_fired;
	bool     chord_home_fired;
};

enum hid_cmd_kind {
	HID_CMD_INVALID = 0,
	HID_CMD_UNLOCK  = 1,
	HID_CMD_HOME    = 2,
	HID_CMD_TAP     = 3,
	HID_CMD_SWIPE   = 4,
	HID_CMD_KEY     = 5,
};

struct hid_remote_cmd {
	enum hid_cmd_kind kind;
	uint32_t x1, y1, x2, y2;
	uint32_t key_mask;
};

void touchless_btn_init(struct touchless_btn_state *st);
/* Feed raw button bitmask at monotonic timestamp now_ms -> returns triggered touchless_action */
enum touchless_action touchless_btn_update(struct touchless_btn_state *st, uint32_t raw_mask, uint32_t now_ms);
/* Event-stream adapter matching drivers/board/buttons.c:271 (darwin_touch_post DARWIN_BUTTON_DOWN/UP) */
enum touchless_action touchless_on_darwin_button_event(struct touchless_btn_state *st, uint32_t ev_type,
                                                       uint32_t record, uint32_t now_ms);
/* Periodic tick (e.g., 16ms POLL_MS) to advance 5000ms Power+VolDown emergency hold timer without new edges */
enum touchless_action touchless_btn_tick(struct touchless_btn_state *st, uint32_t now_ms);
/* Parse remote SSH/USB HID text command into validated hid_remote_cmd (returns 0 on success, <0 on invalid) */
int touchless_parse_hid_cmd(const char *line, struct hid_remote_cmd *out);

#endif
