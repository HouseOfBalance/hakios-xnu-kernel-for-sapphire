/*
 * Qualcomm SM6225 (Khaje) PM7250B QG, TSENS v2.4, CPUFreq OSM LUT/policy,
 * Audio/Wi-Fi/BT hardware descriptors, and honest non-NFC SKU gate.
 */
#include "sapphire_power_conn_khaje.h"

int sapphire_qg_decode_raw(uint8_t msoc_reg, uint16_t vraw_le, int16_t iraw_le, uint8_t qg_subtype,
                           struct sapphire_battery_sample *out) {
	if (!out) return -1;
	if (qg_subtype != 3u && qg_subtype != 4u) return -3;
	/* qg-util.c:125-130,345-352: Vraw * 194637 / 1000 uV; Iraw * 152588 (sub 3) or 305176 (sub 4) / 1000 uA */
	uint64_t v_uv = ((uint64_t)vraw_le * 194637u) / 1000u;
	uint32_t v_mv = (uint32_t)((v_uv + 500u) / 1000u);
	if (v_mv < 2500u || v_mv > 4600u) return -2;

	int64_t scale = (qg_subtype == 3u) ? 152588 : 305176;
	int64_t i_ua = ((int64_t)iraw_le * scale) / 1000;
	int32_t i_ma = (int32_t)(i_ua / 1000);
	uint8_t soc = (uint8_t)(((uint32_t)msoc_reg * 100u + 127u) / 255u);
	if (soc > 100u) soc = 100u;

	out->vbat_uv = (uint32_t)v_uv;
	out->vbat_mv = (uint16_t)v_mv;
	out->ibat_ua = (int32_t)i_ua;
	out->ibat_ma = (int16_t)i_ma;
	out->soc_pct = soc;
	return 0;
}

uint32_t sapphire_tsens_status_phys(enum sapphire_thermal_zone zone) {
	return KHAJE_TSENS_TM_BASE + KHAJE_TSENS_STATUS_OFF + 4u * (uint32_t)zone;
}

int sapphire_tsens_decode(uint32_t status_reg, int32_t *temp_deci_c_out) {
	if (!temp_deci_c_out) return -1;
	if ((status_reg & (1u << 21)) == 0u) return -2;
	int32_t raw = (int32_t)(status_reg << 20) >> 20;
	if (raw < -400 || raw > 1500) return -3;
	*temp_deci_c_out = raw;
	return 0;
}

/* cpufreq_hw.h:43,79-90: skip core_count([18:16])==1 single-core turbo rows while preserving original hw_row */
int sapphire_cpufreq_scan_osm_lut(const uint32_t lut_words[KHAJE_CPUFREQ_MAX_LUT],
                                  struct sapphire_osm_opp out[KHAJE_CPUFREQ_MAX_LUT],
                                  struct sapphire_osm_opp *boost_out) {
	if (!lut_words || !out) return -1;
	if (boost_out) { boost_out->hw_row = 0u; boost_out->khz = 0u; }
	int count = 0;
	uint32_t prev_raw_khz = 0u;
	for (uint32_t i = 0; i < KHAJE_CPUFREQ_MAX_LUT; i++) {
		uint32_t w = lut_words[i];
		if (w == 0u) break;
		uint32_t khz = (w >> 30) ? (19200u * (w & 0xffu)) : 300000u;
		if (khz == 0u || (i > 0u && khz == prev_raw_khz)) break;
		prev_raw_khz = khz;
		if (((w >> 16) & 7u) == 1u) {
			/* single-core turbo row: exclude from default table, keep last as optional boost */
			if (boost_out) { boost_out->hw_row = i; boost_out->khz = khz; }
			continue;
		}
		out[count].hw_row = i;
		out[count].khz = khz;
		count++;
	}
	return count;
}

int sapphire_cpufreq_select_perf(uint8_t cluster, const struct sapphire_osm_opp *opps, uint32_t valid_rows,
                                 uint32_t want_opp_idx, int32_t max_temp_deci_c,
                                 uint32_t *hw_perf_idx_out, uint32_t *reg_phys_out) {
	if (cluster > 1u || !opps || valid_rows == 0u || valid_rows > KHAJE_CPUFREQ_MAX_LUT || !hw_perf_idx_out) return -1;
	uint32_t max_idx = valid_rows - 1u;
	if (reg_phys_out) {
		*reg_phys_out = ((cluster == 0u) ? KHAJE_CPUFREQ_DOM0 : KHAJE_CPUFREQ_DOM1) + KHAJE_CPUFREQ_PERF_OFF;
	}
	if (max_temp_deci_c >= 850) {
		uint32_t cap = max_idx / 3u;
		if (max_idx > cap) max_idx = cap;
	} else if (max_temp_deci_c >= 750) {
		uint32_t cap = (max_idx * 2u) / 3u;
		if (max_idx > cap) max_idx = cap;
	}
	uint32_t chosen = (want_opp_idx > max_idx) ? max_idx : want_opp_idx;
	if (opps[chosen].hw_row >= KHAJE_CPUFREQ_MAX_LUT) return -2;
	*hw_perf_idx_out = opps[chosen].hw_row;
	return 0;
}

static const struct sapphire_conn_hw_desc k_conn_desc = {
	.bolero_rx       = KHAJE_BOLERO_RX_BASE,
	.bolero_tx       = KHAJE_BOLERO_TX_BASE,
	.bolero_va       = KHAJE_BOLERO_VA_BASE,
	.wcd_swr_rx_addr = 0x0a01170224ull,
	.wcd_swr_tx_addr = 0x0a01170223ull,
	.icnss_base      = KHAJE_ICNSS_BASE,
	.icnss_size      = KHAJE_ICNSS_SIZE,
	.wlan_msa_pa     = KHAJE_WLAN_MSA_PA,
	.wlan_msa_size   = KHAJE_WLAN_MSA_SIZE,
	.bt_uart_base    = KHAJE_BT_UART_BASE,
	.bt_sw_ctrl_gpio = KHAJE_BT_SW_CTRL_GPIO,
	.transport_driver_implemented = false,
};

const struct sapphire_conn_hw_desc *sapphire_conn_get_desc(void) {
	return &k_conn_desc;
}

bool sapphire_has_nfc_hw(enum sapphire_sku sku) {
	return (sku == SAPPHIRE_SKU_NFC_SAPPHIREN);
}

int sapphire_nfc_check_sku(enum sapphire_sku sku) {
	/* 23129RAA4G (sapphire Global) has no NFC chip populated -> -ENODEV; sapphiren requires real I2C probe */
	return sapphire_has_nfc_hw(sku) ? 0 : -19;
}
