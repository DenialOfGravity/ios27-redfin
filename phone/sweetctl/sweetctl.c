/*
 * sweetctl (ws-n-ctl): the root helper behind SweetControl.app. Installed setuid root:
 *   files put out/sweetctl /var/local/bin/sweetctl 755, then on the phone: toybox chown root:wheel ... && chmod 4755 ...
 * The app runs as mobile; every write goes through here. `sweetctl id` shows whether setuid took (euid 0).
 *
 *   sweetctl id                          uid/euid (setuid check)
 *   sweetctl get NAME                    any sysctl (int, quad or string)
 *   sweetctl set NAME VALUE              kern.sweet_* only
 *   sweetctl kv-get FILE KEY             KEY=VALUE files (mtl2-env, mtl2-live, wland.conf, sweethud, ...)
 *   sweetctl kv-set FILE KEY VALUE       replaces the KEY= line or appends one
 *   sweetctl kv-del FILE KEY             removes the KEY= line(s)
 *   sweetctl flag FILE 0|1               1 = create (empty, kept if present), 0 = remove
 *   sweetctl size FILE N                 a file of N zero bytes (SweetSB's size flags); N < 0 removes it
 *   sweetctl write FILE TEXT             whole file = TEXT + newline ("" = empty file)
 *   sweetctl cat FILE                    print a file
 *   sweetctl kill NAME [SIG]             signal every process whose p_comm is NAME (default 9); launchd restarts jobs.
 *                                        Notes the kill in /var/local/hmetal/intent/NAME first: a restart on purpose,
 *                                        not counted by the Metal dispatcher's crash trip (ws-hm-fallback)
 *   sweetctl respring                    kill -9 SpringBoard
 *   sweetctl render                      kill -9 backboardd (render server: Metal env, CA env; SpringBoard and apps follow)
 *   sweetctl userspace-reboot            reboot3(RB2_USERREBOOT): all of userland again, same kernel, live sysctls kept
 *   sweetctl reboot                      full reboot (the RAM-booted image is gone: fastboot boot it again)
 *   sweetctl boot-set NAME VALUE         remember a kern.sweet_* value in /var/local/sweetctl/boot.conf
 *   sweetctl boot-del NAME | boot-list
 *   sweetctl boot-apply [--once]         set every boot.conf value now (--once: only once per kernel boot;
 *                                        SweetFPS.dylib runs it from SpringBoard at every SpringBoard start)
 *   sweetctl canvas [320|360|375|390 | W H] [--render]
 *                                        read or set logical canvas via IOMobileFramebufferSetCanvasSize (sel 53);
 *                                        --render atomically restarts backboardd right after applying
 *   sweetctl corners [0|1]               read or set DMA2 SmartDMA hardware rounded corners (p scanout corners 0|1)
 *
 * FILE must be under /var/local/ (no ".."). The first change to a file copies it to FILE.pre-sweetctl (or makes
 * FILE.pre-sweetctl-absent when it did not exist); every change is one line in /var/local/sweetctl/changes.log.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DIR_LOCAL	"/var/local/"
#define ROOT_LOCAL	"/private/var/local"
#define DIR_CTL		"/var/local/sweetctl"
#define BOOT_CONF	DIR_CTL "/boot.conf"
#define CHANGES_LOG	DIR_CTL "/changes.log"
#define BOOT_MARK	DIR_CTL "/boot.mark"
#define CORNERS_MARK	DIR_CTL "/corners.mark"
#define POKE_PORT	5141
#define IOMFB_GET_SIZE	8
#define IOMFB_SET_CANVAS 53
#define MAXF		(256 * 1024)
#define MAX_SIZE_FILE	(1024 * 1024)
#define LEAF_MAX	200

static int
die(const char *fmt, const char *a)
{
	fprintf(stderr, "sweetctl: ");
	fprintf(stderr, fmt, a ? a : "");
	fprintf(stderr, "\n");
	return 1;
}

static int
parse_long(const char *s, long *out)
{
	char *end = NULL;
	if (s == NULL || *s == '\0') {
		return -1;
	}
	errno = 0;
	long v = strtol(s, &end, 0);
	if (errno != 0 || end == s || *end != '\0') {
		return -1;
	}
	*out = v;
	return 0;
}

static int
write_all(int fd, const char *data, size_t n)
{
	size_t off = 0;
	while (off < n) {
		ssize_t w = write(fd, data + off, n - off);
		if (w < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (w == 0) {
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

static int
open_local_root(void)
{
	return open(ROOT_LOCAL, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
}

/* Open a directory chain under /private/var/local without following symlinks. */
static int
open_local_dir(const char *rel, int create, mode_t mode)
{
	int dfd = open_local_root();
	if (dfd < 0) {
		return -1;
	}
	const char *p = rel;
	while (*p != '\0') {
		while (*p == '/') {
			p++;
		}
		if (*p == '\0') {
			break;
		}
		const char *end = strchr(p, '/');
		size_t n = end ? (size_t)(end - p) : strlen(p);
		char comp[256];
		if (n == 0 || n >= sizeof(comp) ||
		    (n == 1 && p[0] == '.') ||
		    (n == 2 && p[0] == '.' && p[1] == '.')) {
			close(dfd);
			errno = EINVAL;
			return -1;
		}
		memcpy(comp, p, n);
		comp[n] = '\0';
		if (create && mkdirat(dfd, comp, mode) != 0 && errno != EEXIST) {
			int e = errno;
			close(dfd);
			errno = e;
			return -1;
		}
		int next = openat(dfd, comp, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
		if (next < 0) {
			int e = errno;
			close(dfd);
			errno = e;
			return -1;
		}
		close(dfd);
		dfd = next;
		p = end ? end : p + n;
	}
	return dfd;
}

static int
ensure_local_dir(const char *rel, mode_t mode)
{
	int dfd = open_local_dir(rel, 1, mode);
	if (dfd >= 0) {
		(void)fchmod(dfd, mode);
	}
	return dfd;
}

static void
logchange(int argc, char **argv)
{
	int dfd = ensure_local_dir("sweetctl", 0755);
	if (dfd < 0) {
		return;
	}
	int fd = openat(dfd, "changes.log", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0644);
	close(dfd);
	if (fd < 0) {
		return;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return;
	}
	FILE *f = fdopen(fd, "a");
	if (f == NULL) {
		close(fd);
		return;
	}
	time_t t = time(NULL);
	char ts[32];
	struct tm tmbuf;
	if (localtime_r(&t, &tmbuf) != NULL) {
		strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmbuf);
	} else {
		strcpy(ts, "0000-00-00 00:00:00");
	}
	fprintf(f, "%s uid %d:", ts, (int)getuid());
	for (int i = 1; i < argc; i++) {
		fprintf(f, " '%s'", argv[i]);
	}
	fprintf(f, "\n");
	fclose(f);
}

static const char *
local_rel(const char *p)
{
	if (p == NULL || strlen(p) >= 900) {
		return NULL;
	}
	const char *q = p;
	if (strncmp(q, "/private", 8) == 0) {
		q += 8;
	}
	size_t pre = strlen(DIR_LOCAL);
	if (strncmp(q, DIR_LOCAL, pre) != 0) {
		return NULL;
	}
	q += pre;
	while (*q == '/') {
		q++;
	}
	return *q != '\0' ? q : NULL;
}

static int
open_local_parent(const char *p, char *leaf, size_t leaf_sz, int create_dirs)
{
	const char *rel = local_rel(p);
	if (rel == NULL) {
		errno = EINVAL;
		return -1;
	}
	int dfd = open_local_root();
	if (dfd < 0) {
		return -1;
	}
	const char *cur = rel;
	for (;;) {
		while (*cur == '/') {
			cur++;
		}
		if (*cur == '\0') {
			close(dfd);
			errno = EINVAL;
			return -1;
		}
		const char *slash = strchr(cur, '/');
		size_t n = slash ? (size_t)(slash - cur) : strlen(cur);
		if (n == 0 ||
		    (n == 1 && cur[0] == '.') ||
		    (n == 2 && cur[0] == '.' && cur[1] == '.')) {
			close(dfd);
			errno = EINVAL;
			return -1;
		}
		if (slash == NULL) {
			if (n >= leaf_sz || n >= LEAF_MAX) {
				close(dfd);
				errno = ENAMETOOLONG;
				return -1;
			}
			memcpy(leaf, cur, n);
			leaf[n] = '\0';
			return dfd;
		}
		const char *rest = slash;
		while (*rest == '/') {
			rest++;
		}
		if (*rest == '\0') {
			/* Reject trailing slash on target file paths. */
			close(dfd);
			errno = EINVAL;
			return -1;
		}
		char comp[256];
		if (n >= sizeof(comp)) {
			close(dfd);
			errno = ENAMETOOLONG;
			return -1;
		}
		memcpy(comp, cur, n);
		comp[n] = '\0';
		if (create_dirs && mkdirat(dfd, comp, 0755) != 0 && errno != EEXIST) {
			int e = errno;
			close(dfd);
			errno = e;
			return -1;
		}
		int next = openat(dfd, comp, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
		if (next < 0) {
			int e = errno;
			close(dfd);
			errno = e;
			return -1;
		}
		close(dfd);
		dfd = next;
		cur = rest;
	}
}

/* the whole file, NUL-terminated (NULL + *len 0 if absent/non-regular/symlink/too large; errno set) */
static char *
slurp_at(int dfd, const char *name, size_t *len)
{
	*len = 0;
	int fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW);
	if (fd < 0) {
		return NULL;
	}
	struct stat st;
	if (fstat(fd, &st) != 0) {
		int e = errno;
		close(fd);
		errno = e;
		return NULL;
	}
	if (!S_ISREG(st.st_mode)) {
		close(fd);
		errno = EINVAL;
		return NULL;
	}
	if (st.st_size > (off_t)MAXF) {
		close(fd);
		errno = EFBIG;
		return NULL;
	}
	char *b = malloc(MAXF + 2);
	if (b == NULL) {
		close(fd);
		errno = ENOMEM;
		return NULL;
	}
	ssize_t n = 0, tot = 0;
	while (tot <= MAXF && (n = read(fd, b + tot, (size_t)(MAXF + 1 - tot))) > 0) {
		tot += n;
	}
	int re = errno;
	close(fd);
	if (n < 0) {
		free(b);
		errno = re;
		return NULL;
	}
	if (tot > MAXF) {
		free(b);
		errno = EFBIG;
		return NULL;
	}
	b[tot] = 0;
	*len = (size_t)tot;
	errno = 0;
	return b;
}

static char *
slurp(const char *path, size_t *len)
{
	char leaf[256];
	*len = 0;
	int dfd = open_local_parent(path, leaf, sizeof(leaf), 0);
	if (dfd < 0) {
		return NULL;
	}
	char *b = slurp_at(dfd, leaf, len);
	close(dfd);
	return b;
}

static int
copyfile_at(int dfd, const char *from, const char *to)
{
	size_t n;
	char *b = slurp_at(dfd, from, &n);
	if (b == NULL) {
		return -1;
	}
	int fd = openat(dfd, to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
	if (fd < 0) {
		free(b);
		return -1;
	}
	int r = write_all(fd, b, n);
	(void)fchmod(fd, 0644);
	close(fd);
	free(b);
	return r;
}

/* first change to FILE: keep the original beside it */
static void
backup_once_at(int dfd, const char *leaf)
{
	char bk[256], ab[256];
	snprintf(bk, sizeof(bk), "%s.pre-sweetctl", leaf);
	snprintf(ab, sizeof(ab), "%s.pre-sweetctl-absent", leaf);
	struct stat st;
	if (fstatat(dfd, bk, &st, AT_SYMLINK_NOFOLLOW) == 0 ||
	    fstatat(dfd, ab, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		return;
	}
	if (fstatat(dfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0) {
		if (S_ISREG(st.st_mode)) {
			(void)copyfile_at(dfd, leaf, bk);
		}
	} else if (errno == ENOENT) {
		int fd = openat(dfd, ab, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
		if (fd >= 0) {
			close(fd);
		}
	}
}

static int
write_atomic_at(int dfd, const char *leaf, const char *data, size_t n)
{
	static unsigned seq;
	struct stat st;
	if (fstatat(dfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISREG(st.st_mode)) {
		return die("refusing non-regular file %s", leaf);
	}
	char tmp[256];
	int fd = -1;
	for (unsigned tries = 0; tries < 64; tries++) {
		snprintf(tmp, sizeof(tmp), ".%s.sweetctl.%ld.%u", leaf, (long)getpid(), seq++);
		fd = openat(dfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
		if (fd >= 0) {
			break;
		}
		if (errno != EEXIST) {
			return die("cannot write temp for %s", leaf);
		}
	}
	if (fd < 0) {
		return die("cannot allocate temp for %s", leaf);
	}
	if (n > 0 && write_all(fd, data, n) != 0) {
		close(fd);
		unlinkat(dfd, tmp, 0);
		return die("short write %s", tmp);
	}
	(void)fchmod(fd, 0644);
	if (close(fd) != 0) {
		unlinkat(dfd, tmp, 0);
		return die("close failed %s", tmp);
	}
	if (renameat(dfd, tmp, dfd, leaf) != 0) {
		unlinkat(dfd, tmp, 0);
		return die("rename to %s failed", leaf);
	}
	return 0;
}

/* ---- sysctl ---- */

static int
sysctl_kind(const char *name, int *kind)
{
	int mib[CTL_MAXNAME + 2];
	size_t miblen = CTL_MAXNAME;
	if (sysctlnametomib(name, mib + 2, &miblen) != 0) {
		return -1;
	}
	mib[0] = 0;
	mib[1] = 4;	/* oidfmt */
	unsigned char buf[256];
	size_t len = sizeof(buf);
	if (sysctl(mib, (u_int)miblen + 2, buf, &len, NULL, 0) != 0 || len < 4) {
		return -1;
	}
	uint32_t k;
	memcpy(&k, buf, 4);
	*kind = (int)(k & CTLTYPE);
	return 0;
}

static int
cmd_get(const char *name)
{
	int kind = CTLTYPE_INT;
	sysctl_kind(name, &kind);
	if (kind == CTLTYPE_STRING) {
		size_t len = 0;
		if (sysctlbyname(name, NULL, &len, NULL, 0) != 0) {
			return die("no sysctl %s", name);
		}
		for (int i = 0; i < 6; i++) {
			if (len > (size_t)MAXF * 4) {
				return die("sysctl too large: %s", name);
			}
			size_t cap = len + len / 2 + 64;
			char *s = malloc(cap + 1);
			if (s == NULL) {
				return die("out of memory%s", "");
			}
			size_t l = cap;
			if (sysctlbyname(name, s, &l, NULL, 0) == 0) {
				s[l] = 0;
				printf("%s\n", s);
				free(s);
				return 0;
			}
			int e = errno;
			free(s);
			if (e != ENOMEM) {
				return die("no sysctl %s", name);
			}
			len = cap * 2;
		}
		return die("sysctl grew while reading: %s", name);
	}
	uint64_t v = 0;
	size_t l = sizeof(v);
	if (sysctlbyname(name, &v, &l, NULL, 0) != 0) {
		return die("no sysctl %s", name);
	}
	if (l == 4) {
		printf("%d\n", (int)(uint32_t)v);
	} else {
		printf("%lld\n", (long long)v);
	}
	return 0;
}

static int
sysctl_set(const char *name, const char *val)
{
	if (strncmp(name, "nami.", 5) != 0 && strncmp(name, "kern.sweet_", 11) != 0) {
		return die("set: only nami.* or kern.sweet_* (%s)", name);
	}
	int kind = CTLTYPE_INT;
	if (sysctl_kind(name, &kind) != 0) {
		return die("no sysctl %s", name);
	}
	int r;
	if (kind == CTLTYPE_STRING) {
		r = sysctlbyname(name, NULL, NULL, (void *)val, strlen(val) + 1);
	} else if (kind == CTLTYPE_QUAD) {
		char *end = NULL;
		errno = 0;
		long long q = strtoll(val, &end, 0);
		if (errno != 0 || end == val || *end != '\0') {
			return die("bad integer value: %s", val);
		}
		int64_t qv = (int64_t)q;
		r = sysctlbyname(name, NULL, NULL, &qv, sizeof(qv));
	} else {
		long iv = 0;
		if (parse_long(val, &iv) != 0) {
			return die("bad integer value: %s", val);
		}
		int i = (int)iv;
		r = sysctlbyname(name, NULL, NULL, &i, sizeof(i));
	}
	if (r != 0) {
		fprintf(stderr, "sweetctl: set %s=%s: %s\n", name, val, strerror(errno));
		return 1;
	}
	return 0;
}

/* ---- KEY=VALUE files ---- */

/* does line [l, l+n) set KEY? (leading blanks, optional "export ") */
static int
line_is_key(const char *l, size_t n, const char *key)
{
	while (n > 0 && (*l == ' ' || *l == '\t')) {
		l++;
		n--;
	}
	if (n > 7 && strncmp(l, "export ", 7) == 0) {
		l += 7;
		n -= 7;
	}
	size_t k = strlen(key);
	return n > k && strncmp(l, key, k) == 0 && l[k] == '=';
}

static int
kv(const char *path, const char *key, const char *val, int op)	/* op 0 get, 1 set, 2 del */
{
	char leaf[256];
	int dfd = open_local_parent(path, leaf, sizeof(leaf), 0);
	if (dfd < 0) {
		return die("bad path under /var/local: %s", path);
	}
	if (strchr(key, '=') || strchr(key, '\n') || (val && strchr(val, '\n'))) {
		close(dfd);
		return die("bad key or value%s", "");
	}
	size_t n;
	errno = 0;
	char *b = slurp_at(dfd, leaf, &n);
	if (b == NULL && errno != ENOENT) {
		int e = errno;
		close(dfd);
		return e == EFBIG ? die("file too large (>256 KiB): %s", path) : die("cannot read %s", path);
	}
	size_t out_sz = n + strlen(key) + (val ? strlen(val) : 0) + 4;
	char *out = malloc(out_sz);
	if (out == NULL) {
		free(b);
		close(dfd);
		return die("out of memory%s", "");
	}
	size_t o = 0;
	int found = 0;
	for (size_t i = 0; b != NULL && i < n;) {
		size_t e = i;
		while (e < n && b[e] != '\n') {
			e++;
		}
		size_t ll = e - i;
		if (b[i] != '#' && line_is_key(b + i, ll, key)) {
			if (op == 0) {
				const char *eq = memchr(b + i, '=', ll);
				printf("%.*s\n", (int)(ll - (size_t)(eq + 1 - (b + i))), eq + 1);
				free(b);
				free(out);
				close(dfd);
				return 0;
			}
			if (op == 1 && !found) {
				o += (size_t)sprintf(out + o, "%s=%s\n", key, val);
			}
			found = 1;
		} else {
			memcpy(out + o, b + i, ll);
			o += ll;
			out[o++] = '\n';
		}
		i = e + 1;
	}
	if (op == 0) {
		free(b);
		free(out);
		close(dfd);
		return 2;	/* not set: exit 2, no output */
	}
	if (op == 1 && !found) {
		o += (size_t)sprintf(out + o, "%s=%s\n", key, val);
	}
	backup_once_at(dfd, leaf);
	int r = write_atomic_at(dfd, leaf, out, o);
	free(b);
	free(out);
	close(dfd);
	return r;
}

/* ---- processes ---- */

/* (ws-hm-fallback) a kill on purpose: the Metal dispatcher (phone/hmetal/bench/m2shim.m) does not count the killed
 * instance's start toward its crash trip. Before signalling: HM_INTENT/NAME gets one "TIME PID SIG" line for each process
 * signalled; a kill of backboardd or SpringBoard also HM_INTENT/_ui ("TIME": the processes that go down with the render
 * server or SpringBoard: SpringBoard, posters, apps).
 * Not for signals that do not end a process. */
#define HM_INTENT	"/var/local/hmetal/intent"

static int
ends_process(int sig)
{
	return sig != 0 && sig != SIGSTOP && sig != SIGTSTP && sig != SIGCONT && sig != SIGCHLD && sig != SIGWINCH &&
	       sig != SIGURG && sig != SIGINFO && sig != SIGUSR1 && sig != SIGUSR2 && sig != SIGIO;
}

static void
note_intent(const char *name, const char *text)
{
	if (name == NULL || name[0] == '\0' || name[0] == '.' ||
	    strchr(name, '/') != NULL || strlen(name) >= LEAF_MAX) {
		return;
	}
	int dfd = ensure_local_dir("hmetal/intent", 0755);
	if (dfd < 0) {
		return;
	}
	(void)write_atomic_at(dfd, name, text, strlen(text));
	close(dfd);
}

static int
kill_name(const char *name, int sig)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
	size_t len = 0;
	if (sysctl(mib, 3, NULL, &len, NULL, 0) < 0) {
		return die("proc list%s", "");
	}
	len += len / 4;
	struct kinfo_proc *p = malloc(len);
	if (p == NULL) {
		return die("out of memory%s", "");
	}
	if (sysctl(mib, 3, p, &len, NULL, 0) < 0) {
		free(p);
		return die("proc list%s", "");
	}
	int n = (int)(len / sizeof(*p)), killed = 0;
	if (ends_process(sig) && strchr(name, '/') == NULL && name[0] != '.' && name[0] != '\0') {
		char text[1024] = "", line[64];
		long now = (long)time(NULL);
		for (int i = 0; i < n; i++) {
			if (strcmp(p[i].kp_proc.p_comm, name) == 0 && p[i].kp_proc.p_pid > 1) {
				snprintf(line, sizeof(line), "%ld %d %d\n", now, p[i].kp_proc.p_pid, sig);
				if (strlen(text) + strlen(line) < sizeof(text)) strcat(text, line);
			}
		}
		if (text[0]) {
			note_intent(name, text);
			if (!strcmp(name, "backboardd") || !strcmp(name, "SpringBoard")) {
				snprintf(line, sizeof(line), "%ld\n", now);
				note_intent("_ui", line);
			}
		}
	}
	for (int i = 0; i < n; i++) {
		if (strcmp(p[i].kp_proc.p_comm, name) == 0 && p[i].kp_proc.p_pid > 1 && kill(p[i].kp_proc.p_pid, sig) == 0) {
			printf("killed %d %s\n", p[i].kp_proc.p_pid, name);
			killed++;
		}
	}
	free(p);
	return killed ? 0 : die("no process %s", name);
}

static int
do_reboot(int user)
{
	sync();
	if (user) {
		int (*r3)(uint64_t, ...) = (int (*)(uint64_t, ...))dlsym(RTLD_DEFAULT, "reboot3");
		if (r3 == NULL) {
			return die("reboot3 not found%s", "");
		}
		int r = r3(0x2000000000000000ULL);	/* RB2_USERREBOOT */
		fprintf(stderr, "sweetctl: reboot3: %d %s\n", r, strerror(errno));
		return 1;
	}
	int (*rb)(int) = (int (*)(int))dlsym(RTLD_DEFAULT, "reboot");
	if (rb == NULL) {
		return die("reboot not found%s", "");
	}
	rb(0);
	return die("reboot failed: %s", strerror(errno));
}

/* ---- boot.conf (NAME=VALUE) ---- */

static int
boot_apply(int once)
{
	struct timeval bt = { 0, 0 };
	size_t l = sizeof(bt);
	sysctlbyname("kern.boottime", &bt, &l, NULL, 0);
	char mark[64];
	snprintf(mark, sizeof(mark), "%ld\n", (long)bt.tv_sec);
	if (once) {
		size_t n;
		char *m = slurp(BOOT_MARK, &n);
		int same = m != NULL && strcmp(m, mark) == 0;
		free(m);
		if (same) {
			return 0;
		}
	}
	size_t n;
	char *b = slurp(BOOT_CONF, &n);
	int bad = 0, done = 0;
	for (char *s = b, *e; s != NULL && *s; s = e) {
		e = strchr(s, '\n');
		if (e != NULL) {
			*e++ = 0;
		} else {
			e = s + strlen(s);
		}
		char *eq = strchr(s, '=');
		if (*s == '#' || eq == NULL) {
			continue;
		}
		*eq = 0;
		if (sysctl_set(s, eq + 1) == 0) {
			printf("%s=%s\n", s, eq + 1);
			done++;
		} else {
			bad++;
		}
	}
	free(b);
	int dfd = ensure_local_dir("sweetctl", 0755);
	if (dfd >= 0) {
		(void)write_atomic_at(dfd, "boot.mark", mark, strlen(mark));
		close(dfd);
	}
	printf("boot-apply: %d set, %d failed\n", done, bad);
	return bad ? 1 : 0;
}

/* ---- display canvas (DSP-09 C / DSP-11) and DMA2 hardware corners (DSP-09 A / DSP-11) ---- */

static long
boottime_sec(void)
{
	struct timeval bt = { 0, 0 };
	size_t l = sizeof(bt);
	sysctlbyname("kern.boottime", &bt, &l, NULL, 0);
	return (long)bt.tv_sec;
}

static int
reg_u32(io_registry_entry_t entry, CFStringRef key, uint32_t *out)
{
	CFTypeRef prop = IORegistryEntrySearchCFProperty(entry, kIOServicePlane, key, kCFAllocatorDefault,
	    kIORegistryIterateRecursively | kIORegistryIterateParents);
	if (prop == NULL) {
		return 0;
	}
	int ok = 0;
	if (CFGetTypeID(prop) == CFDataGetTypeID() && CFDataGetLength((CFDataRef)prop) >= 4) {
		uint32_t v = 0;
		memcpy(&v, CFDataGetBytePtr((CFDataRef)prop), sizeof(v));
		if (v > 0) {
			*out = v;
			ok = 1;
		}
	} else if (CFGetTypeID(prop) == CFNumberGetTypeID()) {
		int32_t v = 0;
		if (CFNumberGetValue((CFNumberRef)prop, kCFNumberSInt32Type, &v) && v > 0) {
			*out = (uint32_t)v;
			ok = 1;
		}
	}
	CFRelease(prop);
	return ok;
}

static uint32_t
canvas_to_pt(uint32_t w, uint32_t h)
{
	if (w == 960 && h == 2080) return 320;
	if (w == 1080 && h == 2340) return 360;
	if (w == 1125 && h == 2436) return 375;
	if (w == 1170 && h == 2532) return 390;
	return (w + 1) / 3;
}

static int
pt_to_canvas(uint32_t pt, uint32_t *w, uint32_t *h)
{
	if (pt == 320) { *w = 960;  *h = 2080; return 0; }
	if (pt == 360) { *w = 1080; *h = 2340; return 0; }
	if (pt == 375) { *w = 1125; *h = 2436; return 0; }
	if (pt == 390) { *w = 1170; *h = 2532; return 0; }
	return -1;
}

static int
canvas_query(uint32_t *w, uint32_t *h)
{
	io_service_t fb = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("IOMobileFramebuffer"));
	if (!fb) {
		return -1;
	}
	uint32_t sw = 0, sh = 0;
	if (reg_u32(fb, CFSTR("canvas-width"), &sw) && reg_u32(fb, CFSTR("canvas-height"), &sh)) {
		IOObjectRelease(fb);
		*w = sw;
		*h = sh;
		return 0;
	}
	io_connect_t conn = 0;
	kern_return_t kr = IOServiceOpen(fb, mach_task_self(), 0, &conn);
	IOObjectRelease(fb);
	if (kr != KERN_SUCCESS) {
		return -1;
	}
	uint64_t out[2] = { 0, 0 };
	uint32_t cnt = 2;
	kr = IOConnectCallScalarMethod(conn, IOMFB_GET_SIZE, NULL, 0, out, &cnt);
	IOServiceClose(conn);
	if (kr != KERN_SUCCESS || out[0] == 0 || out[1] == 0) {
		return -1;
	}
	*w = (uint32_t)out[0];
	*h = (uint32_t)out[1];
	return 0;
}

static int
cmd_canvas_get(void)
{
	uint32_t w = 0, h = 0;
	if (canvas_query(&w, &h) != 0) {
		return die("cannot query IOMobileFramebuffer canvas size%s", "");
	}
	printf("%u %ux%u\n", canvas_to_pt(w, h), w, h);
	return 0;
}

static int
cmd_canvas_set(int argc, char **argv)
{
	int do_render = 0, nums = 0;
	uint32_t n[2] = { 0, 0 };
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--render")) {
			do_render = 1;
		} else if (nums < 2) {
			char *end = NULL;
			unsigned long v = strtoul(argv[i], &end, 10);
			if (end == argv[i] || *end != '\0' || v == 0 || v > 10000) {
				return die("bad canvas size: %s", argv[i]);
			}
			n[nums++] = (uint32_t)v;
		} else {
			return die("unexpected argument: %s", argv[i]);
		}
	}
	if (nums == 0) {
		return die("canvas: expected 320|360|375|390 or W H%s", "");
	}
	uint32_t w = n[0], h = n[1];
	if (nums == 1 && pt_to_canvas(n[0], &w, &h) != 0) {
		return die("unknown canvas preset (use 320|360|375|390 or W H): %s", argv[2]);
	}
	io_service_t fb = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("IOMobileFramebuffer"));
	if (!fb) {
		return die("IOMobileFramebuffer service not found%s", "");
	}
	io_connect_t conn = 0;
	kern_return_t kr = IOServiceOpen(fb, mach_task_self(), 0, &conn);
	IOObjectRelease(fb);
	if (kr != KERN_SUCCESS) {
		return die("IOServiceOpen(IOMobileFramebuffer) failed%s", "");
	}
	uint64_t in[2] = { w, h };
	kr = IOConnectCallScalarMethod(conn, IOMFB_SET_CANVAS, in, 2, NULL, NULL);
	IOServiceClose(conn);
	if (kr != KERN_SUCCESS) {
		return die("IOMobileFramebufferSetCanvasSize refused dimensions%s", "");
	}
	printf("canvas %ux%u (%u pt)\n", w, h, canvas_to_pt(w, h));
	fflush(stdout);
	if (do_render) {
		signal(SIGHUP, SIG_IGN);
		signal(SIGTERM, SIG_IGN);
		return kill_name("backboardd", SIGKILL);
	}
	return 0;
}

static int
corners_boot_default(void)
{
	char ba[2048];
	size_t l = sizeof(ba) - 1;
	if (sysctlbyname("kern.bootargs", ba, &l, NULL, 0) != 0) {
		return 0;
	}
	ba[l] = 0;
	for (char *p = ba; *p;) {
		while (*p == ' ' || *p == '\t') {
			p++;
		}
		if (strncmp(p, "sweetcorners=", 13) == 0) {
			return strtol(p + 13, NULL, 0) != 0 ? 1 : 0;
		}
		while (*p && *p != ' ' && *p != '\t') {
			p++;
		}
	}
	return 0;
}

static int
corners_get(void)
{
	long bt = boottime_sec(), mbt = 0;
	int val = 0;
	size_t n = 0;
	char *b = slurp(CORNERS_MARK, &n);
	if (b != NULL) {
		int ok = (sscanf(b, "%ld %d", &mbt, &val) == 2 && mbt == bt);
		free(b);
		if (ok) {
			return val ? 1 : 0;
		}
	}
	return corners_boot_default();
}

static int
cmd_corners_set(const char *arg)
{
	if (strcmp(arg, "0") != 0 && strcmp(arg, "1") != 0) {
		return die("corners: expected 0 or 1 (%s)", arg);
	}
	int on = arg[0] == '1' ? 1 : 0;
	int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s < 0) {
		return die("socket: %s", strerror(errno));
	}
	struct sockaddr_in to;
	memset(&to, 0, sizeof(to));
	to.sin_len = sizeof(to);
	to.sin_family = AF_INET;
	to.sin_port = htons(POKE_PORT);
	to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	char cmd[32];
	int len = snprintf(cmd, sizeof(cmd), "p scanout corners %d\n", on);
	ssize_t sent = sendto(s, cmd, (size_t)len, 0, (struct sockaddr *)&to, sizeof(to));
	close(s);
	if (sent != len) {
		return die("UDP poke 127.0.0.1:5141 failed: %s", strerror(errno));
	}
	char mark[64];
	int mlen = snprintf(mark, sizeof(mark), "%ld %d\n", boottime_sec(), on);
	int dfd = ensure_local_dir("sweetctl", 0755);
	if (dfd < 0 || write_atomic_at(dfd, "corners.mark", mark, (size_t)mlen) != 0) {
		if (dfd >= 0) {
			close(dfd);
		}
		return 1;
	}
	close(dfd);
	printf("corners %d\n", on);
	return 0;
}

int
main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: see the top of phone/sweetctl/sweetctl.c\n");
		return 1;
	}
	const char *c = argv[1];
	if (geteuid() == 0) {
		setuid(0);	/* real uid too: children and reboot3 see root */
		setgid(0);
	}
	umask(022);
	if (!strcmp(c, "id")) {
		printf("uid %d euid %d\n", (int)getuid(), (int)geteuid());
		return geteuid() == 0 ? 0 : 1;
	}
	if (!strcmp(c, "get") && argc == 3) {
		return cmd_get(argv[2]);
	}
	if (!strcmp(c, "kv-get") && argc == 4) {
		return kv(argv[2], argv[3], NULL, 0);
	}
	if (!strcmp(c, "cat") && argc == 3) {
		char leaf[256];
		int dfd = open_local_parent(argv[2], leaf, sizeof(leaf), 0);
		if (dfd < 0) {
			return die("bad path under /var/local: %s", argv[2]);
		}
		size_t n;
		errno = 0;
		char *b = slurp_at(dfd, leaf, &n);
		int e = errno;
		close(dfd);
		if (b == NULL) {
			if (e != ENOENT) {
				return e == EFBIG ? die("file too large (>256 KiB): %s", argv[2]) : die("cannot read %s", argv[2]);
			}
			return 2;
		}
		fwrite(b, 1, n, stdout);
		free(b);
		return 0;
	}
	if (!strcmp(c, "boot-list")) {
		size_t n;
		char *b = slurp(BOOT_CONF, &n);
		if (b != NULL) {
			fwrite(b, 1, n, stdout);
		}
		free(b);
		return 0;
	}
	if (!strcmp(c, "canvas") && argc == 2) {
		return cmd_canvas_get();
	}
	if (!strcmp(c, "corners") && argc == 2) {
		printf("%d\n", corners_get());
		return 0;
	}
	/* everything below changes something */
	logchange(argc, argv);
	if (!strcmp(c, "canvas") && argc >= 3) {
		return cmd_canvas_set(argc, argv);
	}
	if (!strcmp(c, "corners") && argc == 3) {
		return cmd_corners_set(argv[2]);
	}
	if (!strcmp(c, "set") && argc == 4) {
		return sysctl_set(argv[2], argv[3]);
	}
	if (!strcmp(c, "kv-set") && argc == 5) {
		return kv(argv[2], argv[3], argv[4], 1);
	}
	if (!strcmp(c, "kv-del") && argc == 4) {
		return kv(argv[2], argv[3], NULL, 2);
	}
	if ((!strcmp(c, "flag") || !strcmp(c, "size") || !strcmp(c, "write")) && argc == 4) {
		const char *p = argv[2];
		char leaf[256];
		int dfd = open_local_parent(p, leaf, sizeof(leaf), 0);
		if (dfd < 0) {
			return die("bad path under /var/local: %s", p);
		}
		if (!strcmp(c, "write")) {
			size_t l = strlen(argv[3]);
			char *d = malloc(l + 2);
			if (d == NULL) {
				close(dfd);
				return die("out of memory%s", "");
			}
			memcpy(d, argv[3], l);
			if (l > 0) {
				d[l++] = '\n';
			}
			backup_once_at(dfd, leaf);
			int r = write_atomic_at(dfd, leaf, d, l);
			free(d);
			close(dfd);
			return r;
		}
		long v = 0;
		if (parse_long(argv[3], &v) != 0) {
			close(dfd);
			return die("bad numeric value: %s", argv[3]);
		}
		if (!strcmp(c, "size") && v > MAX_SIZE_FILE) {
			close(dfd);
			return die("size too large (max 1 MiB): %s", argv[3]);
		}
		backup_once_at(dfd, leaf);
		if (!strcmp(c, "flag") ? v == 0 : v < 0) {
			int r = (unlinkat(dfd, leaf, 0) == 0 || errno == ENOENT) ? 0 : die("cannot remove %s", p);
			close(dfd);
			return r;
		}
		struct stat st;
		if (fstatat(dfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISREG(st.st_mode)) {
			close(dfd);
			return die("refusing non-regular file %s", p);
		}
		if (!strcmp(c, "flag")) {
			int fd = openat(dfd, leaf, O_WRONLY | O_CREAT | O_NOFOLLOW, 0644);
			close(dfd);
			if (fd < 0) {
				return die("cannot create %s", p);
			}
			return close(fd) == 0 ? 0 : die("cannot create %s", p);
		}
		int fd = openat(dfd, leaf, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
		if (fd < 0) {
			close(dfd);
			return die("cannot create %s", p);
		}
		int r = (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && ftruncate(fd, (off_t)v) == 0) ? 0 : -1;
		close(fd);
		close(dfd);
		return r == 0 ? 0 : die("truncate %s", p);
	}
	if (!strcmp(c, "kill") && (argc == 3 || argc == 4)) {
		long sig = SIGKILL;
		if (argc == 4 && (parse_long(argv[3], &sig) != 0 || sig < 0 || sig >= NSIG)) {
			return die("bad signal: %s", argv[3]);
		}
		return kill_name(argv[2], (int)sig);
	}
	if (!strcmp(c, "respring")) {
		return kill_name("SpringBoard", SIGKILL);
	}
	if (!strcmp(c, "render")) {
		return kill_name("backboardd", SIGKILL);
	}
	if (!strcmp(c, "userspace-reboot")) {
		return do_reboot(1);
	}
	if (!strcmp(c, "reboot")) {
		return do_reboot(0);
	}
	if (!strcmp(c, "boot-set") && argc == 4) {
		if (strncmp(argv[2], "nami.", 5) != 0 && strncmp(argv[2], "kern.sweet_", 11) != 0) {
			return die("boot-set: only nami.* or kern.sweet_* (%s)", argv[2]);
		}
		int dfd = ensure_local_dir("sweetctl", 0755);
		if (dfd >= 0) {
			close(dfd);
		}
		return kv(BOOT_CONF, argv[2], argv[3], 1);
	}
	if (!strcmp(c, "boot-del") && argc == 3) {
		return kv(BOOT_CONF, argv[2], NULL, 2);
	}
	if (!strcmp(c, "boot-apply")) {
		return boot_apply(argc > 2 && !strcmp(argv[2], "--once"));
	}
	return die("unknown command or wrong arguments: %s", c);
}
