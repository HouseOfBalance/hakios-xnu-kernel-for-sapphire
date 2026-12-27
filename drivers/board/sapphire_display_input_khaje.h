/*
 * Qualcomm SM6225 (Khaje) Display 120Hz OLED (n7_38_0c_0a_fhdp_video), DCS Backlight (1..2047),
 * ALS Auto-Brightness, FocalTech FT3519T 62-byte subpixel Touch (17279x38399) + DT2W,
 * PM6125 PON/GPIO Buttons, PM7250B Haptic LDO (+0x40/+0x41 u16 LE mV), and IMU orientation.
 *
 * Cross-verified against:
 *   - real sapphire android.dtb (/soc/qcom,gdsc@5f03000 reg=<0x05f01004 4>)
 *   - P12 drivers/board/sapphire_fts.h:63-100
 *   - kernel_xiaomi_sapphire-modules@1f526a6 (focaltech/gesture.c:298-309, qpnp-vibrator-ldo.c:24-34,91-95)
 */
#ifndef SAPPHIRE_DISPLAY_INPUT_KHAJE_H
#define SAPPHIRE_DISPLAY_INPUT_KHAJE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	KHAJE_MDSS_MDP_BASE   = 0x05e00000u,
	KHAJE_MDP_INTF0_BASE  = 0x05e6b800u, /* mdp_intf_base of DSI0 */
	KHAJE_DSI0_CTRL_BASE  = 0x05e94000u,
	KHAJE_DISPCC_BASE     = 0x05f00000u,
	KHAJE_SDE_GDSC        = 0x05f01004u, /* reg=<0x05f01004 4> of /soc/qcom,gdsc@5f03000 (mdss_core_gdsc) */
	KHAJE_CONT_SPLASH_PA  = 0x5c000000u,
	KHAJE_MDSS_IRQ_SPI    = 186u,

	SAPPHIRE_PANEL_W      = 1080u,
	SAPPHIRE_PANEL_H      = 2400u,
	SAPPHIRE_BL_MIN       = 1u,
	SAPPHIRE_BL_MAX       = 2047u,
	SAPPHIRE_DCS_SET_BL   = 0x51u,

	/* Touch FT3519T on QUP0 SE2 (P12 sapphire_fts.h) */
	KHAJE_TOUCH_I2C_BASE  = 0x04a88000u,
	KHAJE_TOUCH_I2C_SPI   = 329u,
	SAPPHIRE_TOUCH_ADDR   = 0x38u,
	SAPPHIRE_TOUCH_IRQ    = 80u,
	SAPPHIRE_TOUCH_RST    = 86u,
	SAPPHIRE_TOUCH_AVDD   = 36u,
	SAPPHIRE_TOUCH_XMAX   = 17279u,
	SAPPHIRE_TOUCH_YMAX   = 38399u,
	SAPPHIRE_TOUCH_SLOTS  = 10u,
	SAPPHIRE_TOUCH_FRAME  = 62u,
	FT_REG_REPORT_START   = 0x01u,
	FT_REG_CHIP_ID_HI     = 0xa3u, /* 0x54 */
	FT_REG_CHIP_ID_LO     = 0x9fu, /* 0x52 */
	FT_REG_GESTURE_EN     = 0xd0u, /* bit 0 enable */
	FT_REG_GESTURE_OUTPUT = 0xd3u,
	FT_GESTURE_DOUBLE_TAP = 0x24u,

	/* Buttons (PM6125 PON pre-gen3 RT_STS +0x810 bits 0/1, GPIO5 active-low) */
	SAPPHIRE_PON_RT_STS_OFF   = 0x0810u,
	SAPPHIRE_BTN_POWER_CODE   = 116u,
	SAPPHIRE_BTN_VOLDOWN_CODE = 114u,
	SAPPHIRE_BTN_VOLUP_CODE   = 115u,
	SAPPHIRE_BTN_VOLUP_GPIO   = 5u,

	/* Haptic PM7250B vibrator LDO PPID 0x353 (qpnp-vibrator-ldo.c:24-34,91-95) */
	SAPPHIRE_HAPTIC_PPID       = 0x0353u,
	SAPPHIRE_HAPTIC_STATUS1    = 0x08u, /* bit 7 = VREG_READY */
	SAPPHIRE_HAPTIC_VSET_LB    = 0x40u, /* uint16 LE millivolts rounded up to 8 mV */
	SAPPHIRE_HAPTIC_VSET_UB    = 0x41u,
	SAPPHIRE_HAPTIC_EN_CTL     = 0x46u, /* bit 7 = ENABLE */
	SAPPHIRE_HAPTIC_MIN_MV     = 1504u,
	SAPPHIRE_HAPTIC_MAX_MV     = 3000u,
};

enum sapphire_refresh_hz {
	SAPPHIRE_HZ_60  = 60,
	SAPPHIRE_HZ_90  = 90,
	SAPPHIRE_HZ_120 = 120,
};

enum sapphire_orientation {
	SAPPHIRE_ORIENT_PORTRAIT      = 1,
	SAPPHIRE_ORIENT_PORTRAIT_DOWN = 2,
	SAPPHIRE_ORIENT_LANDSCAPE_L   = 3,
	SAPPHIRE_ORIENT_LANDSCAPE_R   = 4,
};

struct sapphire_touch_point {
	bool     valid;
	uint8_t  id;
	uint8_t  event; /* 0=down, 1=up, 2=contact */
	uint32_t x;     /* N7 0..17279 subpixel grid */
	uint32_t y;     /* N7 0..38399 subpixel grid */
};

struct sapphire_button_event {
	uint16_t code;
	bool     pressed;
};

struct sapphire_haptic_regs {
	uint8_t vset_lb; /* +0x40 */
	uint8_t vset_ub; /* +0x41 */
	uint8_t en_ctl;  /* +0x46 */
};

/* Map Darwin brightness [0..1000] -> MIPI DCS 0x51 big-endian [51 07 FF for 2047] */
uint16_t sapphire_backlight_from_permille(uint32_t permille, uint8_t dcs_out[3]);
/* Auto-brightness ALS curve: ambient lux -> Darwin brightness permille */
uint32_t sapphire_als_lux_to_permille(uint32_t lux);
/* Validate supported OLED refresh rate (60 / 90 / 120 Hz) -> vblank microseconds */
int sapphire_panel_set_refresh(uint32_t hz, uint32_t *vblank_us_out);
/* Decode full 62-byte FT3519T report (reg 1) atomically; requires size == 62, leaves out untouched on error */
int sapphire_ft3519t_decode_report(const uint8_t *buf, size_t size,
                                   struct sapphire_touch_point out[SAPPHIRE_TOUCH_SLOTS]);
/* Convert N7 raw touch coordinate (0..17279, 0..38399) to /dev/darwin-touch 0..65535 axis (P12 sapphire_touch.h) */
int sapphire_touch_to_darwin_axes(uint8_t finger, uint32_t raw_x, uint32_t raw_y,
                                  uint32_t *x_out, uint32_t *y_out);
/* Check FT3519T DT2W gesture output frame (reg 0xD3) when 0xD0 bit 0 enabled */
bool sapphire_ft3519t_is_dt2w(const uint8_t d3_frame[4], bool reg_d0_bit0);
/* Decode PM6125 PON RT_STS (+0x810 bits 0/1) + PM6125 GPIO5 (active-low) */
int sapphire_buttons_decode(uint8_t pon_rt_sts, bool gpio5_level, struct sapphire_button_event out[3]);
/* Encode PM7250B vibrator LDO registers (+0x40/+0x41 u16 LE mV rounded up to 8mV, +0x46 bit7) */
int sapphire_haptic_encode_regs(uint32_t mv, bool enable, struct sapphire_haptic_regs *out);
/* Check PM7250B vibrator LDO STATUS1 (+0x08 bit 7 VREG_READY) */
bool sapphire_haptic_is_ready(uint8_t status1_reg);
/* Compute iOS UIDeviceOrientation from accelerometer milli-g with hysteresis */
enum sapphire_orientation sapphire_imu_orientation(int32_t ax_mg, int32_t ay_mg, int32_t az_mg, enum sapphire_orientation prev);

#endif
