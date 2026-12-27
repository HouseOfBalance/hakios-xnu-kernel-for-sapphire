/*
 * /var/jb/usr/bin/sapphire_hid:
 * Remote touchless HID bridge over SSH/USB for Redmi Note 13 (sapphire) without a working touchscreen.
 * Parses commands via sapphire_touchless.c and injects REAL 24-byte `struct darwin_touch` records
 * directly into `/dev/darwin-touch` (include/board/input.h) which backboardd reads and synthesizes
 * into live IOHIDEvents. Never fakes success when `/dev/darwin-touch` is unavailable.
 */
#include "sapphire_touchless.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct darwin_touch_rec {
	uint64_t time;
	uint32_t type;
	uint32_t finger;
	uint32_t x, y;
};
_Static_assert(sizeof(struct darwin_touch_rec) == 24, "darwin_touch ABI must be 24 bytes");

static int post_rec(int fd, uint32_t type, uint32_t finger, uint32_t x, uint32_t y) {
	struct darwin_touch_rec r = { 0ull, type, finger, x, y };
	ssize_t w = write(fd, &r, sizeof(r));
	return (w == (ssize_t)sizeof(r)) ? 0 : -(errno ? errno : EIO);
}

static int inject_darwin_touch(const struct hid_remote_cmd *c) {
	int fd = open("/dev/darwin-touch", O_WRONLY);
	if (fd < 0) return -errno;
	int rc = 0;
	if (c->kind == HID_CMD_TAP) {
		rc = post_rec(fd, TL_DARWIN_TOUCH_DOWN, 0u, c->x1, c->y1);
		if (rc == 0) { usleep(50000); rc = post_rec(fd, TL_DARWIN_TOUCH_UP, 0u, c->x1, c->y1); }
	} else if (c->kind == HID_CMD_SWIPE || c->kind == HID_CMD_UNLOCK || c->kind == HID_CMD_HOME) {
		rc = post_rec(fd, TL_DARWIN_TOUCH_DOWN, 0u, c->x1, c->y1);
		for (int i = 1; rc == 0 && i <= 12; i++) {
			usleep(16000);
			uint32_t ix = (uint32_t)((int64_t)c->x1 + ((int64_t)c->x2 - (int64_t)c->x1) * i / 12);
			uint32_t iy = (uint32_t)((int64_t)c->y1 + ((int64_t)c->y2 - (int64_t)c->y1) * i / 12);
			rc = post_rec(fd, TL_DARWIN_TOUCH_MOVE, 0u, ix, iy);
		}
		if (rc == 0) { usleep(16000); rc = post_rec(fd, TL_DARWIN_TOUCH_UP, 0u, c->x2, c->y2); }
	} else if (c->kind == HID_CMD_KEY) {
		uint32_t rec = (c->key_mask == SAPPHIRE_BTN_POWER) ? TL_DARWIN_REC_LOCK :
		               (c->key_mask == SAPPHIRE_BTN_VOL_UP) ? TL_DARWIN_REC_VOL_UP : TL_DARWIN_REC_VOL_DOWN;
		rc = post_rec(fd, TL_DARWIN_BTN_DOWN, rec, 0u, 0u);
		if (rc == 0) { usleep(80000); rc = post_rec(fd, TL_DARWIN_BTN_UP, rec, 0u, 0u); }
	} else {
		rc = -EINVAL;
	}
	close(fd);
	return rc;
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: sapphire_hid [--dry-run] unlock | home | tap X Y | swipe X1 Y1 X2 Y2 | key POWER|VOLUP|VOLDOWN\n");
		return 2;
	}
	int dry_run = 0, arg0 = 1;
	if (strcmp(argv[1], "--dry-run") == 0) { dry_run = 1; arg0 = 2; }
	if (arg0 >= argc) return 2;

	char line[160];
	size_t pos = 0;
	for (int i = arg0; i < argc && pos + 2 < sizeof(line); i++) {
		if (i > arg0) line[pos++] = ' ';
		size_t l = strlen(argv[i]);
		if (pos + l + 1 >= sizeof(line)) return 2;
		memcpy(line + pos, argv[i], l);
		pos += l;
	}
	line[pos] = '\0';

	struct hid_remote_cmd cmd;
	int rc = touchless_parse_hid_cmd(line, &cmd);
	if (rc != 0) {
		fprintf(stderr, "SAPPHIRE_HID_REJECT rc=%d cmd=\"%s\"\n", rc, line);
		return 1;
	}
	if (dry_run) {
		printf("SAPPHIRE_HID_PARSED_DRYRUN kind=%d x1=%u y1=%u x2=%u y2=%u key=%u\n",
		       (int)cmd.kind, cmd.x1, cmd.y1, cmd.x2, cmd.y2, cmd.key_mask);
		return 0;
	}
	int irc = inject_darwin_touch(&cmd);
	if (irc != 0) {
		printf("SAPPHIRE_HID_NO_DEV kind=%d err=%d (%s)\n", (int)cmd.kind, -irc, strerror(-irc));
		return 1;
	}
	printf("SAPPHIRE_HID_INJECTED_DEV kind=%d x1=%u y1=%u x2=%u y2=%u key=%u\n",
	       (int)cmd.kind, cmd.x1, cmd.y1, cmd.x2, cmd.y2, cmd.key_mask);
	return 0;
}
