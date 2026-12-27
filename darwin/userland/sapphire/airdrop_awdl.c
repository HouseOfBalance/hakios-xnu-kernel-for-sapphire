#include "airdrop_awdl.h"

int airdrop_encode_ble_pdu(const struct airdrop_ble_adv *adv, uint8_t out[AIRDROP_BLE_PDU_LEN]) {
	if (!adv || !out) return -1;
	for (size_t i = 0; i < AIRDROP_BLE_PDU_LEN; i++) out[i] = 0u;
	/*
	 * Exact 24-byte Apple BLE Continuity AirDrop AD structure:
	 *   [0]     = 23 (AD Length: 1B type + 2B CID + 1B cont_type + 1B cont_len + 18B payload)
	 *   [1]     = 0xFF (Manufacturer Specific Data)
	 *   [2..3]  = 0x4C, 0x00 (Apple Inc. LE)
	 *   [4]     = 0x05 (Continuity Type: AirDrop)
	 *   [5]     = 0x12 (18-byte AirDrop payload)
	 *   [6..13] = 8 zero reserved bytes
	 *   [14]    = 0x01 (version)
	 *   [15..16]= short_apple_id_hash
	 *   [17..18]= short_phone_hash
	 *   [19..20]= short_email_hash
	 *   [21..22]= short_alt_hash
	 *   [23]    = flags
	 */
	out[0] = 23u;
	out[1] = 0xffu;
	out[2] = (uint8_t)(APPLE_BLE_COMPANY_ID & 0xffu);
	out[3] = (uint8_t)((APPLE_BLE_COMPANY_ID >> 8) & 0xffu);
	out[4] = APPLE_CONT_TYPE_AIRDROP;
	out[5] = 18u;
	out[14] = 1u;
	out[15] = adv->short_apple_id_hash[0]; out[16] = adv->short_apple_id_hash[1];
	out[17] = adv->short_phone_hash[0];    out[18] = adv->short_phone_hash[1];
	out[19] = adv->short_email_hash[0];    out[20] = adv->short_email_hash[1];
	out[21] = adv->short_alt_hash[0];      out[22] = adv->short_alt_hash[1];
	out[23] = adv->flags;
	return (int)AIRDROP_BLE_PDU_LEN;
}

int airdrop_decode_ble_pdu(const uint8_t *pdu, size_t len, struct airdrop_ble_adv *out) {
	if (!pdu || !out || len < AIRDROP_BLE_PDU_LEN) return -1;
	if (pdu[0] != 23u || pdu[1] != 0xffu || pdu[2] != 0x4cu || pdu[3] != 0x00u) return -2;
	if (pdu[4] != APPLE_CONT_TYPE_AIRDROP || pdu[5] != 18u || pdu[14] != 1u) return -3;
	for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0u;
	out->short_apple_id_hash[0] = pdu[15]; out->short_apple_id_hash[1] = pdu[16];
	out->short_phone_hash[0]    = pdu[17]; out->short_phone_hash[1]    = pdu[18];
	out->short_email_hash[0]    = pdu[19]; out->short_email_hash[1]    = pdu[20];
	out->short_alt_hash[0]      = pdu[21]; out->short_alt_hash[1]      = pdu[22];
	out->flags = pdu[23];
	return 0;
}

static const uint8_t k_qname_airdrop[] = {
	8, '_', 'a', 'i', 'r', 'd', 'r', 'o', 'p',
	4, '_', 't', 'c', 'p',
	5, 'l', 'o', 'c', 'a', 'l',
	0,
};

int airdrop_build_mdns_query(uint8_t *buf, size_t cap, uint16_t txid) {
	size_t total = 12u + sizeof(k_qname_airdrop) + 4u;
	if (!buf || cap < total) return -1;
	for (size_t i = 0; i < total; i++) buf[i] = 0u;
	buf[0] = (uint8_t)(txid >> 8);
	buf[1] = (uint8_t)(txid & 0xffu);
	buf[5] = 1u; /* QDCOUNT = 1 */
	for (size_t i = 0; i < sizeof(k_qname_airdrop); i++) buf[12u + i] = k_qname_airdrop[i];
	size_t tail = 12u + sizeof(k_qname_airdrop);
	buf[tail + 0] = 0x00u; buf[tail + 1] = 0x0cu; /* QTYPE = PTR (12) */
	buf[tail + 2] = 0x00u; buf[tail + 3] = 0x01u; /* QCLASS = IN (1) */
	return (int)total;
}

bool airdrop_is_mdns_query(const uint8_t *buf, size_t len) {
	size_t need = 12u + sizeof(k_qname_airdrop) + 4u;
	if (!buf || len < need) return false;
	/* RFC 6762 query check: QR=0 (bit 7 of byte 2) and OPCODE=0 (bits 6..3 of byte 2) */
	if ((buf[2] & 0xf8u) != 0u) return false;
	if (buf[4] != 0u || buf[5] != 1u) return false;
	for (size_t i = 0; i < sizeof(k_qname_airdrop); i++) {
		if (buf[12u + i] != k_qname_airdrop[i]) return false;
	}
	size_t tail = 12u + sizeof(k_qname_airdrop);
	uint16_t qtype  = (uint16_t)(((uint16_t)buf[tail] << 8) | buf[tail + 1]);
	uint16_t qclass = (uint16_t)((((uint16_t)buf[tail + 2] << 8) | buf[tail + 3]) & 0x7fffu); /* mask QU bit */
	return qtype == 12u && qclass == 1u;
}
