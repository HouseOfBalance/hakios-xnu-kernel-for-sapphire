/*
 * Qualcomm SM6225 (Khaje) Display DCS/ALS, FT3519T 62-byte subpixel Touch + DT2W,
 * PM6125 Buttons, PM7250B Haptic LDO (+0x40/+0x41 u16 LE mV), and IMU orientation.
 */
#include "sapphire_display_input_khaje.h"

uint16_t sapphire_backlight_from_permille(uint32_t permille, uint8_t dcs_out[3]) {
	if (permille > 1000u) permille = 1000u;
	uint16_t level = 0u;
	if (permille > 0u) {
		uint64_t lin = permille;
		uint64_t quad = (lin * lin) / 1000u;
		uint64_t blended = (lin + 2u * quad) / 3u;
		uint64_t scaled = (blended * (SAPPHIRE_BL_MAX - SAPPHIRE_BL_MIN) + 500u) / 1000u + SAPPHIRE_BL_MIN;
		if (scaled < SAPPHIRE_BL_MIN) scaled = SAPPHIRE_BL_MIN;
		if (scaled > SAPPHIRE_BL_MAX) scaled = SAPPHIRE_BL_MAX;
		level = (uint16_t)scaled;
	}
	if (dcs_out) {
		dcs_out[0] = SAPPHIRE_DCS_SET_BL;
		dcs_out[1] = (uint8_t)((level >> 8) & 0x07u);
		dcs_out[2] = (uint8_t)(level & 0xffu);
	}
	return level;
}

uint32_t sapphire_als_lux_to_permille(uint32_t lux) {
	static const struct { uint32_t lux; uint32_t pm; } curve[] = {
		{     0u,   45u },
		{     5u,   90u },
		{    30u,  180u },
		{   150u,  340u },
		{   500u,  540u },
		{  2000u,  760u },
		{ 10000u,  940u },
		{ 30000u, 1000u },
	};
	const size_t n = sizeof(curve) / sizeof(curve[0]);
	if (lux >= curve[n - 1].lux) return curve[n - 1].pm;
	for (size_t i = 0; i + 1 < n; i++) {
		if (lux <= curve[i + 1].lux) {
			uint32_t dx = curve[i + 1].lux - curve[i].lux;
			uint32_t dy = curve[i + 1].pm - curve[i].pm;
			return curve[i].pm + ((lux - curve[i].lux) * dy) / dx;
		}
	}
	return 1000u;
}

int sapphire_panel_set_refresh(uint32_t hz, uint32_t *vblank_us_out) {
	if (hz != SAPPHIRE_HZ_60 && hz != SAPPHIRE_HZ_90 && hz != SAPPHIRE_HZ_120) return -1;
	if (vblank_us_out) *vblank_us_out = 1000000u / hz;
	return 0;
}

/* Exact N7 FT3519T 62-byte report decoder matching P12 sapphire_fts.h:63-100; commits out atomically */
int sapphire_ft3519t_decode_report(const uint8_t *buf, size_t size,
                                   struct sapphire_touch_point out[SAPPHIRE_TOUCH_SLOTS]) {
	if (!buf || !out || size != SAPPHIRE_TOUCH_FRAME) return -1;
	struct sapphire_touch_point tmp[SAPPHIRE_TOUCH_SLOTS];
	for (uint32_t i = 0; i < SAPPHIRE_TOUCH_SLOTS; i++) {
		tmp[i].valid = false;
		tmp[i].id = (uint8_t)i;
		tmp[i].event = 1u;
		tmp[i].x = 0u;
		tmp[i].y = 0u;
	}
	uint32_t mode = (uint32_t)(buf[1] >> 4);
	uint32_t n = (uint32_t)(buf[1] & 0x0fu);
	if ((mode != 0u && mode != 2u) || n > SAPPHIRE_TOUCH_SLOTS || (mode == 2u && n == 0u)) return -2;

	uint32_t seen = 0u;
	uint32_t live = 0u;
	uint32_t limit = mode ? n : SAPPHIRE_TOUCH_SLOTS;
	for (uint32_t i = 0; i < limit; i++) {
		const uint8_t *v = buf + 2u + i * 6u;
		uint32_t id = (uint32_t)(v[2] >> 4);
		uint32_t flag = (uint32_t)(v[0] >> 6);
		if (!mode && id == 15u) break;
		if (id >= SAPPHIRE_TOUCH_SLOTS || flag == 3u || (seen & (1u << id))) return -3;
		seen |= (1u << id);
		if (flag == 1u) continue; /* release */
		uint32_t x = (((uint32_t)(v[0] & 0x0fu)) << 8) | v[1];
		uint32_t y = (((uint32_t)(v[2] & 0x0fu)) << 8) | v[3];
		if (mode == 0u) {
			/* N7 extended axes: 15-bit X (0..17279) and 16-bit Y (0..38399) */
			x = (x << 3) | ((uint32_t)(v[4] & 0xc0u) >> 5) | ((uint32_t)(v[0] >> 5) & 1u);
			y = (y << 4) | ((uint32_t)(v[4] & 0x30u) >> 2) | ((uint32_t)(v[0] & 0x10u) >> 3) | (uint32_t)(v[5] >> 7);
		} else {
			if (x >= SAPPHIRE_PANEL_W || y >= SAPPHIRE_PANEL_H) return -4;
			x = (x * SAPPHIRE_TOUCH_XMAX + 539u) / 1079u;
			y = (y * SAPPHIRE_TOUCH_YMAX + 1199u) / 2399u;
		}
		if (x > SAPPHIRE_TOUCH_XMAX || y > SAPPHIRE_TOUCH_YMAX) return -5;
		tmp[id].valid = true;
		tmp[id].id = (uint8_t)id;
		tmp[id].event = (uint8_t)flag;
		tmp[id].x = x;
		tmp[id].y = y;
		live++;
	}
	if (mode == 0u && (live != n || seen == 0u)) return -6;
	for (uint32_t i = 0; i < SAPPHIRE_TOUCH_SLOTS; i++) out[i] = tmp[i];
	return (int)live;
}

/* Matches P12 drivers/board/sapphire_touch.h:5-11 */
int sapphire_touch_to_darwin_axes(uint8_t finger, uint32_t raw_x, uint32_t raw_y,
                                  uint32_t *x_out, uint32_t *y_out) {
	if (finger >= SAPPHIRE_TOUCH_SLOTS || raw_x > SAPPHIRE_TOUCH_XMAX || raw_y > SAPPHIRE_TOUCH_YMAX || !x_out || !y_out) {
		return -1;
	}
	*x_out = (raw_x * 65535u + 8639u) / SAPPHIRE_TOUCH_XMAX;
	*y_out = (raw_y * 65535u + 19199u) / SAPPHIRE_TOUCH_YMAX;
	return 0;
}

bool sapphire_ft3519t_is_dt2w(const uint8_t d3_frame[4], bool reg_d0_bit0) {
	if (!d3_frame || !reg_d0_bit0) return false;
	/* focaltech/gesture.c:298-309: byte 0 is gesture ID (0x24 = double tap) */
	return d3_frame[0] == FT_GESTURE_DOUBLE_TAP;
}

int sapphire_buttons_decode(uint8_t pon_rt_sts, bool gpio5_level, struct sapphire_button_event out[3]) {
	if (!out) return -1;
	out[0].code = SAPPHIRE_BTN_POWER_CODE;
	out[0].pressed = (pon_rt_sts & 0x01u) != 0u;
	out[1].code = SAPPHIRE_BTN_VOLDOWN_CODE;
	out[1].pressed = (pon_rt_sts & 0x02u) != 0u;
	out[2].code = SAPPHIRE_BTN_VOLUP_CODE;
	out[2].pressed = !gpio5_level;
	return 3;
}

/* qpnp-vibrator-ldo.c:24-34,91-95: +0x40/+0x41 = uint16 LE mV rounded up to 8 mV; +0x46 bit 7 = EN */
int sapphire_haptic_encode_regs(uint32_t mv, bool enable, struct sapphire_haptic_regs *out) {
	if (!out) return -1;
	if (!enable) {
		out->vset_lb = 0u;
		out->vset_ub = 0u;
		out->en_ctl = 0u;
		return 0;
	}
	if (mv < SAPPHIRE_HAPTIC_MIN_MV || mv > SAPPHIRE_HAPTIC_MAX_MV) return -2;
	uint32_t rounded = (mv + 7u) & ~7u;
	if (rounded > SAPPHIRE_HAPTIC_MAX_MV) rounded = SAPPHIRE_HAPTIC_MAX_MV;
	out->vset_lb = (uint8_t)(rounded & 0xffu);
	out->vset_ub = (uint8_t)((rounded >> 8) & 0xffu);
	out->en_ctl = 0x80u;
	return 0;
}

bool sapphire_haptic_is_ready(uint8_t status1_reg) {
	return (status1_reg & 0x80u) != 0u;
}

enum sapphire_orientation sapphire_imu_orientation(int32_t ax_mg, int32_t ay_mg, int32_t az_mg, enum sapphire_orientation prev) {
	int32_t abs_z = az_mg < 0 ? -az_mg : az_mg;
	if (abs_z > 820) return prev;
	int32_t abs_x = ax_mg < 0 ? -ax_mg : ax_mg;
	int32_t abs_y = ay_mg < 0 ? -ay_mg : ay_mg;
	if (abs_y > abs_x + 150) {
		return (ay_mg >= 0) ? SAPPHIRE_ORIENT_PORTRAIT : SAPPHIRE_ORIENT_PORTRAIT_DOWN;
	}
	if (abs_x > abs_y + 150) {
		return (ax_mg >= 0) ? SAPPHIRE_ORIENT_LANDSCAPE_L : SAPPHIRE_ORIENT_LANDSCAPE_R;
	}
	return prev;
}
