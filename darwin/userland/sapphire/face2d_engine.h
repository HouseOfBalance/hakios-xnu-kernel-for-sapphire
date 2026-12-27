/*
 * iOS 27.2 Face Unlock 2D Optical Convenience Prototype for Redmi Note 13 (sapphire, 16MP OV16A1Q).
 *
 * IMPORTANT HONESTY & SECURITY BOUNDARY:
 *   This is a 2D optical convenience prototype (LBPH 4x4x16 + ZNCC + 2-frame pixel delta)
 *   because sapphire lacks Apple TrueDepth 3D IR / SEP.
 *   - Profile integrity uses FIPS 180-4 SHA-256 + failed-attempt rate-limit lockout (5 fails -> 30s).
 *   - 2-frame MAD is basic motion filtering only (does NOT prove physical 3D liveness).
 *   - MUST NOT replace Secure Enclave hardware biometrics, Passcode, or Apple Pay.
 */
#ifndef SAPPHIRE_FACE2D_ENGINE_H
#define SAPPHIRE_FACE2D_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	FACE2D_ROI_W         = 64u,
	FACE2D_ROI_H         = 64u,
	FACE2D_ROI_PIXELS    = 64u * 64u,
	FACE2D_LBPH_DIM      = 4u * 4u * 16u, /* 256-dim spatial LBP histogram */
	FACE2D_MAX_TEMPLATES = 3u,
	FACE2D_PROFILE_MAGIC = 0x46324432u,   /* "F2D2" (SHA-256 + lockout) */
	FACE2D_MAX_FAILS     = 5u,
	FACE2D_LOCKOUT_S     = 30u,
};

struct face2d_template {
	uint8_t  roi[FACE2D_ROI_PIXELS];      /* lighting-normalized 64x64 Y-plane */
	float    lbph[FACE2D_LBPH_DIM];       /* L2-normalized 256-dim LBP descriptor */
	uint32_t mean_luma;
	uint32_t std_luma;
};

struct face2d_profile {
	uint32_t magic;
	uint32_t version;
	uint32_t count;
	uint32_t flags;                       /* bit 0: user_opted_in, bit 1: passcode_fallback_ok */
	struct face2d_template tpl[FACE2D_MAX_TEMPLATES];
	uint8_t  digest_sha256[32];           /* FIPS 180-4 SHA-256 integrity seal */
};

struct face2d_lockout {
	uint32_t consec_failures;
	uint32_t locked_until_s;
};

struct face2d_match_result {
	bool     matched;
	bool     liveness_ok;
	bool     quality_ok;
	bool     locked_out;
	float    cosine_score;                /* min(frame_a, frame_b) cosine, threshold >= 0.86 */
	float    zncc_score;                  /* min(frame_a, frame_b) ZNCC, threshold >= 0.72 */
	float    motion_mad;                  /* frame-to-frame mean abs diff */
	int      best_template;
};

void face2d_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
int face2d_extract_template(const uint8_t *y_plane, size_t y_buf_len, uint32_t width, uint32_t height,
                            uint32_t stride, struct face2d_template *out);
float face2d_liveness_mad(const struct face2d_template *frame_a, const struct face2d_template *frame_b);
void face2d_profile_init(struct face2d_profile *prof, bool user_opted_in);
int face2d_profile_enroll(struct face2d_profile *prof, const struct face2d_template *tpl);
bool face2d_profile_valid(const struct face2d_profile *prof);
void face2d_lockout_init(struct face2d_lockout *lo);
/* Verify BOTH frame_a and frame_b with optional rate-limiting lockout (pass NULL lo for stateless test) */
int face2d_verify_pair_guarded(const struct face2d_profile *prof,
                               const struct face2d_template *frame_a,
                               const struct face2d_template *frame_b,
                               struct face2d_lockout *lo, uint32_t now_s,
                               struct face2d_match_result *res_out);
/* Convenience wrapper (stateless) */
int face2d_verify_pair(const struct face2d_profile *prof,
                       const struct face2d_template *frame_a,
                       const struct face2d_template *frame_b,
                       struct face2d_match_result *res_out);

#endif
