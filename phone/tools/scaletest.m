/*
 * scaletest (GPU-43): a drawn picture scaled into a pixel buffer by each route the image frameworks use, and what arrived.
 *   scaletest                       as a process with no Metal device (what photo analysis daemons are)
 *   SCALETEST_NAME=Calculator ...   as a listed one (HM_SHOWN): Core Image then has the GPU
 * The picture is 1200x900: left half red 200/40/20, right half blue 20/60/220. One line a route: the two halves' mean
 * colours, right or WRONG. Buffers are IOSurface-backed BGRA and 420f, and plain memory.
 */
#import <CoreGraphics/CoreGraphics.h>
#import <CoreImage/CoreImage.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <VideoToolbox/VideoToolbox.h>

static int bad;
static void means(CVPixelBufferRef pb, double m[2][3])
{
	CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
	const size_t w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb);
	const BOOL yuv = CVPixelBufferGetPlaneCount(pb) == 2;
	const uint8_t *p = yuv ? CVPixelBufferGetBaseAddressOfPlane(pb, 0) : CVPixelBufferGetBaseAddress(pb), *q = yuv ? CVPixelBufferGetBaseAddressOfPlane(pb, 1) : NULL;
	const size_t r = yuv ? CVPixelBufferGetBytesPerRowOfPlane(pb, 0) : CVPixelBufferGetBytesPerRow(pb), rq = yuv ? CVPixelBufferGetBytesPerRowOfPlane(pb, 1) : 0;
	double n[2] = { 0 };
	memset(m, 0, 6 * sizeof(double));
	for (size_t y = 0; y < h; y++) for (size_t x = 0; x < w; x++) {
		const int side = x >= w / 2;
		if (x + 8 > w / 2 && x < w / 2 + 8) continue;   /* the edge itself */
		if (yuv) m[side][0] += p[y * r + x], m[side][1] += q[y / 2 * rq + x / 2 * 2], m[side][2] += q[y / 2 * rq + x / 2 * 2 + 1];
		else for (int c = 0; c < 3; c++) m[side][c] += p[y * r + x * 4 + 2 - c];
		n[side]++;
	}
	for (int s = 0; s < 2; s++) for (int c = 0; c < 3; c++) m[s][c] /= n[s];
	CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
}
static void report(const char *route, CVPixelBufferRef pb, int status)
{
	static const double rgb[2][3] = { { 200, 40, 20 }, { 20, 60, 220 } };
	const BOOL yuv = pb != NULL && CVPixelBufferGetPlaneCount(pb) == 2;
	double m[2][3] = { { 0 } }, far = 0;
	if (pb) means(pb, m);
	for (int s = 0; s < 2; s++) {
		const double *k = rgb[s], y = 0.299 * k[0] + 0.587 * k[1] + 0.114 * k[2];
		const double want[3] = { yuv ? y : k[0], yuv ? 128 + (k[2] - y) * 0.564 : k[1], yuv ? 128 + (k[0] - y) * 0.713 : k[2] };
		for (int c = 0; c < 3; c++) far = fmax(far, fabs(m[s][c] - want[c]));
	}
	const BOOL ok = pb != NULL && status == 0 && far < 24;   /* (matrices and colour matching differ by some levels) */
	bad += !ok;
	printf("%s %-46s status %d, left %3.0f %3.0f %3.0f, right %3.0f %3.0f %3.0f%s\n", ok ? "ok   " : "WRONG", route, status, m[0][0], m[0][1], m[0][2], m[1][0], m[1][1], m[1][2], yuv ? " (Y Cb Cr)" : "");
	fflush(stdout);
}
static CVPixelBufferRef buffer(OSType f, BOOL surface, size_t w, size_t h)
{
	CVPixelBufferRef pb = NULL;
	NSDictionary *a = surface ? @{ (id)kCVPixelBufferIOSurfacePropertiesKey : @{} } : @{};
	CVPixelBufferCreate(NULL, w, h, f, (__bridge CFDictionaryRef)a, &pb);
	return pb;
}
int main(void)
{
	setprogname(getenv("SCALETEST_NAME") ?: "scaletest");
	@autoreleasepool {
		const size_t W = 1200, H = 900, w = 299, h = 299;
		CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
		CGContextRef c = CGBitmapContextCreate(NULL, W, H, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaNoneSkipLast);
		CGContextSetRGBFillColor(c, 200 / 255., 40 / 255., 20 / 255., 1), CGContextFillRect(c, CGRectMake(0, 0, W / 2, H));
		CGContextSetRGBFillColor(c, 20 / 255., 60 / 255., 220 / 255., 1), CGContextFillRect(c, CGRectMake(W / 2, 0, W / 2, H));
		CGImageRef im = CGBitmapContextCreateImage(c);
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		printf("device: %s\n", dev ? dev.name.UTF8String : "none");
		CIImage *ci = [[CIImage imageWithCGImage:im] imageByApplyingTransform:CGAffineTransformMakeScale((double)w / W, (double)h / H)];
		const OSType formats[] = { kCVPixelFormatType_32BGRA, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange };
		for (int f = 0; f < 2; f++) for (int s = 1; s >= 0; s--) {
			const char *kind = f ? (s ? "420f IOSurface" : "420f memory") : (s ? "BGRA IOSurface" : "BGRA memory");
			char name[96];
			for (int soft = 0; soft < 2; soft++) @autoreleasepool {
				CIContext *x = [CIContext contextWithOptions:soft ? @{ kCIContextUseSoftwareRenderer : @YES } : @{}];
				CVPixelBufferRef pb = buffer(formats[f], s, w, h);
				[x render:ci toCVPixelBuffer:pb bounds:CGRectMake(0, 0, w, h) colorSpace:cs];
				snprintf(name, sizeof(name), "Core Image%s to %s", soft ? " (software)" : x ? "" : " (no context)", kind);
				report(name, pb, 0);
				CVPixelBufferRelease(pb);
			}
			CVPixelBufferRef src = buffer(kCVPixelFormatType_32BGRA, YES, W, H), dst = buffer(formats[f], s, w, h);
			CVPixelBufferLockBaseAddress(src, 0);
			CGContextRef d = CGBitmapContextCreate(CVPixelBufferGetBaseAddress(src), W, H, 8, CVPixelBufferGetBytesPerRow(src), cs,
							       (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
			CGContextDrawImage(d, CGRectMake(0, 0, W, H), im);
			CGContextRelease(d);
			CVPixelBufferUnlockBaseAddress(src, 0);
			if (f == 0 && s == 1) report("Core Graphics to BGRA IOSurface (no scaling)", src, 0);
			VTPixelTransferSessionRef vt = NULL;
			OSStatus e = VTPixelTransferSessionCreate(NULL, &vt);
			if (e == 0) e = VTPixelTransferSessionTransferImage(vt, src, dst);
			snprintf(name, sizeof(name), "VideoToolbox pixel transfer to %s", kind);
			report(name, dst, e);
			if (vt) CFRelease(vt);
			CVPixelBufferRelease(src), CVPixelBufferRelease(dst);
		}
		printf("%d wrong\n", bad);
		fflush(stdout);
	}
	_exit(bad != 0);
}
