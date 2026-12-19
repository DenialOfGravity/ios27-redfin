/*
 * File server for the running iOS root, over USB Ethernet: TCP
 * 192.168.7.2:2223 (on the Mac: 127.0.0.1:2223 through FlameBridge,
 * tools/flame-files.py). One request per connection, a header line then
 * data:
 *
 *   PUT <path> <mode-octal> <size>\n<size bytes>  -> "OK <size>\n"  (root:wheel)
 *   GET <path>\n                                  -> "OK <size>\n<bytes>"
 *   READ <path> <offset> <len>\n                  -> "OK <len>\n<bytes>"  (decimal; for
 *                                                    devices, e.g. /dev/pmem at a PA)
 *   MKDIR <path> <mode-octal>\n                   -> "OK\n"
 *   LINK <target> <path>\n                        -> "OK\n"  (symlink)
 *   RM <path>\n                                   -> "OK\n"
 *   CHMOD <path> <mode-octal>\n                   -> "OK\n"
 *
 * Errors: "ERR <errno>\n". Paths have no spaces. Started with the USB
 * gadget (sweet_usb.c) when the interface comes up.
 *
 * 0997: one thread serves the connections one after another, and its socket
 * calls had no timeouts: a connection whose peer went quiet (half-open after
 * a client timeout, a lost RST over the USB link, a zero window) held it in
 * sock_receive/sock_send for good, while new connections still completed in
 * the listen backlog and then waited for a reply that never came (r41a, r46a:
 * "timeout at the header read", ssh/pokes/UDP log fine). Now each accepted
 * socket gets SO_RCVTIMEO/SO_SNDTIMEO (15 s without progress ends it), and
 * the poke "p fs" logs the server's state; "p fs reset" shuts the current
 * connection down (sock_shutdown) to free a stuck server without a reboot.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <sys/kernel.h>
#include <sys/kauth.h>
#include <sys/kpi_socket.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <netinet/in.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <libkern/libkern.h>
#include <kern/locks.h>
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>

extern int sweet_vfs_mkdir(const char *path, int mode);
extern int sweet_vfs_symlink(const char *target, const char *link);
extern int sweet_vfs_unlink(const char *path);
extern kern_return_t thread_terminate(thread_t);
void sweet_files_start(void);
void sweet_files_cmd(const char *s, const char *end);

#define SF_BUF          (64 * 1024)
#define SF_TIMEOUT_S    15      /* 0997: no progress for this long ends a connection */
#define SF_USB_IP       0xc0a80702u     /* 192.168.7.2 (ue0) */
#define SF_USB_NET      0xc0a80700u     /* 192.168.7.0/24 */
#define SF_USB_MASK     0xffffff00u

static char *sf_buf;
static int sf_chan;
static uint32_t sf_allow_any;

/* 0997: the server's state for p fs (sf_lock guards sf_cur against the close) */
enum { SF_START, SF_ACCEPT, SF_LINE, SF_RECV, SF_SEND, SF_FILE, SF_CLOSE };
static const char *const sf_state_name[] = { "starting", "accept", "header", "recv data", "send", "file i/o", "close" };
static volatile int sf_state;
static volatile uint64_t sf_since;
static uint64_t sf_conns, sf_done, sf_tmo, sf_bytes_out, sf_bytes_in, sf_resets;
static int sf_last_err, sf_opt_err;
static char sf_req[80];
static socket_t sf_cur;
static LCK_GRP_DECLARE(sweet_files_grp, "sweet_files");
static LCK_MTX_DECLARE(sweet_files_lock, &sweet_files_grp);

static void
sf_set(int st)
{
	lck_mtx_lock(&sweet_files_lock);
	sf_state = st;
	sf_since = mach_absolute_time();
	lck_mtx_unlock(&sweet_files_lock);
}

static int
sf_note(int err)
{
	if (err) {
		lck_mtx_lock(&sweet_files_lock);
		sf_last_err = err;
		if (err == EWOULDBLOCK) {
			sf_tmo++;
		}
		lck_mtx_unlock(&sweet_files_lock);
	}
	return err;
}

static void
sf_sleep_ms(int ms)
{
	(void)tsleep(&sf_chan, PZERO, "sweetfiles", MAX(1, ms * hz / 1000));
}

static bool
sf_parse_u64(const char **pp, unsigned base, uint64_t *out)
{
	const char *p = *pp;
	while (*p == ' ') {
		p++;
	}
	const char *start = p;
	uint64_t v = 0;
	while (*p != '\0' && *p != ' ') {
		unsigned d;
		if (*p >= '0' && *p <= '9') {
			d = (unsigned)(*p - '0');
		} else {
			return false;
		}
		if (d >= base) {
			return false;
		}
		if (v > (UINT64_MAX - d) / base) {
			return false;
		}
		v = v * base + d;
		p++;
	}
	if (p == start) {
		return false;
	}
	*pp = p;
	*out = v;
	return true;
}

static int
sf_recv(socket_t so, void *buf, size_t len, size_t *got, int flags)
{
	struct iovec iov = { .iov_base = buf, .iov_len = len };
	struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
	int err = sock_receive(so, &msg, flags, got);
	if (*got) {
		lck_mtx_lock(&sweet_files_lock);
		sf_bytes_in += *got;
		lck_mtx_unlock(&sweet_files_lock);
	}
	return sf_note(err);
}

static int
sf_recv_all(socket_t so, void *buf, size_t len)
{
	size_t off = 0;
	while (off < len) {
		size_t got = 0;
		sf_set(SF_RECV);
		int err = sf_recv(so, (char *)buf + off, len - off, &got, MSG_WAITALL);
		sf_set(SF_FILE);
		if (err) {
			return err;
		}
		if (got == 0) {
			return ECONNRESET;
		}
		off += got;
	}
	return 0;
}

static int
sf_send(socket_t so, const void *buf, size_t len)
{
	size_t off = 0;
	while (off < len) {
		struct iovec iov = { .iov_base = (char *)buf + off, .iov_len = len - off };
		struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
		size_t sent = 0;
		int st = sf_state;
		sf_set(SF_SEND);
		int err = sock_send(so, &msg, 0, &sent);
		lck_mtx_lock(&sweet_files_lock);
		sf_bytes_out += sent;
		sf_state = st;
		lck_mtx_unlock(&sweet_files_lock);
		if (err) {
			return sf_note(err);
		}
		if (sent == 0) {
			return sf_note(EPIPE);
		}
		off += sent;
	}
	return 0;
}

static void
sf_reply(socket_t so, int err, uint64_t n, bool with_n)
{
	char line[48];
	int len = err ? snprintf(line, sizeof(line), "ERR %d\n", err) :
	    with_n ? snprintf(line, sizeof(line), "OK %llu\n", n) : snprintf(line, sizeof(line), "OK\n");
	(void)sf_send(so, line, (size_t)len);
}

/* Header line: up to '\n', read byte by byte so data after it stays queued. */
static int
sf_line(socket_t so, char *line, size_t max)
{
	size_t n = 0;
	while (n + 1 < max) {
		size_t got = 0;
		int err = sf_recv(so, line + n, 1, &got, MSG_WAITALL);
		if (err || got == 0) {
			return err ? err : ECONNRESET;
		}
		if (line[n] == '\n') {
			line[n] = 0;
			return 0;
		}
		n++;
	}
	line[n] = 0;
	return ENAMETOOLONG;
}

static int
sf_setattr(const char *path, int mode, bool owner)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int err = vnode_lookup(path, 0, &vp, ctx);
	if (err) {
		return err;
	}
	struct vnode_attr va;
	VATTR_INIT(&va);
	VATTR_SET(&va, va_mode, mode & 07777);
	if (owner) {
		VATTR_SET(&va, va_uid, 0);
		VATTR_SET(&va, va_gid, 0);
	}
	err = vnode_setattr(vp, &va, ctx);
	vnode_put(vp);
	return err;
}

static int
sf_put(socket_t so, const char *path, int mode, uint64_t size)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int err = vnode_open(path, O_CREAT | O_TRUNC | FWRITE, mode & 07777, 0, &vp, ctx);
	if (err) {
		return err;
	}
	/* O_TRUNC through vnode_open does not shorten an existing file here: a smaller file kept the old tail */
	err = vnode_setsize(vp, 0, 0, ctx);
	if (err) {
		vnode_close(vp, FWRITE, ctx);
		return err;
	}
	uint64_t off = 0;
	while (off < size) {
		size_t chunk = (size_t)MIN((uint64_t)SF_BUF, size - off);
		int rerr = sf_recv_all(so, sf_buf, chunk);
		if (rerr) {
			err = rerr;
			break;
		}
		int resid = 0;
		err = vn_rdwr(UIO_WRITE, vp, sf_buf, (int)chunk, (off_t)off, UIO_SYSSPACE, IO_UNIT,
		    vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
		if (!err && resid) {
			err = EIO;
		}
		if (err) {
			break;
		}
		off += chunk;
	}
	if (!err) {
		struct vnode_attr va;
		VATTR_INIT(&va);
		VATTR_SET(&va, va_mode, mode & 07777);
		VATTR_SET(&va, va_uid, 0);
		VATTR_SET(&va, va_gid, 0);
		err = vnode_setattr(vp, &va, ctx);
	}
	vnode_close(vp, FWRITE, ctx);
	return err;
}

static int
sf_get(socket_t so, const char *path)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	off_t size = 0;
	int err = vnode_open(path, FREAD, 0, 0, &vp, ctx);
	if (!err) {
		err = vnode_size(vp, &size, ctx);
	}
	if (err) {
		if (vp != NULLVP) {
			vnode_close(vp, FREAD, ctx);
		}
		sf_reply(so, err, 0, false);
		return err;
	}
	sf_reply(so, 0, (uint64_t)size, true);
	for (off_t off = 0; off < size && !err;) {
		int chunk = (int)MIN((off_t)SF_BUF, size - off), resid = 0;
		err = vn_rdwr(UIO_READ, vp, sf_buf, chunk, off, UIO_SYSSPACE, IO_UNIT,
		    vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
		if (!err) {
			int got = chunk - resid;
			if (got <= 0) {
				err = EIO;
				break;
			}
			err = sf_send(so, sf_buf, (size_t)got);
			off += got;
		}
	}
	vnode_close(vp, FREAD, ctx);
	return err;
}

/* Range read: works on character devices (vnode_size is 0 there). */
static int
sf_read(socket_t so, const char *path, uint64_t off, uint64_t len)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int err = vnode_open(path, FREAD, 0, 0, &vp, ctx);
	if (err) {
		sf_reply(so, err, 0, false);
		return err;
	}
	/* Read the first chunk before replying, so a bad offset gives ERR. */
	int chunk = (int)MIN((uint64_t)SF_BUF, len), resid = 0;
	err = vn_rdwr(UIO_READ, vp, sf_buf, chunk, (off_t)off, UIO_SYSSPACE, IO_UNIT,
	    vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
	if (err || resid) {
		vnode_close(vp, FREAD, ctx);
		sf_reply(so, err ? err : EIO, 0, false);
		return err ? err : EIO;
	}
	sf_reply(so, 0, len, true);
	for (uint64_t done = 0;;) {
		err = sf_send(so, sf_buf, (size_t)chunk);
		done += (uint64_t)chunk;
		if (err || done >= len) {
			break;
		}
		chunk = (int)MIN((uint64_t)SF_BUF, len - done);
		err = vn_rdwr(UIO_READ, vp, sf_buf, chunk, (off_t)(off + done), UIO_SYSSPACE, IO_UNIT,
		    vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
		if (err || resid) {
			err = err ? err : EIO;
			break;          /* short stream: the client sees a closed socket */
		}
	}
	vnode_close(vp, FREAD, ctx);
	return err;
}

static void
sf_handle(socket_t so)
{
	static char line[1100];
	char a[512];
	uint64_t n = 0;
	sf_set(SF_LINE);
	int err = sf_line(so, line, sizeof(line));
	if (err) {
		if (err == ENAMETOOLONG) {
			sf_reply(so, err, 0, false);
		}
		return;
	}
	lck_mtx_lock(&sweet_files_lock);
	strlcpy(sf_req, line, sizeof(sf_req));
	lck_mtx_unlock(&sweet_files_lock);
	sf_set(SF_FILE);
	a[0] = 0;
	if (!strncmp(line, "PUT ", 4)) {
		uint64_t mode = 0644;
		const char *p = line + 4;
		const char *sp = strchr(p, ' ');
		if (!sp || sp == p || (size_t)(sp - p) >= sizeof(a)) {
			sf_reply(so, EINVAL, 0, false);
			return;
		}
		memcpy(a, p, (size_t)(sp - p));
		a[sp - p] = 0;
		const char *q = sp + 1;
		if (!sf_parse_u64(&q, 8, &mode) || mode > 07777ULL || *q != ' ' ||
		    !sf_parse_u64(&q, 10, &n) || *q != '\0' || n > (uint64_t)INT64_MAX) {
			sf_reply(so, EINVAL, 0, false);
			return;
		}
		err = sf_put(so, a, (int)mode, n);
		printf("SWEET FILES: PUT %s %llo %llu -> %d\n", a, mode, n, err);
		sf_reply(so, err, n, true);
		return;
	}
	if (!strncmp(line, "GET ", 4)) {
		err = sf_get(so, line + 4);
		printf("SWEET FILES: GET %s -> %d\n", line + 4, err);
		return;
	}
	if (!strncmp(line, "READ ", 5)) {
		const char *p = line + 5;
		const char *sp = strchr(p, ' ');
		if (!sp || sp == p || (size_t)(sp - p) >= sizeof(a)) {
			sf_reply(so, EINVAL, 0, false);
			return;
		}
		memcpy(a, p, (size_t)(sp - p));
		a[sp - p] = 0;
		uint64_t off = 0;
		const char *q = sp + 1;
		if (!sf_parse_u64(&q, 10, &off) || *q != ' ' ||
		    !sf_parse_u64(&q, 10, &n) || *q != '\0' ||
		    off > (uint64_t)INT64_MAX || n > (uint64_t)INT64_MAX - off) {
			sf_reply(so, EINVAL, 0, false);
			return;
		}
		err = sf_read(so, a, off, n);
		printf("SWEET FILES: READ %s %llu %llu -> %d\n", a, off, n, err);
		return;
	}
	char *sp = strchr(line, ' ');
	if (!sp) {
		sf_reply(so, EINVAL, 0, false);
		return;
	}
	*sp = 0;
	char *arg1 = sp + 1, *arg2 = strchr(arg1, ' ');
	if (arg2) {
		*arg2++ = 0;
	}
	if (!strcmp(line, "MKDIR")) {
		uint64_t mode = 0755;
		if (arg2) {
			const char *q = arg2;
			if (!sf_parse_u64(&q, 8, &mode) || mode > 07777ULL || *q != '\0') {
				sf_reply(so, EINVAL, 0, false);
				return;
			}
		}
		err = sweet_vfs_mkdir(arg1, (int)mode);
		if (err == EEXIST) {
			err = 0;
		}
	} else if (!strcmp(line, "LINK") && arg2) {
		err = sweet_vfs_symlink(arg1, arg2);
	} else if (!strcmp(line, "RM")) {
		err = sweet_vfs_unlink(arg1);
	} else if (!strcmp(line, "CHMOD") && arg2) {
		uint64_t mode = 0;
		const char *q = arg2;
		if (!sf_parse_u64(&q, 8, &mode) || mode > 07777ULL || *q != '\0') {
			sf_reply(so, EINVAL, 0, false);
			return;
		}
		err = sf_setattr(arg1, (int)mode, false);
	} else {
		err = EINVAL;
	}
	printf("SWEET FILES: %s %s %s -> %d\n", line, arg1, arg2 ? arg2 : "", err);
	sf_reply(so, err, 0, false);
}

static void
sf_thread(void *arg __unused, wait_result_t wr __unused)
{
	socket_t ls = NULL;
	struct sockaddr_in me;
	int one = 1;

	PE_parse_boot_argn("sweetfilesany", &sf_allow_any, sizeof(sf_allow_any));
	sf_buf = kalloc_data(SF_BUF, Z_WAITOK);
	if (sf_buf == NULL) {
		printf("SWEET FILES: kalloc_data(%u) failed, server disabled\n", SF_BUF);
		(void)thread_terminate(current_thread());
		thread_block(THREAD_CONTINUE_NULL);
	}
	for (;;) {
		if (sock_socket(PF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, NULL, &ls) == 0) {
			(void)sock_setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
			bzero(&me, sizeof(me));
			me.sin_len = sizeof(me);
			me.sin_family = AF_INET;
			me.sin_port = htons(2223);
			me.sin_addr.s_addr = htonl(sf_allow_any ? INADDR_ANY : SF_USB_IP);
			if (sock_bind(ls, (struct sockaddr *)&me) == 0 && sock_listen(ls, 4) == 0) {
				break;
			}
			sock_close(ls);
		}
		ls = NULL;
		sf_sleep_ms(1000);
	}
	printf("SWEET FILES: listening on tcp %s:2223\n", sf_allow_any ? "0.0.0.0" : "192.168.7.2");
	struct timeval tv = { .tv_sec = SF_TIMEOUT_S, .tv_usec = 0 };
	for (;;) {
		socket_t c = NULL;
		struct sockaddr_in peer;
		bzero(&peer, sizeof(peer));
		sf_set(SF_ACCEPT);
		if (sock_accept(ls, (struct sockaddr *)&peer, sizeof(peer), 0, NULL, NULL, &c) != 0 || c == NULL) {
			sf_sleep_ms(100);
			continue;
		}
		if (!sf_allow_any) {
			uint32_t sip = ntohl(peer.sin_addr.s_addr);
			if (peer.sin_family != AF_INET || (sip & SF_USB_MASK) != SF_USB_NET) {
				printf("SWEET FILES: rejected peer %u.%u.%u.%u\n",
				    (sip >> 24) & 0xff, (sip >> 16) & 0xff, (sip >> 8) & 0xff, sip & 0xff);
				sock_close(c);
				continue;
			}
		}
		int e1 = sock_setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));   /* 0997 */
		int e2 = sock_setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		lck_mtx_lock(&sweet_files_lock);
		sf_conns++;
		sf_req[0] = 0;
		sf_opt_err = e1 ? e1 : e2;
		sf_cur = c;
		lck_mtx_unlock(&sweet_files_lock);
		sf_handle(c);
		sf_set(SF_CLOSE);
		lck_mtx_lock(&sweet_files_lock);
		sf_cur = NULL;
		lck_mtx_unlock(&sweet_files_lock);
		sock_close(c);
		lck_mtx_lock(&sweet_files_lock);
		sf_done++;
		lck_mtx_unlock(&sweet_files_lock);
	}
}

/* 0997: p fs [reset] (bsd/dev/sweet_poke.c): the server's state on the log; reset: shut the current connection down */
void
sweet_files_cmd(const char *s, const char *end)
{
	bool reset = end - s >= 5 && !strncmp(s, "reset", 5);
	char req_snap[sizeof(sf_req)];
	lck_mtx_lock(&sweet_files_lock);
	uint64_t since = sf_since;
	int st = sf_state;
	bool busy = sf_cur != NULL;
	if (reset && busy) {
		(void)sock_shutdown(sf_cur, SHUT_RDWR);
		sf_resets++;
	}
	strlcpy(req_snap, sf_req, sizeof(req_snap));
	uint64_t conns = sf_conns, done = sf_done, tmo = sf_tmo, resets = sf_resets;
	uint64_t bytes_out = sf_bytes_out, bytes_in = sf_bytes_in;
	int last_err = sf_last_err, opt_err = sf_opt_err;
	lck_mtx_unlock(&sweet_files_lock);
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time() - since, &ns);
	printf("SWEET FILES: state %s for %llu ms%s, request \"%s\", connections %llu done %llu, timeouts %llu, resets %llu, "
	    "last err %d, sockopt err %d, bytes out %llu in %llu%s\n",
	    (unsigned)st < sizeof(sf_state_name) / sizeof(sf_state_name[0]) ? sf_state_name[st] : "?", ns / 1000000,
	    busy ? " (a connection open)" : "", req_snap, conns, done, tmo, resets, last_err, opt_err,
	    bytes_out, bytes_in, reset ? (busy ? "; reset: connection shut down" : "; reset: no connection") : "");
}

void
sweet_files_start(void)
{
	thread_t thread;
	if (kernel_thread_start(sf_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
