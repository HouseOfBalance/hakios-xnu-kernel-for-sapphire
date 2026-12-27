/*
 * Pure freestanding-safe C Face Unlock 2D optical prototype:
 *   - Bounds-checked NV12 Y-plane crop & lighting normalization -> 64x64
 *   - 4x4x16 noise-tolerant LBPH cosine similarity + ZNCC on BOTH consecutive frames
 *   - Two-frame MAD motion gate + FIPS 180-4 SHA-256 profile seal + 5-fail/30s lockout
 */
#include "face2d_engine.h"

static float f_sqrt(float x) {
	if (x <= 0.0f) return 0.0f;
	float scale = 1.0f;
	while (x >= 4.0f) { x *= 0.25f; scale *= 2.0f; }
	while (x < 0.25f) { x *= 4.0f; scale *= 0.5f; }
	float g = 0.5f * (x + 1.0f);
	for (int i = 0; i < 10; i++) g = 0.5f * (g + x / g);
	return g * scale;
}

/* Freestanding FIPS 180-4 SHA-256 */
static uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void sha256_compress(uint32_t st[8], const uint8_t blk[64]) {
	static const uint32_t K[64] = {
		0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
		0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
		0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
		0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
		0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
		0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
		0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
		0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
	};
	uint32_t w[64];
	for (unsigned i = 0; i < 16u; i++) {
		w[i] = ((uint32_t)blk[i * 4u] << 24) | ((uint32_t)blk[i * 4u + 1u] << 16) |
		       ((uint32_t)blk[i * 4u + 2u] << 8) | (uint32_t)blk[i * 4u + 3u];
	}
	for (unsigned i = 16u; i < 64u; i++) {
		uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
		uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
		w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
	}
	uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
	for (unsigned i = 0; i < 64u; i++) {
		uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t t1 = h + S1 + ch + K[i] + w[i];
		uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	st[0] += a; st[1] += b; st[2] += c; st[3] += d;
	st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

void face2d_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
	uint32_t st[8] = {
		0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
		0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
	};
	size_t off = 0;
	while (len - off >= 64u) {
		sha256_compress(st, data + off);
		off += 64u;
	}
	uint8_t tail[128];
	for (size_t i = 0; i < sizeof(tail); i++) tail[i] = 0u;
	size_t rem = len - off;
	for (size_t i = 0; i < rem; i++) tail[i] = data[off + i];
	tail[rem] = 0x80u;
	size_t blk_end = (rem < 56u) ? 64u : 128u;
	uint64_t bits = (uint64_t)len * 8ull;
	for (unsigned i = 0; i < 8u; i++) {
		tail[blk_end - 1u - i] = (uint8_t)((bits >> (i * 8u)) & 0xffu);
	}
	sha256_compress(st, tail);
	if (blk_end == 128u) sha256_compress(st, tail + 64u);
	for (unsigned i = 0; i < 8u; i++) {
		out[i * 4u + 0u] = (uint8_t)(st[i] >> 24);
		out[i * 4u + 1u] = (uint8_t)(st[i] >> 16);
		out[i * 4u + 2u] = (uint8_t)(st[i] >> 8);
		out[i * 4u + 3u] = (uint8_t)(st[i]);
	}
}

static void profile_seal(const struct face2d_profile *prof, uint8_t out[32]) {
	size_t n = offsetof(struct face2d_profile, digest_sha256);
	face2d_sha256((const uint8_t *)prof, n, out);
}

static bool ct_eq32(const uint8_t a[32], const uint8_t b[32]) {
	uint8_t diff = 0u;
	for (unsigned i = 0; i < 32u; i++) diff |= (uint8_t)(a[i] ^ b[i]);
	return diff == 0u;
}

int face2d_extract_template(const uint8_t *y_plane, size_t y_buf_len, uint32_t width, uint32_t height,
                            uint32_t stride, struct face2d_template *out) {
	if (!y_plane || !out || width < 64u || height < 64u || stride < width) return -1;
	if (width > 16384u || height > 16384u || stride > 32768u) return -1;
	size_t min_bytes = (size_t)(height - 1u) * (size_t)stride + (size_t)width;
	if (y_buf_len < min_bytes) return -1;
	for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0;

	uint32_t min_dim = (width < height) ? width : height;
	uint32_t crop = (min_dim * 60u) / 100u;
	if (crop < 64u) crop = 64u;
	uint32_t x0 = (width - crop) / 2u;
	uint32_t y0 = (height - crop) / 2u;

	uint8_t raw[FACE2D_ROI_PIXELS];
	uint64_t sum = 0;
	for (uint32_t dy = 0; dy < FACE2D_ROI_H; dy++) {
		uint32_t sy = y0 + (uint32_t)(((uint64_t)dy * crop) / FACE2D_ROI_H);
		const uint8_t *row = y_plane + (size_t)sy * stride;
		for (uint32_t dx = 0; dx < FACE2D_ROI_W; dx++) {
			uint32_t sx = x0 + (uint32_t)(((uint64_t)dx * crop) / FACE2D_ROI_W);
			uint8_t v = row[sx];
			raw[dy * FACE2D_ROI_W + dx] = v;
			sum += v;
		}
	}

	uint32_t mean = (uint32_t)(sum / FACE2D_ROI_PIXELS);
	uint64_t var_sum = 0;
	for (uint32_t i = 0; i < FACE2D_ROI_PIXELS; i++) {
		int32_t d = (int32_t)raw[i] - (int32_t)mean;
		var_sum += (uint64_t)(d * d);
	}
	float std = f_sqrt((float)var_sum / (float)FACE2D_ROI_PIXELS);
	out->mean_luma = mean;
	out->std_luma = (uint32_t)(std + 0.5f);
	if (mean < 20u || mean > 245u || std < 8.0f) return -2;

	for (uint32_t i = 0; i < FACE2D_ROI_PIXELS; i++) {
		float nv = 128.0f + (((float)raw[i] - (float)mean) * 48.0f) / std;
		if (nv < 0.0f) nv = 0.0f;
		if (nv > 255.0f) nv = 255.0f;
		out->roi[i] = (uint8_t)(nv + 0.5f);
	}

	for (uint32_t y = 1; y + 1 < FACE2D_ROI_H; y++) {
		uint32_t cy = y / 16u;
		for (uint32_t x = 1; x + 1 < FACE2D_ROI_W; x++) {
			uint32_t cx = x / 16u;
			int32_t c = (int32_t)out->roi[y * FACE2D_ROI_W + x];
			uint32_t code = 0u;
			if ((int32_t)out->roi[(y - 1u) * FACE2D_ROI_W + x] >= c - 2) code |= 1u;
			if ((int32_t)out->roi[y * FACE2D_ROI_W + (x + 1u)] >= c - 2) code |= 2u;
			if ((int32_t)out->roi[(y + 1u) * FACE2D_ROI_W + x] >= c - 2) code |= 4u;
			if ((int32_t)out->roi[y * FACE2D_ROI_W + (x - 1u)] >= c - 2) code |= 8u;
			out->lbph[(cy * 4u + cx) * 16u + code] += 1.0f;
		}
	}

	float norm2 = 0.0f;
	for (uint32_t i = 0; i < FACE2D_LBPH_DIM; i++) norm2 += out->lbph[i] * out->lbph[i];
	float inv = (norm2 > 1e-6f) ? (1.0f / f_sqrt(norm2)) : 0.0f;
	for (uint32_t i = 0; i < FACE2D_LBPH_DIM; i++) out->lbph[i] *= inv;
	return 0;
}

float face2d_liveness_mad(const struct face2d_template *a, const struct face2d_template *b) {
	if (!a || !b) return 0.0f;
	uint64_t diff = 0;
	for (uint32_t i = 0; i < FACE2D_ROI_PIXELS; i++) {
		int32_t d = (int32_t)a->roi[i] - (int32_t)b->roi[i];
		diff += (uint64_t)(d < 0 ? -d : d);
	}
	return (float)diff / (float)FACE2D_ROI_PIXELS;
}

void face2d_profile_init(struct face2d_profile *prof, bool user_opted_in) {
	if (!prof) return;
	for (size_t i = 0; i < sizeof(*prof); i++) ((uint8_t *)prof)[i] = 0;
	prof->magic = FACE2D_PROFILE_MAGIC;
	prof->version = 2u;
	prof->count = 0u;
	prof->flags = user_opted_in ? 3u : 2u; /* bit 1: passcode/USB fallback always enabled */
	profile_seal(prof, prof->digest_sha256);
}

int face2d_profile_enroll(struct face2d_profile *prof, const struct face2d_template *tpl) {
	if (!prof || !tpl || prof->magic != FACE2D_PROFILE_MAGIC || prof->version != 2u) return -1;
	if ((prof->flags & 1u) == 0u) return -4;
	uint8_t expect[32];
	profile_seal(prof, expect);
	if (!ct_eq32(expect, prof->digest_sha256)) return -5;
	if (prof->count >= FACE2D_MAX_TEMPLATES) return -2;
	if (tpl->std_luma < 8u) return -3;
	prof->tpl[prof->count++] = *tpl;
	profile_seal(prof, prof->digest_sha256);
	return (int)prof->count;
}

bool face2d_profile_valid(const struct face2d_profile *prof) {
	if (!prof) return false;
	if (prof->magic != FACE2D_PROFILE_MAGIC || prof->version != 2u) return false;
	if (prof->count == 0u || prof->count > FACE2D_MAX_TEMPLATES) return false;
	if ((prof->flags & 1u) == 0u) return false;
	uint8_t expect[32];
	profile_seal(prof, expect);
	return ct_eq32(expect, prof->digest_sha256);
}

void face2d_lockout_init(struct face2d_lockout *lo) {
	if (!lo) return;
	lo->consec_failures = 0u;
	lo->locked_until_s = 0u;
}

static float zncc_score(const uint8_t a[FACE2D_ROI_PIXELS], const uint8_t b[FACE2D_ROI_PIXELS]) {
	float ma = 0.0f, mb = 0.0f;
	for (uint32_t i = 0; i < FACE2D_ROI_PIXELS; i++) { ma += a[i]; mb += b[i]; }
	ma /= (float)FACE2D_ROI_PIXELS;
	mb /= (float)FACE2D_ROI_PIXELS;
	float num = 0.0f, da = 0.0f, db = 0.0f;
	for (uint32_t i = 0; i < FACE2D_ROI_PIXELS; i++) {
		float xa = (float)a[i] - ma;
		float xb = (float)b[i] - mb;
		num += xa * xb;
		da += xa * xa;
		db += xb * xb;
	}
	float den = f_sqrt(da * db);
	return (den > 1e-6f) ? (num / den) : -1.0f;
}

int face2d_verify_pair_guarded(const struct face2d_profile *prof,
                               const struct face2d_template *frame_a,
                               const struct face2d_template *frame_b,
                               struct face2d_lockout *lo, uint32_t now_s,
                               struct face2d_match_result *res_out) {
	if (!prof || !frame_a || !frame_b || !res_out) return -1;
	for (size_t i = 0; i < sizeof(*res_out); i++) ((uint8_t *)res_out)[i] = 0;
	res_out->best_template = -1;
	if (!face2d_profile_valid(prof)) return -2;

	if (lo && now_s < lo->locked_until_s) {
		res_out->locked_out = true;
		return -3;
	}

	bool qual = (frame_a->std_luma >= 8u && frame_b->std_luma >= 8u);
	res_out->quality_ok = qual;

	float mad = face2d_liveness_mad(frame_a, frame_b);
	res_out->motion_mad = mad;
	bool live = (mad >= 0.35f && mad <= 28.0f);
	res_out->liveness_ok = live;

	float best_cos = -1.0f, best_zncc = -1.0f;
	int best_idx = -1;
	for (uint32_t t = 0; t < prof->count; t++) {
		float cos_a = 0.0f, cos_b = 0.0f;
		for (uint32_t i = 0; i < FACE2D_LBPH_DIM; i++) {
			cos_a += prof->tpl[t].lbph[i] * frame_a->lbph[i];
			cos_b += prof->tpl[t].lbph[i] * frame_b->lbph[i];
		}
		float z_a = zncc_score(prof->tpl[t].roi, frame_a->roi);
		float z_b = zncc_score(prof->tpl[t].roi, frame_b->roi);
		float cos_min = (cos_a < cos_b) ? cos_a : cos_b;
		float z_min   = (z_a < z_b) ? z_a : z_b;
		if (cos_min > best_cos) {
			best_cos = cos_min;
			best_zncc = z_min;
			best_idx = (int)t;
		}
	}
	res_out->cosine_score = best_cos;
	res_out->zncc_score = best_zncc;
	res_out->best_template = best_idx;
	res_out->matched = (qual && live && best_cos >= 0.86f && best_zncc >= 0.72f);

	if (lo) {
		if (res_out->matched) {
			lo->consec_failures = 0u;
			lo->locked_until_s = 0u;
		} else {
			lo->consec_failures++;
			if (lo->consec_failures >= FACE2D_MAX_FAILS) {
				lo->locked_until_s = now_s + FACE2D_LOCKOUT_S;
				lo->consec_failures = 0u;
				res_out->locked_out = true;
			}
		}
	}
	return 0;
}

int face2d_verify_pair(const struct face2d_profile *prof,
                       const struct face2d_template *frame_a,
                       const struct face2d_template *frame_b,
                       struct face2d_match_result *res_out) {
	return face2d_verify_pair_guarded(prof, frame_a, frame_b, NULL, 0u, res_out);
}
