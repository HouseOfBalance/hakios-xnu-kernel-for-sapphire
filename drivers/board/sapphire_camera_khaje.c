/*
 * Qualcomm SM6225 (Khaje) Camera + safety-guarded dual-GPIO Torch/Flash driver.
 * Enforces:
 *   - stage-tracked reverse-order rollback (never writes unclocked PHY/TFE on early fail)
 *   - verified + timing-complete module blob bound to sensor_id (RWFRAME1 P12 camera_isp.c)
 *   - flash auto-cutoff <= 1280 ms with ENF lowered strictly BEFORE ENM (cam_flash_core.c:441-448)
 */
#include "sapphire_camera_khaje.h"

#define GDSC_SW_COLLAPSE_BIT  (1u << 0)
#define GDSC_PWR_ON_BIT       (1u << 31)
#define TORCH_TEMP_CUT_DC     480
#define TORCH_TEMP_RESUME_DC  460

static const struct sapphire_sensor_desc k_sensors[SAPPHIRE_CAM_COUNT] = {
	[SAPPHIRE_CAM_WIDE] = {
		.id = SAPPHIRE_CAM_WIDE, .name = "wide", .chip = "S5KHM6",
		.is_front = false, .roll_angle = 270, .android_orient = 90,
		.bayer = SAPPHIRE_BAYER_GRBG, .width = 4000, .height = 3000,
		.cci_master = 0, .csiphy_sd_index = 0,
		.mclk_gpio = 20, .mclk_gcc_clk = 24, .reset_gpio = 18,
		.cci_sda_gpio = 22, .cci_scl_gpio = 23,
		.tlmm_pwr_gpio_a = 26, .tlmm_pwr_gpio_b = 85,
		.pm6125_pwr_gpio = -1, .pm7250b_pwr_gpio = -1,
	},
	[SAPPHIRE_CAM_FRONT] = {
		.id = SAPPHIRE_CAM_FRONT, .name = "front", .chip = "OV16A1Q",
		.is_front = true, .roll_angle = 270, .android_orient = 270,
		.bayer = SAPPHIRE_BAYER_BGGR, .width = 2304, .height = 1728,
		.cci_master = 1, .csiphy_sd_index = 2,
		.mclk_gpio = 21, .mclk_gcc_clk = 26, .reset_gpio = 24,
		.cci_sda_gpio = 29, .cci_scl_gpio = 30,
		.tlmm_pwr_gpio_a = -1, .tlmm_pwr_gpio_b = -1,
		.pm6125_pwr_gpio = 2, .pm7250b_pwr_gpio = 3,
	},
	[SAPPHIRE_CAM_ULTRAWIDE] = {
		.id = SAPPHIRE_CAM_ULTRAWIDE, .name = "ultra-wide", .chip = "S5K4H7",
		.is_front = false, .roll_angle = 90, .android_orient = 90,
		.bayer = SAPPHIRE_BAYER_GRBG, .width = 3264, .height = 2448,
		.cci_master = 1, .csiphy_sd_index = 1,
		.mclk_gpio = 27, .mclk_gcc_clk = 28, .reset_gpio = 19,
		.cci_sda_gpio = 29, .cci_scl_gpio = 30,
		.tlmm_pwr_gpio_a = -1, .tlmm_pwr_gpio_b = -1,
		.pm6125_pwr_gpio = 2, .pm7250b_pwr_gpio = 3,
	},
	[SAPPHIRE_CAM_MACRO] = {
		.id = SAPPHIRE_CAM_MACRO, .name = "macro", .chip = "SC202PCS",
		.is_front = false, .roll_angle = 90, .android_orient = 90,
		.bayer = SAPPHIRE_BAYER_BGGR, .width = 1600, .height = 1200,
		.cci_master = 0, .csiphy_sd_index = 1,
		.mclk_gpio = 28, .mclk_gcc_clk = 30, .reset_gpio = 68,
		.cci_sda_gpio = 22, .cci_scl_gpio = 23,
		.tlmm_pwr_gpio_a = 34, .tlmm_pwr_gpio_b = -1,
		.pm6125_pwr_gpio = 2, .pm7250b_pwr_gpio = -1,
	},
};

static uint32_t csiphy_base_for(uint8_t idx) {
	if (idx == 0) return KHAJE_CSIPHY0_BASE;
	if (idx == 1) return KHAJE_CSIPHY1_BASE;
	return KHAJE_CSIPHY2_BASE;
}

static uint32_t tfe_base_for(uint8_t idx) {
	if (idx == 0) return KHAJE_TFE0_BASE;
	if (idx == 1) return KHAJE_TFE1_BASE;
	return KHAJE_TFE2_BASE;
}

static void sensor_rails_set(struct sapphire_camera_state *st, const struct sapphire_sensor_desc *d, bool on) {
	if (d->tlmm_pwr_gpio_a >= 0) st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, (uint8_t)d->tlmm_pwr_gpio_a, on);
	if (d->tlmm_pwr_gpio_b >= 0) st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, (uint8_t)d->tlmm_pwr_gpio_b, on);
	if (d->pm6125_pwr_gpio >= 0) st->ops->gpio_set(st->ctx, KHAJE_GPIO_PM6125, (uint8_t)d->pm6125_pwr_gpio, on);
	if (d->pm7250b_pwr_gpio >= 0) st->ops->gpio_set(st->ctx, KHAJE_GPIO_PM7250B, (uint8_t)d->pm7250b_pwr_gpio, on);
}

/* Always drop ENF strictly BEFORE ENM (cam_flash_core.c:441-448) */
static void force_torch_off(struct sapphire_camera_state *st) {
	st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, SAPPHIRE_TORCH_ENF_TLMM, false);
	st->ops->gpio_set(st->ctx, KHAJE_GPIO_PM6125, SAPPHIRE_TORCH_ENM_PM6125, false);
	st->torch_mode = SAPPHIRE_TORCH_OFF;
	st->flash_start_ms = 0;
}

/* Reverse-order rollback: touches ONLY blocks that were actually brought up */
static void rollback_sensor(struct sapphire_camera_state *st, const struct sapphire_sensor_desc *d, uint8_t tfe_idx) {
	if (st->tfe_armed) {
		uint32_t tfe = tfe_base_for(tfe_idx);
		st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_MASK0_OFF, 0u);
		st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_MASK1_OFF, 0u);
		st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_MASK2_OFF, 0u);
		st->tfe_armed = false;
	}
	if (st->phy_armed) {
		uint32_t phy = csiphy_base_for(d->csiphy_sd_index);
		st->ops->mmio_write(st->ctx, phy + KHAJE_CSIPHY_LANE_EN_OFF, 0u);
		st->phy_armed = false;
	}
	if (st->reset_high) {
		st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, d->reset_gpio, false);
		st->ops->delay_us(st->ctx, 1000);
		st->reset_high = false;
	}
	if (st->rails_on) {
		sensor_rails_set(st, d, false);
		st->rails_on = false;
	}
	if (st->vio_on) {
		st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, SAPPHIRE_CAM_VIO_TLMM_GPIO, false);
		st->vio_on = false;
	}
	if (st->we_enabled_gdsc) {
		uint32_t v = st->ops->mmio_read(st->ctx, KHAJE_CAMSS_GDSC);
		st->ops->mmio_write(st->ctx, KHAJE_CAMSS_GDSC, v | GDSC_SW_COLLAPSE_BIT);
		st->we_enabled_gdsc = false;
	}
	st->gdsc_on = false;
	st->active_sensor = -1;
	st->bound_blob.verified = false;
}

static bool valid_module_blob(uint8_t sensor_id, const struct sapphire_sensor_module_blob *b) {
	if (!b || !b->verified || b->sensor_id != sensor_id) return false;
	if (b->i2c_addr_7bit == 0u || b->i2c_addr_7bit > 0x7fu || b->csiphy_lane_mask == 0u) return false;
	if (b->line_ns == 0u || b->frame_lines_min == 0u || b->frame_lines_max < b->frame_lines_min ||
	    b->margin == 0u || b->frame_lines_min <= b->margin || b->gain_unity == 0u || b->gain_max < b->gain_unity)
		return false;
	return true;
}

const struct sapphire_sensor_desc *sapphire_camera_get_desc(uint8_t sensor_id) {
	if (sensor_id >= SAPPHIRE_CAM_COUNT) return NULL;
	return &k_sensors[sensor_id];
}

int sapphire_camera_init(struct sapphire_camera_state *st, const struct khaje_cam_ops *ops, void *ctx) {
	if (!st || !ops || !ops->mmio_read || !ops->mmio_write || !ops->gpio_set || !ops->cci_read16 || !ops->delay_us || !ops->now_ms)
		return -1;
	for (size_t i = 0; i < sizeof(*st); i++) ((uint8_t *)st)[i] = 0;
	st->ops = ops;
	st->ctx = ctx;
	st->active_sensor = -1;
	st->flash_hw_allowed = false; /* disabled on real HW unless independent cutoff watchdog armed */
	force_torch_off(st);
	return 0;
}

int sapphire_camera_power_off(struct sapphire_camera_state *st) {
	if (!st || !st->ops) return -1;
	force_torch_off(st); /* always lower flash/torch on camera teardown */
	if (st->active_sensor >= 0 && st->active_sensor < SAPPHIRE_CAM_COUNT) {
		rollback_sensor(st, &k_sensors[st->active_sensor], st->active_tfe_idx);
	}
	return 0;
}

int sapphire_camera_power_on(struct sapphire_camera_state *st, uint8_t sensor_id, uint8_t tfe_idx,
                             const struct sapphire_sensor_module_blob *blob, uint16_t *chip_id_out) {
	if (!st || !st->ops || sensor_id >= SAPPHIRE_CAM_COUNT || tfe_idx >= 3u) return -1;
	if (!valid_module_blob(sensor_id, blob)) return -6;
	if (st->active_sensor >= 0) sapphire_camera_power_off(st);

	const struct sapphire_sensor_desc *d = &k_sensors[sensor_id];

	/* 1. Hold reset low, acquire CAMSS GDSC (0x01458004) preserving pre-existing ON state */
	st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, d->reset_gpio, false);
	uint32_t gdsc = st->ops->mmio_read(st->ctx, KHAJE_CAMSS_GDSC);
	if ((gdsc & GDSC_PWR_ON_BIT) && !(gdsc & GDSC_SW_COLLAPSE_BIT)) {
		st->we_enabled_gdsc = false; /* already powered: never collapse on rollback or stop */
		st->gdsc_on = true;
	} else {
		st->ops->mmio_write(st->ctx, KHAJE_CAMSS_GDSC, gdsc & ~GDSC_SW_COLLAPSE_BIT);
		bool pwr_ok = false;
		for (int i = 0; i < 100; i++) {
			if (st->ops->mmio_read(st->ctx, KHAJE_CAMSS_GDSC) & GDSC_PWR_ON_BIT) { pwr_ok = true; break; }
			st->ops->delay_us(st->ctx, 50);
		}
		if (!pwr_ok) {
			st->ops->mmio_write(st->ctx, KHAJE_CAMSS_GDSC, gdsc);
			st->we_enabled_gdsc = false;
			st->gdsc_on = false;
			return -2;
		}
		st->we_enabled_gdsc = true;
		st->gdsc_on = true;
	}

	/* 2. Power cam_vio (TLMM 54) + board rails + release reset */
	st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, SAPPHIRE_CAM_VIO_TLMM_GPIO, true);
	st->vio_on = true;
	sensor_rails_set(st, d, true);
	st->rails_on = true;
	st->ops->delay_us(st->ctx, 2000);
	st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, d->reset_gpio, true);
	st->reset_high = true;
	st->ops->delay_us(st->ctx, 9000);

	/* 3. Clear stale CCI ACK (+0xc08/+0xc00), reset CCI0 (+0x4), poll STATUS_0 (+0xc0c), clear ACK */
	st->ops->mmio_write(st->ctx, KHAJE_CCI0_BASE + KHAJE_CCI_IRQ_CLEAR_0_OFF, KHAJE_CCI_IRQ_RST_DONE_BIT);
	st->ops->mmio_write(st->ctx, KHAJE_CCI0_BASE + KHAJE_CCI_IRQ_GLOBAL_CLEAR_OFF, 1u);
	uint32_t rst_val = (d->cci_master == 0u) ? KHAJE_CCI_RESET_M0_VAL : KHAJE_CCI_RESET_M1_VAL;
	st->ops->mmio_write(st->ctx, KHAJE_CCI0_BASE + KHAJE_CCI_RESET_CMD_OFF, rst_val);
	bool cci_ok = false;
	for (int i = 0; i < 100; i++) {
		if (st->ops->mmio_read(st->ctx, KHAJE_CCI0_BASE + KHAJE_CCI_IRQ_STATUS_0_OFF) & KHAJE_CCI_IRQ_RST_DONE_BIT) {
			cci_ok = true;
			break;
		}
		st->ops->delay_us(st->ctx, 50);
	}
	if (!cci_ok) { rollback_sensor(st, d, tfe_idx); return -7; }
	st->ops->mmio_write(st->ctx, KHAJE_CCI0_BASE + KHAJE_CCI_IRQ_CLEAR_0_OFF, KHAJE_CCI_IRQ_RST_DONE_BIT);
	st->ops->mmio_write(st->ctx, KHAJE_CCI0_BASE + KHAJE_CCI_IRQ_GLOBAL_CLEAR_OFF, 1u);

	/* 4. Verify sensor Chip ID (rollback never touches unclocked PHY/TFE if this fails!) */
	uint16_t got_id = 0;
	if (st->ops->cci_read16(st->ctx, d->cci_master, blob->i2c_addr_7bit, blob->chip_id_reg, &got_id) != 0) {
		rollback_sensor(st, d, tfe_idx);
		return -3;
	}
	if (chip_id_out) *chip_id_out = got_id;
	if (got_id != blob->chip_id_expected) {
		rollback_sensor(st, d, tfe_idx);
		return -4;
	}

	/* 5. Arm CSIPHY (using module's lane_mask, NOT hardcoded 0x1f) and TFE530 */
	uint32_t phy = csiphy_base_for(d->csiphy_sd_index);
	uint32_t tfe = tfe_base_for(tfe_idx);
	st->ops->mmio_write(st->ctx, phy + KHAJE_CSIPHY_RESET_OFF, 1u);
	st->ops->delay_us(st->ctx, 10);
	st->ops->mmio_write(st->ctx, phy + KHAJE_CSIPHY_RESET_OFF, 0u);
	st->ops->mmio_write(st->ctx, phy + KHAJE_CSIPHY_LANE_EN_OFF, blob->csiphy_lane_mask);
	st->phy_armed = true;

	st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_CLEAR0_OFF, 0xffffffffu);
	st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_CLEAR1_OFF, 0xffffffffu);
	st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_CLEAR2_OFF, 0xffffffffu);
	st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_CMD_OFF, 1u);
	st->ops->mmio_write(st->ctx, tfe + KHAJE_TFE_IRQ_MASK0_OFF, 0x00000003u);
	st->tfe_armed = true;

	st->active_sensor = (int)sensor_id;
	st->active_tfe_idx = tfe_idx;
	st->bound_blob = *blob;
	st->frame_lines = blob->frame_lines_min;
	st->exposure_lines = blob->frame_lines_min - blob->margin;
	st->gain = blob->gain_unity;
	return 0;
}

int sapphire_camera_fill_frame_hdr(struct sapphire_camera_state *st, struct darwin_camera_frame *hdr, uint64_t mach_time) {
	if (!st || !hdr || st->active_sensor < 0 || !st->bound_blob.verified) return -1;
	const struct sapphire_sensor_desc *d = &k_sensors[st->active_sensor];
	const struct sapphire_sensor_module_blob *b = &st->bound_blob;
	for (size_t i = 0; i < sizeof(*hdr); i++) ((uint8_t *)hdr)[i] = 0;
	for (size_t i = 0; i < 8; i++) hdr->magic[i] = DARWIN_CAMERA_MAGIC_BYTES[i];
	hdr->header_bytes = (uint32_t)sizeof(*hdr);
	hdr->width = d->width;
	hdr->height = d->height;
	hdr->stride = (uint32_t)((d->width * 5u) / 4u);
	hdr->format = 1u;
	hdr->bayer = d->bayer;
	hdr->black = b->black_level;
	hdr->sequence = ++st->frame_seq;
	hdr->time = mach_time;
	hdr->exposure_lines = st->exposure_lines;
	hdr->line_ns = b->line_ns;
	hdr->gain = st->gain;
	hdr->gain_unity = b->gain_unity;
	hdr->gain_max = b->gain_max;
	hdr->frame_lines = st->frame_lines;
	hdr->frame_lines_min = b->frame_lines_min;
	hdr->frame_lines_max = b->frame_lines_max;
	hdr->margin = b->margin;
	hdr->sensor = d->id;
	hdr->focus = DARWIN_CAMERA_NO_FOCUS;
	for (size_t i = 0; i < sizeof(hdr->chip) - 1 && d->chip[i]; i++) hdr->chip[i] = d->chip[i];
	hdr->darwin_back = SAPPHIRE_CAM_WIDE;
	hdr->darwin_front = SAPPHIRE_CAM_FRONT;
	return 0;
}

int sapphire_torch_set_mode(struct sapphire_camera_state *st, enum sapphire_torch_mode mode, int battery_temp_deci_c) {
	if (!st || !st->ops) return -1;
	if (battery_temp_deci_c >= TORCH_TEMP_CUT_DC) {
		st->torch_thermal_cut = true;
		force_torch_off(st);
		return -5;
	}
	if (st->torch_thermal_cut) {
		if (battery_temp_deci_c > TORCH_TEMP_RESUME_DC) return -5;
		st->torch_thermal_cut = false;
	}
	if (mode == SAPPHIRE_TORCH_OFF) {
		force_torch_off(st);
		return 0;
	}
	if (mode == SAPPHIRE_TORCH_FLASH) {
		if (!st->flash_hw_allowed) return -8; /* software gate: caller must arm real cutoff watchdog first */
		if (st->torch_mode == SAPPHIRE_TORCH_FLASH) {
			/* Never reset deadline on repeated FLASH calls! Enforce original start timestamp. */
			uint64_t now = st->ops->now_ms(st->ctx);
			if (now < st->flash_start_ms || (now - st->flash_start_ms) >= SAPPHIRE_FLASH_MAX_MS) {
				force_torch_off(st);
			}
			return -9;
		}
		st->ops->gpio_set(st->ctx, KHAJE_GPIO_PM6125, SAPPHIRE_TORCH_ENM_PM6125, true);
		st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, SAPPHIRE_TORCH_ENF_TLMM, true);
		st->torch_mode = SAPPHIRE_TORCH_FLASH;
		st->flash_start_ms = st->ops->now_ms(st->ctx);
		return 0;
	}
	if (mode == SAPPHIRE_TORCH_TORCH) {
		/* Torch mode: ENF low BEFORE ENM high */
		st->ops->gpio_set(st->ctx, KHAJE_GPIO_TLMM, SAPPHIRE_TORCH_ENF_TLMM, false);
		st->ops->gpio_set(st->ctx, KHAJE_GPIO_PM6125, SAPPHIRE_TORCH_ENM_PM6125, true);
		st->torch_mode = SAPPHIRE_TORCH_TORCH;
		st->flash_start_ms = 0;
		return 0;
	}
	/* Unknown mode: fail-safe OFF instead of falling through into TORCH */
	force_torch_off(st);
	return -1;
}

bool sapphire_torch_watchdog_tick(struct sapphire_camera_state *st, int battery_temp_deci_c) {
	if (!st || !st->ops || st->torch_mode == SAPPHIRE_TORCH_OFF) return false;
	if (battery_temp_deci_c >= TORCH_TEMP_CUT_DC) {
		st->torch_thermal_cut = true;
		force_torch_off(st);
		return true;
	}
	if (st->torch_mode == SAPPHIRE_TORCH_FLASH) {
		uint64_t now = st->ops->now_ms(st->ctx);
		if (now < st->flash_start_ms || (now - st->flash_start_ms) >= SAPPHIRE_FLASH_MAX_MS) {
			force_torch_off(st); /* ENF down BEFORE ENM */
			return true;
		}
	}
	return false;
}
