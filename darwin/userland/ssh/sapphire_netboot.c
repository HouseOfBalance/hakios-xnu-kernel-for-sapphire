/*
 * /darwin/lib/libdarwin-netboot.dylib (SB25b) -- injected into configd (UID 0, launchd bootstrap_port).
 * FIXES SB25a recursion bug caught by Codex:
 *   1. Runs ONLY inside actual process named "configd" (getprogname() check!).
 *   2. Strips DYLD_INSERT_LIBRARIES from child envp so sapphire_net_sshd / dropbear NEVER inherit it!
 *   3. Acquires atomic lockfile /private/var/run/sapphire_netboot.lock (O_CREAT|O_EXCL) -> guaranteed
 *      exactly ONE spawn and ONE Dropbear owner on port 22!
 */
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <pthread.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;

static void say(const char *fmt, ...) {
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) { (void)write(fd, buf, (size_t)n); close(fd); }
}

static void *netboot_thread(void *arg) {
	(void)arg;
	(void)mkdir("/private/var/run", 0755);
	int lfd = open("/private/var/run/sapphire_netboot.lock", O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (lfd < 0) {
		say("sapphire: netboot lock already held (pid=%d errno=%d) -> skipping duplicate spawn\n", getpid(), errno);
		return NULL;
	}
	char pidbuf[32];
	int pn = snprintf(pidbuf, sizeof(pidbuf), "%d\n", getpid());
	if (pn > 0) (void)write(lfd, pidbuf, (size_t)pn);
	close(lfd);

	say("sapphire: netboot single-owner active inside configd pid=%d uid=%u\n", getpid(), (unsigned)getuid());
	for (int i = 0; i < 40; i++) {
		if (if_nametoindex("en0") != 0) break;
		usleep(250000);
	}
	sleep(2);

	/* Build sanitized child envp with DYLD_INSERT_LIBRARIES stripped */
	char *clean_env[64];
	int ne = 0;
	if (environ) {
		for (int i = 0; environ[i] && ne < 62; i++) {
			if (strncmp(environ[i], "DYLD_INSERT_LIBRARIES=", 22) == 0) continue;
			clean_env[ne++] = environ[i];
		}
	}
	clean_env[ne] = NULL;

	char *sshd_argv[] = { "/darwin/bin/sapphire_net_sshd", "--from-launchd", NULL };
	pid_t spid = -1;
	int rc = posix_spawn(&spid, sshd_argv[0], NULL, NULL, sshd_argv, clean_env);
	say("sapphire: netboot spawned sapphire_net_sshd rc=%d pid=%d (clean_env=%d)\n", rc, (int)spid, ne);
	return NULL;
}

__attribute__((constructor))
static void netboot_init(void) {
	const char *prog = getprogname();
	if (!prog || strcmp(prog, "configd") != 0) return;
	pthread_t th;
	if (pthread_create(&th, NULL, netboot_thread, NULL) == 0) {
		pthread_detach(th);
	}
}
