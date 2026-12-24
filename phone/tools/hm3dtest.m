/*
 * hm3dtest (GPU-44): the Metal features a 3D engine leans on, each drawn or copied offscreen and read back, on one plug-in
 * bundle loaded into this process alone. Nothing of the system is changed.
 *   hm3dtest [NAME,...]           the tests (all without a name); one line each, "ok" or "FAIL" with the numbers
 *   HM3D_BUNDLE=PATH              the bundle (default /var/local/hmetal/lib/HakiosMetal.bundle); HM_* variables apply
 *   HM3D_OUT=DIR                  SceneKit's picture there as raw RGBA8 (scene-WxH.rgba)
 *   HM3D_DUMP=DIR                 every pipeline's functions there as AIR bitcode (NAME-N.air), for air2nir on the build host
 * The shaders are Metal source below, compiled by the phone's own MTLCompilerService.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <SceneKit/SceneKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>
#import <objc/message.h>
#import <objc/runtime.h>

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static id<MTLLibrary> lib;
static int failed, ran;

static NSString *const kSource = @""
"#include <metal_stdlib>\nusing namespace metal;\n"
"struct V { float4 p [[position]]; float4 c; };\n"
"struct U { float4 rect; float4 color; float z; };\n"
"vertex V vquad(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {\n"
"  float2 k = float2(i & 1, (i >> 1) & 1); V o; o.p = float4(mix(u.rect.xy, u.rect.zw, k), u.z, 1); o.c = u.color; return o; }\n"
"struct VC { float4 p [[position]]; float4 c; float clip [[clip_distance]] [6]; };\n"
"vertex VC vclip(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {\n"
"  float2 k = float2(i & 1, (i >> 1) & 1); VC o; o.p = float4(mix(u.rect.xy, u.rect.zw, k), u.z, 1); o.c = u.color;\n"
"  for (int n = 0; n < 6; n++) o.clip[n] = 1; o.clip[0] = o.p.x; o.clip[5] = 0.5 - o.p.y; return o; }\n"
"struct FC { float4 p [[position]]; float4 c; };\n"
"fragment float4 flatc(FC v [[stage_in]]) { return v.c; }\n"
"fragment float4 flat(V v [[stage_in]]) { return v.c; }\n"
"fragment float4 tex(V v [[stage_in]], texture2d<float> t [[texture(0)]]) { return t.read(uint2(v.p.xy)); }\n"
"fragment float4 lod(V v [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, float2(0.5), level(8)); }\n"
"fragment float4 deptht(V v [[stage_in]], depth2d<float> t [[texture(0)]]) { return float4(t.read(uint2(v.p.xy)), 0, 0, 1); }\n"
"fragment float4 count(V v [[stage_in]], device atomic_uint *n [[buffer(1)]]) { atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return v.c; }\n"
"[[early_fragment_tests]] fragment float4 countEarly(V v [[stage_in]], device atomic_uint *n [[buffer(1)]]) { atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return v.c; }\n"
"fragment float4 store(V v [[stage_in]], device float4 *o [[buffer(1)]]) { o[uint(v.p.x) + 64 * uint(v.p.y)] = float4(v.p.xy, 1, 1) / 64; return v.c; }\n"
"fragment float4 load(V v [[stage_in]], const device float4 *o [[buffer(1)]]) { return o[uint(v.p.x) + 64 * uint(v.p.y)]; }\n"
"vertex void vstore(uint i [[vertex_id]], device uint *o [[buffer(1)]]) { o[i] = i * 3 + 7; }\n"
"kernel void args(device uint *a [[buffer(0)]]) { a[0] = 4; a[1] = 1; a[2] = 0; a[3] = 0; }\n";

static void result(const char *name, BOOL ok, NSString *fmt, ...) NS_FORMAT_FUNCTION(3, 4);
static void result(const char *name, BOOL ok, NSString *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	printf("%-4s %-16s %s\n", ok ? "ok" : "FAIL", name, [[NSString alloc] initWithFormat:fmt arguments:ap].UTF8String);
	fflush(stdout);
	va_end(ap);
	ran++;
	failed += !ok;
}

struct U { float rect[4], color[4], z, pad[3]; };
static const struct U kFull = { { -1, -1, 1, 1 }, { 1, 0, 0, 1 }, 0.5f, { 0 } };

static id<MTLTexture> texture(MTLPixelFormat f, NSUInteger w, NSUInteger h, MTLTextureUsage usage, void (^more)(MTLTextureDescriptor *))
{
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:w height:h mipmapped:NO];

	d.usage = usage;
	d.storageMode = MTLStorageModeShared;
	if (more) more(d);
	return [dev newTextureWithDescriptor:d];
}
static id<MTLTexture> target(void) { return texture(MTLPixelFormatRGBA8Unorm, 64, 64, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, nil); }

static id<MTLRenderPipelineState> pipeline(NSString *vs, NSString *fs, MTLPixelFormat depth, void (^more)(MTLRenderPipelineDescriptor *))
{
	MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
	NSError *e = nil;

	d.vertexFunction = [lib newFunctionWithName:vs];
	d.fragmentFunction = fs ? [lib newFunctionWithName:fs] : nil;
	d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
	d.depthAttachmentPixelFormat = depth;
	if (more) more(d);
	id<MTLRenderPipelineState> p = [dev newRenderPipelineStateWithDescriptor:d error:&e];
	if (!p) printf("     pipeline %s+%s: %s\n", vs.UTF8String, fs.UTF8String ?: "nil", e.localizedDescription.UTF8String);
	return p;
}
static id<MTLDepthStencilState> depthState(MTLCompareFunction f, BOOL write)
{
	MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];

	d.depthCompareFunction = f;
	d.depthWriteEnabled = write;
	return [dev newDepthStencilStateWithDescriptor:d];
}
static MTLRenderPassDescriptor *pass(id<MTLTexture> color, id<MTLTexture> depth)
{
	MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor renderPassDescriptor];

	d.colorAttachments[0].texture = color;
	d.colorAttachments[0].loadAction = MTLLoadActionClear;
	d.colorAttachments[0].storeAction = MTLStoreActionStore;
	d.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
	d.depthAttachment.texture = depth;
	d.depthAttachment.loadAction = MTLLoadActionClear;
	d.depthAttachment.clearDepth = 1;
	d.depthAttachment.storeAction = MTLStoreActionStore;
	return d;
}
static void draw(id<MTLRenderCommandEncoder> e, id<MTLRenderPipelineState> p, struct U u)
{
	[e setRenderPipelineState:p];
	[e setVertexBytes:&u length:sizeof(u) atIndex:0];
	[e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
}
static NSString *finish(id<MTLCommandBuffer> cb)
{
	[cb commit];
	[cb waitUntilCompleted];
	return cb.error.localizedDescription;
}
static uint32_t pixel(id<MTLTexture> t, NSUInteger x, NSUInteger y, NSUInteger slice)
{
	uint32_t v = 0;

	[t getBytes:&v bytesPerRow:256 bytesPerImage:0 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0 slice:slice];
	return v;
}
/* how many of a 64x64 RGBA8 picture's pixels have a red over 127 */
static unsigned reds(id<MTLTexture> t)
{
	uint32_t p[64 * 64];
	unsigned n = 0;

	[t getBytes:p bytesPerRow:256 fromRegion:MTLRegionMake2D(0, 0, 64, 64) mipmapLevel:0];
	for (unsigned i = 0; i < 64 * 64; i++) n += (p[i] & 0xff) > 127;
	return n;
}

static void t_caps(void)
{
	static const char *const q[] = { "supportsBaseVertexInstanceDrawing", "supportsTextureSwizzle", "supportsTextureCubeArray", "supportsMSAADepthResolve",
					 "supportsMSAAStencilResolve", "supportsUnalignedVertexFetch", "supportsDepthClipMode" };
	NSMutableString *s = [NSMutableString string];

	for (unsigned i = 0; i < 7; i++) {
		SEL sel = sel_registerName(q[i]);
		[s appendFormat:@"%s=%d ", q[i] + 8, [dev respondsToSelector:sel] ? ((BOOL (*)(id, SEL))objc_msgSend)(dev, sel) : -1];
	}
	result("caps", YES, @"%@", s);
}

static void t_lines(void)
{
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	struct U u = { { -0.8f, -0.8f, 0.8f, 0.8f }, { 1, 0, 0, 1 }, 0.5f, { 0 } };

	[e setTriangleFillMode:MTLTriangleFillModeLines];
	draw(e, pipeline(@"vquad", @"flat", MTLPixelFormatInvalid, nil), u);
	[e endEncoding];
	NSString *err = finish(cb);
	unsigned n = reds(t);

	result("fill-lines", !err && n > 150 && n < 400 && (pixel(t, 20, 24, 0) & 0xff) == 0, @"%u of 4096 pixels drawn (an outline and a diagonal), %@", n, err);
}

static void t_clamp(void)
{
	id<MTLTexture> t = target(), z = texture(MTLPixelFormatDepth32Float, 64, 64, MTLTextureUsageRenderTarget, nil);
	unsigned n[2];
	NSString *err = nil;

	for (int clamp = 0; clamp < 2; clamp++) {
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, z)];
		struct U u = kFull;

		u.z = 1.5f;   /* past the far plane */
		[e setDepthStencilState:depthState(MTLCompareFunctionLessEqual, YES)];
		[e setDepthClipMode:clamp ? MTLDepthClipModeClamp : MTLDepthClipModeClip];
		draw(e, pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float, nil), u);
		[e endEncoding];
		err = finish(cb) ?: err;
		n[clamp] = reds(t);
	}
	result("depth-clamp", !err && n[0] == 0 && n[1] == 4096, @"clip draws %u, clamp %u pixels, %@", n[0], n[1], err);
}

static id<MTLTexture> samples(MTLPixelFormat f)
{
	return texture(f, 64, 64, MTLTextureUsageRenderTarget, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureType2DMultisample;
		d.sampleCount = 4;
		d.storageMode = MTLStorageModePrivate;
	});
}

static void t_msaa(void)
{
	/* alpha 0.5 to coverage: 2 of 4 samples; resolved into layer 2 of an array */
	id<MTLTexture> ms = samples(MTLPixelFormatRGBA8Unorm);
	id<MTLTexture> arr = texture(MTLPixelFormatRGBA8Unorm, 64, 64, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureType2DArray;
		d.arrayLength = 4;
	});
	MTLRenderPassDescriptor *d = pass(ms, nil);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	struct U u = kFull;

	d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
	d.colorAttachments[0].resolveTexture = arr;
	d.colorAttachments[0].resolveSlice = 2;
	u.color[3] = 0.5f;
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
	draw(e, pipeline(@"vquad", @"flat", MTLPixelFormatInvalid, ^(MTLRenderPipelineDescriptor *p) {
		p.rasterSampleCount = 4;
		p.alphaToCoverageEnabled = YES;
	}), u);
	[e endEncoding];
	NSString *err = finish(cb);
	uint32_t in = pixel(arr, 30, 30, 2), out = pixel(arr, 30, 30, 1);

	result("a2c+slice", !err && (in & 0xff) > 90 && (in & 0xff) < 165, @"slice 2 has %08x (half red), slice 1 %08x, %@", in, out, err);
}

static void t_zresolve(void)
{
	id<MTLTexture> ms = samples(MTLPixelFormatRGBA8Unorm), mz = samples(MTLPixelFormatDepth32Float), t = target(), c1 = target();
	id<MTLTexture> z = texture(MTLPixelFormatDepth32Float, 64, 64, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, nil);
	MTLRenderPassDescriptor *d = pass(ms, mz);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	struct U u = { { -1, -1, 0, 1 }, { 1, 0, 0, 1 }, 0.25f, { 0 } };

	d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
	d.colorAttachments[0].resolveTexture = c1;
	d.depthAttachment.storeAction = MTLStoreActionMultisampleResolve;
	d.depthAttachment.resolveTexture = z;
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
	[e setDepthStencilState:depthState(MTLCompareFunctionLess, YES)];
	draw(e, pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float, ^(MTLRenderPipelineDescriptor *p) { p.rasterSampleCount = 4; }), u);
	[e endEncoding];
	e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	[e setFragmentTexture:z atIndex:0];
	draw(e, pipeline(@"vquad", @"deptht", MTLPixelFormatInvalid, nil), kFull);
	[e endEncoding];
	NSString *err = finish(cb);
	uint32_t a = pixel(t, 10, 30, 0) & 0xff, b = pixel(t, 50, 30, 0) & 0xff;

	result("depth-resolve", !err && a >= 62 && a <= 66 && b == 255, @"depth %u/255 where drawn (64), %u where cleared (255), %@", a, b, err);
}

static void t_slices(void)
{
	/* a pattern a plane: buffer -> 3D texture -> 2D array -> buffer */
	const NSUInteger row = 256, image = row * 32;
	id<MTLBuffer> in = [dev newBufferWithLength:image * 4 options:0], out = [dev newBufferWithLength:image * 4 options:0];
	uint32_t *p = in.contents, *q = out.contents;
	id<MTLTexture> vol = texture(MTLPixelFormatRGBA8Unorm, 64, 32, MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureType3D;
		d.depth = 4;
	});
	id<MTLTexture> arr = texture(MTLPixelFormatRGBA8Unorm, 64, 32, MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureType2DArray;
		d.arrayLength = 5;
	});
	unsigned bad = 0;

	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
	[b copyFromBuffer:in sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:image sourceSize:MTLSizeMake(64, 32, 4) toTexture:vol
	 destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
	for (NSUInteger z = 0; z < 4; z++) {
		[b copyFromTexture:vol sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, z) sourceSize:MTLSizeMake(64, 32, 1) toTexture:arr
		  destinationSlice:z + 1 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
		[b copyFromTexture:arr sourceSlice:z + 1 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(64, 32, 1) toBuffer:out
		 destinationOffset:z * image destinationBytesPerRow:row destinationBytesPerImage:image];
	}
	[b endEncoding];
	for (unsigned i = 0; i < 64 * 32 * 4; i++) p[i] = 0xff000000u | i * 2654435761u >> 8;   /* written after encoding, before commit */
	NSString *err = finish(cb);
	for (unsigned i = 0; i < 64 * 32 * 4; i++) bad += p[i] != q[i];
	result("slices", !err && bad == 0, @"%u of 8192 texels wrong through a 3D texture and an array, %@", bad, err);
}

static void t_swizzle(void)
{
	id<MTLTexture> t = target(), s = texture(MTLPixelFormatRGBA8Unorm, 64, 64, MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.swizzle = MTLTextureSwizzleChannelsMake(MTLTextureSwizzleBlue, MTLTextureSwizzleOne, MTLTextureSwizzleRed, MTLTextureSwizzleAlpha);
	});
	NSMutableData *data = [NSMutableData dataWithLength:64 * 64 * 4];
	uint32_t *p = data.mutableBytes;

	for (unsigned i = 0; i < 64 * 64; i++) p[i] = 0xffc08040;   /* r 40 g 80 b c0 */
	[s replaceRegion:MTLRegionMake2D(0, 0, 64, 64) mipmapLevel:0 withBytes:p bytesPerRow:256];
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	[e setFragmentTexture:s atIndex:0];
	draw(e, pipeline(@"vquad", @"tex", MTLPixelFormatInvalid, nil), kFull);
	[e endEncoding];
	NSString *err = finish(cb);
	uint32_t v = pixel(t, 9, 9, 0);

	result("swizzle", !err && s != nil && v == 0xff40ffc0, @"%08x (ff40ffc0), %@", v, err);
}

static void t_lod(void)
{
	id<MTLTexture> t = target(), s = texture(MTLPixelFormatRGBA8Unorm, 64, 64, MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) { d.mipmapLevelCount = 7; });
	uint32_t got[2];
	NSString *err = nil;

	for (unsigned l = 0; l < 7; l++) {
		NSMutableData *data = [NSMutableData dataWithLength:64 * 64 * 4];
		uint32_t *p = data.mutableBytes;

		for (unsigned i = 0; i < 64 * 64; i++) p[i] = 0xff000000 | (l * 16);
		[s replaceRegion:MTLRegionMake2D(0, 0, 64 >> l, 64 >> l) mipmapLevel:l withBytes:p bytesPerRow:(64 >> l) * 4];
	}
	for (int clamped = 0; clamped < 2; clamped++) {
		MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];

		sd.mipFilter = MTLSamplerMipFilterNearest;
		id<MTLSamplerState> ss = [dev newSamplerStateWithDescriptor:sd];
		[e setFragmentTexture:s atIndex:0];
		if (clamped) [e setFragmentSamplerState:ss lodMinClamp:0 lodMaxClamp:2 atIndex:0];
		else [e setFragmentSamplerState:ss atIndex:0];
		draw(e, pipeline(@"vquad", @"lod", MTLPixelFormatInvalid, nil), kFull);
		[e endEncoding];
		err = finish(cb) ?: err;
		got[clamped] = (pixel(t, 9, 9, 0) & 0xff) / 16;
	}
	result("lod-clamp", !err && got[0] == 6 && got[1] == 2, @"level %u unclamped (6), %u clamped (2), %@", got[0], got[1], err);
}

static void t_storage(void)
{
	/* what one pass's fragment stage stores a later pass reads; then the same with a barrier inside one pass */
	id<MTLBuffer> b = [dev newBufferWithLength:64 * 64 * 16 options:0], b2 = [dev newBufferWithLength:64 * 64 * 16 options:0];
	id<MTLTexture> t0 = target(), t = target(), t2 = target();
	id<MTLRenderPipelineState> store = pipeline(@"vquad", @"store", MTLPixelFormatInvalid, nil), load = pipeline(@"vquad", @"load", MTLPixelFormatInvalid, nil);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t0, nil)];
	unsigned bad = 0, bad2 = 0;

	[e setFragmentBuffer:b offset:0 atIndex:1];
	draw(e, store, kFull);
	[e endEncoding];
	e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	[e setFragmentBuffer:b offset:0 atIndex:1];
	draw(e, load, kFull);
	[e endEncoding];
	e = [cb renderCommandEncoderWithDescriptor:pass(t2, nil)];
	[e setFragmentBuffer:b2 offset:0 atIndex:1];
	draw(e, store, kFull);
	[e memoryBarrierWithScope:MTLBarrierScopeBuffers afterStages:MTLRenderStageFragment beforeStages:MTLRenderStageVertex];
	draw(e, load, kFull);
	[e endEncoding];
	NSString *err = finish(cb);
	uint32_t p[2][64 * 64];
	[t getBytes:p[0] bytesPerRow:256 fromRegion:MTLRegionMake2D(0, 0, 64, 64) mipmapLevel:0];
	[t2 getBytes:p[1] bytesPerRow:256 fromRegion:MTLRegionMake2D(0, 0, 64, 64) mipmapLevel:0];
	for (int y = 0; y < 64; y++) {
		for (int x = 0; x < 64; x++) {
			const int want = (int)((x + 0.5f) / 64 * 255 + 0.5f);
			bad += abs((int)(p[0][y * 64 + x] & 0xff) - want) > 1;
			bad2 += abs((int)(p[1][y * 64 + x] & 0xff) - want) > 1;
		}
	}
	result("stage-writes", !err && bad == 0 && bad2 == 0, @"%u pixels stale in the next pass, %u after a barrier in one, %@", bad, bad2, err);
}

static void t_early(void)
{
	/* a fragment behind what is drawn: a stage that writes memory runs before the depth test unless it says early */
	uint32_t n[2];
	NSString *err = nil;

	for (int early = 0; early < 2; early++) {
		id<MTLBuffer> c = [dev newBufferWithLength:16 options:0];
		id<MTLTexture> t = target(), z = texture(MTLPixelFormatDepth32Float, 64, 64, MTLTextureUsageRenderTarget, nil);
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, z)];
		struct U u = kFull;

		[e setDepthStencilState:depthState(MTLCompareFunctionLess, YES)];
		u.z = 0.2f;
		draw(e, pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float, nil), u);
		u.z = 0.7f;
		[e setFragmentBuffer:c offset:0 atIndex:1];
		draw(e, pipeline(@"vquad", early ? @"countEarly" : @"count", MTLPixelFormatDepth32Float, nil), u);
		[e endEncoding];
		err = finish(cb) ?: err;
		n[early] = *(uint32_t *)c.contents;
	}
	result("early-late-z", !err && n[0] >= 4096 && n[1] == 0, @"hidden fragments that ran: %u without early tests (4096), %u with (0), %@", n[0], n[1], err);
}

static void t_noraster(void)
{
	id<MTLBuffer> b = [dev newBufferWithLength:64 options:0];
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	id<MTLRenderPipelineState> p = pipeline(@"vstore", nil, MTLPixelFormatInvalid, ^(MTLRenderPipelineDescriptor *d) { d.rasterizationEnabled = NO; });

	if (p == nil) {
		[e endEncoding];
		result("raster-off", NO, @"no pipeline");
		return;
	}
	[e setRenderPipelineState:p];
	[e setVertexBuffer:b offset:0 atIndex:1];
	[e drawPrimitives:MTLPrimitiveTypePoint vertexStart:0 vertexCount:8];
	[e endEncoding];
	NSString *err = finish(cb);
	const uint32_t *v = b.contents;
	unsigned bad = 0;
	for (unsigned i = 0; i < 8; i++) bad += v[i] != i * 3 + 7;
	result("raster-off", !err && bad == 0, @"%u of 8 vertices' stores missing, %@", bad, err);
}

/* a pass of 4 samples with depth and stencil that keeps nothing (VectorKit has them): its fragments run all the same */
static void t_discard(void)
{
	id<MTLBuffer> c = [dev newBufferWithLength:16 options:0];
	MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:64 height:64 mipmapped:NO];
	id<MTLTexture> t, z;

	d.textureType = MTLTextureType2DMultisample;
	d.sampleCount = 4;
	d.usage = MTLTextureUsageRenderTarget;
	d.storageMode = MTLStorageModeMemoryless;
	t = [dev newTextureWithDescriptor:d];
	d.pixelFormat = MTLPixelFormatDepth32Float_Stencil8;
	z = [dev newTextureWithDescriptor:d];
	MTLRenderPassDescriptor *r = pass(t, z);
	r.stencilAttachment.texture = z;
	r.colorAttachments[0].storeAction = r.depthAttachment.storeAction = r.stencilAttachment.storeAction = MTLStoreActionDontCare;
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
	[e setFragmentBuffer:c offset:0 atIndex:1];
	draw(e, pipeline(@"vquad", @"count", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *p) {
		p.rasterSampleCount = 4;
		p.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
	}), kFull);
	[e endEncoding];
	NSString *err = finish(cb);
	unsigned n = *(uint32_t *)c.contents;
	result("msaa-discard", !err && n >= 4096, @"%u fragments ran (4096 or more), %@", n, err);
}

/* [[clip_distance]] [6]: distance 0 cuts the left half, distance 5 the top quarter; 32 x 48 pixels are left */
static void t_clipdist(void)
{
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	id<MTLRenderPipelineState> p = pipeline(@"vclip", @"flatc", MTLPixelFormatInvalid, nil);

	if (p) draw(e, p, kFull);
	[e endEncoding];
	NSString *err = finish(cb);
	unsigned n = reds(t);
	BOOL right = (pixel(t, 40, 40, 0) & 0xff) == 0xff && (pixel(t, 20, 40, 0) & 0xff) == 0 && (pixel(t, 40, 8, 0) & 0xff) == 0;
	result("clip-distance", p && !err && n == 32 * 48 && right, @"%u pixels (1536), in the right place %d, %@", n, right, err);
}

static void t_indirect(void)
{
	id<MTLBuffer> a = [dev newBufferWithLength:64 options:0];
	id<MTLTexture> t = target();
	NSError *ne = nil;
	id<MTLComputePipelineState> k = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"args"] error:&ne];
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder];
	struct U u = kFull;

	[c setComputePipelineState:k];
	[c setBuffer:a offset:0 atIndex:0];
	[c dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
	[c endEncoding];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	[e setRenderPipelineState:pipeline(@"vquad", @"flat", MTLPixelFormatInvalid, nil)];
	[e setVertexBytes:&u length:sizeof(u) atIndex:0];
	[e drawPrimitives:MTLPrimitiveTypeTriangleStrip indirectBuffer:a indirectBufferOffset:0];
	[e endEncoding];
	NSString *err = finish(cb);
	unsigned n = reds(t);
	result("indirect", !err && n == 4096, @"%u of 4096 pixels by arguments a kernel wrote, %@", n, err);
}

static void t_reflection(void)
{
	MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
	MTLRenderPipelineReflection *r = nil;
	NSError *e = nil;

	d.vertexFunction = [lib newFunctionWithName:@"vquad"];
	d.fragmentFunction = [lib newFunctionWithName:@"lod"];
	d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
	(void)[dev newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionArgumentInfo | MTLPipelineOptionBufferTypeInfo reflection:&r error:&e];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
	NSArray<MTLArgument *> *va = r.vertexArguments, *fa = r.fragmentArguments;
#pragma clang diagnostic pop
	NSMutableArray *names = [NSMutableArray array];
	for (MTLArgument *a in [va arrayByAddingObjectsFromArray:fa]) [names addObject:[NSString stringWithFormat:@"%@@%lu", a.name, (unsigned long)a.index]];
	NSUInteger members = va.count ? va[0].bufferStructType.members.count : 0;
	result("reflection", va.count == 1 && fa.count == 2 && members == 3, @"%@, U has %lu members (3), %@", [names componentsJoinedByString:@" "],
	       (unsigned long)members, e.localizedDescription);
}

/* a lit, shadowed scene through SCNRenderer: SceneKit's own shaders, depth, MSAA, reflection */
static void t_scene(void)
{
	SCNScene *scene = [SCNScene scene];
	const int w = 512, h = 512;

	SCNNode *ball = [SCNNode nodeWithGeometry:[SCNSphere sphereWithRadius:1]], *floor = [SCNNode nodeWithGeometry:[SCNBox boxWithWidth:8 height:0.2 length:8 chamferRadius:0]];
	SCNNode *box = [SCNNode nodeWithGeometry:[SCNBox boxWithWidth:1 height:1 length:1 chamferRadius:0.1]];
	CGFloat red[] = { 0.9, 0.1, 0.1, 1 }, blue[] = { 0.1, 0.3, 0.9, 1 }, grey[] = { 0.7, 0.7, 0.7, 1 };
	CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
	ball.geometry.firstMaterial.diffuse.contents = (__bridge_transfer id)CGColorCreate(cs, red);
	box.geometry.firstMaterial.diffuse.contents = (__bridge_transfer id)CGColorCreate(cs, blue);
	box.geometry.firstMaterial.lightingModelName = SCNLightingModelPhysicallyBased;
	floor.geometry.firstMaterial.diffuse.contents = (__bridge_transfer id)CGColorCreate(cs, grey);
	box.position = SCNVector3Make(1.9f, -0.4f, 0.6f);
	floor.position = SCNVector3Make(0, -1.1f, 0);
	SCNNode *cam = [SCNNode node], *sun = [SCNNode node], *amb = [SCNNode node];
	cam.camera = [SCNCamera camera];
	cam.position = SCNVector3Make(0, 1.5f, 6);
	cam.eulerAngles = SCNVector3Make(-0.25f, 0, 0);
	sun.light = [SCNLight light];
	sun.light.type = SCNLightTypeDirectional;
	sun.light.castsShadow = YES;
	sun.eulerAngles = SCNVector3Make(-0.9f, 0.6f, 0);
	amb.light = [SCNLight light];
	amb.light.type = SCNLightTypeAmbient;
	amb.light.intensity = 200;
	for (SCNNode *n in @[ ball, box, floor, cam, sun, amb ]) [scene.rootNode addChildNode:n];

	SCNRenderer *r = [SCNRenderer rendererWithDevice:dev options:nil];
	r.scene = scene;
	r.pointOfView = cam;
	id<MTLTexture> t = texture(MTLPixelFormatRGBA8Unorm, w, h, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, nil);
	NSString *err = nil;
	for (int frame = 0; frame < 3; frame++) {
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *d = pass(t, nil);
		[r renderAtTime:frame / 60.0 viewport:CGRectMake(0, 0, w, h) commandBuffer:cb passDescriptor:d];
		err = finish(cb) ?: err;
	}
	NSMutableData *px = [NSMutableData dataWithLength:w * h * 4];
	[t getBytes:px.mutableBytes bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
	const uint8_t *p = px.bytes;
	unsigned nr = 0, nb = 0, ng = 0, dark = 0;
	for (int i = 0; i < w * h; i++, p += 4) {
		nr += p[0] > 60 && p[0] > 2 * p[1] && p[0] > 2 * p[2];
		nb += p[2] > 60 && p[2] > 2 * p[0];
		ng += p[0] > 90 && abs(p[0] - p[1]) < 12 && abs(p[1] - p[2]) < 12;
		dark += p[0] > 10 && p[0] <= 60 && abs(p[0] - p[1]) < 12 && abs(p[1] - p[2]) < 12;
	}
	const char *out = getenv("HM3D_OUT");
	if (out) [px writeToFile:[NSString stringWithFormat:@"%s/scene-%dx%d.rgba", out, w, h] atomically:NO];
	result("scenekit", !err && nr > 5000 && nb > 1000 && ng > 10000, @"red %u, blue %u, lit floor %u, shadowed %u pixels, %@", nr, nb, ng, dark, err);
}

/* HM3D_DUMP */
typedef id (*MakePipeline)(id, SEL, MTLRenderPipelineDescriptor *, NSError **) NS_RETURNS_RETAINED;
static MakePipeline pipelineWas;
static id dumped(id self, SEL _cmd, MTLRenderPipelineDescriptor *d, NSError **e) NS_RETURNS_RETAINED;
static id dumped(id self, SEL _cmd, MTLRenderPipelineDescriptor *d, NSError **e)
{
	static int n;

	for (id<MTLFunction> f in [NSArray arrayWithObjects:d.vertexFunction, d.fragmentFunction, nil]) {
		NSData *air = ((NSData *(*)(id, SEL))objc_msgSend)(f, sel_registerName("bitcodeData"));
		[air writeToFile:[NSString stringWithFormat:@"%s/%@-%d.air", getenv("HM3D_DUMP"), f.name, n] atomically:NO];
	}
	n++;
	return pipelineWas(self, _cmd, d, e);
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		static const struct { const char *name; void (*run)(void); } tests[] = {
			{ "caps", t_caps }, { "lines", t_lines }, { "clamp", t_clamp }, { "msaa", t_msaa }, { "zresolve", t_zresolve }, { "slices", t_slices },
			{ "swizzle", t_swizzle }, { "lod", t_lod }, { "storage", t_storage }, { "early", t_early }, { "noraster", t_noraster }, { "clipdist", t_clipdist }, { "discard", t_discard },
			{ "indirect", t_indirect }, { "reflection", t_reflection }, { "scene", t_scene },
		};
		setenv("HAKIOS_METAL_ALL", "1", 1);   /* the plug-in shows itself to the processes it lists alone */
		NSString *path = @(getenv("HM3D_BUNDLE") ?: "/var/local/hmetal/lib/HakiosMetal.bundle");
		NSBundle *b = [NSBundle bundleWithPath:path];
		NSError *e = nil;
		Class c = [b loadAndReturnError:&e] ? NSClassFromString(@"HakiosMetalDevice") : Nil;
		io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOAcceleratorES"));

		if (c == Nil || s == IO_OBJECT_NULL) {
			printf("no device class in %s (%s) or no IOAcceleratorES (%u)\n", path.UTF8String, e.description.UTF8String, s);
			return 2;
		}
		dev = ((id (*)(id, SEL, mach_port_t))objc_msgSend)([c alloc], sel_registerName("initWithAcceleratorPort:"), s);
		/* what MTLAddDevice sends a device before a client sees it: the limits, families and feature answers */
		for (NSString *n in @[ @"initLimits", @"initGPUFamilySupport", @"initFeatureQueries" ]) {
			SEL sel = NSSelectorFromString(n);
			if ([(id)dev respondsToSelector:sel]) ((void (*)(id, SEL))objc_msgSend)((id)dev, sel);
		}
		queue = [dev newCommandQueue];
		if (getenv("HM3D_DUMP")) {
			pipelineWas = (MakePipeline)
			    method_setImplementation(class_getInstanceMethod(c, @selector(newRenderPipelineStateWithDescriptor:error:)), (IMP)dumped);
		}
		if (dev == nil || queue == nil) { printf("no device or queue\n"); return 2; }
		lib = [dev newLibraryWithSource:kSource options:nil error:&e];
		if (lib == nil) { printf("newLibraryWithSource: %s\n", e.localizedDescription.UTF8String); return 2; }
		for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
			if (argc > 1 && ![[@(argv[1]) componentsSeparatedByString:@","] containsObject:@(tests[i].name)]) continue;
			@autoreleasepool {
				@try { tests[i].run(); }
				@catch (NSException *x) { result(tests[i].name, NO, @"exception %@", x.reason); }
			}
		}
		printf("%d tests, %d failed\n", ran, failed);
	}
	return failed != 0;
}
