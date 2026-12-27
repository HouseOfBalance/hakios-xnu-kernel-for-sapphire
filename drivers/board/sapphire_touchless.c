#include "sapphire_touchless.h"

void touchless_btn_init(struct touchless_btn_state *st) {
	if (!st) return;
	st->stable_mask = 0u;
	st->pending_mask = 0u;
	st->pending_since_ms = 0u;
	st->chord_start_ms = 0u;
	st->emerg_fired = false;
	st->chord_home_fired = false;
}

enum touchless_action touchless_btn_update(struct touchless_btn_state *st, uint32_t raw_mask, uint32_t now_ms) {
	if (!st) return TL_ACT_NONE;
	raw_mask &= (SAPPHIRE_BTN_POWER | SAPPHIRE_BTN_VOL_UP | SAPPHIRE_BTN_VOL_DOWN);

	/* 30ms software debounce */
	if (raw_mask != st->pending_mask) {
		st->pending_mask = raw_mask;
		st->pending_since_ms = now_ms;
		return TL_ACT_NONE;
	}
	if ((now_ms - st->pending_since_ms) < SAPPHIRE_BTN_DEBOUNCE_MS) {
		return TL_ACT_NONE;
	}

	uint32_t prev = st->stable_mask;
	uint32_t cur = raw_mask;
	uint32_t rising = cur & ~prev;
	st->stable_mask = cur;

	/* Safety chord: Power + VolDown held >= 5000ms -> emergency safe reboot */
	const uint32_t emerg_bits = SAPPHIRE_BTN_POWER | SAPPHIRE_BTN_VOL_DOWN;
	if ((cur & emerg_bits) == emerg_bits) {
		if ((prev & emerg_bits) != emerg_bits) {
			st->chord_start_ms = now_ms;
			st->emerg_fired = false;
		} else if (!st->emerg_fired && (now_ms - st->chord_start_ms) >= SAPPHIRE_EMERG_HOLD_MS) {
			st->emerg_fired = true;
			return TL_ACT_EMERG_REBOOT;
		}
		return TL_ACT_NONE;
	}
	st->emerg_fired = false;

	/* Touchless Home/Unlock chord: VolUp + VolDown */
	const uint32_t home_bits = SAPPHIRE_BTN_VOL_UP | SAPPHIRE_BTN_VOL_DOWN;
	if ((cur & home_bits) == home_bits) {
		if (!st->chord_home_fired) {
			st->chord_home_fired = true;
			return TL_ACT_HOME_UNLOCK;
		}
		return TL_ACT_NONE;
	}
	st->chord_home_fired = false;

	/* Single button rising edges */
	if (rising == SAPPHIRE_BTN_VOL_UP)   return TL_ACT_FOCUS_PREV;
	if (rising == SAPPHIRE_BTN_VOL_DOWN) return TL_ACT_FOCUS_NEXT;
	if (rising == SAPPHIRE_BTN_POWER)    return TL_ACT_WAKE_SLEEP;
	return TL_ACT_NONE;
}

enum touchless_action touchless_on_darwin_button_event(struct touchless_btn_state *st, uint32_t ev_type,
                                                       uint32_t record, uint32_t now_ms) {
	if (!st) return TL_ACT_NONE;
	uint32_t bit = 0u;
	if (record == TL_DARWIN_REC_LOCK)          bit = SAPPHIRE_BTN_POWER;
	else if (record == TL_DARWIN_REC_VOL_UP)   bit = SAPPHIRE_BTN_VOL_UP;
	else if (record == TL_DARWIN_REC_VOL_DOWN) bit = SAPPHIRE_BTN_VOL_DOWN;
	else return TL_ACT_NONE;

	/* buttons.c:249 already debounced 2 consecutive 16ms polls before darwin_touch_post(),
	 * so apply event edge directly to pending_mask with elapsed >= DEBOUNCE_MS. */
	uint32_t next = st->stable_mask;
	if (ev_type == TL_DARWIN_BTN_DOWN)    next |= bit;
	else if (ev_type == TL_DARWIN_BTN_UP) next &= ~bit;
	else return TL_ACT_NONE;

	st->pending_mask = next;
	st->pending_since_ms = (now_ms >= SAPPHIRE_BTN_DEBOUNCE_MS) ? (now_ms - SAPPHIRE_BTN_DEBOUNCE_MS) : 0u;
	return touchless_btn_update(st, next, now_ms);
}

enum touchless_action touchless_btn_tick(struct touchless_btn_state *st, uint32_t now_ms) {
	if (!st) return TL_ACT_NONE;
	return touchless_btn_update(st, st->pending_mask, now_ms);
}

static bool streq_n(const char *s, const char *lit, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (s[i] != lit[i]) return false;
	}
	return lit[n] == '\0';
}

static bool parse_u32(const char **pp, uint32_t *val_out) {
	const char *p = *pp;
	while (*p == ' ' || *p == '\t') p++;
	if (*p < '0' || *p > '9') return false;
	uint64_t v = 0;
	while (*p >= '0' && *p <= '9') {
		v = v * 10ull + (uint64_t)(*p - '0');
		if (v > SAPPHIRE_HID_MAX_COORD) return false;
		p++;
	}
	if (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') return false;
	*val_out = (uint32_t)v;
	*pp = p;
	return true;
}

static bool trailing_clean(const char *p) {
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return *p == '\0';
}

int touchless_parse_hid_cmd(const char *line, struct hid_remote_cmd *out) {
	if (!line || !out) return -1;
	out->kind = HID_CMD_INVALID;
	out->x1 = out->y1 = out->x2 = out->y2 = out->key_mask = 0u;

	const char *p = line;
	while (*p == ' ' || *p == '\t') p++;
	const char *tok = p;
	while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	size_t tlen = (size_t)(p - tok);
	if (tlen == 0u) return -1;

	if (streq_n(tok, "unlock", tlen) && trailing_clean(p)) {
		out->kind = HID_CMD_UNLOCK;
		out->x1 = 32768u; out->y1 = 62000u; out->x2 = 32768u; out->y2 = 18000u;
		return 0;
	}
	if (streq_n(tok, "home", tlen) && trailing_clean(p)) {
		out->kind = HID_CMD_HOME;
		out->x1 = 32768u; out->y1 = 64000u; out->x2 = 32768u; out->y2 = 16000u;
		return 0;
	}
	if (streq_n(tok, "tap", tlen)) {
		if (!parse_u32(&p, &out->x1) || !parse_u32(&p, &out->y1) || !trailing_clean(p)) return -2;
		out->kind = HID_CMD_TAP;
		return 0;
	}
	if (streq_n(tok, "swipe", tlen)) {
		if (!parse_u32(&p, &out->x1) || !parse_u32(&p, &out->y1) ||
		    !parse_u32(&p, &out->x2) || !parse_u32(&p, &out->y2) || !trailing_clean(p)) return -3;
		out->kind = HID_CMD_SWIPE;
		return 0;
	}
	if (streq_n(tok, "key", tlen)) {
		while (*p == ' ' || *p == '\t') p++;
		const char *k = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
		size_t klen = (size_t)(p - k);
		if (!trailing_clean(p)) return -4;
		if (streq_n(k, "POWER", klen))        out->key_mask = SAPPHIRE_BTN_POWER;
		else if (streq_n(k, "VOLUP", klen))   out->key_mask = SAPPHIRE_BTN_VOL_UP;
		else if (streq_n(k, "VOLDOWN", klen)) out->key_mask = SAPPHIRE_BTN_VOL_DOWN;
		else return -4;
		out->kind = HID_CMD_KEY;
		return 0;
	}
	return -5;
}
