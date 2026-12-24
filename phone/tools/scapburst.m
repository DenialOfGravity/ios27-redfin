/*
 * scapburst (GPU-42): looks for parts of the screen that flash. Takes screenshots as scap does (the render server draws
 * the screen again into a surface of ours, also with UBWC scanout on) one after another for SECONDS, keeps a 1/12 size copy
 * of each and reports every picture with an area that differs from BOTH the picture before and the one after, while
 * those two agree: a flash. An ordinary animation changes steadily and does not count.
 *   scapburst SECONDS -s           instead: one line per picture that differs from the one before (time, gap since the last
 *                                  change, mean and largest cell change): how smoothly something small moves
 *   scapburst SECONDS [OUTDIR]     OUTDIR gets the pictures around the first 6 flashes (NNN-{a,b,c}.bgra, 1/3 size)
 */
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <mach/mach_time.h>

enum { W = 1125, H = 2436, S = 12, TW = W / S, TH = H / S, B = 3, BW = W / B, BH = H / B };
typedef struct { double t; uint8_t small[TH][TW][3]; uint32_t *big; } Pic;

static double
now(void)
{
	static mach_timebase_info_data_t tb;
	if (tb.denom == 0) mach_timebase_info(&tb);
	return (double)mach_absolute_time() * tb.numer / tb.denom / 1e9;
}

static int
apart(const uint8_t *a, const uint8_t *b)
{
	int d = 0;
	for (int c = 0; c < 3; c++) d = MAX(d, abs(a[c] - b[c]));
	return d;
}

static void
save(const char *dir, int n, char which, const Pic *p)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/%03d-%c.bgra", dir, n, which);
	FILE *f = fopen(path, "wb");
	if (f == NULL) return;
	fwrite(p->big, 4, BW * BH, f);
	fclose(f);
}

int
main(int argc, char **argv)
{
	double secs = argc > 1 ? atof(argv[1]) : 20;
	bool steps = argc > 2 && strcmp(argv[2], "-s") == 0;
	const char *dir = argc > 2 && !steps ? argv[2] : NULL;
	double lastStep = 0;
	dlopen("/System/Library/Frameworks/QuartzCore.framework/QuartzCore", RTLD_NOW);
	void (*render)(mach_port_t, CFStringRef, IOSurfaceRef, int, int) = dlsym(RTLD_DEFAULT, "CARenderServerRenderDisplay");
	if (!render) { fprintf(stderr, "no CARenderServerRenderDisplay\n"); return 1; }
	size_t row = (W * 4 + 63) & ~63ul;
	NSDictionary *d = @{ @"IOSurfaceWidth": @(W), @"IOSurfaceHeight": @(H), @"IOSurfaceBytesPerElement": @4,
	    @"IOSurfaceBytesPerRow": @(row), @"IOSurfaceAllocSize": @(row * H), @"IOSurfacePixelFormat": @(0x42475241) };
	IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)d);
	Pic *ring = calloc(3, sizeof(Pic));
	for (int i = 0; i < 3; i++) ring[i].big = malloc(BW * BH * 4);
	int n = 0, flashes = 0, moved = 0;
	double t0 = now(), end = t0 + secs;
	for (; now() < end; n++) {
		Pic *p = &ring[n % 3];
		render(0, CFSTR("LCD"), s, 0, 0);
		p->t = now() - t0;
		IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
		const uint8_t *b = IOSurfaceGetBaseAddress(s);
		for (int y = 0; y < TH; y++) {
			for (int x = 0; x < TW; x++) {
				unsigned sum[3] = {0};
				for (int j = 1; j < S; j += 4) for (int i = 1; i < S; i += 4)
					for (int c = 0; c < 3; c++) sum[c] += b[(y * S + j) * row + (x * S + i) * 4 + c];
				for (int c = 0; c < 3; c++) p->small[y][x][c] = sum[c] / 9;
			}
		}
		if (dir != NULL && flashes < 6)
			for (int y = 0; y < BH; y++) for (int x = 0; x < BW; x++)
				p->big[y * BW + x] = *(const uint32_t *)(b + y * B * row + x * B * 4);
		IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
		if (steps && n > 0) {
			const Pic *o = &ring[(n - 1) % 3];
			unsigned sum = 0;
			int top = 0;
			for (int y = TH / 2; y < TH * 5 / 6; y++) for (int x = 0; x < TW; x++) {      /* below the clock, above the buttons */
				int c = apart(o->small[y][x], p->small[y][x]);
				sum += c;
				top = MAX(top, c);
			}
			if (top > 0) {
				printf("step %.3f s  +%.0f ms  mean %.2f  max %d\n", p->t, (p->t - lastStep) * 1e3,
				    (double)sum / (TW * (TH * 5 / 6 - TH / 2)), top);
				lastStep = p->t;
			}
		}
		if (steps || n < 2) continue;
		const Pic *a = &ring[(n - 2) % 3], *m = &ring[(n - 1) % 3];
		int bad = 0, change = 0, x0 = TW, x1 = 0, y0 = TH, y1 = 0, worst = 0;
		for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) {
			int ac = apart(a->small[y][x], p->small[y][x]);
			int am = apart(a->small[y][x], m->small[y][x]), mc = apart(m->small[y][x], p->small[y][x]);
			change += ac > 8;
			if (MIN(am, mc) > 14 && MIN(am, mc) > 3 * ac) {
				bad++;
				worst = MAX(worst, MIN(am, mc));
				x0 = MIN(x0, x); x1 = MAX(x1, x); y0 = MIN(y0, y); y1 = MAX(y1, y);
			}
		}
		moved += change > TW * TH / 50;
		if (bad >= 12) {
			printf("flash %d at %.3f s: %d of %d cells, x %d-%d y %d-%d, up to %d/255\n", flashes, m->t, bad, TW * TH,
			    x0 * S, (x1 + 1) * S, y0 * S, (y1 + 1) * S, worst);
			fflush(stdout);
			if (dir != NULL && flashes < 6) { save(dir, flashes, 'a', a); save(dir, flashes, 'b', m); save(dir, flashes, 'c', p); }
			flashes++;
		}
	}
	printf("%d pictures in %.1f s (%.0f/s), %d with movement, %d flashes\n", n, now() - t0, n / (now() - t0), moved, flashes);
	return 0;
}
