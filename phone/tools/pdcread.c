/*
 * pdcread: ask the modem which carrier configuration (MCFG / "MBN") it has selected and which ones it stores.
 *
 * Read only by construction: qmi_send() sends the queries in allowed[] and nothing else. Setting, loading,
 * deleting and (de)activating a configuration (0x23, 0x25, 0x26, 0x27, 0x2b) and "set feature" (0x2e) write the modem's storage and have no code
 * here on purpose; sweet_qmux.c keeps all of PDC away from iOS for the same reason.
 *
 * Talks QRTR through /dev/sweet-mqrtr-aux (needs kern.sweet_mqrtr_aux & 1; one opener at a time). Message layout:
 * libqmi data/qmi-service-pdc.json; 0x2d (TLV 0x01 = slot) from the tables in the Pixel's libqmiservices.so. Of its answer
 * TLV 0x11 is the selection mode: Android's pdc_enable_auto_selection() sets it to 3, and TLV 0x13 to 1, to let the modem
 * choose a carrier file by SIM; 0 = off. The answer to each query comes as an indication with the same message number.
 *
 * A configuration's ID is the SHA-1 of its mcfg_sw.mbn file. The list stops at 25 (TLV 0x12 = 1: there are more), so to
 * learn whether the modem has a given file, ask by ID: pdcread SHA1 [SHA1...].
 *
 * Output names the carrier: do not commit it.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#define DEV             "/dev/sweet-mqrtr-aux"
#define SVC_PDC         0x24u
#define SRC_PORT        0x4700u         /* SBB_AUX_PORT0 */
#define NODE_APPS       1u
#define QRTR_DATA       1u
#define QRTR_NEW_SERVER 4u
#define QRTR_RESUME_TX  7u

enum { GET_SELECTED = 0x22, LIST_CONFIGS = 0x24, GET_INFO = 0x28, GET_FEATURE = 0x2d };
#define SVC_IMSS        0x12u           /* IMS settings: 0x90 which services are switched on */
#define SVC_IMSA        0x21u           /* IMS application: 0x20 registration, 0x21 services */
static const struct { uint8_t svc; uint16_t msg; } allowed[] = {
	{ SVC_PDC, GET_SELECTED }, { SVC_PDC, LIST_CONFIGS }, { SVC_PDC, GET_INFO }, { SVC_PDC, GET_FEATURE },
	{ SVC_IMSA, 0x20 }, { SVC_IMSA, 0x21 }, { SVC_IMSS, 0x90 },
	{ SVC_IMSA, 0x33 }, { SVC_IMSS, 0x98 },         /* bind: which SIM this client asks about; gone when it closes */
};

struct hdr { uint32_t ver, type, src_node, src_port, confirm_rx, size, dst_node, dst_port; };

static int fd = -1;
static uint32_t svc = SVC_PDC, pdc_node, pdc_port;       /* the server being asked */
static uint16_t txn;

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static double
now(void)
{
	struct timeval t;
	gettimeofday(&t, NULL);
	return (double)t.tv_sec + t.tv_usec / 1e6;
}

/*
 * QRTR flow control: a sender stops after 10 unconfirmed packets to a port (it marks one with confirm_rx before that)
 * until the receiver sends RESUME_TX. The block belongs to the port number and outlives this process.
 */
static void
resume(void)
{
	struct { struct hdr h; uint32_t w[5]; } m = {
		{ 1, QRTR_RESUME_TX, NODE_APPS, SRC_PORT, 0, 20, pdc_node, pdc_port },
		{ QRTR_RESUME_TX, NODE_APPS, SRC_PORT, 0, 0 },
	};
	if (write(fd, &m, sizeof(m)) != (ssize_t)sizeof(m)) {
		printf("  RESUME_TX failed: %s\n", strerror(errno));
	}
}

/* one packet: > 0 payload length, 0 timeout, < 0 error */
static int
rx(struct hdr *h, uint8_t *b, size_t cap, double until)
{
	static uint8_t raw[sizeof(struct hdr) + 65536];
	double left = until - now();
	if (left <= 0) {
		return 0;
	}
	struct timeval tv = { (time_t)left, (int)((left - (double)(time_t)left) * 1e6) };
	fd_set r;
	FD_ZERO(&r);
	FD_SET(fd, &r);
	int s = select(fd + 1, &r, NULL, NULL, &tv);
	if (s <= 0) {
		return s;
	}
	ssize_t n = read(fd, raw, sizeof(raw));
	if (n < (ssize_t)sizeof(*h)) {
		return -1;
	}
	memcpy(h, raw, sizeof(*h));
	size_t l = (size_t)n - sizeof(*h);
	if (l > h->size) {
		l = h->size;
	}
	if (l > cap) {
		l = cap;
	}
	memcpy(b, raw + sizeof(*h), l);
	return (int)l + 1;              /* +1: an empty payload is not a timeout */
}

static const uint8_t *
tlv(const uint8_t *p, uint32_t n, uint8_t t, uint32_t *l)
{
	for (uint32_t o = 0; o + 3 <= n;) {
		uint32_t x = (uint32_t)p[o + 1] | (uint32_t)p[o + 2] << 8;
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

static int
qmi_send(uint16_t msg, const uint8_t *tl, uint16_t tn)
{
	int ok = 0;
	for (unsigned i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		ok |= allowed[i].svc == svc && allowed[i].msg == msg;
	}
	if (!ok || tn > 256) {
		errno = EPERM;
		return -1;
	}
	uint8_t b[sizeof(struct hdr) + 7 + 256];
	struct hdr h = { 1, QRTR_DATA, NODE_APPS, SRC_PORT, 0, 7u + tn, pdc_node, pdc_port };
	memcpy(b, &h, sizeof(h));
	uint8_t *q = b + sizeof(h);
	txn++;
	q[0] = 0;
	q[1] = (uint8_t)txn; q[2] = (uint8_t)(txn >> 8);
	q[3] = (uint8_t)msg; q[4] = (uint8_t)(msg >> 8);
	q[5] = (uint8_t)tn;  q[6] = (uint8_t)(tn >> 8);
	memcpy(q + 7, tl, tn);
	size_t len = sizeof(h) + 7u + tn;
	return write(fd, b, len) == (ssize_t)len ? 0 : -1;
}

/* send, check the response, return the TLVs of the indication (length, or < 0) */
static int
query(uint16_t msg, const uint8_t *tl, uint16_t tn, uint8_t *out, size_t cap)
{
	static uint8_t b[65536];
	struct hdr h;
	if (qmi_send(msg, tl, tn) != 0) {
		printf("  0x%02x: send failed: %s\n", msg, strerror(errno));
		return -1;
	}
	double until = now() + 4;
	int n;
	while ((n = rx(&h, b, sizeof(b), until)) > 0) {
		n--;
		if (h.type != QRTR_DATA || h.src_node != pdc_node || h.src_port != pdc_port || n < 7 ||
		    (b[3] | b[4] << 8) != msg) {
			if (h.type == QRTR_DATA && h.confirm_rx) {
				resume();
			}
			continue;
		}
		if (h.confirm_rx) {
			resume();
		}
		uint32_t ml = (uint32_t)(b[5] | b[6] << 8), l;
		if (ml > (uint32_t)n - 7) {
			return -1;
		}
		if (b[0] == 2) {
			const uint8_t *r = tlv(b + 7, ml, 0x02, &l);
			if (r && l >= 4 && (r[0] | r[1] << 8) != 0) {
				printf("  0x%02x: refused, QMI error 0x%x\n", msg, r[2] | r[3] << 8);
				return -1;
			}
			if (svc != SVC_PDC) {   /* the answer is in the response itself */
				if (ml > cap) {
					return -1;
				}
				memcpy(out, b + 7, ml);
				return (int)ml;
			}
		} else if (b[0] == 4 && svc == SVC_PDC) {
			const uint8_t *r = tlv(b + 7, ml, 0x01, &l);
			if (r && l >= 2 && (r[0] | r[1] << 8) != 0) {
				printf("  0x%02x: result 0x%x%s\n", msg, r[0] | r[1] << 8,
				    r[0] == 0x10 && r[1] == 0 ? " (not provisioned: none selected)" : "");
				return -1;
			}
			if (ml > cap) {
				return -1;
			}
			memcpy(out, b + 7, ml);
			return (int)ml;
		}
	}
	printf("  0x%02x: no answer\n", msg);
	return -1;
}

/* a further indication of the same number: its TLVs, or <= 0 */
static int
next_ind(uint16_t msg, uint8_t *out, size_t cap)
{
	static uint8_t b[65536];
	struct hdr h;
	double until = now() + 2;
	int n;
	while ((n = rx(&h, b, sizeof(b), until)) > 0) {
		n--;
		if (h.type == QRTR_DATA && h.confirm_rx) {
			resume();
		}
		if (h.type != QRTR_DATA || h.src_node != pdc_node || h.src_port != pdc_port || n < 7 || b[0] != 4 ||
		    (b[3] | b[4] << 8) != msg) {
			continue;
		}
		uint32_t ml = (uint32_t)(b[5] | b[6] << 8);
		if (ml > (uint32_t)n - 7 || ml > cap) {
			return -1;
		}
		memcpy(out, b + 7, ml);
		return (int)ml;
	}
	return 0;
}

static void
info(uint32_t type, const uint8_t *id, uint8_t il, const char *what)
{
	static uint8_t o[4096];
	uint8_t q[3 + 5 + 255 + 7];
	uint16_t n = 0;
	printf("%-9s %s id ", what, type ? "sw" : "hw");
	for (int i = 0; i < il; i++) {
		printf("%02x", id[i]);
	}
	printf("\n");
	if (il > 200) {
		return;
	}
	q[n++] = 0x01; q[n++] = (uint8_t)(5 + il); q[n++] = 0;
	q[n++] = (uint8_t)type; q[n++] = 0; q[n++] = 0; q[n++] = 0; q[n++] = il;
	memcpy(q + n, id, il);
	n = (uint16_t)(n + il);
	const uint8_t tok[7] = { 0x10, 4, 0, 1, 0, 0, 0 };
	memcpy(q + n, tok, 7);
	n += 7;
	int m = query(GET_INFO, q, n, o, sizeof(o));
	if (m < 0) {
		return;
	}
	uint32_t l;
	const uint8_t *p = tlv(o, (uint32_t)m, 0x12, &l);
	printf("          \"%.*s\"", p ? (int)l : 0, p ? (const char *)p : "");
	p = tlv(o, (uint32_t)m, 0x13, &l);
	printf(" version 0x%08x", p && l >= 4 ? le32(p) : 0);
	p = tlv(o, (uint32_t)m, 0x11, &l);
	printf(" size %u\n", p && l >= 4 ? le32(p) : 0);
}

/* print every number in a response except the result (TLV 0x02); text (IMSA 0x20, TLV 0x13) as it is */
static void
show(uint16_t msg, const char *what)
{
	static uint8_t o[4096];
	int n = query(msg, NULL, 0, o, sizeof(o));
	printf("%s:", what);
	for (uint32_t at = 0; n > 0 && at + 3 <= (uint32_t)n;) {
		uint32_t tl = (uint32_t)(o[at + 1] | o[at + 2] << 8), v = 0;
		if (at + 3 + tl > (uint32_t)n) {
			break;
		}
		for (uint32_t i = 0; i < tl && i < 4; i++) {
			v |= (uint32_t)o[at + 3 + i] << (8 * i);
		}
		if (o[at] == 0x13 && svc == SVC_IMSA && msg == 0x20) {
			printf(" 0x13=\"%.*s\"", (int)tl, (const char *)o + at + 3);
		} else if (o[at] != 0x02) {
			printf(" 0x%02x=%u", o[at], v);
		}
		at += 3 + tl;
	}
	printf("\n");
}

int
main(int argc, char **argv)
{
	static uint8_t b[65536], o[65536];
	struct hdr h;
	int all = argc > 1 && strcmp(argv[1], "-l") == 0, n;
	setvbuf(stdout, NULL, _IOLBF, 0);
	if ((fd = open(DEV, O_RDWR)) < 0) {
		printf("%s: %s\n", DEV, strerror(errno));
		return 1;
	}
	int ims = argc > 1 && strcmp(argv[1], "-r") == 0;
	double until = now() + 2;
	if (ims) {                              /* pdcread -r: the modem's own IMS (libqmi names in the comments) */
		uint32_t node[2] = { 0, 0 }, port[2] = { 0, 0 };
		while ((!port[0] || !port[1]) && (n = rx(&h, b, sizeof(b), until)) > 0) {
			uint32_t v = h.type == QRTR_NEW_SERVER && n > 20 ? le32(b + 4) : 0;
			if (v == SVC_IMSA || v == SVC_IMSS) {
				node[v == SVC_IMSS] = le32(b + 12);
				port[v == SVC_IMSS] = le32(b + 16);
			}
		}
		for (int i = 0; i < 2; i++) {
			svc = i ? SVC_IMSS : SVC_IMSA;
			pdc_node = node[i];
			pdc_port = port[i];
			if (!pdc_port) {
				printf("service 0x%02x: not offered by the modem\n", svc);
				continue;
			}
			resume();
			static uint8_t o[4096];         /* without the bind every question gets error 0x46 */
			const uint8_t primary[7] = { (uint8_t)(i ? 0x01 : 0x10), 4, 0, 0, 0, 0, 0 };
			(void)query(i ? 0x98 : 0x33, primary, sizeof(primary), o, sizeof(o));
			if (i == 0) {
				/* 0x12: 0 not registered, 1 registering, 2 registered, 3 limited; 0x11 error; 0x14: 0 Wi-Fi, 1 mobile */
				show(0x20, "registration");
				/* 0x10 SMS, 0x11 voice, 0x12 video: 0 unavailable, 1 limited, 2 available */
				show(0x21, "services");
			} else {
				/* 0x11 voice, 0x12 video, 0x15 Wi-Fi calling, 0x19 registration, 0x1b SMS: 1 = on */
				show(0x90, "switched on");
			}
		}
		close(fd);
		return 0;
	}
	while (!pdc_port && (n = rx(&h, b, sizeof(b), until)) > 0) {
		if (h.type == QRTR_NEW_SERVER && n > 20 && le32(b + 4) == SVC_PDC) {
			pdc_node = le32(b + 12);
			pdc_port = le32(b + 16);
		}
	}
	if (!pdc_port) {
		printf("the modem does not offer PDC (0x24)\n");
		return 1;
	}
	resume();                       /* an earlier run may have left the port blocked */
	if (argc > 1 && argv[1][0] != '-') {    /* pdcread SHA1...: does the modem have these carrier files? */
		for (int i = 1; i < argc; i++) {
			uint8_t id[20];
			unsigned v, k = 0;
			while (k < sizeof(id) && sscanf(argv[i] + 2 * k, "%2x", &v) == 1) {
				id[k++] = (uint8_t)v;
			}
			if (k == sizeof(id)) {
				info(1, id, sizeof(id), "asked");
			}
		}
		close(fd);
		return 0;
	}
	/* type; then as asked: no slot named, by subscription (TLV 0x11), by slot (TLV 0x12) */
	for (int c = 0; c < 10; c++) {
		uint8_t type = (uint8_t)(c / 5), how = (uint8_t)(c % 5);
		uint8_t q[21] = { 0x01, 4, 0, type, 0, 0, 0, 0x10, 4, 0, 1, 0, 0, 0,
			(uint8_t)(how > 2 ? 0x12 : 0x11), 4, 0, (uint8_t)(how ? (how - 1) & 1 : 0), 0, 0, 0 };
		printf("== %s, %s\n", type ? "carrier (sw)" : "hardware (hw)", how == 0 ? "no slot named" :
		    how == 1 ? "subscription 0" : how == 2 ? "subscription 1" : how == 3 ? "slot 0" : "slot 1");
		if ((n = query(GET_SELECTED, q, how ? 21 : 14, o, sizeof(o))) < 0) {
			continue;
		}
		static uint8_t sel[4096];
		if (n > (int)sizeof(sel)) {
			continue;
		}
		memcpy(sel, o, (size_t)n);
		for (uint8_t t = 0x11; t <= 0x12; t++) {
			uint32_t l;
			const uint8_t *p = tlv(sel, (uint32_t)n, t, &l);
			const char *what = t == 0x11 ? "active" : "pending";
			if (!p || l < 1 || p[0] == 0 || p[0] > l - 1) {
				printf("%-9s none\n", what);
				continue;
			}
			info(type, p + 1, p[0], what);
		}
	}
	for (uint32_t slot = 0; slot < 2; slot++) {
		const uint8_t q[14] = { 0x01, 4, 0, (uint8_t)slot, 0, 0, 0, 0x10, 4, 0, 1, 0, 0, 0 };
		printf("== features, slot %u:", slot);
		n = query(GET_FEATURE, q, sizeof(q), o, sizeof(o));
		for (uint32_t at = 0; n > 0 && at + 3 <= (uint32_t)n;) {
			uint32_t tl = (uint32_t)(o[at + 1] | o[at + 2] << 8), v = 0;
			for (uint32_t i = 0; i < tl && i < 4 && at + 3 + i < (uint32_t)n; i++) {
				v |= (uint32_t)o[at + 3 + i] << (8 * i);
			}
			if (o[at] > 0x10) {
				printf(" 0x%02x=%u", o[at], v);
			}
			at += 3 + tl;
		}
		printf("\n");
	}
	for (uint32_t type = 0; type < 2; type++) {
		const uint8_t q[14] = { 0x10, 4, 0, 1, 0, 0, 0, 0x11, 4, 0, (uint8_t)type, 0, 0, 0 };
		static uint8_t list[65536];
		uint32_t l;
		if ((n = query(LIST_CONFIGS, q, sizeof(q), o, sizeof(o))) < 0) {
			continue;
		}
		/* collect until the modem is quiet; it sends at most 25 */
		const uint8_t *p;
		unsigned got = 0, parts = 0;
		uint32_t used = 0;
		for (;;) {
			p = tlv(o, (uint32_t)n, 0x11, &l);
			if (p && l > 1 && used + l - 1 <= sizeof(list)) {
				memcpy(list + used, p + 1, l - 1);
				used += l - 1;
				got += p[0];
			}
			parts++;
			for (uint32_t at = 0; at + 3 <= (uint32_t)n; at += 3u + (uint32_t)(o[at + 1] | o[at + 2] << 8)) {
				uint32_t tl = (uint32_t)(o[at + 1] | o[at + 2] << 8);
				if (o[at] != 0x11 && o[at] != 0x10 && o[at] != 0x01 && tl >= 1 && at + 3 + tl <= (uint32_t)n) {
					printf("  0x24: TLV 0x%02x, %u bytes, starts 0x%02x%s\n", o[at], tl, o[at + 3],
					    o[at] == 0x12 && o[at + 3] ? " (the list is cut short)" : "");
				}
			}
			if ((n = next_ind(LIST_CONFIGS, o, sizeof(o))) <= 0) {
				break;
			}
		}
		printf("== %u stored %s configurations, in %u part(s)\n", got, type ? "carrier (sw)" : "hardware (hw)", parts);
		for (uint32_t at = 0; all && at + 5 <= used;) {
			uint8_t il = list[at + 4];
			if (at + 5 + il > used) {
				break;
			}
			info(le32(list + at), list + at + 5, il, "stored");
			at += 5u + il;
		}
	}
	close(fd);
	return 0;
}
