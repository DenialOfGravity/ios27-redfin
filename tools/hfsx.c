/*
 * hfsx: read files out of an HFS+/HFSX volume without mounting it.
 *
 * Runs in TWRP to read the iOS 16 root on userdata. The device is only ever opened O_RDONLY, nothing is mounted and
 * the journal is not replayed. It loads the whole catalog and the extents overflow file into memory, so it needs no
 * name comparison rules; about 1 KB of RAM per 5 files.
 *
 *   hfsx DEV info                volume header summary
 *   hfsx DEV list PATH...        every entry under PATH: type mode uid:gid size flags path
 *   hfsx DEV tar PATH... > OUT   the same entries as a GNU tar (hard links as copies, special files left out)
 *
 * Files compressed with decmpfs are listed with flag "z" and left out of the tar with a warning: their data is in an
 * attribute or the resource fork, which this does not read.
 */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct { uint32_t start, count; } ext_t;
typedef struct { uint64_t size; uint32_t blocks; ext_t e[8]; } fork_t;
typedef struct {
	uint32_t id, parent, mtime, uid, gid, special, ftype, fcreator;
	uint16_t mode;
	uint8_t oflags, isdir;
	char *name;
	fork_t data;
} ent_t;
typedef struct { uint32_t id, start; ext_t e[8]; } ovf_t;

static int fd;
static uint32_t bsz;
static ent_t *ents; static size_t nents, cents;
static ovf_t *ovfs; static size_t novfs, covfs;
static uint32_t *byid;          /* sorted by id: index into ents */
static uint32_t *bypar;         /* sorted by parent id */
static int warnings;

static uint16_t b16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t b32(const uint8_t *p) { return (uint32_t)b16(p) << 16 | b16(p + 2); }
static uint64_t b64(const uint8_t *p) { return (uint64_t)b32(p) << 32 | b32(p + 4); }
static void die(const char *m) { fprintf(stderr, "hfsx: %s\n", m); exit(1); }
static void *grow(void *p, size_t n, size_t sz) { p = realloc(p, n * sz); if (!p) die("out of memory"); return p; }

static void rd(void *buf, size_t n, uint64_t off)
{
	for (size_t got = 0; got < n;) {
		ssize_t r = pread(fd, (char *)buf + got, n - got, (off_t)(off + got));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) die("read failed or past the end of the device");
		got += (size_t)r;
	}
}

static void fork_parse(fork_t *f, const uint8_t *p)
{
	f->size = b64(p); f->blocks = b32(p + 12);
	for (int i = 0; i < 8; i++) { f->e[i].start = b32(p + 16 + i * 8); f->e[i].count = b32(p + 20 + i * 8); }
}

/* The run holding fork block fb of a file: device block and how many blocks follow it. */
static int map(uint32_t id, const fork_t *f, uint32_t fb, uint32_t *dev, uint32_t *run)
{
	uint32_t at = 0;
	for (int i = 0; i < 8; i++) {
		if (fb - at < f->e[i].count) { *dev = f->e[i].start + fb - at; *run = f->e[i].count - (fb - at); return 0; }
		at += f->e[i].count;
	}
	for (size_t k = 0; k < novfs; k++) {
		if (ovfs[k].id != id || ovfs[k].start > fb) continue;
		at = ovfs[k].start;
		for (int i = 0; i < 8; i++) {
			if (fb - at < ovfs[k].e[i].count) {
				*dev = ovfs[k].e[i].start + fb - at; *run = ovfs[k].e[i].count - (fb - at); return 0;
			}
			at += ovfs[k].e[i].count;
		}
	}
	return -1;
}

/* Stream a fork; cb returns nonzero to stop. Returns 0 when all of it was read. */
static int fork_read(uint32_t id, const fork_t *f, void (*cb)(void *, const uint8_t *, size_t), void *arg)
{
	static uint8_t *buf;
	const uint32_t max = (4u << 20) / bsz;
	if (!buf && !(buf = malloc(4u << 20))) die("out of memory");
	uint64_t left = f->size;
	for (uint32_t fb = 0; left;) {
		uint32_t dev, run;
		if (map(id, f, fb, &dev, &run)) return -1;
		if (run > max) run = max;
		uint64_t n = (uint64_t)run * bsz; if (n > left) n = left;
		rd(buf, (size_t)n, (uint64_t)dev * bsz);
		cb(arg, buf, (size_t)n);
		left -= n; fb += run;
	}
	return 0;
}

struct mem { uint8_t *p; size_t n; };
static void to_mem(void *a, const uint8_t *b, size_t n) { struct mem *m = a; memcpy(m->p + m->n, b, n); m->n += n; }

static uint8_t *load(uint32_t id, const fork_t *f)
{
	struct mem m = { malloc(f->size ? f->size : 1), 0 };
	if (!m.p) die("out of memory");
	if (fork_read(id, f, to_mem, &m)) die("a B-tree file has unmapped blocks");
	return m.p;
}

static char *utf8(const uint8_t *p, unsigned n)
{
	char *o = malloc(n * 3 + 1), *q = o;
	if (!o) die("out of memory");
	for (unsigned i = 0; i < n; i++) {
		uint32_t c = b16(p + 2 * i);
		if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) { c = 0x10000 + ((c - 0xd800) << 10) + (b16(p + 2 * ++i) - 0xdc00u); }
		if (c == 0) c = 0x2400;                 /* the private directories start with NULs */
		if (c == '/') c = ':';                  /* stored the other way round on disk */
		if (c < 0x80) *q++ = (char)c;
		else if (c < 0x800) { *q++ = (char)(0xc0 | c >> 6); *q++ = (char)(0x80 | (c & 63)); }
		else if (c < 0x10000) { *q++ = (char)(0xe0 | c >> 12); *q++ = (char)(0x80 | (c >> 6 & 63)); *q++ = (char)(0x80 | (c & 63)); }
		else { *q++ = (char)(0xf0 | c >> 18); *q++ = (char)(0x80 | (c >> 12 & 63)); *q++ = (char)(0x80 | (c >> 6 & 63)); *q++ = (char)(0x80 | (c & 63)); }
	}
	*q = 0;
	return o;
}

static void cat_rec(const uint8_t *k, const uint8_t *d, size_t dlen)
{
	uint16_t t = b16(d);
	if (t != 1 && t != 2) return;                   /* threads */
	if (dlen < (t == 1 ? 88u : 248u)) die("short catalog record");
	if (nents == cents) ents = grow(ents, cents = cents ? cents * 2 : 65536, sizeof *ents);
	ent_t *e = &ents[nents++];
	memset(e, 0, sizeof *e);
	e->isdir = t == 1; e->parent = b32(k + 2); e->name = utf8(k + 8, b16(k + 6));
	e->id = b32(d + 8); e->mtime = b32(d + 16);
	e->uid = b32(d + 32); e->gid = b32(d + 36); e->oflags = d[41]; e->mode = b16(d + 42); e->special = b32(d + 44);
	if (t == 2) { e->ftype = b32(d + 48); e->fcreator = b32(d + 52); fork_parse(&e->data, d + 88); }
}

static void ovf_rec(const uint8_t *k, const uint8_t *d, size_t dlen)
{
	if (k[2] != 0 || dlen < 64) return;             /* data forks only */
	if (novfs == covfs) ovfs = grow(ovfs, covfs = covfs ? covfs * 2 : 1024, sizeof *ovfs);
	ovf_t *o = &ovfs[novfs++];
	o->id = b32(k + 4); o->start = b32(k + 8);
	for (int i = 0; i < 8; i++) { o->e[i].start = b32(d + i * 8); o->e[i].count = b32(d + 4 + i * 8); }
}

static void leaves(const uint8_t *t, uint64_t size, void (*cb)(const uint8_t *, const uint8_t *, size_t))
{
	if (size < 512) return;
	uint32_t node = b32(t + 14 + 10), nsz = b16(t + 14 + 18), total = b32(t + 14 + 22), seen = 0;
	if (!nsz || (uint64_t)total * nsz > size) die("bad B-tree header");
	for (; node; node = b32(t + (uint64_t)node * nsz)) {
		if (node >= total || seen++ > total) die("bad B-tree leaf chain");
		const uint8_t *n = t + (uint64_t)node * nsz;
		unsigned nr = b16(n + 10);
		if ((int8_t)n[8] != -1 || nr * 2 + 16 > nsz) die("bad B-tree leaf");
		for (unsigned i = 0; i < nr; i++) {
			unsigned a = b16(n + nsz - 2 * (i + 1)), z = b16(n + nsz - 2 * (i + 2));
			unsigned kl = 2 + b16(n + a); kl += kl & 1;
			if (a < 14 || z > nsz || a + kl + 2 > z) die("bad B-tree record");
			cb(n + a, n + a + kl, z - a - kl);
		}
	}
}

static int c_id(const void *a, const void *b)
{ uint32_t x = ents[*(const uint32_t *)a].id, y = ents[*(const uint32_t *)b].id; return x < y ? -1 : x > y; }
static int c_par(const void *a, const void *b)
{
	const ent_t *x = &ents[*(const uint32_t *)a], *y = &ents[*(const uint32_t *)b];
	return x->parent != y->parent ? (x->parent < y->parent ? -1 : 1) : strcmp(x->name, y->name);
}
static size_t first_child(uint32_t par)
{
	size_t lo = 0, hi = nents;
	while (lo < hi) { size_t m = (lo + hi) / 2; if (ents[bypar[m]].parent < par) lo = m + 1; else hi = m; }
	return lo;
}
static ent_t *child(uint32_t par, const char *name, size_t n)
{
	for (size_t i = first_child(par); i < nents && ents[bypar[i]].parent == par; i++)
		if (strlen(ents[bypar[i]].name) == n && !memcmp(ents[bypar[i]].name, name, n)) return &ents[bypar[i]];
	return NULL;
}
static ent_t *lookup(const char *path)
{
	ent_t *e = child(1, "", 0);
	for (size_t i = 0; !e && i < nents; i++) if (ents[i].id == 2) e = &ents[i];
	for (const char *p = path; e;) {
		while (*p == '/') p++;
		if (!*p) return e;
		size_t n = strcspn(p, "/");
		e = child(e->id, p, n); p += n;
	}
	return NULL;
}
/* A file hard link is a small file of type hlnk/hfs+ naming iNode<N> in the private directory. */
static const ent_t *target(const ent_t *e)
{
	static ent_t *priv;
	if (e->isdir || e->ftype != 0x686c6e6b || e->fcreator != 0x6866732b) return e;
	if (!priv) priv = child(2, "\xe2\x90\x80\xe2\x90\x80\xe2\x90\x80\xe2\x90\x80HFS+ Private Data", 12 + 17);
	char nm[32]; int n = snprintf(nm, sizeof nm, "iNode%u", e->special);
	return priv ? child(priv->id, nm, (size_t)n) : NULL;
}

static void out(void *a, const uint8_t *b, size_t n) { (void)a; if (fwrite(b, 1, n, stdout) != n) die("write failed"); }
static void pad(uint64_t n) { static const uint8_t z[512]; if (n % 512) out(NULL, z, 512 - n % 512); }
static void num(char *f, int w, uint64_t v)
{
	if (w == 12 && v >> 33) { memset(f, 0, 12); f[0] = (char)0x80; for (int i = 0; i < 8; i++) f[11 - i] = (char)(v >> 8 * i); return; }
	snprintf(f, (size_t)w, "%0*llo", w - 1, (unsigned long long)v);
}
static void hdr(const char *name, char type, const ent_t *e, uint64_t size, const char *link)
{
	char h[512] = {0};
	if (strlen(name) > 99 && type != 'L') { hdr("././@LongLink", 'L', NULL, strlen(name) + 1, ""); out(NULL, (const uint8_t *)name, strlen(name) + 1); pad(strlen(name) + 1); }
	if (strlen(link) > 99) { fprintf(stderr, "hfsx: long link target cut: %s\n", name); warnings++; }
	strncpy(h, name, 99);
	num(h + 100, 8, e ? e->mode & 07777 : 0); num(h + 108, 8, e ? e->uid & 07777777 : 0); num(h + 116, 8, e ? e->gid & 07777777 : 0);
	num(h + 124, 12, size); num(h + 136, 12, e && e->mtime > 2082844800u ? e->mtime - 2082844800u : 0);
	h[156] = type; strncpy(h + 157, link, 99); memcpy(h + 257, "ustar  ", 8);
	memset(h + 148, ' ', 8);
	unsigned s = 0; for (int i = 0; i < 512; i++) s += (uint8_t)h[i];
	snprintf(h + 148, 8, "%06o", s); h[155] = ' ';
	out(NULL, (uint8_t *)h, 512);
}

static void visit(const ent_t *e, const char *path, int tar)
{
	const ent_t *f = target(e);
	if (!f) { fprintf(stderr, "hfsx: broken hard link: %s\n", path); warnings++; return; }
	int z = (f->oflags & 0x20) != 0, t = f->mode & S_IFMT;
	char c = e->isdir ? 'd' : t == S_IFLNK ? 'l' : t == S_IFREG || !t ? '-' : '?';
	if (!tar)
		printf("%c %04o %u:%u %llu %s%s %s\n", c, f->mode & 07777, f->uid, f->gid, (unsigned long long)f->data.size, z ? "z" : "-", f != e ? "h" : "-", path);
	else if (c == 'd') { char *n = malloc(strlen(path) + 2); sprintf(n, "%s/", path + 1); if (n[1]) hdr(n, '5', e, 0, ""); free(n); }
	else if (c == 'l') {
		char l[1025] = {0}; struct mem m = { (uint8_t *)l, 0 };
		if (f->data.size > 1024 || fork_read(f->id, &f->data, to_mem, &m)) { fprintf(stderr, "hfsx: bad symlink: %s\n", path); warnings++; }
		else hdr(path + 1, '2', f, 0, l);
	} else if (c == '?' || z) { fprintf(stderr, "hfsx: left out (%s): %s\n", z ? "compressed" : "special file", path); warnings++; }
	else {
		hdr(path + 1, '0', f, f->data.size, "");
		if (fork_read(f->id, &f->data, out, NULL)) die("file with unmapped blocks: the tar is incomplete");
		pad(f->data.size);
	}
	if (!e->isdir) return;
	for (size_t i = first_child(e->id); i < nents && ents[bypar[i]].parent == e->id; i++) {
		const ent_t *k = &ents[bypar[i]];
		char *n = malloc(strlen(path) + strlen(k->name) + 2);
		if (!n) die("out of memory");
		sprintf(n, "%s/%s", path, k->name); visit(k, n, tar); free(n);
	}
}

int main(int argc, char **argv)
{
	uint8_t v[512];
	fork_t ext, cat;
	if (argc < 3 || (strcmp(argv[2], "info") && argc < 4)) die("usage: hfsx DEV info | list PATH... | tar PATH...");
	if ((fd = open(argv[1], O_RDONLY)) < 0) die("cannot open the device");
	rd(v, sizeof v, 1024);
	if (b16(v) != 0x482b && b16(v) != 0x4858) die("no HFS+/HFSX volume header");
	bsz = b32(v + 40);
	if (bsz < 512 || bsz > 1u << 20) die("bad block size");
	fork_parse(&ext, v + 192); fork_parse(&cat, v + 272);
	uint32_t attr = b32(v + 4);
	fprintf(stderr, "hfsx: %c%c, %u blocks of %u, %u free, %u files, %u folders, catalog %llu MB, %s\n", v[0], v[1], b32(v + 44), bsz, b32(v + 48),
	    b32(v + 32), b32(v + 36), (unsigned long long)(cat.size >> 20), attr & 0x100 ? "cleanly unmounted" : "NOT cleanly unmounted (the journal may hold newer metadata)");
	if (!strcmp(argv[2], "info")) return 0;
	leaves(load(3, &ext), ext.size, ovf_rec);
	leaves(load(4, &cat), cat.size, cat_rec);
	byid = grow(NULL, nents + 1, 4); bypar = grow(NULL, nents + 1, 4);
	for (size_t i = 0; i < nents; i++) byid[i] = bypar[i] = (uint32_t)i;
	qsort(byid, nents, 4, c_id); qsort(bypar, nents, 4, c_par);
	for (size_t i = 1; i < nents; i++) if (ents[byid[i]].id == ents[byid[i - 1]].id) die("two entries with one id: inconsistent catalog");
	int tar = !strcmp(argv[2], "tar"), missing = 0;
	for (int i = 3; i < argc; i++) {
		const ent_t *e = lookup(argv[i]);
		char p[4096]; snprintf(p, sizeof p, "/%s", argv[i] + strspn(argv[i], "/"));
		for (size_t n = strlen(p); n && p[n - 1] == '/';) p[--n] = 0;
		if (!e) { fprintf(stderr, "hfsx: not found: %s\n", argv[i]); missing++; continue; }
		visit(e, p, tar);
	}
	if (tar) { static const uint8_t z[1024]; out(NULL, z, 1024); }
	if (fflush(stdout)) die("write failed");
	if (warnings) fprintf(stderr, "hfsx: %d entries left out or cut\n", warnings);
	return missing ? 2 : 0;
}
