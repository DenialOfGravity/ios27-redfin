/*
 * dirtyprobe DIR [MB [FILE]]: do a file's pages come clean after they are written back? (DSP-05)
 * Writes a MB-sized (default 8) file in DIR three ways, then maps it read-only and counts, with
 * mincore(), the resident pages the VM still thinks are modified (MINCORE_MODIFIED: vmp_dirty or the
 * pmap's modify bit), after each step:
 *   A write() then fsync(), mapped read-only afterwards
 *   B mmap(MAP_SHARED, RW), memset, msync(MS_SYNC), then mprotect(PROT_READ)
 *   C B's file again after F_FULLFSYNC and a 2nd msync (does a 2nd write-back clean it?)
 *   D FILE (an existing file nobody writes) mapped read-only and read: modified pages here mean a read
 *     fault, not a write, marks pages modified
 * A healthy kernel prints 0 modified pages after every sync step. Pages that stay modified are written
 * back again on every later sync (fsync, the file system's flush), whether or not anything wrote them.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MINCORE_MODIFIED
#define MINCORE_INCORE 0x1
#define MINCORE_MODIFIED 0x4
#endif

static size_t pg;

static void
count(const char *what, void *p, size_t len)
{
	size_t n = len / pg, in = 0, mod = 0;
	char *v = malloc(n);
	if (v == NULL) {
		printf("%-34s out of memory\n", what);
		return;
	}
	if (mincore(p, len, v) != 0) {
		printf("%-34s mincore: %s\n", what, strerror(errno));
		free(v);
		return;
	}
	for (size_t i = 0; i < n; i++) {
		in += (v[i] & MINCORE_INCORE) != 0;
		mod += (v[i] & MINCORE_MODIFIED) != 0;
	}
	printf("%-34s %5zu pages, %5zu resident, %5zu modified\n", what, n, in, mod);
	free(v);
}

static void
touch(volatile char *p, size_t len)
{
	unsigned s = 0;
	for (size_t i = 0; i < len; i += pg) {
		s += p[i];
	}
	(void)s;
}

int
main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: dirtyprobe DIR [MB]\n");
		return 2;
	}
	pg = (size_t)getpagesize();
	int mb = argc > 2 ? atoi(argv[2]) : 8;
	if (mb <= 0 || mb > 1024) {
		fprintf(stderr, "invalid MB: %d\n", mb);
		return 2;
	}
	size_t len = (size_t)mb << 20;
	char path[1024], *buf = malloc(len);
	if (buf == NULL) {
		perror("malloc");
		return 1;
	}
	memset(buf, 0x5a, len);

	/* A: write() + fsync, then a read-only mapping */
	snprintf(path, sizeof path, "%s/dirtyprobe-a.bin", argv[1]);
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, buf, len) != (ssize_t)len) {
		perror(path);
		return 1;
	}
	char *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		perror("mmap A");
		return 1;
	}
	touch(p, len);
	count("A after write()", p, len);
	fsync(fd);
	count("A after fsync", p, len);
	fcntl(fd, F_FULLFSYNC);
	count("A after F_FULLFSYNC", p, len);
	sleep(3);
	count("A 3 s later", p, len);
	munmap(p, len);
	close(fd);
	unlink(path);

	/* B: written through a shared RW mapping, msync'd, then made read-only */
	snprintf(path, sizeof path, "%s/dirtyprobe-b.bin", argv[1]);
	fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || ftruncate(fd, (off_t)len) != 0) {
		perror(path);
		return 1;
	}
	p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		perror("mmap B");
		return 1;
	}
	memset(p, 0xa5, len);
	count("B after memset", p, len);
	msync(p, len, MS_SYNC);
	count("B after msync(MS_SYNC)", p, len);
	mprotect(p, len, PROT_READ);
	count("B after mprotect(READ)", p, len);
	/* C */
	fcntl(fd, F_FULLFSYNC);
	count("C after F_FULLFSYNC", p, len);
	msync(p, len, MS_SYNC);
	count("C after 2nd msync", p, len);
	sleep(3);
	count("C 3 s later", p, len);
	munmap(p, len);
	close(fd);
	unlink(path);

	/* D: an existing file, read-only, only read */
	if (argc > 3) {
		fd = open(argv[3], O_RDONLY);
		off_t sz = fd < 0 ? 0 : lseek(fd, 0, SEEK_END);
		size_t dl = (size_t)sz & ~(pg - 1);
		if (dl == 0) {
			perror(argv[3]);
			return 1;
		}
		p = mmap(NULL, dl, PROT_READ, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) {
			perror("mmap D");
			return 1;
		}
		count("D mapped, before reading", p, dl);
		touch(p, dl);
		count("D after reading", p, dl);
		munmap(p, dl);
		close(fd);
	}
	return 0;
}
