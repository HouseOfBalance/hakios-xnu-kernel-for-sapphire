/*
 * /darwin/bin/sapphire_net_sshd:
 * Launched from configd (via libdarwin-netboot.dylib) with launchd bootstrap_port.
 * Brings up en0 IPv4/default route if DHCP has not already done so, then supervises
 * Dropbear SSH on port 22 at elevated priority (nice -5) and probes loopback port 22.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

/* Darwin XNU bsd/net/route.h ABI (exact 92-byte rt_msghdr, verified by _Static_assert) */
#define RTM_VERSION 5
#define RTM_ADD     0x1
#define RTM_GET     0x4
#define RTF_UP      0x1
#define RTF_GATEWAY 0x2
#define RTF_STATIC  0x800
#define RTA_DST     0x1
#define RTA_GATEWAY 0x2
#define RTA_NETMASK 0x4

struct darwin_rt_metrics {
	uint32_t rmx_locks, rmx_mtu, rmx_hopcount;
	int32_t  rmx_expire;
	uint32_t rmx_recvpipe, rmx_sendpipe, rmx_ssthresh, rmx_rtt, rmx_rttvar, rmx_pksent, rmx_state;
	uint32_t rmx_filler[3];
};
struct darwin_rt_msghdr {
	uint16_t rtm_msglen;
	uint8_t  rtm_version;
	uint8_t  rtm_type;
	uint16_t rtm_index;
	int32_t  rtm_flags;
	int32_t  rtm_addrs;
	int32_t  rtm_pid;
	int32_t  rtm_seq;
	int32_t  rtm_errno;
	int32_t  rtm_use;
	uint32_t rtm_inits;
	struct darwin_rt_metrics rtm_rmx;
};
_Static_assert(sizeof(struct darwin_rt_msghdr) == 92, "rt_msghdr ABI must be 92 bytes");

struct in_aliasreq_local {
	char                ifra_name[IFNAMSIZ];
	struct sockaddr_in  ifra_addr;
	struct sockaddr_in  ifra_broadaddr;
	struct sockaddr_in  ifra_mask;
};
#ifndef SIOCAIFADDR
#define SIOCAIFADDR _IOW('i', 26, struct in_aliasreq_local)
#endif

static void say(const char *fmt, ...) {
	char buf[448];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		(void)write(fd, buf, (size_t)n);
		close(fd);
	}
}

static bool get_en0_ipv4(char ip_out[32]) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return false;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, "en0", sizeof(ifr.ifr_name) - 1);
	bool ok = false;
	if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
		struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
		if (sin->sin_addr.s_addr != 0) {
			if (ip_out) inet_ntop(AF_INET, &sin->sin_addr, ip_out, 32);
			ok = true;
		}
	}
	close(fd);
	return ok;
}

static void verify_default_route(const char *tag) {
	int rfd = socket(PF_ROUTE, SOCK_RAW, AF_INET);
	if (rfd < 0) {
		say("sapphire: rt_get(%s) socket failed errno=%d\n", tag, errno);
		return;
	}
	struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
	setsockopt(rfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	struct {
		struct darwin_rt_msghdr hdr;
		struct sockaddr_in dst;
	} req;
	memset(&req, 0, sizeof(req));
	req.hdr.rtm_msglen = sizeof(req);
	req.hdr.rtm_version = RTM_VERSION;
	req.hdr.rtm_type = RTM_GET;
	req.hdr.rtm_flags = RTF_UP | RTF_GATEWAY;
	req.hdr.rtm_addrs = RTA_DST;
	req.hdr.rtm_pid = getpid();
	req.hdr.rtm_seq = 42;
	req.dst.sin_len = sizeof(struct sockaddr_in);
	req.dst.sin_family = AF_INET;
	req.dst.sin_addr.s_addr = inet_addr("1.1.1.1");
	ssize_t wrc = write(rfd, &req, sizeof(req));
	int werr = errno;
	if (wrc != (ssize_t)sizeof(req)) {
		say("sapphire: rt_get(%s) write=%zd errno=%d\n", tag, wrc, werr);
		close(rfd);
		return;
	}
	uint8_t buf[512];
	for (int i = 0; i < 8; i++) {
		ssize_t n = read(rfd, buf, sizeof(buf));
		if (n < (ssize_t)sizeof(struct darwin_rt_msghdr)) break;
		const struct darwin_rt_msghdr *h = (const struct darwin_rt_msghdr *)buf;
		if (h->rtm_pid == req.hdr.rtm_pid && h->rtm_seq == req.hdr.rtm_seq) {
			char gw[32] = "-";
			if ((h->rtm_addrs & RTA_GATEWAY) && n >= (ssize_t)(sizeof(*h) + 32)) {
				const struct sockaddr_in *g = (const struct sockaddr_in *)(buf + sizeof(*h) + 16);
				if (g->sin_family == AF_INET) inet_ntop(AF_INET, &g->sin_addr, gw, sizeof(gw));
			}
			say("sapphire: rt_get(%s) idx=%u flags=0x%x errno=%d gw=%s\n",
			    tag, (unsigned)h->rtm_index, (unsigned)h->rtm_flags, h->rtm_errno, gw);
			break;
		}
	}
	close(rfd);
}

static bool configure_en0_static(void) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		say("sapphire: net_sshd socket failed errno=%d\n", errno);
		return false;
	}
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, "en0", sizeof(ifr.ifr_name) - 1);
	if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) {
		ifr.ifr_flags |= (IFF_UP | IFF_RUNNING);
		(void)ioctl(fd, SIOCSIFFLAGS, &ifr);
	}

	struct in_aliasreq_local ifra;
	memset(&ifra, 0, sizeof(ifra));
	strncpy(ifra.ifra_name, "en0", sizeof(ifra.ifra_name) - 1);
	ifra.ifra_addr.sin_len = sizeof(struct sockaddr_in);
	ifra.ifra_addr.sin_family = AF_INET;
	ifra.ifra_addr.sin_addr.s_addr = inet_addr("10.0.2.15");
	ifra.ifra_broadaddr.sin_len = sizeof(struct sockaddr_in);
	ifra.ifra_broadaddr.sin_family = AF_INET;
	ifra.ifra_broadaddr.sin_addr.s_addr = inet_addr("10.0.2.255");
	ifra.ifra_mask.sin_len = sizeof(struct sockaddr_in);
	ifra.ifra_mask.sin_family = AF_INET;
	ifra.ifra_mask.sin_addr.s_addr = inet_addr("255.255.255.0");
	int rc = ioctl(fd, SIOCAIFADDR, &ifra);
	int saved = errno;
	close(fd);
	if (rc != 0 && saved != EEXIST) {
		say("sapphire: net_sshd SIOCAIFADDR en0 failed errno=%d\n", saved);
		return false;
	}

	int rfd = socket(PF_ROUTE, SOCK_RAW, AF_INET);
	if (rfd < 0) {
		say("sapphire: net_sshd PF_ROUTE socket failed errno=%d\n", errno);
	} else {
		struct {
			struct darwin_rt_msghdr hdr;
			struct sockaddr_in dst;
			struct sockaddr_in gw;
			struct sockaddr_in mask;
		} msg;
		memset(&msg, 0, sizeof(msg));
		msg.hdr.rtm_msglen = sizeof(msg);
		msg.hdr.rtm_version = RTM_VERSION;
		msg.hdr.rtm_type = RTM_ADD;
		msg.hdr.rtm_flags = RTF_UP | RTF_GATEWAY | RTF_STATIC;
		msg.hdr.rtm_addrs = RTA_DST | RTA_GATEWAY | RTA_NETMASK;
		msg.hdr.rtm_pid = getpid();
		msg.hdr.rtm_seq = 1;
		msg.dst.sin_len = sizeof(struct sockaddr_in);
		msg.dst.sin_family = AF_INET;
		msg.gw.sin_len = sizeof(struct sockaddr_in);
		msg.gw.sin_family = AF_INET;
		msg.gw.sin_addr.s_addr = inet_addr("10.0.2.2");
		msg.mask.sin_len = sizeof(struct sockaddr_in);
		msg.mask.sin_family = AF_INET;
		errno = 0;
		ssize_t wrc = write(rfd, &msg, sizeof(msg));
		int werr = errno;
		say("sapphire: net_sshd PF_ROUTE RTM_ADD rfd=%d wrc=%zd/%zu errno=%d\n", rfd, wrc, sizeof(msg), werr);
		close(rfd);
	}
	verify_default_route("after_static");
	return true;
}

int main(int argc, char **argv) {
	bool from_launchd = (argc > 1 && strcmp(argv[1], "--from-launchd") == 0);
	(void)setsid();
	(void)setpriority(PRIO_PROCESS, 0, -5);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);

	int confd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (confd >= 0) {
		dup2(confd, STDOUT_FILENO);
		dup2(confd, STDERR_FILENO);
		if (confd > 2) close(confd);
	}


	unsigned idx = 0;
	for (int i = 0; i < 60; i++) {
		idx = if_nametoindex("en0");
		if (idx != 0) break;
		usleep(500000);
	}
	if (idx == 0) {
		say("sapphire: net_sshd ERROR en0 never appeared\n");
		return 1;
	}

	char ip[32] = "";
	bool had_dhcp = get_en0_ipv4(ip);
	if (had_dhcp) {
		say("sapphire: net_sshd en0 idx=%u dhcp_ok=1 ip=%s from_launchd=%d\n", idx, ip, from_launchd ? 1 : 0);
		verify_default_route("dhcp");
	} else {
		bool st_ok = configure_en0_static();
		(void)get_en0_ipv4(ip);
		say("sapphire: net_sshd en0 idx=%u static_ok=%d ip=%s from_launchd=%d\n", idx, st_ok ? 1 : 0, ip[0] ? ip : "?", from_launchd ? 1 : 0);
	}

	struct stat kst;
	int krc = stat("/darwin/etc/ssh/dropbear_ed25519_host_key", &kst);
	say("sapphire: net_sshd host_key rc=%d sz=%lld mode=%o uid=%u\n",
	    krc, krc == 0 ? (long long)kst.st_size : -1LL, krc == 0 ? (unsigned)(kst.st_mode & 0777) : 0u,
	    krc == 0 ? (unsigned)kst.st_uid : 999u);

	char *db_argv[] = {
		"/darwin/bin/dropbear", "-F", "-s",
		"-p", "0.0.0.0:22",
		"-P", "/private/var/run/dropbear.pid",
		"-r", "/darwin/etc/ssh/dropbear_ed25519_host_key",
		"-D", "/darwin/etc/ssh",
		NULL,
	};
	char *db_env[] = {
		"PATH=/darwin/bin:/var/jb/usr/bin:/usr/bin:/bin:/usr/sbin:/sbin",
		"HOME=/private/var/root",
		"SHELL=/darwin/bin/sh",
		NULL,
	};

	for (int attempt = 0; attempt < 60; attempt++) {
		pid_t child = fork();
		if (child == 0) {
			(void)setpriority(PRIO_PROCESS, 0, -5);
			execve("/darwin/bin/dropbear", db_argv, db_env);
			say("sapphire: net_sshd execve dropbear failed errno=%d\n", errno);
			_exit(127);
		}
		if (child > 0) {
			/* Probe local TCP port 22 up to 180 x 0.5s = 90s until Dropbear is ACTUALLY listening */
			bool listening = false;
			int last_err = 0;
			for (int p = 0; p < 180; p++) {
				int st_chk = 0;
				if (waitpid(child, &st_chk, WNOHANG) == child) {
					say("sapphire: net_sshd dropbear exited early status=0x%x\n", st_chk);
					child = -1;
					break;
				}
				int s = socket(AF_INET, SOCK_STREAM, 0);
				if (s >= 0) {
					struct sockaddr_in sa;
					memset(&sa, 0, sizeof(sa));
					sa.sin_len = sizeof(sa);
					sa.sin_family = AF_INET;
					sa.sin_port = htons(22);
					sa.sin_addr.s_addr = inet_addr("127.0.0.1");
					if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
						listening = true;
						close(s);
						break;
					}
					last_err = errno;
					close(s);
				}
				usleep(500000);
			}
			if (listening) {
				say("sapphire: SSHD_READY en0=%s port=22 from_launchd=%d listening=1 attempt=%d\n",
				    ip[0] ? ip : "10.0.2.15", from_launchd ? 1 : 0, attempt);
			} else if (child > 0) {
				say("sapphire: net_sshd probe timeout after 90s last_errno=%d (dropbear pid=%d still alive)\n",
				    last_err, (int)child);
			}
			if (child > 0) {
				int st = 0;
				(void)waitpid(child, &st, 0);
				say("sapphire: net_sshd dropbear exited status=0x%x, restarting in 4s\n", st);
			}
		}
		sleep(4);
	}
	return 0;
}
