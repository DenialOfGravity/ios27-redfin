/*
 * scap (SYS-05): what iOS shows, drawn again by the render server into a surface of its own: works with UBWC scanout on
 * and restarts nothing (pa27 shot reads the panel's memory instead and cannot read a compressed one).
 *   scap OUT.bgra     raw BGRA8, WIDTH x HEIGHT printed
 */
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>

int main(int argc, char **argv)
{
	if (argc < 2) { fprintf(stderr, "scap OUT.bgra\n"); return 2; }
	void *q = dlopen("/System/Library/Frameworks/QuartzCore.framework/QuartzCore", RTLD_NOW);
	void (*render)(mach_port_t, CFStringRef, IOSurfaceRef, int, int) = dlsym(q, "CARenderServerRenderDisplay");
	if (!render) { fprintf(stderr, "no CARenderServerRenderDisplay\n"); return 1; }
	size_t w = 1125, h = 2436, row = (w * 4 + 63) & ~63ul;
	NSDictionary *p = @{ @"IOSurfaceWidth": @(w), @"IOSurfaceHeight": @(h), @"IOSurfaceBytesPerElement": @4,
	    @"IOSurfaceBytesPerRow": @(row), @"IOSurfaceAllocSize": @(row * h), @"IOSurfacePixelFormat": @(0x42475241) };
	IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)p);
	if (!s) { fprintf(stderr, "no surface\n"); return 1; }
	render(0, CFSTR("LCD"), s, 0, 0);
	IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
	FILE *f = fopen(argv[1], "wb");
	const uint8_t *b = IOSurfaceGetBaseAddress(s);
	size_t any = 0;
	for (size_t y = 0; f && y < h; y++) { fwrite(b + y * row, 4, w, f); any += b[y * row + 2000] != 0; }
	if (f) fclose(f);
	IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
	printf("%zux%zu %s\n", w, h, any ? "drawn" : "EMPTY (no capture right?)");
	return any ? 0 : 1;
}
