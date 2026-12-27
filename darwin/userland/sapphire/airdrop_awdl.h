/*
 * AirDrop / AWDL / BLE Continuity Discovery Foundation for iOS 27.2 on Sapphire (WCN3990).
 * Implements:
 *   - RFC 6762/6763 mDNS _airdrop._tcp.local PTR query builder/parser (QR=0, opcode=0, QU-masked IN)
 *   - Apple BLE Continuity AirDrop advertising PDU (24 bytes: AD len=23, 0xFF, 0x004C, Type 0x05, Len 18)
 *   - Runtime check for PRIV_NET_RESTRICTED_AWDL / en0 / awdl0 / IPv6 link-local readiness
 *
 * HONESTY BOUNDARY:
 *   Stock Apple AirDrop device-to-device transfer requires proprietary AWDL 802.11 frame sync +
 *   Apple identity certificates/TLS; this module implements the open mDNS/BLE/entitlement foundation
 *   and honestly reports physical awdl0/WCN3990 transport absence until WCN3990 driver is brought up.
 */
#ifndef SAPPHIRE_AIRDROP_AWDL_H
#define SAPPHIRE_AIRDROP_AWDL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	APPLE_BLE_COMPANY_ID    = 0x004Cu,
	APPLE_CONT_TYPE_AIRDROP = 0x05u,
	AIRDROP_BLE_PDU_LEN     = 24u, /* 1B AD len(23) + 1B 0xFF + 2B CID + 1B type(0x05) + 1B len(18) + 18B payload */
	MDNS_PORT               = 5353u,
};

struct airdrop_ble_adv {
	uint8_t  short_apple_id_hash[2];
	uint8_t  short_phone_hash[2];
	uint8_t  short_email_hash[2];
	uint8_t  short_alt_hash[2];
	uint8_t  flags; /* 0x01 = Discoverable */
};

/* Build Apple Continuity BLE AirDrop Manufacturer Specific Data PDU (exact 24 bytes) */
int airdrop_encode_ble_pdu(const struct airdrop_ble_adv *adv, uint8_t out[AIRDROP_BLE_PDU_LEN]);
/* Parse & validate Apple Continuity BLE AirDrop PDU (exact 24 bytes, all 4 hashes + flags) */
int airdrop_decode_ble_pdu(const uint8_t *pdu, size_t len, struct airdrop_ble_adv *out);
/* Build RFC 6762 mDNS PTR query for _airdrop._tcp.local (returns bytes written or <0) */
int airdrop_build_mdns_query(uint8_t *buf, size_t cap, uint16_t txid);
/* Verify a DNS/mDNS packet is a valid query (QR=0, opcode=0, QDCOUNT=1, PTR, IN w/ QU mask) */
bool airdrop_is_mdns_query(const uint8_t *buf, size_t len);

#endif
