/*
 * qmilisten: offer one QMI service to the modem for a while and print what the modem asks of it.
 *
 * To find out which services of the phone's side the modem misses (TEL-06: 0x302, the IMS data connection manager that
 * Android's imsdatadaemon serves). Every request is answered with "failure, not supported" (0x5e) so that the modem does not
 * wait for a timeout; nothing is set up and no modem setting is written. Closing /dev/qrtr takes the service away again.
 *
 * usage: qmilisten SERVICE(hex) [INSTANCE(hex, default 1)] [SECONDS (default 60)]
 * The payloads can hold APNs and addresses: do not commit the output.
 */
#include <errno.h>
#include <fcntl.h>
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
#define QRTR_RESUME_TX  7u
#define PORT_CTRL       0xfffffffeu
#define NODE_APPS       1u
#define IOC_PORT        _IOR('q', 0x22, uint32_t)

struct hdr { uint32_t ver, type, src_node, src_port, confirm_rx, size, dst_node, dst_port; };

static double
now(void)
{
	struct timeval t;
	gettimeofday(&t, NULL);
	return (double)t.tv_sec + t.tv_usec / 1e6;
}

int
main(int argc, char **argv)
{
	static uint8_t raw[sizeof(struct hdr) + 65536];
	uint32_t svc = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 16) : 0, port = 0;
	uint32_t inst = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 16) : 1;
	int secs = argc > 3 ? atoi(argv[3]) : 60;
	unsigned reqs = 0, other = 0;
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (svc < 0x100) {                      /* the modem's own services live there: never stand in for one */
		printf("usage: qmilisten SERVICE(hex, >= 100) [INSTANCE] [SECONDS]\n");
		return 2;
	}
	int fd = open("/dev/qrtr", O_RDWR);
	if (fd < 0 || ioctl(fd, IOC_PORT, &port) != 0) {
		printf("/dev/qrtr: %s\n", strerror(errno));
		return 1;
	}
	struct { struct hdr h; uint32_t w[5]; } s = {
		{ 1, QRTR_NEW_SERVER, NODE_APPS, PORT_CTRL, 0, 20, 0, PORT_CTRL }, { QRTR_NEW_SERVER, svc, inst, NODE_APPS, port } };
	if (write(fd, &s, sizeof(s)) != (ssize_t)sizeof(s)) {
		printf("announce: %s\n", strerror(errno));
		return 1;
	}
	double t0 = now(), end = t0 + secs;
	printf("service 0x%x instance 0x%x offered on port 0x%x for %d s\n", svc, inst, port, secs);
	for (double left; (left = end - now()) > 0;) {
		struct timeval tv = { (time_t)left, (int)((left - (double)(time_t)left) * 1e6) };
		fd_set r;
		FD_ZERO(&r);
		FD_SET(fd, &r);
		if (select(fd + 1, &r, NULL, NULL, &tv) <= 0) {
			break;
		}
		ssize_t n = read(fd, raw, sizeof(raw));
		struct hdr h;
		if (n < (ssize_t)sizeof(h)) {
			break;
		}
		memcpy(&h, raw, sizeof(h));
		const uint8_t *q = raw + sizeof(h);
		uint32_t l = (uint32_t)n - (uint32_t)sizeof(h);
		if (h.type != QRTR_DATA || h.dst_port != port) {
			other++;                /* the list of servers, clients coming and going */
			continue;
		}
		printf("%7.3f from %u:0x%x, %u bytes:", now() - t0, h.src_node, h.src_port, l);
		for (uint32_t i = 0; i < l && i < 1024; i++) {
			printf(" %02x", q[i]);
		}
		printf("\n");
		if (h.confirm_rx) {
			struct { struct hdr h; uint32_t w[5]; } m = {
				{ 1, QRTR_RESUME_TX, NODE_APPS, port, 0, 20, h.src_node, h.src_port },
				{ QRTR_RESUME_TX, NODE_APPS, port, 0, 0 } };
			(void)!write(fd, &m, sizeof(m));
		}
		if (l < 7 || q[0] != 0) {
			continue;               /* not a request */
		}
		reqs++;
		struct { struct hdr h; uint8_t b[14]; } a = { { 1, QRTR_DATA, NODE_APPS, port, 0, 14, h.src_node, h.src_port },
			{ 2, q[1], q[2], q[3], q[4], 7, 0, 0x02, 4, 0, 1, 0, 0x5e, 0 } };
		if (write(fd, &a, sizeof(a)) - (ssize_t)(sizeof(a.h) + 14) < 0) {
			printf("        answer failed: %s\n", strerror(errno));
		}
	}
	printf("done: %u request(s), %u control packet(s)\n", reqs, other);
	return 0;
}
