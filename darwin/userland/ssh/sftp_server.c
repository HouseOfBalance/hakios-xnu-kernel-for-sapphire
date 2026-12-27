/*
 * Minimal POSIX SFTP v3 server (/darwin/libexec/sftp-server) for iOS 27.2 Dropbear SSH.
 * Speaks draft-ietf-secsh-filexfer-02 over stdin/stdout with full root filesystem access
 * (/, /private/var, /var/jb, /Applications, /System, logs) for sftp, OpenSSH 9+ scp, WinSCP,
 * Cyberduck, FileZilla, and asyncssh.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define SFTP_VERSION 3
#define MAX_PKT      (256u * 1024u)
#define MAX_HANDLES  64

enum {
	SSH_FXP_INIT           = 1,
	SSH_FXP_VERSION        = 2,
	SSH_FXP_OPEN           = 3,
	SSH_FXP_CLOSE          = 4,
	SSH_FXP_READ           = 5,
	SSH_FXP_WRITE          = 6,
	SSH_FXP_LSTAT          = 7,
	SSH_FXP_FSTAT          = 8,
	SSH_FXP_SETSTAT        = 9,
	SSH_FXP_FSETSTAT       = 10,
	SSH_FXP_OPENDIR        = 11,
	SSH_FXP_READDIR        = 12,
	SSH_FXP_REMOVE         = 13,
	SSH_FXP_MKDIR          = 14,
	SSH_FXP_RMDIR          = 15,
	SSH_FXP_REALPATH       = 16,
	SSH_FXP_STAT           = 17,
	SSH_FXP_RENAME         = 18,
	SSH_FXP_READLINK       = 19,
	SSH_FXP_STATUS         = 101,
	SSH_FXP_HANDLE         = 102,
	SSH_FXP_DATA           = 103,
	SSH_FXP_NAME           = 104,
	SSH_FXP_ATTRS          = 105,
};

enum {
	SSH_FX_OK                = 0,
	SSH_FX_EOF               = 1,
	SSH_FX_NO_SUCH_FILE      = 2,
	SSH_FX_PERMISSION_DENIED = 3,
	SSH_FX_FAILURE           = 4,
	SSH_FX_BAD_MESSAGE       = 5,
	SSH_FX_OP_UNSUPPORTED    = 8,
};

enum {
	SSH_FILEXFER_ATTR_SIZE        = 0x00000001u,
	SSH_FILEXFER_ATTR_UIDGID      = 0x00000002u,
	SSH_FILEXFER_ATTR_PERMISSIONS = 0x00000004u,
	SSH_FILEXFER_ATTR_ACMODTIME   = 0x00000008u,
};

enum {
	SSH_FXF_READ   = 0x00000001u,
	SSH_FXF_WRITE  = 0x00000002u,
	SSH_FXF_APPEND = 0x00000004u,
	SSH_FXF_CREAT  = 0x00000008u,
	SSH_FXF_TRUNC  = 0x00000010u,
	SSH_FXF_EXCL   = 0x00000020u,
};

struct handle {
	bool used;
	bool is_dir;
	int fd;
	DIR *dir;
	char path[PATH_MAX];
};

static struct handle handles[MAX_HANDLES];
static uint8_t inbuf[MAX_PKT];
static uint8_t outbuf[MAX_PKT + 64u];

static bool read_all(int fd, void *dst, size_t n) {
	uint8_t *p = dst;
	while (n > 0) {
		ssize_t r = read(fd, p, n);
		if (r < 0) {
			if (errno == EINTR) continue;
			return false;
		}
		if (r == 0) return false;
		p += (size_t)r;
		n -= (size_t)r;
	}
	return true;
}

static bool write_all(int fd, const void *src, size_t n) {
	const uint8_t *p = src;
	while (n > 0) {
		ssize_t w = write(fd, p, n);
		if (w < 0) {
			if (errno == EINTR) continue;
			return false;
		}
		p += (size_t)w;
		n -= (size_t)w;
	}
	return true;
}

struct rbuf { const uint8_t *p; size_t len, pos; };
struct wbuf { uint8_t *p; size_t cap, pos; };

static bool get_u8(struct rbuf *r, uint8_t *v) {
	if (r->pos + 1 > r->len) return false;
	*v = r->p[r->pos++];
	return true;
}
static bool get_u32(struct rbuf *r, uint32_t *v) {
	if (r->pos + 4 > r->len) return false;
	const uint8_t *p = r->p + r->pos;
	*v = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
	r->pos += 4;
	return true;
}
static bool get_u64(struct rbuf *r, uint64_t *v) {
	uint32_t hi, lo;
	if (!get_u32(r, &hi) || !get_u32(r, &lo)) return false;
	*v = ((uint64_t)hi << 32) | lo;
	return true;
}
static bool get_str(struct rbuf *r, char *dst, size_t cap) {
	uint32_t n;
	if (!get_u32(r, &n) || r->pos + n > r->len || n + 1 > cap) return false;
	memcpy(dst, r->p + r->pos, n);
	dst[n] = '\0';
	r->pos += n;
	return true;
}

static void put_u8(struct wbuf *w, uint8_t v) {
	if (w->pos + 1 <= w->cap) w->p[w->pos++] = v;
}
static void put_u32(struct wbuf *w, uint32_t v) {
	if (w->pos + 4 <= w->cap) {
		w->p[w->pos++] = (uint8_t)(v >> 24);
		w->p[w->pos++] = (uint8_t)(v >> 16);
		w->p[w->pos++] = (uint8_t)(v >> 8);
		w->p[w->pos++] = (uint8_t)v;
	}
}
static void put_u64(struct wbuf *w, uint64_t v) {
	put_u32(w, (uint32_t)(v >> 32));
	put_u32(w, (uint32_t)v);
}
static void put_bytes(struct wbuf *w, const void *src, uint32_t n) {
	put_u32(w, n);
	if (w->pos + n <= w->cap) {
		memcpy(w->p + w->pos, src, n);
		w->pos += n;
	}
}
static void put_str(struct wbuf *w, const char *s) {
	put_bytes(w, s, (uint32_t)strlen(s));
}
static void put_attrs(struct wbuf *w, const struct stat *st) {
	put_u32(w, SSH_FILEXFER_ATTR_SIZE | SSH_FILEXFER_ATTR_UIDGID |
	           SSH_FILEXFER_ATTR_PERMISSIONS | SSH_FILEXFER_ATTR_ACMODTIME);
	put_u64(w, (uint64_t)st->st_size);
	put_u32(w, (uint32_t)st->st_uid);
	put_u32(w, (uint32_t)st->st_gid);
	put_u32(w, (uint32_t)st->st_mode);
	put_u32(w, (uint32_t)st->st_atime);
	put_u32(w, (uint32_t)st->st_mtime);
}

static void send_pkt(struct wbuf *w) {
	uint32_t body_len = (uint32_t)(w->pos - 4u);
	w->p[0] = (uint8_t)(body_len >> 24);
	w->p[1] = (uint8_t)(body_len >> 16);
	w->p[2] = (uint8_t)(body_len >> 8);
	w->p[3] = (uint8_t)body_len;
	(void)write_all(STDOUT_FILENO, w->p, w->pos);
}

static uint32_t errno_to_fx(int e) {
	if (e == 0) return SSH_FX_OK;
	if (e == ENOENT || e == ENOTDIR) return SSH_FX_NO_SUCH_FILE;
	if (e == EACCES || e == EPERM) return SSH_FX_PERMISSION_DENIED;
	return SSH_FX_FAILURE;
}

static void send_status(uint32_t id, uint32_t code, const char *msg) {
	struct wbuf w = { outbuf, sizeof(outbuf), 4 };
	put_u8(&w, SSH_FXP_STATUS);
	put_u32(&w, id);
	put_u32(&w, code);
	put_str(&w, msg ? msg : "");
	put_str(&w, "");
	send_pkt(&w);
}

static int alloc_handle(void) {
	for (int i = 0; i < MAX_HANDLES; i++) {
		if (!handles[i].used) {
			memset(&handles[i], 0, sizeof(handles[i]));
			handles[i].used = true;
			handles[i].fd = -1;
			return i;
		}
	}
	return -1;
}

static struct handle *lookup_handle(struct rbuf *r) {
	char hs[16];
	if (!get_str(r, hs, sizeof(hs))) return NULL;
	char *end = NULL;
	long idx = strtol(hs, &end, 10);
	if (!end || *end != '\0' || idx < 0 || idx >= MAX_HANDLES || !handles[idx].used) return NULL;
	return &handles[idx];
}

static void skip_attrs(struct rbuf *r, uint32_t *mode_out) {
	uint32_t flags = 0;
	if (!get_u32(r, &flags)) return;
	if (flags & SSH_FILEXFER_ATTR_SIZE) { uint64_t x; (void)get_u64(r, &x); }
	if (flags & SSH_FILEXFER_ATTR_UIDGID) { uint32_t u, g; (void)get_u32(r, &u); (void)get_u32(r, &g); }
	if (flags & SSH_FILEXFER_ATTR_PERMISSIONS) {
		uint32_t m = 0644;
		if (get_u32(r, &m) && mode_out) *mode_out = m;
	}
	if (flags & SSH_FILEXFER_ATTR_ACMODTIME) { uint32_t a, m; (void)get_u32(r, &a); (void)get_u32(r, &m); }
}

int main(void) {
	for (;;) {
		uint8_t hdr[4];
		if (!read_all(STDIN_FILENO, hdr, 4)) break;
		uint32_t len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
		if (len == 0 || len > MAX_PKT) break;
		if (!read_all(STDIN_FILENO, inbuf, len)) break;

		struct rbuf r = { inbuf, len, 0 };
		uint8_t type = 0;
		if (!get_u8(&r, &type)) break;

		if (type == SSH_FXP_INIT) {
			uint32_t ver = 0;
			(void)get_u32(&r, &ver);
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_VERSION);
			put_u32(&w, SFTP_VERSION);
			send_pkt(&w);
			continue;
		}

		uint32_t id = 0;
		if (!get_u32(&r, &id)) continue;

		if (type == SSH_FXP_REALPATH) {
			char req[PATH_MAX], res[PATH_MAX];
			if (!get_str(&r, req, sizeof(req))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			const char *target = (req[0] == '\0' || strcmp(req, ".") == 0) ? "/" : req;
			const char *outp = realpath(target, res) ? res : target;
			struct stat st;
			if (stat(outp, &st) != 0) memset(&st, 0, sizeof(st));
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_NAME);
			put_u32(&w, id);
			put_u32(&w, 1);
			put_str(&w, outp);
			put_str(&w, outp);
			put_attrs(&w, &st);
			send_pkt(&w);
		} else if (type == SSH_FXP_STAT || type == SSH_FXP_LSTAT) {
			char path[PATH_MAX];
			struct stat st;
			if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			int rc = (type == SSH_FXP_LSTAT) ? lstat(path, &st) : stat(path, &st);
			if (rc != 0) { send_status(id, errno_to_fx(errno), strerror(errno)); continue; }
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_ATTRS);
			put_u32(&w, id);
			put_attrs(&w, &st);
			send_pkt(&w);
		} else if (type == SSH_FXP_FSTAT) {
			struct handle *h = lookup_handle(&r);
			struct stat st;
			if (!h || h->is_dir || fstat(h->fd, &st) != 0) {
				send_status(id, h ? errno_to_fx(errno) : SSH_FX_FAILURE, "fstat failed");
				continue;
			}
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_ATTRS);
			put_u32(&w, id);
			put_attrs(&w, &st);
			send_pkt(&w);
		} else if (type == SSH_FXP_OPEN) {
			char path[PATH_MAX];
			uint32_t pflags = 0, mode = 0644;
			if (!get_str(&r, path, sizeof(path)) || !get_u32(&r, &pflags)) {
				send_status(id, SSH_FX_BAD_MESSAGE, "bad open");
				continue;
			}
			skip_attrs(&r, &mode);
			int oflags = 0;
			if ((pflags & SSH_FXF_READ) && (pflags & SSH_FXF_WRITE)) oflags = O_RDWR;
			else if (pflags & SSH_FXF_WRITE) oflags = O_WRONLY;
			else oflags = O_RDONLY;
			if (pflags & SSH_FXF_APPEND) oflags |= O_APPEND;
			if (pflags & SSH_FXF_CREAT) oflags |= O_CREAT;
			if (pflags & SSH_FXF_TRUNC) oflags |= O_TRUNC;
			if (pflags & SSH_FXF_EXCL) oflags |= O_EXCL;
			int idx = alloc_handle();
			if (idx < 0) { send_status(id, SSH_FX_FAILURE, "too many handles"); continue; }
			int fd = open(path, oflags, (mode_t)(mode & 07777u));
			if (fd < 0) { handles[idx].used = false; send_status(id, errno_to_fx(errno), strerror(errno)); continue; }
			handles[idx].fd = fd;
			snprintf(handles[idx].path, sizeof(handles[idx].path), "%s", path);
			char hs[16];
			snprintf(hs, sizeof(hs), "%d", idx);
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_HANDLE);
			put_u32(&w, id);
			put_str(&w, hs);
			send_pkt(&w);
		} else if (type == SSH_FXP_READ) {
			struct handle *h = lookup_handle(&r);
			uint64_t off = 0;
			uint32_t want = 0;
			if (!h || h->is_dir || !get_u64(&r, &off) || !get_u32(&r, &want)) {
				send_status(id, SSH_FX_FAILURE, "bad read");
				continue;
			}
			if (want > 65536u) want = 65536u;
			uint8_t *dst = outbuf + 13u; /* 4 len + 1 type + 4 id + 4 data_len */
			ssize_t got = pread(h->fd, dst, want, (off_t)off);
			if (got < 0) { send_status(id, errno_to_fx(errno), strerror(errno)); continue; }
			if (got == 0) { send_status(id, SSH_FX_EOF, "EOF"); continue; }
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_DATA);
			put_u32(&w, id);
			put_u32(&w, (uint32_t)got);
			w.pos += (size_t)got;
			send_pkt(&w);
		} else if (type == SSH_FXP_WRITE) {
			struct handle *h = lookup_handle(&r);
			uint64_t off = 0;
			uint32_t n = 0;
			if (!h || h->is_dir || !get_u64(&r, &off) || !get_u32(&r, &n) || r.pos + n > r.len) {
				send_status(id, SSH_FX_BAD_MESSAGE, "bad write");
				continue;
			}
			ssize_t put = pwrite(h->fd, r.p + r.pos, n, (off_t)off);
			if (put < 0 || (uint32_t)put != n) {
				send_status(id, errno_to_fx(errno), strerror(errno));
			} else {
				send_status(id, SSH_FX_OK, "OK");
			}
		} else if (type == SSH_FXP_OPENDIR) {
			char path[PATH_MAX];
			if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			int idx = alloc_handle();
			if (idx < 0) { send_status(id, SSH_FX_FAILURE, "too many handles"); continue; }
			DIR *d = opendir(path);
			if (!d) { handles[idx].used = false; send_status(id, errno_to_fx(errno), strerror(errno)); continue; }
			handles[idx].is_dir = true;
			handles[idx].dir = d;
			snprintf(handles[idx].path, sizeof(handles[idx].path), "%s", path);
			char hs[16];
			snprintf(hs, sizeof(hs), "%d", idx);
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_HANDLE);
			put_u32(&w, id);
			put_str(&w, hs);
			send_pkt(&w);
		} else if (type == SSH_FXP_READDIR) {
			struct handle *h = lookup_handle(&r);
			if (!h || !h->is_dir) { send_status(id, SSH_FX_FAILURE, "bad dir handle"); continue; }
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_NAME);
			put_u32(&w, id);
			size_t cnt_pos = w.pos;
			put_u32(&w, 0);
			uint32_t cnt = 0;
			struct dirent *de;
			while (cnt < 64 && w.pos + 1024 < w.cap && (de = readdir(h->dir)) != NULL) {
				char full[PATH_MAX];
				struct stat st;
				snprintf(full, sizeof(full), "%s/%s", h->path, de->d_name);
				if (lstat(full, &st) != 0) memset(&st, 0, sizeof(st));
				put_str(&w, de->d_name);
				put_str(&w, de->d_name);
				put_attrs(&w, &st);
				cnt++;
			}
			if (cnt == 0) {
				send_status(id, SSH_FX_EOF, "EOF");
			} else {
				outbuf[cnt_pos + 0] = (uint8_t)(cnt >> 24);
				outbuf[cnt_pos + 1] = (uint8_t)(cnt >> 16);
				outbuf[cnt_pos + 2] = (uint8_t)(cnt >> 8);
				outbuf[cnt_pos + 3] = (uint8_t)cnt;
				send_pkt(&w);
			}
		} else if (type == SSH_FXP_CLOSE) {
			struct handle *h = lookup_handle(&r);
			if (!h) { send_status(id, SSH_FX_FAILURE, "bad handle"); continue; }
			if (h->is_dir && h->dir) closedir(h->dir);
			else if (h->fd >= 0) close(h->fd);
			h->used = false;
			send_status(id, SSH_FX_OK, "OK");
		} else if (type == SSH_FXP_REMOVE) {
			char path[PATH_MAX];
			if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			send_status(id, unlink(path) == 0 ? SSH_FX_OK : errno_to_fx(errno), "remove");
		} else if (type == SSH_FXP_MKDIR) {
			char path[PATH_MAX];
			uint32_t mode = 0755;
			if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			skip_attrs(&r, &mode);
			send_status(id, mkdir(path, (mode_t)(mode & 07777u)) == 0 ? SSH_FX_OK : errno_to_fx(errno), "mkdir");
		} else if (type == SSH_FXP_RMDIR) {
			char path[PATH_MAX];
			if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			send_status(id, rmdir(path) == 0 ? SSH_FX_OK : errno_to_fx(errno), "rmdir");
		} else if (type == SSH_FXP_RENAME) {
			char oldp[PATH_MAX], newp[PATH_MAX];
			if (!get_str(&r, oldp, sizeof(oldp)) || !get_str(&r, newp, sizeof(newp))) {
				send_status(id, SSH_FX_BAD_MESSAGE, "bad rename");
				continue;
			}
			send_status(id, rename(oldp, newp) == 0 ? SSH_FX_OK : errno_to_fx(errno), "rename");
		} else if (type == SSH_FXP_SETSTAT || type == SSH_FXP_FSETSTAT) {
			char path[PATH_MAX];
			struct handle *h = NULL;
			uint32_t mode = 0;
			if (type == SSH_FXP_SETSTAT) {
				if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			} else {
				h = lookup_handle(&r);
				if (!h || h->is_dir) { send_status(id, SSH_FX_FAILURE, "bad handle"); continue; }
			}
			skip_attrs(&r, &mode);
			int rc = 0;
			if (mode != 0) rc = (type == SSH_FXP_SETSTAT) ? chmod(path, (mode_t)(mode & 07777u)) : fchmod(h->fd, (mode_t)(mode & 07777u));
			send_status(id, rc == 0 ? SSH_FX_OK : errno_to_fx(errno), "setstat");
		} else if (type == SSH_FXP_READLINK) {
			char path[PATH_MAX], dst[PATH_MAX];
			if (!get_str(&r, path, sizeof(path))) { send_status(id, SSH_FX_BAD_MESSAGE, "bad path"); continue; }
			ssize_t n = readlink(path, dst, sizeof(dst) - 1);
			if (n < 0) { send_status(id, errno_to_fx(errno), strerror(errno)); continue; }
			dst[n] = '\0';
			struct stat st;
			memset(&st, 0, sizeof(st));
			struct wbuf w = { outbuf, sizeof(outbuf), 4 };
			put_u8(&w, SSH_FXP_NAME);
			put_u32(&w, id);
			put_u32(&w, 1);
			put_str(&w, dst);
			put_str(&w, dst);
			put_attrs(&w, &st);
			send_pkt(&w);
		} else {
			send_status(id, SSH_FX_OP_UNSUPPORTED, "unsupported");
		}
	}
	return 0;
}
