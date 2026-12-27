/*
 * /var/jb/usr/bin/face2d_ctl:
 * On-device iOS 27.2 Face Unlock 2D optical prototype CLI (SHA-256 profile + persistent 5-fail/30s lockout).
 * Distinguishes ENOENT (uninitialized) from corrupt/IO errors (refuses silent overwrite), writes atomically
 * via tmp+fsync+rename, and checks wipe return status.
 */
#include "face2d_engine.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PROFILE_DIR   "/private/var/mobile/Library/FaceUnlock2D"
#define PROFILE_PATH  "/private/var/mobile/Library/FaceUnlock2D/profile.f2d"
#define PROFILE_TMP   "/private/var/mobile/Library/FaceUnlock2D/profile.f2d.tmp"
#define LOCKOUT_PATH  "/private/var/mobile/Library/FaceUnlock2D/lockout.bin"
#define LOCKOUT_TMP   "/private/var/mobile/Library/FaceUnlock2D/lockout.bin.tmp"

static int atomic_write_file(const char *tmp_path, const char *dst_path, const void *buf, size_t len) {
	(void)mkdir(PROFILE_DIR, 0700);
	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return -errno;
	ssize_t n = write(fd, buf, len);
	int fs = (n == (ssize_t)len) ? fsync(fd) : -1;
	int cl = close(fd);
	if (n != (ssize_t)len || fs != 0 || cl != 0) {
		(void)unlink(tmp_path);
		return -EIO;
	}
	if (rename(tmp_path, dst_path) != 0) {
		int e = errno;
		(void)unlink(tmp_path);
		return -e;
	}
	return 0;
}

/* Returns 0 on valid profile, -ENOENT if absent, -EIO if truncated/corrupt, or -errno */
static int load_profile(struct face2d_profile *p) {
	int fd = open(PROFILE_PATH, O_RDONLY);
	if (fd < 0) return -errno;
	ssize_t n = read(fd, p, sizeof(*p));
	close(fd);
	if (n != (ssize_t)sizeof(*p) || !face2d_profile_valid(p)) return -EIO;
	return 0;
}

static void load_lockout(struct face2d_lockout *lo) {
	face2d_lockout_init(lo);
	int fd = open(LOCKOUT_PATH, O_RDONLY);
	if (fd < 0) return;
	struct face2d_lockout tmp;
	if (read(fd, &tmp, sizeof(tmp)) == (ssize_t)sizeof(tmp)) *lo = tmp;
	close(fd);
}

static int read_y_file(const char *path, uint32_t w, uint32_t h, uint8_t **buf_out) {
	size_t need = (size_t)w * (size_t)h;
	uint8_t *b = (uint8_t *)malloc(need);
	if (!b) return -ENOMEM;
	int fd = open(path, O_RDONLY);
	if (fd < 0) { free(b); return -errno; }
	size_t got = 0;
	while (got < need) {
		ssize_t r = read(fd, b + got, need - got);
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	if (got < need) { free(b); return -EIO; }
	*buf_out = b;
	return 0;
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: face2d_ctl status | wipe | enroll <y_file> <w> <h> | verify <y_a> <y_b> <w> <h>\n");
		return 2;
	}
	if (strcmp(argv[1], "status") == 0) {
		struct face2d_profile p;
		int lrc = load_profile(&p);
		if (lrc == 0) {
			printf("FACE2D_STATUS enrolled=1 count=%u opted_in=%u sha256=1\n", p.count, p.flags & 1u);
			return 0;
		}
		if (lrc == -ENOENT) {
			printf("FACE2D_STATUS enrolled=0 sha256=1\n");
			return 0;
		}
		printf("FACE2D_STATUS enrolled=corrupt err=%d\n", -lrc);
		return 1;
	}
	if (strcmp(argv[1], "wipe") == 0) {
		int u1 = unlink(PROFILE_PATH);
		int e1 = (u1 == 0 || errno == ENOENT) ? 0 : errno;
		int u2 = unlink(LOCKOUT_PATH);
		int e2 = (u2 == 0 || errno == ENOENT) ? 0 : errno;
		if (e1 != 0 || e2 != 0) {
			fprintf(stderr, "FACE2D_WIPE_FAIL e1=%d e2=%d\n", e1, e2);
			return 1;
		}
		printf("FACE2D_WIPED\n");
		return 0;
	}
	if (strcmp(argv[1], "enroll") == 0 && argc == 5) {
		uint32_t w = (uint32_t)strtoul(argv[3], NULL, 10);
		uint32_t h = (uint32_t)strtoul(argv[4], NULL, 10);
		if (w < 64u || h < 64u || w > 16384u || h > 16384u) { fprintf(stderr, "bad dims\n"); return 1; }
		size_t ylen = (size_t)w * (size_t)h;
		uint8_t *y = NULL;
		if (read_y_file(argv[2], w, h, &y) != 0) { fprintf(stderr, "read failed\n"); return 1; }
		struct face2d_template tpl;
		int rc = face2d_extract_template(y, ylen, w, h, w, &tpl);
		free(y);
		if (rc != 0) { fprintf(stderr, "quality/extract failed rc=%d\n", rc); return 1; }

		struct face2d_profile p;
		int lrc = load_profile(&p);
		if (lrc == -ENOENT) {
			face2d_profile_init(&p, true);
		} else if (lrc != 0) {
			fprintf(stderr, "refusing to overwrite corrupt/unreadable profile (err=%d; wipe first)\n", -lrc);
			return 1;
		}
		int cnt = face2d_profile_enroll(&p, &tpl);
		if (cnt < 0 || atomic_write_file(PROFILE_TMP, PROFILE_PATH, &p, sizeof(p)) != 0) {
			fprintf(stderr, "enroll/save failed cnt=%d\n", cnt);
			return 1;
		}
		printf("FACE2D_ENROLLED count=%d mean=%u std=%u\n", cnt, tpl.mean_luma, tpl.std_luma);
		return 0;
	}
	if (strcmp(argv[1], "verify") == 0 && argc == 6) {
		uint32_t w = (uint32_t)strtoul(argv[4], NULL, 10);
		uint32_t h = (uint32_t)strtoul(argv[5], NULL, 10);
		if (w < 64u || h < 64u || w > 16384u || h > 16384u) return 1;
		size_t ylen = (size_t)w * (size_t)h;
		uint8_t *ya = NULL, *yb = NULL;
		if (read_y_file(argv[2], w, h, &ya) != 0 || read_y_file(argv[3], w, h, &yb) != 0) {
			free(ya); free(yb); return 1;
		}
		struct face2d_template ta, tb;
		int ra = face2d_extract_template(ya, ylen, w, h, w, &ta);
		int rb = face2d_extract_template(yb, ylen, w, h, w, &tb);
		free(ya); free(yb);
		if (ra != 0 || rb != 0) { printf("FACE2D_VERIFY matched=0 reason=quality\n"); return 1; }
		struct face2d_profile p;
		int lrc = load_profile(&p);
		if (lrc != 0) {
			printf("FACE2D_VERIFY matched=0 reason=%s\n", (lrc == -ENOENT) ? "not_enrolled" : "corrupt_profile");
			return 1;
		}
		struct face2d_lockout lo;
		load_lockout(&lo);
		struct face2d_match_result res;
		uint32_t now_s = (uint32_t)time(NULL);
		int vrc = face2d_verify_pair_guarded(&p, &ta, &tb, &lo, now_s, &res);
		(void)atomic_write_file(LOCKOUT_TMP, LOCKOUT_PATH, &lo, sizeof(lo));
		if (vrc == -3 || res.locked_out) {
			printf("FACE2D_VERIFY matched=0 locked_out=1 until=%u\n", lo.locked_until_s);
			return 1;
		}
		if (vrc != 0) return 1;
		printf("FACE2D_VERIFY matched=%d live=%d qual=%d cos=%.3f zncc=%.3f mad=%.2f tpl=%d\n",
		       res.matched ? 1 : 0, res.liveness_ok ? 1 : 0, res.quality_ok ? 1 : 0,
		       res.cosine_score, res.zncc_score, res.motion_mad, res.best_template);
		return res.matched ? 0 : 1;
	}
	return 2;
}
