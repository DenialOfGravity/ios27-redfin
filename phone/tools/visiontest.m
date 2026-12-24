/*
 * visiontest (USR-12): Vision requests on one drawn picture, their results as hashes, so that two runs under different
 * HM_* variables can be compared: a network that ran on the GPU rightly gives the same numbers every time.
 *   visiontest [ROUNDS] [IMAGE]
 *   VISIONTEST_ONLY=Classify, VISIONTEST_NAME=x (not a listed name: no GPU, the CPU's answer)
 *   VISIONTEST_BUNDLE=DIR             this driver, not the installed one
 *   HM_HEAP_ALIAS=0 visiontest 2    every heap texture its own allocation
 * One line a request and round: name, ms, FNV hash and a readable part of the result, the most the GPU pool fell (MB).
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <Vision/Vision.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

extern int sysctlbyname(const char *, void *, size_t *, void *, size_t);
static _Atomic int low, start;
static int avail(void)   /* MB of the kernel's GPU pool free: this port's currentAllocatedSize is 0 */
{
	int v = 0;
	size_t n = sizeof v;
	return sysctlbyname("kern.sweet_gpu_pool_avail_mb", &v, &n, NULL, 0) == 0 ? v : 0;
}
static void *watch(void *a)
{
	for (;;) {
		int n = avail();
		if (n < low) low = n;
		usleep(2000);
	}
	return a;
}
static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	while (n--) h = (h ^ *b++) * 1099511628211ull;
	return h;
}
static CGImageRef picture(void)
{
	size_t w = 1200, h = 900;
	CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
	CGContextRef c = CGBitmapContextCreate(NULL, w, h, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaNoneSkipLast);
	CGContextSetRGBFillColor(c, .45, .7, .95, 1); CGContextFillRect(c, CGRectMake(0, 0, w, h));
	CGContextSetRGBFillColor(c, .3, .6, .25, 1); CGContextFillRect(c, CGRectMake(0, 0, w, 300));
	CGContextSetRGBFillColor(c, .85, .15, .1, 1); CGContextFillEllipseInRect(c, CGRectMake(420, 200, 360, 360));   /* an apple */
	CGContextSetRGBFillColor(c, .95, .6, .5, 1); CGContextFillEllipseInRect(c, CGRectMake(500, 430, 70, 60));
	CGContextSetRGBFillColor(c, .35, .2, .1, 1); CGContextFillRect(c, CGRectMake(590, 540, 18, 90));
	CGContextSetRGBFillColor(c, .2, .55, .15, 1); CGContextFillEllipseInRect(c, CGRectMake(605, 580, 130, 50));
	return CGBitmapContextCreateImage(c);
}
int main(int argc, char **argv)
{
	int rounds = argc > 1 ? atoi(argv[1]) : 1;
	setprogname(getenv("VISIONTEST_NAME") ?: "Calculator");   /* a name HakiosMetal shows the device to (HM_SHOWN) */
	@autoreleasepool {
		/* this driver, not the installed one: Metal asks the runtime for the class by name, the first image with it answers */
		if (getenv("VISIONTEST_BUNDLE") && ![[NSBundle bundleWithPath:@(getenv("VISIONTEST_BUNDLE"))] load]) return fprintf(stderr, "no bundle\n"), 1;
		CGImageRef im = NULL;
		if (argc > 2) {
			CGImageSourceRef s = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(argv[2])], NULL);
			if (s) im = CGImageSourceCreateImageAtIndex(s, 0, NULL);
		} else im = picture();
		if (!im) { fprintf(stderr, "no picture\n"); return 1; }
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		printf("device: %s\n", dev ? dev.name.UTF8String : "none, all of it runs on the CPU");
		start = low = avail();
		pthread_t t;
		pthread_create(&t, NULL, watch, NULL);
		for (int r = 0; r < rounds; r++) {
			for (NSString *name in @[ @"VNClassifyImageRequest", @"VNGenerateImageFeaturePrintRequest", @"VNGenerateForegroundInstanceMaskRequest",
						  @"VNGenerateAttentionBasedSaliencyImageRequest" ]) {
				const char *only = getenv("VISIONTEST_ONLY");   /* a part of the request's name */
				if (only && ![name containsString:@(only)]) continue;
				@autoreleasepool {
					VNRequest *q = [NSClassFromString(name) new];
					NSError *e = nil;
					VNImageRequestHandler *hd = [[VNImageRequestHandler alloc] initWithCGImage:im options:@{}];
					uint64_t h = 14695981039346656037ull;
					NSMutableString *txt = [NSMutableString string];
					low = avail();
					CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
					BOOL ok = q != nil && [hd performRequests:@[ q ] error:&e];
					double ms = (CFAbsoluteTimeGetCurrent() - t0) * 1e3;
					int n = 0;
					for (id o in q.results) {
						CVPixelBufferRef pb = NULL;
						if ([o isKindOfClass:[VNClassificationObservation class]]) {
							float c = [o confidence];
							h = fnv(h, [[o identifier] UTF8String], [[o identifier] length]);
							h = fnv(h, &c, sizeof c);
							if (n++ < 3) [txt appendFormat:@" %@ %.4f", [o identifier], c];
						} else if ([o isKindOfClass:[VNFeaturePrintObservation class]]) {
							NSData *d = [o data];
							h = fnv(h, d.bytes, d.length);
							const float *f = d.bytes;
							[txt appendFormat:@" %lu bytes %.4f %.4f %.4f", (unsigned long)d.length, f[0], f[1], f[2]];
						} else if ([o respondsToSelector:@selector(instanceMask)]) {
							pb = [(VNInstanceMaskObservation *)o instanceMask];
							[txt appendFormat:@" %lu subject(s)", (unsigned long)[[o allInstances] count]];
						} else if ([o isKindOfClass:[VNPixelBufferObservation class]]) pb = [o pixelBuffer];
						if (pb) {
							CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
							size_t W = CVPixelBufferGetWidth(pb), H = CVPixelBufferGetHeight(pb), R = CVPixelBufferGetBytesPerRow(pb), set = 0;
							size_t B = CVPixelBufferGetPixelFormatType(pb) == kCVPixelFormatType_OneComponent8 ? 1 : 4;
							for (size_t y = 0; y < H; y++) {
								const uint8_t *p = (const uint8_t *)CVPixelBufferGetBaseAddress(pb) + y * R;
								h = fnv(h, p, W * B);
								for (size_t x = 0; x < W * B; x++) set += p[x] != 0;
							}
							CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
							[txt appendFormat:@" %zux%zu, %zu bytes not 0", W, H, set];
						}
					}
					printf("%d %-45s %6.0f ms %016llx pool down to -%d MB%s%s%s\n", r, name.UTF8String + 2, ms, h, start - low, txt.UTF8String,
					       ok ? "" : " FAILED ", ok ? "" : (e.localizedDescription.UTF8String ?: ""));
					fflush(stdout);
				}
			}
		}
	}
	_exit(0);
}
