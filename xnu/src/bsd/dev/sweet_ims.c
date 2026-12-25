/*
 * redfin TEL-06: the data connection of the modem's own IMS (voice over LTE).
 *
 * The Pixel 5 modem registers for VoLTE itself, but asks the phone side for the "ims" data connection: it is the client
 * of QMI service 0x302 (IMS DCM), which Android's imsdatadaemon serves. Nothing served it here, so the modem never
 * registered and every call fell back to 2G/3G. This thread is that service:
 *   0x20 activate   -> response (connection number, cookie, instance); WDS as libdsi_netctrl does it (bind mux 0xa2, bind
 *                      SIM 0xaf, IP family 0x4d, start 0x20 with APN + family + 3GPP profile, settings 0x2d); indication
 *                      0x20 with the address as text. Failed or lost: indication 0x20 with error 0x0d, no address.
 *   0x21 deactivate -> response, WDS stop.      0x22 get address -> response + indication 0x22.
 *   0x24 (indication) the network changed the address.      0x23, 0x2e, 0x33, 0x34 -> success (phone-side media: unused).
 * One connection, and only APN type 0 (IMS): the others, the emergency one among them, are refused as unknown, so the
 * modem uses its other ways (circuit-switched) for those.
 * The packets stay inside the modem: mux SWEET_IMS_MUX belongs to no pdp_ip unit, sweet_ipa.c drops what comes on it.
 * Nothing is stored in the modem. If the SIM's carrier file has no VoLTE the modem asks nothing and this thread sleeps.
 *
 * kern.sweet_ims: 1 (default; boot-arg sweetims) serve it, 0 withdraw the service (the modem leaves IMS).
 * kern.sweet_ims_state: the connection and what the modem's IMSA service (0x21) says of the registration.
 * Lines: "SWEET IMS: ..." (never an address or an identity).
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <netinet/in.h>
#include <kern/locks.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <libkern/libkern.h>
#include "sweet_bb.h"
#include "sweet_ipa.h"

extern kern_return_t kernel_thread_start(thread_continue_t, void *, thread_t *);
extern void thread_deallocate(thread_t);

#define IMS_SAY(fmt, ...)       printf("SWEET IMS: " fmt, ##__VA_ARGS__)

#define SVC_DCM                 0x302u
#define SVC_WDS                 0x01u
#define SVC_IMSA                0x21u
#define SWEET_IMS_MUX           9u      /* iOS uses 1..8 (pdp_ip0..7) */
#define QMI_ERR_NO_NETWORK      0x0du   /* what imsdatadaemon puts in the "no connection" indication (its result stays 0) */
#define QMI_ERR_NOT_SUPPORTED   0x5eu
#define IMS_ID_MIN              0x14u   /* connection numbers of imsdatadaemon (qpDplFetchUniqueAppID): 0x14..0x63 */
#define IMS_ID_MAX              0x63u
#define IMS_REQ_MS              10000u  /* WDS answers */
#define IMS_START_MS            90000u  /* StartNetworkInterface: the network's answer */
#define IMS_DATA_MS             60000u  /* wait for the IPA and the modem's data format after a boot */
#define IMS_IOS_MS              30000u  /* of these, wait for iOS's own data call (kern.sweet_ims_wait 2) */

struct ims_pkt {
	struct ims_pkt *next;
	struct sbb_qrtr_hdr h;
	uint32_t n;
	uint8_t d[];
};

static LCK_GRP_DECLARE(ims_grp, "sweet_ims");
static LCK_MTX_DECLARE(ims_lock, &ims_grp);
static struct ims_pkt *ims_first, *ims_last;
static uint32_t ims_q_count, ims_q_dropped;
static bool ims_wake_flag, ims_ready;
static int ims_on = 1;
static int ims_wait = 1;        /* before our connection starts: 1 the data path runs, 2 iOS's own data call is up (30 s at most) */

struct ims_peer { uint32_t node, port; };

/* everything below belongs to the thread; the state sysctl only reads single words of it */
enum { C_IDLE, C_WAIT_DATA, C_BIND_MUX, C_BIND_SUB, C_FAMILY, C_START, C_SETTINGS, C_UP, C_STOPPING };
static const char *const st_name[] = { "none", "waiting for the data path", "bind mux", "bind SIM", "IP family", "starting",
	"settings", "up", "stopping" };
static struct {
	int st;
	struct ims_peer client;
	uint64_t deadline;
	uint8_t id, has_cookie, has_inst;
	uint32_t cookie, inst, family, profile, handle;
	char apn[101], addr[MAX_IPv6_STR_LEN];
} c;
static struct ims_peer wds, imsa;
static uint16_t txn;
static uint8_t next_id = IMS_ID_MIN;
static bool announced;
static int reg_state = -1, reg_error = -1, reg_tech = -1, svc_voice = -1, svc_sms = -1;
static uint32_t n_req, n_up, n_fail, n_lost;

/* ---- queue: from the link thread and /dev/qrtr ---- */

bool
sweet_ims_port(uint32_t port)
{
	return port >= SBB_IMS_PORT0 && port < SBB_IMS_PORT0 + 3u;
}

void
sweet_ims_wake(void)
{
	if (!ims_ready) {
		return;
	}
	lck_mtx_lock(&ims_lock);
	ims_wake_flag = true;
	wakeup(&ims_wake_flag);
	lck_mtx_unlock(&ims_lock);
}

void
sweet_ims_enqueue(const struct sbb_qrtr_hdr *h, const uint8_t *d, uint32_t n)
{
	if (!ims_ready || n > 8192) {
		return;
	}
	struct ims_pkt *p = kalloc_data(sizeof(*p) + n, Z_WAITOK);
	if (p == NULL) {
		return;
	}
	p->next = NULL;
	p->h = *h;
	p->n = n;
	if (n) {
		memcpy(p->d, d, n);
	}
	lck_mtx_lock(&ims_lock);
	if (ims_q_count < 128) {
		if (ims_last != NULL) {
			ims_last->next = p;
		} else {
			ims_first = p;
		}
		ims_last = p;
		ims_q_count++;
		p = NULL;
		ims_wake_flag = true;
		wakeup(&ims_wake_flag);
	} else {
		ims_q_dropped++;
	}
	lck_mtx_unlock(&ims_lock);
	if (p != NULL) {
		kfree_data(p, sizeof(*p) + n);
	}
}

static struct ims_pkt *
ims_pop(void)
{
	lck_mtx_lock(&ims_lock);
	struct ims_pkt *p = ims_first;
	if (p != NULL) {
		ims_first = p->next;
		if (ims_first == NULL) {
			ims_last = NULL;
		}
		ims_q_count--;
	}
	lck_mtx_unlock(&ims_lock);
	return p;
}

/* ---- QMI ---- */

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)le16(p) | (uint32_t)le16(p + 2) << 16; }

static const uint8_t *
tlv(const uint8_t *p, uint32_t n, uint8_t t, uint32_t *l)
{
	for (uint32_t o = 0; o + 3 <= n;) {
		uint32_t x = le16(p + o + 1);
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

struct ims_msg { uint32_t n; uint8_t b[300]; };        /* b: 7 bytes of QMI header, then the TLVs */

static void
put(struct ims_msg *m, uint8_t t, const void *v, uint32_t l)
{
	if (m->n + 3 + l <= sizeof(m->b)) {
		m->b[m->n] = t;
		m->b[m->n + 1] = (uint8_t)l;
		m->b[m->n + 2] = (uint8_t)(l >> 8);
		memcpy(m->b + m->n + 3, v, l);
		m->n += 3 + l;
	}
}
static void put8(struct ims_msg *m, uint8_t t, uint8_t v) { put(m, t, &v, 1); }
static void put32(struct ims_msg *m, uint8_t t, uint32_t v) { put(m, t, &v, 4); }

static void
put_result(struct ims_msg *m, uint16_t res, uint16_t err)
{
	uint16_t r[2] = { res, err };
	put(m, 0x02, r, 4);
}

/* u32 family, u8 length, the address as text */
static void
put_addr(struct ims_msg *m, uint8_t t)
{
	uint8_t a[5 + sizeof(c.addr)];
	uint32_t l = (uint32_t)strnlen(c.addr, sizeof(c.addr));
	memcpy(a, &c.family, 4);
	a[4] = (uint8_t)l;
	memcpy(a + 5, c.addr, l);
	put(m, t, a, 5 + l);
}

/* flags: 0 request, 2 response, 4 indication */
static int
send_qmi(uint32_t from, struct ims_peer to, uint8_t flags, uint16_t tx, uint16_t id, struct ims_msg *m)
{
	uint32_t ml = m->n - 7;
	const uint8_t q[7] = { flags, (uint8_t)tx, (uint8_t)(tx >> 8), (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)ml, (uint8_t)(ml >> 8) };
	memcpy(m->b, q, 7);
	int e = sbb_qrtr_send(SBB_QRTR_DATA, from, to.node, to.port, m->b, m->n);
	if (e) {
		IMS_SAY("message 0x%02x not sent (%d)\n", id, e);
	}
	return e;
}

/* ---- the modem's registration (IMSA) ---- */

static void
imsa_ask(bool first)
{
	if (imsa.port == 0) {
		return;
	}
	if (first) {
		struct ims_msg b = { .n = 7 }, r = { .n = 7 };
		put32(&b, 0x10, 0);
		send_qmi(SBB_IMS_IMSA_PORT, imsa, 0, ++txn, 0x33, &b);  /* bind: first subscription */
		put8(&r, 0x10, 1);
		put8(&r, 0x11, 1);
		send_qmi(SBB_IMS_IMSA_PORT, imsa, 0, ++txn, 0x22, &r);  /* tell me about changes: 0x23, 0x24 */
	}
	struct ims_msg a = { .n = 7 }, s = { .n = 7 };
	send_qmi(SBB_IMS_IMSA_PORT, imsa, 0, ++txn, 0x20, &a);
	send_qmi(SBB_IMS_IMSA_PORT, imsa, 0, ++txn, 0x21, &s);
}

static int
tlv_int(const uint8_t *t, uint32_t n, uint8_t id)
{
	uint32_t l;
	const uint8_t *v = tlv(t, n, id, &l);
	return v == NULL || l == 0 ? -1 : l >= 4 ? (int)le32(v) : l >= 2 ? (int)le16(v) : v[0];
}

static void
imsa_msg(const uint8_t *q, uint32_t n)
{
	uint16_t id = le16(q + 3);
	uint32_t ml = n - 7;
	if (q[0] == 4 && (id == 0x23 || id == 0x24)) {
		imsa_ask(false);
	} else if (q[0] == 2 && id == 0x20) {
		int s = tlv_int(q + 7, ml, 0x12), e = tlv_int(q + 7, ml, 0x11), te = tlv_int(q + 7, ml, 0x14);
		if (s != reg_state || e != reg_error || te != reg_tech) {
			static const char *const nm[] = { "not registered", "registering", "REGISTERED", "limited" };
			reg_state = s;
			reg_error = e;
			reg_tech = te;
			IMS_SAY("the modem is %s with the carrier's voice service (over %s, error %d)\n", s >= 0 && s < 4 ? nm[s] : "?",
			    te == 0 ? "Wi-Fi" : te == 1 ? "mobile" : "?", e);
		}
	} else if (q[0] == 2 && id == 0x21) {
		int v = tlv_int(q + 7, ml, 0x11), s = tlv_int(q + 7, ml, 0x10);
		if (v != svc_voice || s != svc_sms) {
			svc_voice = v;
			svc_sms = s;
			IMS_SAY("services: voice %s, SMS %s\n", v == 2 ? "available" : "no", s == 2 ? "available" : "no");
		}
	}
}

/* ---- the connection ---- */

/* the modem forgets this client: whatever connection and binding it had goes with it */
static void
wds_forget(void)
{
	uint32_t w[5] = { SBB_QRTR_DEL_CLIENT, SBB_NODE_APPS, SBB_IMS_WDS_PORT, 0, 0 };
	if (sbb_link_state() == 2) {
		(void)sbb_qrtr_send(SBB_QRTR_DEL_CLIENT, SBB_IMS_WDS_PORT, SBB_NODE_BCAST, SBB_PORT_CTRL, w, sizeof(w));
	}
}

static void
go(int st)
{
	struct ims_msg m = { .n = 7 };
	const uint32_t ep[2] = { 4, 1 };        /* as sweet_qmux.c for iOS's own connections */
	uint16_t id = 0;
	c.st = st;
	c.deadline = sbb_ms() + (st == C_START ? IMS_START_MS : st == C_WAIT_DATA ? IMS_DATA_MS : IMS_REQ_MS);
	switch (st) {
	case C_BIND_MUX: put(&m, 0x10, ep, 8); put8(&m, 0x11, SWEET_IMS_MUX); id = 0xa2; break;
	case C_BIND_SUB: put32(&m, 0x01, 1); id = 0xaf; break;
	case C_FAMILY:   put8(&m, 0x01, c.family ? 6 : 4); id = 0x4d; break;
	case C_START:
		put(&m, 0x14, c.apn, (uint32_t)strnlen(c.apn, sizeof(c.apn)));
		put8(&m, 0x19, c.family ? 6 : 4);
		put8(&m, 0x31, (uint8_t)c.profile);
		id = 0x20;
		break;
	case C_SETTINGS: put32(&m, 0x10, 0xa700); id = 0x2d; break;
	case C_STOPPING: put32(&m, 0x01, c.handle); id = 0x21; break;
	default: return;
	}
	(void)send_qmi(SBB_IMS_WDS_PORT, wds, 0, ++txn, id, &m);
}

/* indication 0x20: connected (with the address), or not */
static void
activate_ind(bool up)
{
	struct ims_msg m = { .n = 7 };
	put_result(&m, 0, up ? 0 : QMI_ERR_NO_NETWORK);
	put8(&m, 0x01, c.id);
	if (c.has_cookie) {
		put32(&m, 0x10, c.cookie);
	}
	if (up) {
		put_addr(&m, 0x11);
	}
	if (c.has_inst && c.inst) {
		put32(&m, 0x12, c.inst);
	}
	(void)send_qmi(SBB_IMS_DCM_PORT, c.client, 4, ++txn, 0x20, &m);
}

static void
conn_failed(const char *why)
{
	IMS_SAY("connection %u: %s (state: %s)\n", c.id, why, st_name[c.st]);
	if (c.st == C_UP) {
		n_lost++;
	} else {
		n_fail++;
	}
	activate_ind(false);
	c.st = C_IDLE;
	c.addr[0] = 0;
	wds_forget();
}

static void
wds_msg(const uint8_t *q, uint32_t n)
{
	uint16_t id = le16(q + 3), res = 0, err = 0;
	uint32_t ml = n - 7, l;
	const uint8_t *t = q + 7, *v;
	if (q[0] == 4) {
		if (id == 0x22 && (v = tlv(t, ml, 0x01, &l)) != NULL && l >= 1 && c.st == C_UP) {
			if (v[0] == 1) {
				const uint8_t *e = tlv(t, ml, 0x11, &l);
				IMS_SAY("the network ended the connection (reason type %u code %u)\n", e && l >= 4 ? le16(e) : 0,
				    e && l >= 4 ? le16(e + 2) : 0);
				conn_failed("lost");
			} else if (v[0] == 2) {         /* perhaps another address */
				struct ims_msg m = { .n = 7 };
				put32(&m, 0x10, 0xa700);
				(void)send_qmi(SBB_IMS_WDS_PORT, wds, 0, ++txn, 0x2d, &m);
			}
		}
		return;
	}
	if (q[0] != 2) {
		return;
	}
	if ((v = tlv(t, ml, 0x02, &l)) != NULL && l >= 4) {
		res = le16(v);
		err = le16(v + 2);
	}
	static const struct { int st; uint16_t id; int next; } seq[] = {
		{ C_BIND_MUX, 0xa2, C_BIND_SUB }, { C_BIND_SUB, 0xaf, C_FAMILY }, { C_FAMILY, 0x4d, C_START }, { C_START, 0x20, C_SETTINGS },
	};
	for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		if (c.st != seq[i].st || id != seq[i].id) {
			continue;
		}
		if (res) {
			v = tlv(t, ml, 0x11, &l);
			IMS_SAY("WDS 0x%02x refused: error 0x%x, reason type %u code %u\n", id, err, v && l >= 4 ? le16(v) : 0,
			    v && l >= 4 ? le16(v + 2) : 0);
			conn_failed("not made");
			return;
		}
		if (id == 0x20) {
			v = tlv(t, ml, 0x01, &l);
			c.handle = v != NULL && l >= 4 ? le32(v) : 0;
		}
		go(seq[i].next);
		return;
	}
	if (c.st == C_STOPPING && id == 0x21) {
		IMS_SAY("connection %u stopped (%s)\n", c.id, res ? "with an error" : "ok");
		c.st = C_IDLE;
		c.addr[0] = 0;
		wds_forget();
	} else if ((c.st == C_SETTINGS || c.st == C_UP) && id == 0x2d) {
		char a[MAX_IPv6_STR_LEN] = "";
		v = tlv(t, ml, c.family ? 0x25 : 0x1e, &l);
		if (c.family && v != NULL && l >= 16) {
			(void)inet_ntop(AF_INET6, v, a, sizeof(a));
		} else if (!c.family && v != NULL && l >= 4) {
			const uint8_t r[4] = { v[3], v[2], v[1], v[0] };
			(void)inet_ntop(AF_INET, r, a, sizeof(a));
		}
		if (c.st == C_SETTINGS) {
			if (a[0] == 0) {
				conn_failed("no address");
				return;
			}
			strlcpy(c.addr, a, sizeof(c.addr));
			c.st = C_UP;
			n_up++;
			IMS_SAY("connection %u is up (IPv%d)\n", c.id, c.family ? 6 : 4);
			activate_ind(true);
		} else if (a[0] != 0 && strncmp(a, c.addr, sizeof(a)) != 0) {
			struct ims_msg m = { .n = 7 };
			strlcpy(c.addr, a, sizeof(c.addr));
			put8(&m, 0x01, c.id);
			put_addr(&m, 0x10);
			if (c.has_inst) {
				put32(&m, 0x11, c.inst);
			}
			IMS_SAY("connection %u has another address: the modem is told\n", c.id);
			(void)send_qmi(SBB_IMS_DCM_PORT, c.client, 4, ++txn, 0x24, &m);
		}
	}
}

static void
dcm_activate(struct ims_peer from, uint16_t tx, const uint8_t *t, uint32_t ml)
{
	struct ims_msg m = { .n = 7 };
	uint32_t l;
	const uint8_t *v = tlv(t, ml, 0x01, &l);
	if (v == NULL || l < 1 || v[0] > 100 || l < 17u + v[0]) {
		put_result(&m, 1, 0x01);                /* malformed */
		(void)send_qmi(SBB_IMS_DCM_PORT, from, 2, tx, 0x20, &m);
		return;
	}
	const uint8_t *w = v + 1 + v[0];                /* APN type, radio, address family, profiles (low half 3GPP) */
	uint32_t type = le32(w), rat = le32(w + 4), family = le32(w + 8), xl;
	if (type != 0 || family > 1) {
		IMS_SAY("connection of type %u (family %u) refused\n", type, family);
		put_result(&m, 1, QMI_ERR_NOT_SUPPORTED);
		(void)send_qmi(SBB_IMS_DCM_PORT, from, 2, tx, 0x20, &m);
		return;
	}
	n_req++;
	bool keep = c.st != C_IDLE && c.st != C_STOPPING && c.family == family && c.client.node == from.node && c.client.port == from.port;
	if (!keep) {
		if (c.st != C_IDLE) {
			wds_forget();
		}
		bzero(&c, sizeof(c));
		c.client = from;
		memcpy(c.apn, v + 1, v[0]);
		c.family = family;
		c.profile = le32(w + 12) & 0xffffu;
		c.id = next_id;
		next_id = next_id >= IMS_ID_MAX ? IMS_ID_MIN : (uint8_t)(next_id + 1);
	}
	const uint8_t *x = tlv(t, ml, 0x10, &xl);
	c.has_cookie = x != NULL && xl >= 4;
	c.cookie = c.has_cookie ? le32(x) : 0;
	x = tlv(t, ml, 0x13, &xl);
	c.has_inst = x != NULL && xl >= 4;
	c.inst = c.has_inst ? le32(x) : 0;
	IMS_SAY("the modem asks for its connection: IPv%d, profile %u, radio %u -> %u%s\n", family ? 6 : 4, c.profile, rat, c.id,
	    keep ? " (already there)" : "");
	put_result(&m, 0, 0);
	put8(&m, 0x10, c.id);
	if (c.has_cookie) {
		put32(&m, 0x11, c.cookie);
	}
	if (c.has_inst) {
		put32(&m, 0x12, c.inst);
	}
	(void)send_qmi(SBB_IMS_DCM_PORT, from, 2, tx, 0x20, &m);
	if (!keep) {
		go(C_WAIT_DATA);
	} else if (c.st == C_UP) {
		activate_ind(true);
	}
}

static void
dcm_msg(struct ims_peer from, const uint8_t *q, uint32_t n)
{
	uint16_t tx = le16(q + 1), id = le16(q + 3);
	uint32_t ml = n - 7, l;
	const uint8_t *t = q + 7, *v = tlv(t, ml, 0x01, &l);
	struct ims_msg m = { .n = 7 };
	if (q[0] != 0) {
		return;
	}
	if (id == 0x20) {
		dcm_activate(from, tx, t, ml);
		return;
	}
	if ((id == 0x21 || id == 0x22) && v != NULL && l >= 1) {
		bool mine = c.st != C_IDLE && v[0] == c.id;
		uint8_t cid = v[0];
		put_result(&m, 0, 0);
		put8(&m, 0x10, cid);
		if (c.has_inst) {
			put32(&m, 0x11, c.inst);
		}
		(void)send_qmi(SBB_IMS_DCM_PORT, from, 2, tx, id, &m);
		if (id == 0x21) {
			IMS_SAY("the modem gives connection %u back%s\n", cid, mine ? "" : " (not there)");
			if (mine && c.st == C_UP) {
				go(C_STOPPING);
			} else if (mine && c.st != C_STOPPING) {
				c.st = C_IDLE;
				wds_forget();
			}
		} else if (mine && c.st == C_UP) {
			struct ims_msg a = { .n = 7 };
			put8(&a, 0x01, cid);
			put_addr(&a, 0x10);
			if (c.has_inst) {
				put32(&a, 0x11, c.inst);
			}
			(void)send_qmi(SBB_IMS_DCM_PORT, from, 4, ++txn, 0x22, &a);
		}
		return;
	}
	bool ok = id == 0x23 || id == 0x2e || id == 0x33 || id == 0x34;
	if (!ok) {
		IMS_SAY("request 0x%02x (%u bytes) is not known here\n", id, ml);
	}
	put_result(&m, ok ? 0 : 1, ok ? 0 : QMI_ERR_NOT_SUPPORTED);
	(void)send_qmi(SBB_IMS_DCM_PORT, from, 2, tx, id, &m);
}

/* ---- thread ---- */

static void
ims_handle(const struct sbb_qrtr_hdr *h, const uint8_t *d, uint32_t n)
{
	if (h->type == SBB_QRTR_DEL_CLIENT && n >= 12) {
		if (c.st != C_IDLE && le32(d + 4) == c.client.node && le32(d + 8) == c.client.port) {
			IMS_SAY("the modem's client is gone: connection %u dropped\n", c.id);
			c.st = C_IDLE;
			wds_forget();
		}
		return;
	}
	if (h->type != SBB_QRTR_DATA) {
		return;                                 /* NEW_SERVER and the like: only a reason to look again */
	}
	if (h->confirm_rx) {
		sbb_efs_resume_tx(h->dst_port, h->src_node, h->src_port);
	}
	if (n < 7 || (uint32_t)le16(d + 5) > n - 7) {
		return;
	}
	n = 7u + le16(d + 5);
	if (h->dst_port == SBB_IMS_DCM_PORT) {
		dcm_msg((struct ims_peer){ h->src_node, h->src_port }, d, n);
	} else if (h->dst_port == SBB_IMS_WDS_PORT && h->src_port == wds.port) {
		wds_msg(d, n);
	} else if (h->dst_port == SBB_IMS_IMSA_PORT && h->src_port == imsa.port) {
		imsa_msg(d, n);
	}
}

static void
ims_forget_all(void)
{
	c.st = C_IDLE;
	c.addr[0] = 0;
	announced = false;
	wds.port = imsa.port = 0;
	reg_state = reg_error = reg_tech = svc_voice = svc_sms = -1;
}

static bool
may_start(uint64_t now)
{
	bool path = !(ims_wait & 1) || sweet_ipa_prepare();
	bool ios = !(ims_wait & 2) || sweet_qmux_data_up() || now + IMS_DATA_MS >= c.deadline + IMS_IOS_MS;
	return path && ios && sweet_qmux_data_ready();
}

static void
ims_thread(__unused void *param, __unused wait_result_t wr)
{
	uint32_t seen_ups = 0;
	for (;;) {
		uint32_t ups = sbb_link_ups();
		bool up = sbb_link_state() == 2;
		if (ups != seen_ups && up) {            /* the modem (re)started: nothing of before is left there */
			seen_ups = ups;
			ims_forget_all();
		}
		struct ims_pkt *p;
		while ((p = ims_pop()) != NULL) {
			ims_handle(&p->h, p->d, p->n);
			kfree_data(p, sizeof(*p) + p->n);
		}
		if (up && ims_on && !announced) {
			uint32_t vi;
			if (sbb_server_svc(SVC_WDS, &wds.node, &wds.port, &vi) && sbb_server_svc(SVC_IMSA, &imsa.node, &imsa.port, &vi)) {
				announced = true;
				imsa_ask(true);
				sbb_srv_register_local(SVC_DCM, 1, SBB_IMS_DCM_PORT);
				IMS_SAY("serving the modem's IMS data requests (QMI 0x302)\n");
			}
		} else if (up && !ims_on && announced) {
			if (c.st == C_UP) {
				go(C_STOPPING);
			} else if (c.st == C_IDLE) {
				sbb_srv_unregister_local(SVC_DCM, 1, SBB_IMS_DCM_PORT);
				announced = false;
				IMS_SAY("service withdrawn (kern.sweet_ims 0)\n");
			}
		}
		uint64_t now = sbb_ms();
		if (c.st == C_WAIT_DATA && may_start(now)) {
			go(C_BIND_MUX);
		} else if (c.st == C_STOPPING && now >= c.deadline) {
			c.st = C_IDLE;
			wds_forget();
		} else if (c.st != C_IDLE && c.st != C_UP && now >= c.deadline) {
			conn_failed("no answer in time");
		}
		lck_mtx_lock(&ims_lock);
		if (!ims_wake_flag && ims_first == NULL) {
			struct timespec ts = { .tv_sec = 0, .tv_nsec = 250 * 1000 * 1000 };
			bool idle = (c.st == C_IDLE || c.st == C_UP) && ims_on == (int)announced;
			(void)msleep(&ims_wake_flag, &ims_lock, PZERO, "sweetims", idle ? NULL : &ts);
		}
		ims_wake_flag = false;
		lck_mtx_unlock(&ims_lock);
	}
}

void
sweet_ims_init(void)
{
	PE_parse_boot_argn("sweetims", &ims_on, sizeof(ims_on));
	ims_on = ims_on != 0;
	thread_t th;
	ims_ready = true;
	if (kernel_thread_start(ims_thread, NULL, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
	} else {
		ims_ready = false;
		IMS_SAY("no thread\n");
	}
}

static int
sysctl_ims_on SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int v = ims_on, changed = 0;
	int e = sysctl_io_number(req, v, sizeof(v), &v, &changed);
	if (e == 0 && changed) {
		if (proc_suser(req->p) != 0) {
			return EPERM;
		}
		ims_on = v != 0;
		sweet_ims_wake();
	}
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_ims, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_ims_on, "I",
    "TEL-06: serve the modem's IMS data requests (VoLTE); 0 = withdraw the service, the modem leaves IMS");

SYSCTL_INT(_kern, OID_AUTO, sweet_ims_wait, CTLFLAG_RW | CTLFLAG_LOCKED, &ims_wait, 0,
    "TEL-06: what the modem's IMS connection waits for: 1 the IPA data path runs, 2 iOS's own data call is up (30 s at most)");

static int
sysctl_ims_state SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char s[256];
	int st = c.st;
	snprintf(s, sizeof(s), "service %s | connection %s (%u) | registration %d error %d over %d | voice %d sms %d | asked %u up %u failed %u "
	    "lost %u dropped %u", announced ? "on" : "off", st_name[st], c.id, reg_state, reg_error, reg_tech, svc_voice, svc_sms, n_req, n_up,
	    n_fail, n_lost, ims_q_dropped);
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_ims_state, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_ims_state, "A",
    "TEL-06: the modem's IMS connection and registration (registration 2 = registered; voice/sms 2 = available)");
#endif /* ARM64_BOARD_CONFIG_SWEET */
