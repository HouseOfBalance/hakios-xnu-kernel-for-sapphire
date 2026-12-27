/*
 * Qualcomm SM6225 (Khaje) Camera (TFE530 + CSID530 + CSIPHY v1.2.1 + CCI0 v1.2)
 * and thermally + time-guarded dual-GPIO Torch/Flash driver for Redmi Note 13 4G (sapphire).
 *
 * Cross-verified against:
 *   - real sapphire android.dtb (sha256: ced7be19813eaca0...)
 *   - xiaomi-6225-AD@e4364809 & kernel_xiaomi_sapphire-modules@1f526a6
 *     (cam_csiphy_1_2_1_hwreg.h:24-40, cam_tfe530.h:825-842, cam_cci_hwreg.h:37,41,43,47,73,
 *      cam_flash_core.c:441-448)
 *   - P12 include/board/camera.h (120-byte RWFRAME1) & camera_isp.c:237-275
 */
#ifndef SAPPHIRE_CAMERA_KHAJE_H
#define SAPPHIRE_CAMERA_KHAJE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	KHAJE_TLMM_BASE      = 0x00400000u,
	KHAJE_GCC_BASE       = 0x01400000u,
	KHAJE_CAMSS_GDSC     = 0x01458004u,
	KHAJE_CAMSS_TOP_BASE = 0x05c11000u,
	KHAJE_CAMNOC_BASE    = 0x05c13000u,
	KHAJE_CCI0_BASE      = 0x05c1b000u,
	KHAJE_CSIPHY0_BASE   = 0x05c52000u,
	KHAJE_CSIPHY1_BASE   = 0x05c54000u,
	KHAJE_CSIPHY2_BASE   = 0x05c56000u,
	KHAJE_TFE0_BASE      = 0x05c6e000u,
	KHAJE_TFE1_BASE      = 0x05c75000u,
	KHAJE_TFE2_BASE      = 0x05c7c000u,
};

enum {
	/* cam_cci_hwreg.h:37,41,43,47,73 (1f526a6) */
	KHAJE_CCI_RESET_CMD_OFF        = 0x0004u,
	KHAJE_CCI_IRQ_GLOBAL_CLEAR_OFF = 0x0c00u,
	KHAJE_CCI_IRQ_MASK_0_OFF       = 0x0c04u,
	KHAJE_CCI_IRQ_CLEAR_0_OFF      = 0x0c08u,
	KHAJE_CCI_IRQ_STATUS_0_OFF     = 0x0c0cu,
	KHAJE_CCI_RESET_M0_VAL         = 0x000003f1u,
	KHAJE_CCI_RESET_M1_VAL         = 0x0003f001u,
	KHAJE_CCI_IRQ_RST_DONE_BIT     = (1u << 24),

	/* cam_csiphy_1_2_1_hwreg.h:24-40 */
	KHAJE_CSIPHY_RESET_OFF         = 0x0800u,
	KHAJE_CSIPHY_LANE_EN_OFF       = 0x0814u,

	/* cam_tfe530.h:825-842 */
	KHAJE_TFE_IRQ_CMD_OFF          = 0x1030u,
	KHAJE_TFE_IRQ_MASK0_OFF        = 0x1034u,
	KHAJE_TFE_IRQ_MASK1_OFF        = 0x1038u,
	KHAJE_TFE_IRQ_MASK2_OFF        = 0x103cu,
	KHAJE_TFE_IRQ_CLEAR0_OFF       = 0x1040u,
	KHAJE_TFE_IRQ_CLEAR1_OFF       = 0x1044u,
	KHAJE_TFE_IRQ_CLEAR2_OFF       = 0x1048u,
	KHAJE_TFE_IRQ_STATUS0_OFF      = 0x104cu,
	KHAJE_TFE_IRQ_STATUS1_OFF      = 0x1050u,
	KHAJE_TFE_IRQ_STATUS2_OFF      = 0x1054u,

	/* Real sapphire android.dtb GPIOs & flashlight qcom,duration-ms=1280 */
	SAPPHIRE_CAM_VIO_TLMM_GPIO     = 54u,
	SAPPHIRE_TORCH_ENM_PM6125      = 8u,
	SAPPHIRE_TORCH_ENF_TLMM        = 93u,
	SAPPHIRE_FLASH_MAX_MS          = 1280u,
};

enum sapphire_sensor_id {
	SAPPHIRE_CAM_WIDE      = 0,
	SAPPHIRE_CAM_FRONT     = 1,
	SAPPHIRE_CAM_ULTRAWIDE = 2,
	SAPPHIRE_CAM_MACRO     = 3,
	SAPPHIRE_CAM_COUNT     = 4,
};

enum sapphire_bayer_order {
	SAPPHIRE_BAYER_RGGB = 0,
	SAPPHIRE_BAYER_GRBG = 1,
	SAPPHIRE_BAYER_GBRG = 2,
	SAPPHIRE_BAYER_BGGR = 3,
};

enum sapphire_torch_mode {
	SAPPHIRE_TORCH_OFF   = 0, /* ENM=0, ENF=0 */
	SAPPHIRE_TORCH_TORCH = 1, /* ENM=1, ENF=0 */
	SAPPHIRE_TORCH_FLASH = 2, /* ENM=1, ENF=1 (auto-cutoff <= 1280 ms, ENF off before ENM!) */
};

#define DARWIN_CAMERA_MAGIC_BYTES "RWFRAME1"
#define DARWIN_CAMERA_NO_FOCUS    0xffffffffu

struct darwin_camera_frame {
	char     magic[8];
	uint32_t header_bytes;
	uint32_t width, height;
	uint32_t stride;
	uint32_t format;          /* 1: MIPI RAW10 */
	uint32_t bayer;
	uint32_t black;
	uint64_t sequence;
	uint64_t time;
	uint32_t exposure_lines;
	uint32_t line_ns;
	uint32_t gain;
	uint32_t gain_unity;
	uint32_t gain_max;
	uint32_t frame_lines;
	uint32_t frame_lines_min;
	uint32_t frame_lines_max;
	uint32_t margin;
	uint32_t sensor;
	uint32_t focus;
	char     chip[12];
	uint8_t  upside_down;
	uint8_t  darwin_back;
	uint8_t  darwin_front;
	uint8_t  unused;
	uint32_t reserved;
};
_Static_assert(sizeof(struct darwin_camera_frame) == 120, "must match P12 include/board/camera.h (120 bytes)");

/* Bound sensor+mode parameters parsed from vendor com.qti.sensormodule.*.bin */
struct sapphire_sensor_module_blob {
	bool     verified;        /* true ONLY when parsed from verified sensormodule blob */
	uint8_t  sensor_id;       /* must match requested sensor_id */
	uint8_t  i2c_addr_7bit;   /* 1..0x7f */
	uint8_t  csiphy_lane_mask;/* non-zero lane mask from module (never hardcoded 0x1f) */
	uint16_t chip_id_reg;
	uint16_t chip_id_expected;
	uint32_t line_ns;         /* required by P12 camera_isp.c:237-275 */
	uint32_t frame_lines_min;
	uint32_t frame_lines_max;
	uint32_t margin;
	uint32_t gain_unity;
	uint32_t gain_max;
	uint32_t black_level;
};

struct sapphire_sensor_desc {
	uint8_t  id;
	const char *name;
	const char *chip;
	bool     is_front;
	uint16_t roll_angle;      /* DTB roll: [270, 270, 90, 90] */
	uint16_t android_orient;
	uint8_t  bayer;
	uint16_t width;
	uint16_t height;
	uint8_t  cci_master;      /* DTB: [0, 1, 1, 0] */
	uint8_t  csiphy_sd_index; /* DTB: [0, 2, 1, 1] */
	uint8_t  mclk_gpio;
	uint8_t  mclk_gcc_clk;
	uint8_t  reset_gpio;
	uint8_t  cci_sda_gpio;
	uint8_t  cci_scl_gpio;
	int8_t   tlmm_pwr_gpio_a;
	int8_t   tlmm_pwr_gpio_b;
	int8_t   pm6125_pwr_gpio;
	int8_t   pm7250b_pwr_gpio;
};

enum khaje_gpio_bank {
	KHAJE_GPIO_TLMM    = 0,
	KHAJE_GPIO_PM6125  = 1,
	KHAJE_GPIO_PM7250B = 2,
};

struct khaje_cam_ops {
	uint32_t (*mmio_read)(void *ctx, uint32_t phys);
	void     (*mmio_write)(void *ctx, uint32_t phys, uint32_t val);
	void     (*gpio_set)(void *ctx, enum khaje_gpio_bank bank, uint8_t pin, bool high);
	int      (*cci_read16)(void *ctx, uint8_t master, uint8_t addr7, uint16_t reg, uint16_t *out);
	void     (*delay_us)(void *ctx, uint32_t us);
	uint64_t (*now_ms)(void *ctx); /* monotonic clock for independent flash cutoff */
};

struct sapphire_camera_state {
	const struct khaje_cam_ops *ops;
	void    *ctx;
	/* Exact stage flags so rollback ONLY touches enabled blocks in reverse order */
	bool     gdsc_on, we_enabled_gdsc, vio_on, rails_on, reset_high, phy_armed, tfe_armed;
	int      active_sensor;
	uint8_t  active_tfe_idx;
	struct sapphire_sensor_module_blob bound_blob;
	uint64_t frame_seq;
	uint32_t exposure_lines, gain, frame_lines;
	/* Torch/Flash state with mandatory <=1280 ms flash safety cutoff */
	enum sapphire_torch_mode torch_mode;
	bool     torch_thermal_cut;
	bool     flash_hw_allowed; /* software precondition gate (default false; NOT proof of an independent HW watchdog!) */
	uint64_t flash_start_ms;
};

const struct sapphire_sensor_desc *sapphire_camera_get_desc(uint8_t sensor_id);
int sapphire_camera_init(struct sapphire_camera_state *st, const struct khaje_cam_ops *ops, void *ctx);
int sapphire_camera_power_on(struct sapphire_camera_state *st, uint8_t sensor_id, uint8_t tfe_idx,
                             const struct sapphire_sensor_module_blob *blob, uint16_t *chip_id_out);
int sapphire_camera_power_off(struct sapphire_camera_state *st);
int sapphire_camera_fill_frame_hdr(struct sapphire_camera_state *st, struct darwin_camera_frame *hdr, uint64_t mach_time);
int sapphire_torch_set_mode(struct sapphire_camera_state *st, enum sapphire_torch_mode mode, int battery_temp_deci_c);
/* Must be ticked by watchdog/timer: forces flash OFF (ENF then ENM) if >= 1280ms or temp >= 48C */
bool sapphire_torch_watchdog_tick(struct sapphire_camera_state *st, int battery_temp_deci_c);

#endif
