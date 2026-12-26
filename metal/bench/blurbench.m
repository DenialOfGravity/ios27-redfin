/*
 * blurbench (GPU-32): QuartzCore's own narrow_blur_N passes off screen, timed one direction at a time.
 *
 *   blurbench [--taps 7,11,15,19] [--size 576x1280] [--passes 8] [--rounds 12] [--norms 1|2] [--dump DIR]
 *
 * Loads the phone's own QuartzCore default.metallib (nothing of Apple's is copied anywhere) and draws
 * downsample_blur_vert_lph + narrow_blur_N_frag_lph from one RGBA16Float texture into another, as CoreAnimation's
 * wallpaper blur does. HMB_BUNDLE=PATH picks the driver bundle, HM_* its switches, so one build can be held against
 * another without touching backboardd. Private render targets are compressed when HM_UBWC_RT=1 (set here by default, as
 * backboardd runs). Every line carries an FNV-1a checksum of the drawn pixels: a faster variant must print the same one.
 *   BLUR taps dir us_min us_med  cycles/px  sum=...  [counter deltas per pixel, when kern.sweet_gpuperf_sel is set]
 * --taps 0 is the glass chain's variable_blur_downsample instead: a BGRA8 W x H source (--size 576x896 as on the home
 * screen; compressed or, with HM_UBWC_RT=0, linear) into one of half the size.
 * --taps 104, 106, 108, 202, 204: downsample_4, _6, _8 and downsample_blur_2, _4 (GPU-33) into a quarter (202: half) of the size.
 * Ours, MIT.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <IOKit/IOKitLib.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

@interface NSObject (BlurBenchPlugin)
- (id)initWithAcceleratorPort:(io_service_t)port;
@end

#define GPU_HZ 625e6
struct vert { float pos[4], uv[2]; };
/* narrow_blur_N's [[buffer(1)]]: tap offsets (texture coordinates), one weight per offset pair, "divide by alpha" */
struct blur_u { float off[8][2]; __fp16 w[8]; __fp16 normalize, pad[3]; };
_Static_assert(sizeof(struct blur_u) == 88, "NarrowBlurUniforms");

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

/* kern.sweet_gpuperf: "GROUP:countable@slot=value ..." (cumulative) */
struct ctr { char name[24]; uint64_t v; };
static int counters(struct ctr *c, int max)
{
	char buf[4096];
	size_t len = sizeof(buf) - 1;
	if (sysctlbyname("nami.gpu.gpuperf", buf, &len, NULL, 0) != 0 &&
	    sysctlbyname("kern.sweet_gpuperf", buf, &len, NULL, 0) != 0)
		return 0;
	buf[len < sizeof(buf) ? len : sizeof(buf) - 1] = 0;
	int n = 0;
	for (char *save = NULL, *t = strtok_r(buf, " \n", &save); t && n < max; t = strtok_r(NULL, " \n", &save)) {
		char *at = strchr(t, '@'), *eq = strchr(t, '=');
		if (!at || !eq || at > eq || !strchr(t, ':'))
			continue;
		snprintf(c[n].name, sizeof(c[n].name), "%.*s", (int)(at - t), t);
		c[n++].v = strtoull(eq + 1, NULL, 10);
	}
	return n;
}

static bool listHas0(const char *l) { return !strcmp(l, "0") || !strncmp(l, "0,", 2); }

static NSData *metallib_slice(const char *path)
{
	NSData *d = [NSData dataWithContentsOfFile:@(path)];
	const uint8_t *b = d.bytes;
	for (size_t i = 0; b && i + 24 < d.length && i < 65536; i += 4)
		if (!memcmp(b + i, "MTLB", 4)) {
			uint64_t n;
			memcpy(&n, b + i + 16, 8);
			return i + n <= d.length ? [d subdataWithRange:NSMakeRange(i, n)] : nil;
		}
	return nil;
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		const char *taps = "7,11,15,19", *dumpDir = NULL;
		const char *libPath = "/System/Library/Frameworks/QuartzCore.framework/default.metallib";
		int W = 576, H = 1280, passes = 8, rounds = 12, norms = 1;
		for (int i = 1; i + 1 < argc; i += 2) {
			if (!strcmp(argv[i], "--taps")) taps = argv[i + 1];
			else if (!strcmp(argv[i], "--size")) sscanf(argv[i + 1], "%dx%d", &W, &H);
			else if (!strcmp(argv[i], "--passes")) passes = atoi(argv[i + 1]);
			else if (!strcmp(argv[i], "--rounds")) rounds = atoi(argv[i + 1]);
			else if (!strcmp(argv[i], "--norms")) norms = atoi(argv[i + 1]);     /* 2: also the divide-by-alpha path */
			else if (!strcmp(argv[i], "--lib")) libPath = argv[i + 1];     /* another metallib with these functions */
			else if (!strcmp(argv[i], "--dump")) dumpDir = argv[i + 1];
			else { fprintf(stderr, "blurbench: unknown option %s\n", argv[i]); return 2; }
		}
		if (W < 16 || H < 16 || W > 4096 || H > 4096 || passes < 1 || passes > 64 || rounds < 1 || rounds > 200) return 2;
		setenv("HAKIOS_METAL_ALL", "1", 1);
		setenv("HM_UBWC_RT", "1", 0);
		setenv("HM_UBWC_MIN", "500x500", 0);
		if (!getenv("HAKIOS_METAL_CACHE")) {     /* never the system's cache: a variant's stages must not leak into it */
			mkdir("/var/local/scratch/blurbench-cache", 0777);
			setenv("HAKIOS_METAL_CACHE", "/var/local/scratch/blurbench-cache", 1);
		}
		const char *bp = getenv("HMB_BUNDLE") ? getenv("HMB_BUNDLE") : "/System/Library/Extensions/HakiosMetal.bundle";
		NSError *err = nil;
		NSBundle *bundle = [NSBundle bundleWithPath:@(bp)];
		if (![bundle loadAndReturnError:&err]) { printf("blurbench: %s: %s\n", bp, err.description.UTF8String); return 1; }
		Class cls = NSClassFromString(@"HakiosMetalDevice");
		io_service_t svc = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("IOAcceleratorES"));
		id<MTLDevice> dev = [[cls alloc] initWithAcceleratorPort:svc];
		if (!dev) { printf("blurbench: no device\n"); return 1; }
		for (NSString *s in @[ @"initLimits", @"initGPUFamilySupport", @"initFeatureQueries" ])
			if ([(id)dev respondsToSelector:NSSelectorFromString(s)])
				((void (*)(id, SEL))objc_msgSend)((id)dev, NSSelectorFromString(s));
		id<MTLCommandQueue> q = [dev newCommandQueue];
		NSData *ld = metallib_slice(libPath);
		if (!ld) { printf("blurbench: no metallib in %s\n", libPath); return 1; }
		id<MTLLibrary> lib = [dev newLibraryWithData:dispatch_data_create(ld.bytes, ld.length, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT) error:&err];
		id<MTLFunction> vs = [lib newFunctionWithName:@"downsample_blur_vert_lph"];
		if (!vs) { printf("blurbench: no vertex function: %s\n", err.description.UTF8String); return 1; }

		/* the picture: smooth gradients, soft blocks and a little noise, premultiplied, extended range (up to 1.5) */
		size_t row = ((size_t)W * 8 + 255) & ~(size_t)255;
		id<MTLBuffer> up = [dev newBufferWithLength:row * H options:MTLResourceStorageModeShared];
		id<MTLBuffer> down = [dev newBufferWithLength:row * H options:MTLResourceStorageModeShared];
		uint32_t rng = 1;
		for (int y = 0; y < H; y++) {
			__fp16 *p = (__fp16 *)((uint8_t *)up.contents + row * y);
			for (int x = 0; x < W; x++) {
				rng = rng * 1664525u + 1013904223u;
				float n = (float)(rng >> 24) / 255.0f * 0.02f, a = 0.6f + 0.4f * x / W;
				p[x * 4 + 0] = (__fp16)(a * (1.2f * x / W + n));
				p[x * 4 + 1] = (__fp16)(a * (0.9f * y / H + n));
				p[x * 4 + 2] = (__fp16)(a * ((((x >> 5) ^ (y >> 5)) & 1) ? 0.8f : 0.2f));
				p[x * 4 + 3] = (__fp16)a;
			}
		}
		MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:W height:H mipmapped:NO];
		td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		td.storageMode = MTLStorageModePrivate;
		id<MTLTexture> L = [dev newTextureWithDescriptor:td], A = [dev newTextureWithDescriptor:td], B = [dev newTextureWithDescriptor:td];
		MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
		sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
		sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
		id<MTLSamplerState> smp = [dev newSamplerStateWithDescriptor:sd];
		{
			id<MTLCommandBuffer> cb = [q commandBuffer];
			id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
			[b copyFromBuffer:up sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:row * H sourceSize:MTLSizeMake(W, H, 1)
				toTexture:L destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
			[b endEncoding];
			[cb commit];
			[cb waitUntilCompleted];
		}
		const struct vert v[6] = { { { -1, 1, 0, 1 }, { 0, 0 } }, { { 1, 1, 0, 1 }, { 1, 0 } }, { { -1, -1, 0, 1 }, { 0, 1 } },
			{ { -1, -1, 0, 1 }, { 0, 1 } }, { { 1, 1, 0, 1 }, { 1, 0 } }, { { 1, -1, 0, 1 }, { 1, 1 } } };
		id<MTLBuffer> vb = [dev newBufferWithBytes:v length:sizeof(v) options:MTLResourceStorageModeShared];
		static const float mvp[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, texmat[4] = { 1, 1, 0, 0 };
		const __fp16 edr = 1.0f;
		MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
		vd.attributes[0].format = MTLVertexFormatFloat4;
		vd.attributes[1].format = MTLVertexFormatFloat2;
		vd.attributes[1].offset = 16;
		vd.layouts[0].stride = sizeof(struct vert);

		/* --taps 0: the glass chain's first blur */
		if (listHas0(taps)) {
			struct { float lod, sx, sy, pad; float rect[4]; } vu = { 0, 1.0f / W, 1.0f / H, 0, { 0, 0, 1, 1 } };
			MTLTextureDescriptor *bd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
			bd.usage = td.usage;
			bd.storageMode = MTLStorageModePrivate;
			id<MTLTexture> src = [dev newTextureWithDescriptor:bd];
			bd.width = W / 2;
			bd.height = H / 2;
			id<MTLTexture> dst = [dev newTextureWithDescriptor:bd];
			id<MTLRenderPipelineState> p[2];
			NSString *fs[2] = { @"narrow_blur_7_frag_lph", @"variable_blur_downsample_frag_lph" };
			for (int i = 0; i < 2; i++) {
				MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
				d.vertexFunction = vs;
				d.fragmentFunction = [lib newFunctionWithName:fs[i]];
				d.vertexDescriptor = vd;
				d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
				p[i] = [dev newRenderPipelineStateWithDescriptor:d error:&err];
				if (!p[i]) { printf("BLUR var no pipeline: %s\n", err.description.UTF8String); return 1; }
			}
			struct blur_u u;
			memset(&u, 0, sizeof(u));
			u.w[0] = (__fp16)0.5f;
			double us[200];
			struct ctr c0[24], c1[24];
			int nc = 0;
			for (int r = -2; r < rounds; r++) {
				if (r == 0) nc = counters(c0, 24);
				id<MTLCommandBuffer> cb = [q commandBuffer];
				for (int i = r == -2 ? 0 : 1; i < (r == -2 ? 1 : 1 + passes); i++) {
					int k = r == -2 ? 0 : 1;     /* first the source, drawn, so that it is laid out as CA's is */
					MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
					rp.colorAttachments[0].texture = k ? dst : src;
					rp.colorAttachments[0].loadAction = MTLLoadActionClear;
					rp.colorAttachments[0].storeAction = MTLStoreActionStore;
					id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
					[e setRenderPipelineState:p[k]];
					[e setVertexBuffer:vb offset:0 atIndex:0];
					[e setVertexBytes:mvp length:sizeof(mvp) atIndex:2];
					[e setVertexBytes:texmat length:sizeof(texmat) atIndex:3];
					if (k) [e setFragmentBytes:&vu length:sizeof(vu) atIndex:1];
					else [e setFragmentBytes:&u length:sizeof(u) atIndex:1];
					[e setFragmentBytes:&edr length:sizeof(edr) atIndex:6];
					[e setFragmentTexture:k ? src : L atIndex:3];
					[e setFragmentSamplerState:smp atIndex:0];
					[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
					[e endEncoding];
				}
				[cb commit];
				[cb waitUntilCompleted];
				if (cb.status == MTLCommandBufferStatusError) { printf("BLUR var failed: %s\n", cb.error.description.UTF8String); return 1; }
				if (r >= 0) us[r] = (cb.GPUEndTime - cb.GPUStartTime) * 1e6 / passes;
			}
			int nc1 = counters(c1, 24);
			qsort(us, rounds, sizeof(double), cmp_d);
			const size_t r4 = ((size_t)W * 2 + 255) & ~(size_t)255;
			id<MTLCommandBuffer> cb = [q commandBuffer];
			id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
			[b copyFromTexture:dst sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W / 2, H / 2, 1)
				toBuffer:down destinationOffset:0 destinationBytesPerRow:r4 destinationBytesPerImage:r4 * (H / 2)];
			[b endEncoding];
			[cb commit];
			[cb waitUntilCompleted];
			uint64_t f = 0xcbf29ce484222325ull;
			const uint8_t *px = down.contents;
			for (int y = 0; y < H / 2; y++)
				for (int x = 0; x < W / 2 * 4; x++)
					f = (f ^ px[r4 * y + x]) * 0x100000001b3ull;
			const uint8_t *m = px + r4 * (H / 4) + (W / 4) * 4;
			const double n = (double)(W / 2) * (H / 2);
			printf("BLUR  0 *  min %7.1f med %7.1f us  %.3f cyc/px  sum=%016llx mid=%u,%u,%u,%u", us[0], us[rounds / 2],
			    us[rounds / 2] * 1e-6 * GPU_HZ / n, f, m[0], m[1], m[2], m[3]);
			for (int i = 0; i < nc && nc == nc1; i++)
				printf(" %s=%.3f", c0[i].name, (double)(c1[i].v - c0[i].v) / (n * passes * rounds));
			printf("\n");
			fflush(stdout);
		}
		char list[128];
		snprintf(list, sizeof(list), "%s", taps);
		bool first = true;
		for (char *save = NULL, *t = strtok_r(list, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
			int n = atoi(t), pairs = (n + 1) / 4;
			const int down4 = n >= 100, div = !down4 ? 1 : n == 202 ? 2 : 4, dw = W / div, dh = H / div;
			if (down4 ? n != 104 && n != 106 && n != 108 && n != 202 && n != 204 : pairs < 1 || pairs > 8) continue;
			if (down4) pairs = 0;
			MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
			d.vertexFunction = vs;
			d.fragmentFunction = [lib newFunctionWithName:down4 ? [NSString stringWithFormat:n < 200 ? @"downsample_%d_frag_lph" : @"downsample_blur_%d_frag_lph", n % 100]
			    : [NSString stringWithFormat:@"narrow_blur_%d_frag_lph", n]];
			d.vertexDescriptor = vd;
			d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA16Float;
			id<MTLRenderPipelineState> pso = [dev newRenderPipelineStateWithDescriptor:d error:&err];
			if (!pso) { printf("BLUR %d no pipeline: %s\n", n, err.description.UTF8String); continue; }
			/* linear-sampling Gaussian: texel pairs (0,1) (2,3) ... on each side */
			double sigma = n / 5.0, w[8], off[8], sum = 0;
			for (int i = 0; i < pairs; i++) {
				double a = exp(-0.5 * pow(2 * i / sigma, 2)) * (i ? 1 : 0.5), b = exp(-0.5 * pow((2 * i + 1) / sigma, 2));
				w[i] = a + b;
				off[i] = 2 * i + b / (a + b);
				sum += 2 * w[i];
			}
			id<MTLTexture> D = B;
			if (down4) {
				MTLTextureDescriptor *dd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:dw height:dh mipmapped:NO];
				dd.usage = td.usage;
				dd.storageMode = MTLStorageModePrivate;
				D = [dev newTextureWithDescriptor:dd];
			}
			for (int norm = 0; norm < (down4 ? 1 : norms); norm++) {
				for (int dir = 0; dir < (down4 ? 1 : 2); dir++) {     /* 0: vertical, 1: horizontal */
					struct blur_u u;
					memset(&u, 0, sizeof(u));
					for (int i = 0; i < pairs; i++) {
						u.off[i][dir ? 0 : 1] = (float)(off[i] / (dir ? W : H));
						u.w[i] = (__fp16)(w[i] / sum);
					}
					u.normalize = norm;
					for (int i = 0; down4 && i < 8; i++) {     /* a grid of taps a texel and a half apart, as a 4x box takes them */
						u.off[i][0] = ((i & 1) ? 1.f : -1.f) * (i < 4 ? 1 : 1.5f) / W;
						u.off[i][1] = ((i & 2) ? 1.f : -1.f) * (i < 4 ? 1 : 1.5f) / H;
						u.w[i] = (__fp16)(i < 4 ? 0.25f : 0.125f);
					}
					void (^draw)(id<MTLCommandBuffer>, id<MTLTexture>, id<MTLTexture>) = ^(id<MTLCommandBuffer> cb, id<MTLTexture> src, id<MTLTexture> dst) {
						MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
						rp.colorAttachments[0].texture = dst;
						rp.colorAttachments[0].loadAction = MTLLoadActionClear;
						rp.colorAttachments[0].storeAction = MTLStoreActionStore;
						id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
						[e setRenderPipelineState:pso];
						[e setVertexBuffer:vb offset:0 atIndex:0];
						[e setVertexBytes:mvp length:sizeof(mvp) atIndex:2];
						[e setVertexBytes:texmat length:sizeof(texmat) atIndex:3];
						[e setFragmentBytes:&u length:sizeof(u) atIndex:1];
						[e setFragmentBytes:&edr length:sizeof(edr) atIndex:6];
						[e setFragmentTexture:src atIndex:3];
						[e setFragmentSamplerState:smp atIndex:0];
						[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
						[e endEncoding];
					};
					if (first) {     /* the source itself must come out of a render pass, or it is not compressed as CA's is */
						id<MTLCommandBuffer> cb = [q commandBuffer];
						draw(cb, L, A);
						[cb commit];
						[cb waitUntilCompleted];
						first = false;
					}
					double us[200];
					struct ctr c0[24], c1[24];
					int nc = 0;
					for (int r = -2; r < rounds; r++) {
						if (r == 0) nc = counters(c0, 24);
						id<MTLCommandBuffer> cb = [q commandBuffer];
						for (int i = 0; i < passes; i++)
							draw(cb, A, D);
						[cb commit];
						[cb waitUntilCompleted];
						if (cb.status == MTLCommandBufferStatusError) { printf("BLUR %d failed: %s\n", n, cb.error.description.UTF8String); return 1; }
						if (r >= 0) us[r] = (cb.GPUEndTime - cb.GPUStartTime) * 1e6 / passes;
					}
					int nc1 = counters(c1, 24);
					qsort(us, rounds, sizeof(double), cmp_d);
					id<MTLCommandBuffer> cb = [q commandBuffer];
					id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
					[b copyFromTexture:D sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(dw, dh, 1)
						toBuffer:down destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:row * H];
					[b endEncoding];
					[cb commit];
					[cb waitUntilCompleted];
					uint64_t f = 0xcbf29ce484222325ull;
					const uint8_t *px = down.contents;
					for (int y = 0; y < dh; y++)
						for (int x = 0; x < dw * 8; x++)
							f = (f ^ px[row * y + x]) * 0x100000001b3ull;
					const __fp16 *mid = (const __fp16 *)(px + row * (dh / 2)) + (dw / 2) * 4;
					printf("BLUR %2d %c%s min %7.1f med %7.1f us  %.3f cyc/px  sum=%016llx mid=%.3f,%.3f,%.3f,%.3f", n, dir ? 'H' : 'V', norm ? "n" : " ",
					    us[0], us[rounds / 2], us[rounds / 2] * 1e-6 * GPU_HZ / ((double)dw * dh), f, mid[0], mid[1], mid[2], mid[3]);
					for (int i = 0; i < nc && nc == nc1; i++)
						printf(" %s=%.3f", c0[i].name, (double)(c1[i].v - c0[i].v) / ((double)dw * dh * passes * rounds));
					printf("\n");
					fflush(stdout);
					if (dumpDir)
						[[NSData dataWithBytesNoCopy:(void *)px length:row * H freeWhenDone:NO]
							writeToFile:[NSString stringWithFormat:@"%s/blur%d%c%d.rgba16f", dumpDir, n, dir ? 'H' : 'V', norm] atomically:NO];
				}
			}
		}
		return 0;
	}
}
