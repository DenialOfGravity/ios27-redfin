/*
 * imsdcm: stand in for Android's imsdatadaemon so that the modem's own IMS (VoLTE) can get its data connection (TEL-06).
 *
 * The modem asks service 0x302 (IMS DCM) to open the "ims" connection. This answers as the Pixel's imsdatadaemon does:
 *   0x20 activate   -> response (connection number, cookie, instance), then WDS as libdsi_netctrl does it (bind mux 0xa2, bind SIM
 *                      0xaf, IP family 0x4d, start 0x20 with APN + family + 3GPP profile, settings 0x2d), then indication 0x20
 *                      with the address as text;
 *   0x21 deactivate -> WDS stop, response;   0x23, 0x2e, 0x33, 0x34 -> success;   others -> "not supported".
 * Layouts: the IDL tables and handlers of imsdatadaemon / libdsi_netctrl (~/redfin27-work/re/imsdatadaemon/ANALYSIS.md).
 * It writes no modem setting: the connection ends with this program (WDS stop; the kernel also drops its clients at close).
 * No packets pass through here: the modem's IMS uses the connection inside the modem.
 *
 * usage: imsdcm [SECONDS (60)] [MUX (9: no pdp_ip unit of iOS uses it)]      The output has addresses: do not commit it.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#define QRTR_DATA       1u
#define QRTR_NEW_SERVER 4u
#define QRTR_DEL_SERVER 5u
#define QRTR_RESUME_TX  7u
#define PORT_CTRL       0xfffffffeu
#define NODE_APPS       1u
#define SVC_DCM         0x302u
#define SVC_WDS         0x01u
#define SVC_IMSA        0x21u
#define WDS_PORT        0x5a01u
#define IMSA_PORT       0x5a02u
#define IOC_PORT        _IOR('q', 0x22, uint32_t)
#define IOC_BIND        _IOW('q', 0x23, uint32_t)

struct hdr { uint32_t ver, type, src_node, src_port, confirm_rx, size, dst_node, dst_port; };
struct srv { uint32_t node, port; };

static int fd = -1;
static uint32_t dcm_port, mux = 9;
static struct srv wds, imsa;
static uint16_t txn;
static double t0;
static volatile sig_atomic_t quit;

/* the one connection */
static struct {
	enum { IDLE, BIND_MUX, BIND_SUB, FAMILY, START, SETTINGS, UP, STOPPING } st;
	struct srv client;              /* who asked */
	uint8_t id, has_cookie, has_inst;
	uint32_t cookie, inst, family, profile, handle, sub;
	char apn[101], addr[INET6_ADDRSTRLEN];
} c;
static uint8_t next_id = 0x14;          /* as qpDplFetchUniqueAppID: 0x14..0x63 */

static double
now(void)
{
	struct timeval t;
	gettimeofday(&t, NULL);
	return (double)t.tv_sec + t.tv_usec / 1e6;
}
#define LOG(...) do { printf("%7.3f ", now() - t0); printf(__VA_ARGS__); printf("\n"); } while (0)

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static const uint8_t *
tlv(const uint8_t *p, uint32_t n, uint8_t t, uint32_t *l)
{
	for (uint32_t o = 0; o + 3 <= n;) {
		uint32_t x = (uint32_t)(p[o + 1] | p[o + 2] << 8);
		if (o + 3 + x > n) {
			break;
		}
		if (p[o] == t) {
			*l = x;
			return p + o + 3;
		}
		o += 3 + x;
	}
	*l = 0;
	return NULL;
}

struct msg { uint8_t b[512]; uint32_t n; };
static void
put(struct msg *m, uint8_t t, const void *v, uint32_t l)
{
	if (m->n + 3 + l <= sizeof(m->b)) {
		m->b[m->n++] = t;
		m->b[m->n++] = (uint8_t)l;
		m->b[m->n++] = (uint8_t)(l >> 8);
		memcpy(m->b + m->n, v, l);
		m->n += l;
	}
}
static void put8(struct msg *m, uint8_t t, uint8_t v) { put(m, t, &v, 1); }
static void put32(struct msg *m, uint8_t t, uint32_t v) { put(m, t, &v, 4); }
static void
put_result(struct msg *m, uint16_t err)
{
	uint16_t r[2] = { err != 0, err };
	put(m, 0x02, r, 4);
}

/* flags: 0 request, 2 response, 4 indication */
static void
send_qmi(uint32_t from, struct srv to, uint8_t flags, uint16_t tx, uint16_t id, const struct msg *m)
{
	struct { struct hdr h; uint8_t b[7 + 512]; } p;
	p.h = (struct hdr){ 1, QRTR_DATA, NODE_APPS, from, 0, 7 + m->n, to.node, to.port };
	const uint8_t q[7] = { flags, (uint8_t)tx, (uint8_t)(tx >> 8), (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)m->n, (uint8_t)(m->n >> 8) };
	memcpy(p.b, q, 7);
	memcpy(p.b + 7, m->b, m->n);
	size_t len = sizeof(p.h) + 7 + m->n;
	if (write(fd, &p, len) != (ssize_t)len) {
		LOG("send 0x%x from port 0x%x: %s", id, from, strerror(errno));
	}
}

static void
wds_step(void)
{
	struct msg m = { .n = 0 };
	const uint32_t ep[2] = { 4, 1 };        /* embedded, interface 1: as sweet_qmux.c for iOS's own connections */
	uint16_t id = 0;
	switch (c.st) {
	case BIND_MUX: put(&m, 0x10, ep, 8); put8(&m, 0x11, (uint8_t)mux); id = 0xa2; break;
	case BIND_SUB: put32(&m, 0x01, c.sub); id = 0xaf; break;
	case FAMILY:   put8(&m, 0x01, c.family ? 6 : 4); id = 0x4d; break;
	case START:
		put(&m, 0x14, c.apn, (uint32_t)strlen(c.apn));
		put8(&m, 0x19, c.family ? 6 : 4);
		put8(&m, 0x31, (uint8_t)c.profile);
		id = 0x20;
		break;
	case SETTINGS: put32(&m, 0x10, 0xa700); id = 0x2d; break; /* address, gateway, P-CSCF (PCO, list), MTU, family */
	case STOPPING: put32(&m, 0x01, c.handle); id = 0x21; break;
	default: return;
	}
	send_qmi(WDS_PORT, wds, 0, ++txn, id, &m);
}

/* QMI_IMS_DCM_PDP_ACTIVATE_IND: err 0 = connected, with the address */
static void
activate_ind(uint16_t err)
{
	struct msg m = { .n = 0 };
	put_result(&m, err);
	put8(&m, 0x01, c.id);
	if (c.has_cookie) {
		put32(&m, 0x10, c.cookie);
	}
	if (!err) {
		uint8_t a[5 + INET6_ADDRSTRLEN];
		memcpy(a, &c.family, 4);
		a[4] = (uint8_t)strlen(c.addr);
		memcpy(a + 5, c.addr, a[4]);
		put(&m, 0x11, a, 5u + a[4]);
	}
	if (c.has_inst && c.inst) {
		put32(&m, 0x12, c.inst);
	}
	LOG("-> modem: connection %u %s (error 0x%x)", c.id, err ? "FAILED" : "up", err);
	send_qmi(dcm_port, c.client, 4, ++txn, 0x20, &m);
}

static void
dcm_request(struct srv from, const uint8_t *q, uint32_t n)
{
	uint16_t tx = (uint16_t)(q[1] | q[2] << 8), id = (uint16_t)(q[3] | q[4] << 8);
	uint32_t ml = (uint32_t)(q[5] | q[6] << 8), l;
	const uint8_t *t = q + 7, *v;
	struct msg m = { .n = 0 };
	if (q[0] != 0 || ml > n - 7) {
		return;
	}
	printf("%7.3f <- modem: DCM 0x%02x, %u bytes:", now() - t0, id, ml);
	for (uint32_t i = 0; i < ml; i++) {
		printf(" %02x", t[i]);
	}
	printf("\n");
	if (id == 0x20 && (v = tlv(t, ml, 0x01, &l)) != NULL && l >= 17 && v[0] <= 100 && l >= 17u + v[0]) {
		const uint8_t *w = v + 1 + v[0];        /* APN type, RAT, address family, profiles (low half 3GPP) */
		uint32_t apn_type = le32(w), rat = le32(w + 4), xl;
		if (c.st != IDLE || apn_type != 0) {    /* one connection, and only the IMS one: never the emergency APN */
			LOG("activate for APN type %u refused (state %d)", apn_type, c.st);
			put_result(&m, 0x5e);
			send_qmi(dcm_port, from, 2, tx, id, &m);
			return;
		}
		memset(&c, 0, sizeof(c));
		c.client = from;
		memcpy(c.apn, v + 1, v[0]);
		c.family = le32(w + 8);
		c.profile = le32(w + 12) & 0xffff;
		c.sub = 1;
		if ((v = tlv(t, ml, 0x10, &xl)) && xl >= 4) { c.has_cookie = 1; c.cookie = le32(v); }
		if ((v = tlv(t, ml, 0x13, &xl)) && xl >= 4) { c.has_inst = 1; c.inst = le32(v); }
		c.id = next_id;
		next_id = next_id >= 0x63 ? 0x14 : next_id + 1;
		LOG("activate \"%s\", RAT %u, IPv%d, profile %u -> connection %u", c.apn, rat, c.family ? 6 : 4, c.profile, c.id);
		put_result(&m, 0);
		put8(&m, 0x10, c.id);
		if (c.has_cookie) { put32(&m, 0x11, c.cookie); }
		if (c.has_inst) { put32(&m, 0x12, c.inst); }
		send_qmi(dcm_port, from, 2, tx, id, &m);
		c.st = BIND_MUX;
		wds_step();
	} else if (id == 0x21 && (v = tlv(t, ml, 0x01, &l)) != NULL && l >= 1) {
		LOG("deactivate connection %u", v[0]);
		put_result(&m, 0);
		put8(&m, 0x10, v[0]);
		if (c.has_inst) { put32(&m, 0x11, c.inst); }
		send_qmi(dcm_port, from, 2, tx, id, &m);
		if (c.st == UP && v[0] == c.id) {
			c.st = STOPPING;
			wds_step();
		}
	} else {
		put_result(&m, id == 0x23 || id == 0x2e || id == 0x33 || id == 0x34 ? 0 : 0x5e);
		send_qmi(dcm_port, from, 2, tx, id, &m);
	}
}

static void
wds_msg(const uint8_t *q, uint32_t n)
{
	uint16_t id = (uint16_t)(q[3] | q[4] << 8), res = 0, err = 0;
	uint32_t ml = (uint32_t)(q[5] | q[6] << 8), l;
	const uint8_t *t = q + 7, *v;
	if (ml > n - 7) {
		return;
	}
	if (q[0] == 4) {
		if (id == 0x22 && (v = tlv(t, ml, 0x01, &l)) && l >= 1) {
			const uint8_t *e = tlv(t, ml, 0x11, &l);
			LOG("WDS: connection status %u%s", v[0], v[0] == 2 ? " (connected)" : v[0] == 1 ? " (disconnected)" : "");
			if (e && l >= 4) {
				LOG("     end reason type %u code %u", e[0] | e[1] << 8, e[2] | e[3] << 8);
			}
			if (v[0] == 1 && c.st == UP) {
				activate_ind(1);
				c.st = IDLE;
			}
		}
		return;
	}
	if (q[0] != 2) {
		return;
	}
	if ((v = tlv(t, ml, 0x02, &l)) && l >= 4) {
		res = (uint16_t)(v[0] | v[1] << 8);
		err = (uint16_t)(v[2] | v[3] << 8);
	}
	LOG("WDS 0x%02x: %s 0x%x", id, res ? "ERROR" : "ok", err);
	if (id == 0x20 && res) {
		if ((v = tlv(t, ml, 0x11, &l)) && l >= 4) {
			LOG("     end reason type %u code %u", v[0] | v[1] << 8, v[2] | v[3] << 8);
		}
	}
	if (c.st == STOPPING) {
		c.st = IDLE;
	} else if (res && c.st != IDLE && c.st != UP && c.st != SETTINGS) {
		activate_ind(err);
		c.st = IDLE;
	} else if (c.st == BIND_MUX && id == 0xa2) {
		c.st = BIND_SUB;
		wds_step();
	} else if (c.st == BIND_SUB && id == 0xaf) {
		c.st = FAMILY;
		wds_step();
	} else if (c.st == FAMILY && id == 0x4d) {
		c.st = START;
		wds_step();
	} else if (c.st == START && id == 0x20) {
		v = tlv(t, ml, 0x01, &l);
		c.handle = v && l >= 4 ? le32(v) : 0;
		c.st = SETTINGS;
		wds_step();
	} else if (c.st == SETTINGS && id == 0x2d) {
		const uint8_t *a = tlv(t, ml, c.family ? 0x25 : 0x1e, &l);
		if (c.family && a && l >= 16) {
			inet_ntop(AF_INET6, a, c.addr, sizeof(c.addr));
		} else if (!c.family && a && l >= 4) {
			const uint8_t r[4] = { a[3], a[2], a[1], a[0] };
			inet_ntop(AF_INET, r, c.addr, sizeof(c.addr));
		}
		printf("%7.3f      settings:", now() - t0);
		for (uint32_t o = 0; o + 3 <= ml; o += 3u + (uint32_t)(t[o + 1] | t[o + 2] << 8)) {
			printf(" 0x%02x[%u]", t[o], t[o + 1] | t[o + 2] << 8);
		}
		printf(" address \"%s\"\n", c.addr);
		c.st = UP;
		activate_ind(c.addr[0] ? 0 : 1);
	}
}

static void
imsa_msg(const uint8_t *q, uint32_t n)
{
	static uint8_t last[2][512];
	static uint32_t ln[2];
	uint16_t id = (uint16_t)(q[3] | q[4] << 8);
	uint32_t ml = (uint32_t)(q[5] | q[6] << 8);
	int k = id == 0x21;
	if (q[0] != 2 || (id != 0x20 && id != 0x21) || ml > n - 7 || ml > 512 || (ml == ln[k] && !memcmp(last[k], q + 7, ml))) {
		return;
	}
	memcpy(last[k], q + 7, ml);
	ln[k] = ml;
	printf("%7.3f IMS %s:", now() - t0, k ? "services" : "registration");
	const uint8_t *t = q + 7;
	for (uint32_t o = 0; o + 3 <= ml;) {
		uint32_t l = (uint32_t)(t[o + 1] | t[o + 2] << 8), x = 0;
		if (o + 3 + l > ml) {
			break;
		}
		if (!k && t[o] == 0x13) {
			printf(" 0x13=\"%.*s\"", (int)l, (const char *)t + o + 3);
		} else {
			for (uint32_t i = 0; i < l && i < 4; i++) {
				x |= (uint32_t)t[o + 3 + i] << (8 * i);
			}
			printf(" 0x%02x=%u", t[o], x);
		}
		o += 3 + l;
	}
	printf("\n");
}

static void on_sig(int s) { (void)s; quit = 1; }

int
main(int argc, char **argv)
{
	static uint8_t raw[sizeof(struct hdr) + 65536];
	int secs = argc > 1 ? atoi(argv[1]) : 60, announced = 0;
	uint32_t p1 = WDS_PORT, p2 = IMSA_PORT;
	if (argc > 2) {
		mux = (uint32_t)atoi(argv[2]);
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGHUP, on_sig);
	t0 = now();
	if (mux < 2 || mux > 254 || (fd = open("/dev/qrtr", O_RDWR)) < 0 || ioctl(fd, IOC_PORT, &dcm_port) || ioctl(fd, IOC_BIND, &p1) ||
	    ioctl(fd, IOC_BIND, &p2)) {
		printf("/dev/qrtr: %s\n", strerror(errno));
		return 1;
	}
	double end = t0 + secs, poll = 0, stop = 0;
	for (;;) {
		double t = now();
		if ((t >= end || quit) && !stop) {
			stop = t + 3;
			if (c.st == UP) {
				LOG("time is up: stopping the connection");
				c.st = STOPPING;
				wds_step();
			}
		}
		if (stop && (t >= stop || c.st == IDLE)) {
			break;
		}
		if (!announced && wds.port && t > t0 + 0.3) {
			struct { struct hdr h; uint32_t w[5]; } s = { { 1, QRTR_NEW_SERVER, NODE_APPS, PORT_CTRL, 0, 20, 0, PORT_CTRL },
				{ QRTR_NEW_SERVER, SVC_DCM, 1, NODE_APPS, dcm_port } };
			announced = 1;
			LOG("offering 0x302 on port 0x%x; WDS %u:0x%x, IMSA %u:0x%x, mux %u", dcm_port, wds.node, wds.port, imsa.node, imsa.port, mux);
			if (imsa.port) {
				struct msg m = { .n = 0 };
				put32(&m, 0x10, 0);
				send_qmi(IMSA_PORT, imsa, 0, ++txn, 0x33, &m);
			}
			if (write(fd, &s, sizeof(s)) != (ssize_t)sizeof(s)) {
				LOG("announce: %s", strerror(errno));
			}
		}
		if (announced && imsa.port && t >= poll) {
			struct msg m = { .n = 0 };
			send_qmi(IMSA_PORT, imsa, 0, ++txn, 0x20, &m);
			send_qmi(IMSA_PORT, imsa, 0, ++txn, 0x21, &m);
			poll = t + 1;
		}
		struct timeval tv = { 0, 200000 };
		fd_set r;
		FD_ZERO(&r);
		FD_SET(fd, &r);
		if (select(fd + 1, &r, NULL, NULL, &tv) <= 0) {
			continue;
		}
		struct hdr h;
		ssize_t n = read(fd, raw, sizeof(raw));
		if (n < (ssize_t)sizeof(h)) {
			continue;
		}
		memcpy(&h, raw, sizeof(h));
		const uint8_t *q = raw + sizeof(h);
		uint32_t l = (uint32_t)n - (uint32_t)sizeof(h);
		if (h.type == QRTR_NEW_SERVER && l >= 20 && le32(q + 12) != NODE_APPS) {
			struct srv s = { le32(q + 12), le32(q + 16) };
			if (le32(q + 4) == SVC_WDS && !wds.port) { wds = s; }
			if (le32(q + 4) == SVC_IMSA) { imsa = s; }
			continue;
		}
		if (h.type != QRTR_DATA) {
			continue;
		}
		if (h.confirm_rx) {
			struct { struct hdr h; uint32_t w[5]; } m = { { 1, QRTR_RESUME_TX, NODE_APPS, h.dst_port, 0, 20, h.src_node, h.src_port },
				{ QRTR_RESUME_TX, NODE_APPS, h.dst_port, 0, 0 } };
			(void)!write(fd, &m, sizeof(m));
		}
		if (l < 7) {
			continue;
		}
		if (h.dst_port == dcm_port) {
			dcm_request((struct srv){ h.src_node, h.src_port }, q, l);
		} else if (h.dst_port == WDS_PORT) {
			wds_msg(q, l);
		} else if (h.dst_port == IMSA_PORT) {
			imsa_msg(q, l);
		}
	}
	LOG("done");
	return 0;
}
