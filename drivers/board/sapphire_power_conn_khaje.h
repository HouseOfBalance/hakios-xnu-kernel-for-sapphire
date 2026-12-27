/*
 * Qualcomm SM6225 (Khaje) Power/Battery (PM7250B QG PPID 0x248), Thermal (TSENS v2.4),
 * CPUFreq OSM HW (0x0f521000/0x0f523000, max-lut-entries=12), Audio/Wi-Fi/BT hardware descriptors,
 * and honest non-NFC SKU gate for 23129RAA4G (sapphire).
 *
 * Cross-verified against:
 *   - real sapphire android.dtb
 *   - P12 drivers/board/{cpufreq_hw.h, thermal_core.h, thermal.c}
 *   - kernel_xiaomi_sapphire-modules@1f526a6 (qcom-psy/qg-reg.h:107-110, qg-util.c:125-130,345-352;
 *     wcd937x-registers.h:9,247-250)
 */
#ifndef SAPPHIRE_POWER_CONN_KHAJE_H
#define SAPPHIRE_POWER_CONN_KHAJE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	KHAJE_SPMI_CORE_BASE   = 0x01c40000u,
	KHAJE_SPMI_CHNLS_BASE  = 0x01e00000u,
	KHAJE_SPMI_OBSRVR      = 0x03e00000u,

	/* PM7250B QG PPID 0x248 register offsets (qg-reg.h:107-110) */
	KHAJE_QG_PPID          = 0x0248u,
	KHAJE_QG_MSOC_OFF      = 0x00bfu, /* 0..255 */
	KHAJE_QG_VRAW_LO_OFF   = 0x00c0u, /* u16 LE * 194637 / 1000 uV */
	KHAJE_QG_IRAW_LO_OFF   = 0x00c2u, /* s16 LE * 152588 (sub 3) or 305176 (sub 4) / 1000 uA */
	KHAJE_BATTERY_MAH      = 5000u,

	/* TSENS v2.4 (P12 thermal.c:81): status at TM + 0xA0 + 4*id, TRDY at TM + 0xE4 */
	KHAJE_TSENS_SROT_BASE  = 0x04410000u,
	KHAJE_TSENS_TM_BASE    = 0x04411000u,
	KHAJE_TSENS_STATUS_OFF = 0x00a0u,
	KHAJE_TSENS_TRDY_OFF   = 0x00e4u,

	/* CPUFreq OSM HW (cpufreq_hw.h:43 & real android.dtb max-lut-entries=12) */
	KHAJE_CPUFREQ_DOM0     = 0x0f521000u,
	KHAJE_CPUFREQ_DOM1     = 0x0f523000u,
	KHAJE_CPUFREQ_LUT_OFF  = 0x0110u,
	KHAJE_CPUFREQ_LUT_STRIDE = 32u,
	KHAJE_CPUFREQ_PERF_OFF = 0x0920u,
	KHAJE_CPUFREQ_MAX_LUT  = 12u,

	/* Audio Bolero/WCD937x & Wi-Fi/BT DTB hardware addresses (transport drivers staged separately) */
	KHAJE_BOLERO_RX_BASE   = 0x0a600000u,
	KHAJE_BOLERO_TX_BASE   = 0x0a620000u,
	KHAJE_BOLERO_VA_BASE   = 0x0a730000u,
	KHAJE_BOLERO_RX_SPI    = 297u,
	KHAJE_BOLERO_VA_SPI    = 296u,
	WCD937X_SWR_CHIP_ID0   = 0x3401u, /* SoundWire logical register, NOT MMIO */
	WCD937X_SWR_CHIP_ID3   = 0x3404u,

	KHAJE_ICNSS_BASE       = 0x0c800000u,
	KHAJE_ICNSS_SIZE       = 0x00800000u,
	KHAJE_WLAN_MSA_PA      = 0x51900000u,
	KHAJE_WLAN_MSA_SIZE    = 0x00100000u,
	KHAJE_BT_UART_BASE     = 0x04a8c000u,
	KHAJE_BT_SW_CTRL_GPIO  = 87u,
};

enum sapphire_thermal_zone {
	TSENS_CPU1_0 = 6,
	TSENS_CPU1_1 = 7,
	TSENS_CPU1_2 = 8,
	TSENS_CPU1_3 = 9,
	TSENS_CPUSS0 = 10,
	TSENS_CPUSS1 = 11,
	TSENS_CPUSS2 = 12,
	TSENS_DISP   = 14,
	TSENS_GPU    = 15,
};

enum sapphire_sku {
	SAPPHIRE_SKU_GLOBAL_23129RAA4G = 0, /* Non-NFC hardware SKU (user's phone) */
	SAPPHIRE_SKU_NFC_SAPPHIREN     = 1, /* ST21NFC sibling */
};

struct sapphire_battery_sample {
	uint32_t vbat_uv;
	uint16_t vbat_mv;
	int32_t  ibat_ua;
	int16_t  ibat_ma;
	uint8_t  soc_pct;
};

struct sapphire_conn_hw_desc {
	uint32_t bolero_rx, bolero_tx, bolero_va;
	uint64_t wcd_swr_rx_addr, wcd_swr_tx_addr;
	uint32_t icnss_base, icnss_size;
	uint32_t wlan_msa_pa, wlan_msa_size;
	uint32_t bt_uart_base;
	uint8_t  bt_sw_ctrl_gpio;
	bool     transport_driver_implemented; /* false: DTB hardware descriptor only */
};

struct sapphire_osm_opp {
	uint32_t hw_row; /* original hardware LUT index written to +0x920 */
	uint32_t khz;
};

/* Decode PM7250B QG raw SPMI registers (+0xBF MSOC, +0xC0 Vraw u16 LE, +0xC2 Iraw s16 LE, subtype 3 or 4) */
int sapphire_qg_decode_raw(uint8_t msoc_reg, uint16_t vraw_le, int16_t iraw_le, uint8_t qg_subtype,
                           struct sapphire_battery_sample *out);
/* Compute TSENS v2.4 sensor status register physical address (TM + 0xA0 + 4*id) and decode status word */
uint32_t sapphire_tsens_status_phys(enum sapphire_thermal_zone zone);
int sapphire_tsens_decode(uint32_t status_reg, int32_t *temp_deci_c_out);
/* Scan OSM LUT (+0x110, stride 32, max 12 rows) skipping single-core turbo rows ([18:16]==1) while preserving hw_row */
int sapphire_cpufreq_scan_osm_lut(const uint32_t lut_words[KHAJE_CPUFREQ_MAX_LUT],
                                  struct sapphire_osm_opp out[KHAJE_CPUFREQ_MAX_LUT],
                                  struct sapphire_osm_opp *boost_out);
/* Select OSM perf hardware row clamped to valid non-boost OPPs & thermal policy; rejects cluster > 1 */
int sapphire_cpufreq_select_perf(uint8_t cluster, const struct sapphire_osm_opp *opps, uint32_t valid_rows,
                                 uint32_t want_opp_idx, int32_t max_temp_deci_c,
                                 uint32_t *hw_perf_idx_out, uint32_t *reg_phys_out);
/* Return honest hardware descriptor for Bolero/WCD937x/ICNSS/WCN3990 (marks transport not yet implemented) */
const struct sapphire_conn_hw_desc *sapphire_conn_get_desc(void);
/* Honest SKU gate for NFC (23129RAA4G has no NFC silicon -> -ENODEV) */
bool sapphire_has_nfc_hw(enum sapphire_sku sku);
int sapphire_nfc_check_sku(enum sapphire_sku sku);

#endif
