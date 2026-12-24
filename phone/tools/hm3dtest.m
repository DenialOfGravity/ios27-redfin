/*
 * hm3dtest (GPU-44): the Metal features a 3D engine leans on, each drawn or copied offscreen and read back, on one plug-in
 * bundle loaded into this process alone. Nothing of the system is changed.
 *   hm3dtest [NAME,...]           the tests (all without a name); one line each, "ok" or "FAIL" with the numbers
 *   HM3D_BUNDLE=PATH              the bundle (default /var/local/hmetal/lib/HakiosMetal.bundle); HM_* variables apply
 *   HM3D_OUT=DIR                  pictures there as raw pixels: SceneKit's (scene-WxH.rgba), the multisample cases' (ms-CASE.raw)
 *   HM3D_CASE=NAME                one of the multisample cases (bgra8, half, ...) alone
 *   HM3D_DUMP=DIR                 every pipeline's functions there as AIR bitcode (NAME-N.air), for air2nir on the build host
 * The shaders are Metal source below, compiled by the phone's own MTLCompilerService.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <SceneKit/SceneKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>
#import <IOSurface/IOSurfaceRef.h>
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
"fragment float4 overit(V v [[stage_in]], float4 under [[color(0)]]) { return float4(mix(under.rgb, v.c.rgb, v.c.a), 1); }\n"
/* cell N of 82 x 82 over the rect's corner and size, two triangles, a little relief in its colour */
"vertex V vmesh(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {\n"
"  const uint k[6] = { 0, 1, 2, 2, 1, 3 }; uint c = i / 6, v = k[i % 6]; float2 g = float2(c % 82 + (v & 1), c / 82 + (v >> 1)) / 82; V o;\n"
"  float h = sin(g.x * 20) * cos(g.y * 20); o.p = float4(u.rect.xy + g * u.rect.zw, u.z + h * 0.01, 1); o.c = float4(u.color.rgb + h * 0.1, 1); return o; }\n"
/* vertices of a grid 600 wide by their index alone: nothing but the position; the same with N rounds of arithmetic; and read from a buffer */
"vertex float4 vgrid(uint i [[vertex_id]], constant U &u [[buffer(0)]]) { return float4(u.rect.xy + float2(i % 600, i / 600) * u.rect.zw, u.z, 1); }\n"
"vertex float4 vwork(uint i [[vertex_id]], constant U &u [[buffer(0)]]) { float2 g = float2(i % 600, i / 600); float4 a = float4(g, u.z, 1);\n"
"  for (int k = 0; k < 40; k++) a = fma(a, u.color, a.yzwx); return float4(u.rect.xy + g * u.rect.zw + a.xy * 1e-30, u.z, 1); }\n"
"vertex float4 vread(uint i [[vertex_id]], constant U &u [[buffer(0)]], const device float2 *g [[buffer(1)]]) { return float4(u.rect.xy + g[i] * u.rect.zw, u.z, 1); }\n"
/* a matrix of its own an instance, as Maps' ground reads one; and a colour out of a 3D table a vertex */
"vertex float4 vinst(uint i [[vertex_id]], uint n [[instance_id]], constant U &u [[buffer(0)]], const device float4x4 *m [[buffer(1)]]) {\n"
"  return m[n] * float4(u.rect.xy + float2(i % 600, i / 600) * u.rect.zw, u.z, 1); }\n"
"vertex V vlut(uint i [[vertex_id]], constant U &u [[buffer(0)]], texture3d<half> t [[texture(0)]]) {\n"
"  constexpr sampler s(filter::linear); V o; float2 g = float2(i % 600, i / 600); o.p = float4(u.rect.xy + g * u.rect.zw, u.z, 1); o.c = float4(t.sample(s, float3(g / 600, 0.5), level(0))); return o; }\n"
"struct VV { float4 p [[position]]; float4 a, b, c, d; };\n"
"vertex VV vwide(uint i [[vertex_id]], constant U &u [[buffer(0)]]) { VV o; float2 g = float2(i % 600, i / 600); o.p = float4(u.rect.xy + g * u.rect.zw, u.z, 1); o.a = g.xyxy; o.b = g.yxyx; o.c = o.p; o.d = o.p.yxwz; return o; }\n"
"fragment float4 fwide(VV v [[stage_in]]) { return v.a + v.b + v.c + v.d; }\n"
"fragment float4 fone() { return float4(1); }\n"
"struct VL { float4 p [[position]]; float4 c; uint layer [[render_target_array_index]]; };\n"
/* instance N into layer N, or (vport) through viewport N; its red is (N + 1) / 8 */
"vertex VL vlayer(uint i [[vertex_id]], uint n [[instance_id]], constant U &u [[buffer(0)]]) {\n"
"  float2 k = float2(i & 1, (i >> 1) & 1); VL o; o.p = float4(mix(u.rect.xy, u.rect.zw, k), u.z + n * 0.05, 1); o.c = float4((n + 1) / 8.0, 0, 0, 1); o.layer = n; return o; }\n"
"struct VP { float4 p [[position]]; float4 c; ushort view [[viewport_array_index]]; };\n"
"vertex VP vview(uint i [[vertex_id]], uint n [[instance_id]], constant U &u [[buffer(0)]]) {\n"
"  float2 k = float2(i & 1, (i >> 1) & 1); VP o; o.p = float4(mix(u.rect.xy, u.rect.zw, k), u.z, 1); o.c = float4((n + 1) / 8.0, 0, 0, 1); o.view = n; return o; }\n"
"struct FL { float4 p [[position]]; float4 c; uint layer [[render_target_array_index]]; };\n"
"fragment float4 flayer(FL v [[stage_in]]) { return float4(v.c.r, (v.layer + 1) / 8.0, 0, 1); }\n"
"struct FP { float4 p [[position]]; float4 c; uint view [[viewport_array_index]]; };\n"
"fragment float4 fview(FP v [[stage_in]]) { return float4(v.c.r, (v.view + 1) / 8.0, 0, 1); }\n"
"fragment float4 stencilt(float4 p [[position]], texture2d<uint> t [[texture(0)]]) { return float4(t.read(uint2(p.xy)).r * 10 / 255.0); }\n"
"struct SI { float3 p [[attribute(0)]]; float4 c [[attribute(1)]]; };\n"
"kernel void deform(SI v [[stage_in]], uint i [[thread_position_in_grid]], device float4 *o [[buffer(0)]]) { o[2 * i] = float4(v.p, 1); o[2 * i + 1] = v.c; }\n"
"kernel void filllevel(texture2d<float, access::write> o [[texture(0)]], constant uint &l [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {\n"
"  if (p.x < o.get_width(l) && p.y < o.get_height(l)) o.write(float4(l + 1, p.x, p.y, 1), p, l); }\n"
"kernel void downlevel(texture2d<float, access::read_write> t [[texture(0)]], constant uint &l [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {\n"
"  t.write(t.read(p * 2, l - 1) + float4(100, 0, 0, 0), p, l); }\n"
"kernel void cubedepth(depthcube<float> d [[texture(0)]], device float *o [[buffer(0)]]) {\n"
"  constexpr sampler s(coord::normalized, filter::nearest);\n"
"  const float3 dir[6] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };\n"
"  for (uint i = 0; i < 6; i++) o[i] = d.sample(s, dir[i], level(0)); }\n"
"struct VC { float4 p [[position]]; float4 c; float clip [[clip_distance]] [6]; };\n"
"vertex VC vclip(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {\n"
"  float2 k = float2(i & 1, (i >> 1) & 1); VC o; o.p = float4(mix(u.rect.xy, u.rect.zw, k), u.z, 1); o.c = u.color;\n"
"  for (int n = 0; n < 6; n++) o.clip[n] = 1; o.clip[0] = o.p.x; o.clip[5] = 0.5 - o.p.y; return o; }\n"
"struct FC { float4 p [[position]]; float4 c; };\n"
"fragment float4 flatc(FC v [[stage_in]]) { return v.c; }\n"
"fragment float4 flat(V v [[stage_in]]) { return v.c; }\n"
/* a map's tile, as VectorKit names and places it (the driver knows it by this), and a costly background */
"namespace PolygonFill { struct In { float4 v [[attribute(0)]]; }; struct View { float4x4 m; float a; }; struct Fill { float4x4 m; float4 color; float s; float2 o, k; };\n"
"vertex V polygonFill_vertex(In i [[stage_in]], constant View &view [[buffer(1)]], constant Fill &f [[buffer(3)]]) {\n"
"  float2 q = i.v.xy * f.k + f.o; float4 t = f.m[0] * q.x + f.m[1] * q.y + f.m[3]; V o; o.p = view.m * float4(t.xy, i.v.z * 2 - 1, 1); o.c = f.color; return o; } }\n"
"fragment float4 costly(V v [[stage_in]]) { float4 a = v.p * 0.001; for (int k = 0; k < 40; k++) a = fma(a, v.c, a.yzwx * 0.5); return float4(fract(a.xyz), 1); }\n"
"fragment float4 tex(V v [[stage_in]], texture2d<float> t [[texture(0)]]) { return t.read(uint2(v.p.xy)); }\n"
"fragment float4 lod(V v [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, float2(0.5), level(8)); }\n"
"fragment float4 deptht(V v [[stage_in]], depth2d<float> t [[texture(0)]]) { return float4(t.read(uint2(v.p.xy)), 0, 0, 1); }\n"
"fragment float4 count(V v [[stage_in]], device atomic_uint *n [[buffer(1)]]) { atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return v.c; }\n"
"[[early_fragment_tests]] fragment float4 countEarly(V v [[stage_in]], device atomic_uint *n [[buffer(1)]]) { atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return v.c; }\n"
"fragment float4 store(V v [[stage_in]], device float4 *o [[buffer(1)]]) { o[uint(v.p.x) + 64 * uint(v.p.y)] = float4(v.p.xy, 1, 1) / 64; return v.c; }\n"
"fragment float4 load(V v [[stage_in]], const device float4 *o [[buffer(1)]]) { return o[uint(v.p.x) + 64 * uint(v.p.y)]; }\n"
"vertex void vstore(uint i [[vertex_id]], device uint *o [[buffer(1)]]) { o[i] = i * 3 + 7; }\n"
"kernel void args(device uint *a [[buffer(0)]]) { a[0] = 4; a[1] = 1; a[2] = 0; a[3] = 0; }\n"
"struct Who { uint3 g, group, local, size, groups, grid; uint index; };\n"
"kernel void who(device Who *o [[buffer(0)]], device atomic_uint *n [[buffer(1)]], uint3 g [[thread_position_in_grid]], uint3 group [[threadgroup_position_in_grid]],\n"
"  uint3 local [[thread_position_in_threadgroup]], uint3 size [[threads_per_threadgroup]], uint3 groups [[threadgroups_per_grid]], uint3 grid [[threads_per_grid]],\n"
"  uint index [[thread_index_in_threadgroup]]) {\n"
"  uint i = g.x + grid.x * (g.y + grid.y * g.z); atomic_fetch_add_explicit(&n[i], 1, memory_order_relaxed);\n"
"  o[i].g = g; o[i].group = group; o[i].local = local; o[i].size = size; o[i].groups = groups; o[i].grid = grid; o[i].index = index; }\n"
"kernel void share(device uint2 *o [[buffer(0)]], threadgroup uint *a [[threadgroup(0)]], uint3 g [[thread_position_in_grid]], uint3 size [[threads_per_threadgroup]],\n"
"  uint3 grid [[threads_per_grid]], uint index [[thread_index_in_threadgroup]]) {\n"
"  threadgroup uint b[64]; uint i = g.x + grid.x * (g.y + grid.y * g.z), n = size.x * size.y * size.z; uint2 s = 0;\n"
"  a[index] = i + 1; b[n - 1 - index] = 3 * i; threadgroup_barrier(mem_flags::mem_threadgroup);\n"
"  for (uint k = 0; k < n; k++) { s.x += a[k]; s.y += b[k]; } o[i] = s; }\n";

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
					 "supportsMSAAStencilResolve", "supportsUnalignedVertexFetch", "supportsDepthClipMode", "supportsLayeredRendering",
					 "supportsViewportAndScissorArray" };
	SEL views = sel_registerName("maxViewportCount");
	NSMutableString *s = [NSMutableString string];

	for (unsigned i = 0; i < sizeof(q) / sizeof(q[0]); i++) {
		SEL sel = sel_registerName(q[i]);
		[s appendFormat:@"%s=%d ", q[i] + 8, [dev respondsToSelector:sel] ? ((BOOL (*)(id, SEL))objc_msgSend)(dev, sel) : -1];
	}
	[s appendFormat:@"viewports=%lu", [dev respondsToSelector:views] ? (unsigned long)((NSUInteger (*)(id, SEL))objc_msgSend)(dev, views) : 0ul];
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

/* (GPU-46) 4-sample passes over many tiles: triangles with depth, resolved. Each case's picture is hashed, and written to
 * HM3D_OUT/ms-CASE.raw when that is set: HM_GMEM_MSAA=0 (samples in memory, the 2D engine's resolve) is the one to match */
static id<MTLTexture> sized(MTLPixelFormat f, NSUInteger w, NSUInteger h, NSUInteger n, BOOL memoryless)
{
	return texture(f, w, h, MTLTextureUsageRenderTarget | (n == 1 ? MTLTextureUsageShaderRead : 0), ^(MTLTextureDescriptor *d) {
		if (n > 1) {
			d.textureType = MTLTextureType2DMultisample;
			d.sampleCount = n;
			d.storageMode = memoryless ? MTLStorageModeMemoryless : MTLStorageModePrivate;
		} else if (memoryless) {
			d.storageMode = MTLStorageModeMemoryless;
		}
	});
}
static void triangles(id<MTLRenderCommandEncoder> e, id<MTLRenderPipelineState> p, unsigned seed, unsigned count, float size)
{
	srand(seed);
	[e setRenderPipelineState:p];
	[e setDepthStencilState:depthState(MTLCompareFunctionLess, YES)];
	for (unsigned i = 0; i < count; i++) {
		float r[8];
		for (unsigned k = 0; k < 8; k++) r[k] = (float)(rand() % 10000) / 10000;
		struct U u = { { r[0] * 2 - 1, r[1] * 2 - 1, r[0] * 2 - 1 + (r[2] - 0.5f) * size, r[1] * 2 - 1 + (r[3] - 0.5f) * size }, { r[4], r[5], r[6], 1 }, r[7], { 0 } };
		[e setVertexBytes:&u length:sizeof(u) atIndex:0];
		[e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:3];
	}
}
static void t_mstiles(void)
{
	static const struct { const char *name; MTLPixelFormat f; unsigned w, h, mode; } cases[] = {
		{ "rgba8", MTLPixelFormatRGBA8Unorm, 700, 444, 0 }, { "bgra8", MTLPixelFormatBGRA8Unorm, 1080, 1200, 0 }, { "odd-height", MTLPixelFormatBGRA8Unorm, 301, 203, 0 },
		{ "srgb", MTLPixelFormatBGRA8Unorm_sRGB, 700, 444, 0 }, { "half", MTLPixelFormatRGBA16Float, 700, 444, 0 },
		{ "two-passes", MTLPixelFormatBGRA8Unorm, 700, 444, 1 }, { "resolve-only", MTLPixelFormatBGRA8Unorm, 700, 444, 2 },
	};
	const char *dir = getenv("HM3D_OUT");

	for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
		if (getenv("HM3D_CASE") && strcmp(getenv("HM3D_CASE"), cases[c].name) != 0) continue;
		const unsigned w = cases[c].w, h = cases[c].h, mode = cases[c].mode;
		const MTLPixelFormat f = cases[c].f;
		const NSUInteger bpp = f == MTLPixelFormatRGBA16Float ? 8 : 4;
		id<MTLTexture> ms = sized(f, w, h, 4, mode == 0), z = sized(MTLPixelFormatDepth32Float_Stencil8, w, h, 4, mode == 0), out = sized(f, w, h, 1, NO);
		id<MTLRenderPipelineState> p = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *d) {
			d.rasterSampleCount = 4;
			d.colorAttachments[0].pixelFormat = f;
			d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
		});
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *d = pass(ms, z);
		d.stencilAttachment.texture = z;
		d.colorAttachments[0].clearColor = MTLClearColorMake(0.25, 0.5, 0.75, 1);
		if (mode != 0) {   /* the samples and depths kept by one pass and loaded by the next */
			id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
			triangles(e, p, 1, 150, 1);
			[e endEncoding];
			d.colorAttachments[0].loadAction = d.depthAttachment.loadAction = MTLLoadActionLoad;
		}
		d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
		d.colorAttachments[0].resolveTexture = out;
		d.depthAttachment.storeAction = d.stencilAttachment.storeAction = MTLStoreActionDontCare;
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
		triangles(e, p, 2, mode == 2 ? 1 : 150, mode == 2 ? 0.1f : 1);
		[e endEncoding];
		NSString *err = finish(cb);
		NSMutableData *px = [NSMutableData dataWithLength:w * h * bpp];
		[out getBytes:px.mutableBytes bytesPerRow:w * bpp fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
		uint64_t k = 0xcbf29ce484222325ull;
		const uint8_t *b = px.bytes;
		unsigned colours = 0;
		for (NSUInteger i = 0; i < px.length; i++) k = (k ^ b[i]) * 0x100000001b3ull;
		for (NSUInteger i = bpp; i < px.length; i += bpp) colours += memcmp(b + i, b + i - bpp, bpp) != 0;
		if (dir) [px writeToFile:[NSString stringWithFormat:@"%s/ms-%s.raw", dir, cases[c].name] atomically:NO];
		result([NSString stringWithFormat:@"ms-%s", cases[c].name].UTF8String, !err && colours > w, @"%ux%u, %016llx, %u edges, %@", w, h, k, colours, err);
	}
}
/* (GPU-46) what a screen of 4 samples with depth and stencil costs the GPU, 300 small shapes and 20 large ones */
static void t_mscost(void)
{
	const unsigned w = 1080, h = 2340;
	id<MTLTexture> ms = sized(MTLPixelFormatBGRA8Unorm, w, h, 4, YES), z = sized(MTLPixelFormatDepth32Float_Stencil8, w, h, 4, YES), out = sized(MTLPixelFormatBGRA8Unorm, w, h, 1, NO);
	id<MTLRenderPipelineState> p = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *d) {
		d.rasterSampleCount = 4;
		d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
		d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
	});
	double best = 1e9, sum = 0;
	NSString *err = nil;

	for (unsigned n = 0; n < 60 && err == nil; n++) {
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *d = pass(ms, z);
		d.stencilAttachment.texture = z;
		d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
		d.colorAttachments[0].resolveTexture = out;
		d.depthAttachment.storeAction = d.stencilAttachment.storeAction = MTLStoreActionDontCare;
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
		triangles(e, p, 3, 300, 0.2f);
		triangles(e, p, 4, 20, 2);
		[e endEncoding];
		err = finish(cb) ?: err;
		const double t = (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
		if (n >= 30) best = MIN(best, t), sum += t;
	}
	result("ms-cost", !err, @"%.2f ms GPU a frame at best, %.2f on average (30 frames), %@", best, sum / 30, err);
}

/* (GPU-46) a map's screen: one sample with depth and stencil, 8 full fills and N small shapes of their own constants, two
   pipelines in turn: what N adds in tiles is their state replayed a tile. The picture's hash is the same however it is drawn */
static void t_drawcost(void)
{
	const unsigned w = 1125, h = 2436, counts[] = { 0, 100, 400, 800, 800, 800, 160, 0 };
	/* HM3D_PRIVATE=1: a private colour target, which HM_UBWC_RT compresses; the hash is then of a copy */
	const BOOL private = getenv("HM3D_PRIVATE") != NULL;
	id<MTLTexture> shown = sized(MTLPixelFormatBGRA8Unorm, w, h, 1, NO), t = shown;
	if (private) {
		MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
		td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		td.storageMode = MTLStorageModePrivate;
		t = [dev newTextureWithDescriptor:td];
	}
	id<MTLTexture> z = sized(MTLPixelFormatDepth32Float_Stencil8, w, h, 1, YES);
	void (^with)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *d) {
		d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
		d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
	};
	id<MTLRenderPipelineState> p = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, with);
	id<MTLRenderPipelineState> q = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *d) {
		with(d);
		d.colorAttachments[0].blendingEnabled = YES;
		d.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
		d.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
	});
	id<MTLRenderPipelineState> depthOnly = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *d) {
		with(d);
		d.colorAttachments[0].writeMask = MTLColorWriteMaskNone;
	});
	id<MTLRenderPipelineState> alphaOnly = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *d) {
		with(d);
		d.colorAttachments[0].writeMask = MTLColorWriteMaskAlpha;
	});
	id<MTLRenderPipelineState> fetch = pipeline(@"vquad", @"overit", MTLPixelFormatDepth32Float_Stencil8, with);
	id<MTLRenderPipelineState> mesh = pipeline(@"vmesh", @"flat", MTLPixelFormatDepth32Float_Stencil8, with);
	const char *only = getenv("HM3D_CASE");   /* one case alone, for a frame capture */
	for (unsigned c = only != NULL ? atoi(only) : 0; c < (only != NULL ? atoi(only) + 1u : 8u); c++) {
		double best = 1e9, sum = 0;
		NSString *err = nil;
		for (unsigned n = 0; n < 40 && err == nil; n++) {
			id<MTLCommandBuffer> cb = [queue commandBuffer];
			MTLRenderPassDescriptor *d = pass(t, z);
			d.stencilAttachment.texture = z;
			d.depthAttachment.storeAction = d.stencilAttachment.storeAction = MTLStoreActionDontCare;
			id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
			[e setDepthStencilState:depthState(MTLCompareFunctionAlways, YES)];
			for (unsigned i = 0; i < 8; i++) draw(e, p, (struct U){ { -1, -1, 1, 1 }, { i / 8.0f, 0.5f, 1 - i / 8.0f, 1 }, 0.5f, { 0 } });
			[e setDepthStencilState:depthState(MTLCompareFunctionLess, YES)];
			for (unsigned i = 0; i < counts[c]; i++) {
				const uint32_t r = (i + 1) * 2654435761u;
				const float x = (r >> 20) / 2048.0f - 1, y = ((r >> 8) & 0xfff) / 2048.0f - 1;
				/* (the fifth case: 40 small shapes that read the pixel under them, each after one that does not, as Maps' dashed roads) */
				draw(e, c == 5 && i % 20 == 7 ? fetch : (i / 8) & 1 ? q : p, (struct U){ { x, y, x + 0.12f, y + 0.05f }, { (r & 255) / 255.0f, (i & 63) / 63.0f, 0.3f, 0.6f }, 0.4f - (i & 255) / 1024.0f, { 0 } });
			}
			/* the seventh: the depth alone written over the whole screen 8 times, as Maps clears it between its layers, and shapes tested against it */
			for (unsigned i = 0; c == 6 && i < 8; i++) {
				[e setDepthStencilState:depthState(MTLCompareFunctionAlways, YES)];
				draw(e, depthOnly, (struct U){ { -1, -1, 1, 1 }, { 1, 0, 1, 1 }, 0.9f - i / 16.0f, { 0 } });
				[e setDepthStencilState:depthState(MTLCompareFunctionLess, YES)];
				for (unsigned k = 0; k < 20; k++) draw(e, q, (struct U){ { k / 10.0f - 1, i / 4.0f - 1, k / 10.0f - 0.8f, i / 4.0f - 0.7f }, { k / 20.0f, i / 8.0f, 1, 0.5f }, 0.3f + (k * 7 + i) % 20 / 32.0f, { 0 } });
			}
			/* the eighth: the alpha alone written over the whole screen 8 times, as Maps does once a frame */
			for (unsigned i = 0; c == 7 && i < 8; i++) draw(e, alphaOnly, (struct U){ { -1, -1, 1, 1 }, { 1, 0, 1, i / 8.0f }, 0.3f - i / 32.0f, { 0 } });
			/* the fifth: 14 meshes of 40000 vertices, as Maps' ground, and a few shapes over them */
			for (unsigned i = 0; c == 4 && i < 14; i++) {
				struct U u = { { (i % 4) * 0.5f - 1, (i / 4) * 0.5f - 1, 0.5f, 0.5f }, { 0.2f, i / 14.0f, 0.4f, 0.5f }, 0.1f, { 0 } };
				[e setRenderPipelineState:mesh];
				[e setVertexBytes:&u length:sizeof u atIndex:0];
				[e setFragmentBytes:&u length:sizeof u atIndex:0];
				[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:40344];   /* 82 x 82 cells */
			}
			for (unsigned i = 0; c == 4 && i < 10; i++) draw(e, q, (struct U){ { i / 5.0f - 1, -0.5f, i / 5.0f - 0.9f, 0.5f }, { 1, 1, i / 10.0f, 0.5f }, 0.05f, { 0 } });
			[e endEncoding];
			err = finish(cb) ?: err;
			const double ms = (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
			if (n >= 20) best = MIN(best, ms), sum += ms;
		}
		if (private) {   /* the copy is timed too: what a picture drawn apart and copied to a surface would add */
			double copy = 1e9;
			for (unsigned n = 0; n < 8; n++) {
				id<MTLCommandBuffer> cb = [queue commandBuffer];
				id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
				[b copyFromTexture:t toTexture:shown];
				[b endEncoding];
				err = finish(cb) ?: err;
				copy = MIN(copy, (cb.GPUEndTime - cb.GPUStartTime) * 1e3);
			}
			if (c == 0) fprintf(stderr, "copy to a shared texture: %.2f ms\n", copy);
		}
		uint64_t k = 14695981039346656037ull;
		NSMutableData *px = [NSMutableData dataWithLength:w * h * 4];
		[shown getBytes:px.mutableBytes bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
		const uint32_t *v = px.bytes;
		for (unsigned i = 0; i < w * h; i++) k = (k ^ v[i]) * 1099511628211ull;
		result([NSString stringWithFormat:@"draw-cost-%u%s", counts[c], c == 4 ? "-mesh" : c == 5 ? "-fetch" : c == 6 ? "-zclear" : c == 7 ? "-alpha" : ""].UTF8String, !err, @"%.2f ms GPU a frame at best, %.2f on average, picture %016llx, %@", best, sum / 20, k, err);
	}
}

/* (GPU-46) a map: a costly background under four tiles that cover the screen in most frames and leave part of it in others, their
 * seams anywhere in a pixel, with depth and stencil. The hash over every frame is the same with HM_CULL=0 (nothing dropped) */
static void t_maptiles(void)
{
	const unsigned w = 1125, h = 2436;
	id<MTLTexture> t = sized(MTLPixelFormatBGRA8Unorm, w, h, 1, NO), z = sized(MTLPixelFormatDepth32Float_Stencil8, w, h, 1, YES);
	void (^with)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *d) {
		d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
		d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
	};
	id<MTLRenderPipelineState> clear = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float_Stencil8, with), grid = pipeline(@"vquad", @"costly", MTLPixelFormatDepth32Float_Stencil8, with);
	id<MTLRenderPipelineState> tile = pipeline(@"PolygonFill::polygonFill_vertex", @"flat", MTLPixelFormatDepth32Float_Stencil8, ^(MTLRenderPipelineDescriptor *d) {
		with(d);
		MTLVertexDescriptor *v = [MTLVertexDescriptor vertexDescriptor];
		v.attributes[0].format = MTLVertexFormatFloat4;
		v.layouts[0].stride = 16;
		d.vertexDescriptor = v;
	});
	MTLDepthStencilDescriptor *sd = [MTLDepthStencilDescriptor new];
	sd.depthCompareFunction = MTLCompareFunctionAlways;
	sd.depthWriteEnabled = YES;
	MTLStencilDescriptor *f = [MTLStencilDescriptor new];
	f.depthStencilPassOperation = f.stencilFailureOperation = f.depthFailureOperation = MTLStencilOperationReplace;
	sd.frontFaceStencil = sd.backFaceStencil = f;
	id<MTLDepthStencilState> mark = [dev newDepthStencilStateWithDescriptor:sd];
	sd.depthCompareFunction = MTLCompareFunctionLessEqual;
	sd.depthWriteEnabled = NO;
	f.depthStencilPassOperation = f.stencilFailureOperation = f.depthFailureOperation = MTLStencilOperationKeep;
	f.stencilCompareFunction = MTLCompareFunctionEqual;
	sd.frontFaceStencil = sd.backFaceStencil = f;
	id<MTLDepthStencilState> marked = [dev newDepthStencilStateWithDescriptor:sd];
	const float corner[6][4] = { { 0, 0, .5f, 1 }, { 1, 0, .5f, 1 }, { 1, 1, .5f, 1 }, { 0, 0, .5f, 1 }, { 1, 1, .5f, 1 }, { 0, 1, .5f, 1 } };
	NSMutableData *px = [NSMutableData dataWithLength:w * h * 4];
	uint64_t k = 14695981039346656037ull;
	double sum = 0;
	NSString *err = clear && grid && tile ? nil : @"no pipeline";

	srand(7);
	for (unsigned n = 0; n < 60 && err == nil; n++) {
		/* the tiles' size and where they meet, in pixels: every fifth frame they fall short, and in some the seam is on a pixel's centre */
		const double size = 1300 + rand() % 600 + (rand() % 1000) / 1000.0, sx = n % 5 == 4 ? 1200 + size - 1300 : 300 + rand() % 500 + (n % 3 ? (rand() % 1000) / 1000.0 : 0.5);
		const double sy = 1100 + rand() % 200 + (n % 4 ? (rand() % 1000) / 1000.0 : 0.5 + (rand() % 9 - 4) / 256.0);
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *d = pass(t, z);
		d.stencilAttachment.texture = z;
		d.depthAttachment.storeAction = d.stencilAttachment.storeAction = MTLStoreActionDontCare;
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
		[e setStencilReferenceValue:0x80];
		[e setDepthStencilState:mark];
		draw(e, clear, (struct U){ { -1, -1, 1, 1 }, { .1f, .2f, .3f, 1 }, 1, { 0 } });
		[e setDepthStencilState:marked];
		draw(e, grid, (struct U){ { -1, -1, 1, 1 }, { .9f, .7f, .8f, .6f }, .5f, { 0 } });
		[e setDepthStencilState:depthState(MTLCompareFunctionAlways, NO)];
		[e setRenderPipelineState:tile];
		/* (every seventh frame's tiles face away: not drawn at all) */
		[e setCullMode:n % 2 ? MTLCullModeBack : n % 3 ? MTLCullModeFront : MTLCullModeNone];
		[e setFrontFacingWinding:(n % 2) != (n % 7 == 6) ? MTLWindingClockwise : MTLWindingCounterClockwise];
		for (unsigned i = 0; i < 4; i++) {
			const float W = 0.00385f, a = W * 2 * size / w, b = -W * 2 * size / h;
			struct { float m[16], a, pad[3]; } view = { { a, 0, 0, 0, 0, b, 0, 0, 0, 0, -.001f, -.000977f, 0, 0, .002f, W } };
			struct { float m[16], color[4], s, pad, o[2], k[2], end[2]; } fill = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, { i / 4.0f, .5f, 1 - i / 4.0f, 1 }, 1, 0, { 0, 0 }, { 1, 1 }, { 0, 0 } };
			view.m[12] = W * (2 * (sx - (i & 1 ? 0 : size)) / w - 1);
			view.m[13] = W * (1 - 2 * (sy - (i & 2 ? 0 : size)) / h);
			[e setVertexBytes:corner length:sizeof corner atIndex:0];
			[e setVertexBytes:&view length:sizeof view atIndex:1];
			[e setVertexBytes:&fill length:sizeof fill atIndex:3];
			[e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
		}
		[e setCullMode:MTLCullModeNone];
		for (unsigned i = 0; i < 12; i++) draw(e, clear, (struct U){ { i / 6.0f - 1, -.2f, i / 6.0f - .9f, .3f }, { 1, i / 12.0f, 0, 1 }, .4f, { 0 } });
		[e endEncoding];
		err = finish(cb);
		sum += (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
		[t getBytes:px.mutableBytes bytesPerRow:w * 4 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
		const uint32_t *v = px.bytes;
		uint64_t one = 14695981039346656037ull;
		for (unsigned i = 0; i < w * h; i++) one = (one ^ v[i]) * 1099511628211ull;
		k = (k ^ one) * 1099511628211ull;
		if (getenv("HM3D_EACH")) printf("frame %u size %.3f seam %.3f %.3f: %016llx\n", n, size, sx, sy, one);
	}
	result("map-tiles", !err, @"%.2f ms GPU a frame on average, pictures %016llx, %@", sum / 60, k, err);
}

/* (GPU-46) an app's screen: a surface drawn into by passes of many draws, which the plug-in draws compressed and copies
 * (HM_UBWC_STANDIN), and by what comes between: a pass that loads the picture, one of few draws, a store action set at the end or
 * not at all, the pixel under a shape read, the surface sampled. The hashes are the same with HM_UBWC_STANDIN=0, with 32,always and,
 * for HM3D_FRAMES=200, where the queue tries both ways */
static void t_surface(void)
{
	const unsigned w = 1125, h = 2436;
	const MTLPixelFormat formats[] = { MTLPixelFormatBGRA8Unorm, MTLPixelFormatBGRA8Unorm_sRGB, MTLPixelFormatBGRA8Unorm };
	for (unsigned c = 0; c < 3; c++) {
		const MTLPixelFormat format = formats[c];
		const unsigned W = c == 2 ? 700 : w, H = c == 2 ? 901 : h, row = (W * 4 + 63) & ~63u;
		IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H), (id)kIOSurfaceBytesPerElement: @4,
			(id)kIOSurfaceBytesPerRow: @(row), (id)kIOSurfacePixelFormat: @(0x42475241) });
		MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:W height:H mipmapped:NO];
		td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		id<MTLTexture> t = surface ? [dev newTextureWithDescriptor:td iosurface:surface plane:0] : nil, z = sized(MTLPixelFormatDepth32Float, W, H, 1, YES);
		id<MTLTexture> seen = sized(MTLPixelFormatBGRA8Unorm, W, H, 1, NO);
		void (^with)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *d) {
			d.colorAttachments[0].pixelFormat = format;
			d.colorAttachments[0].blendingEnabled = YES;
			d.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
			d.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
		};
		id<MTLRenderPipelineState> p = pipeline(@"vquad", @"flat", MTLPixelFormatDepth32Float, with);
		id<MTLRenderPipelineState> under = pipeline(@"vquad", @"overit", MTLPixelFormatDepth32Float, ^(MTLRenderPipelineDescriptor *d) { d.colorAttachments[0].pixelFormat = format; });
		id<MTLRenderPipelineState> look = pipeline(@"vquad", @"tex", MTLPixelFormatInvalid, ^(MTLRenderPipelineDescriptor *d) { d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm; });
		NSMutableData *px = [NSMutableData dataWithLength:W * H * 4];
		uint64_t k = 14695981039346656037ull;
		double ms = 0;
		NSString *err = t && z && p && under && look ? nil : @"not made";
		void (^shapes)(id<MTLRenderCommandEncoder>, unsigned, unsigned) = ^(id<MTLRenderCommandEncoder> e, unsigned n, unsigned seed) {
			[e setDepthStencilState:depthState(MTLCompareFunctionLessEqual, YES)];
			for (unsigned i = 0; i < n; i++) {
				const uint32_t q = (i + 1 + seed * 1000) * 2654435761u;
				const float x = (q >> 20) / 2048.0f - 1, y = ((q >> 8) & 0xfff) / 2048.0f - 1;
				draw(e, i % 29 == 9 ? under : p, (struct U){ { x, y, x + .3f, y + .15f }, { (q & 255) / 255.0f, (i & 63) / 63.0f, .3f, .6f }, .9f - i / 1024.0f, { 0 } });
			}
		};
		const unsigned frames = getenv("HM3D_FRAMES") ? atoi(getenv("HM3D_FRAMES")) : 12;
		for (unsigned n = 0; n < frames && err == nil; n++) {
			id<MTLCommandBuffer> cb = [queue commandBuffer];
			MTLRenderPassDescriptor *d = pass(t, z);
			d.colorAttachments[0].clearColor = MTLClearColorMake(n / 12.0, .5, .25, 1);
			if (n % 4 == 3) d.colorAttachments[0].storeAction = MTLStoreActionUnknown;
			if (n % 4 == 2) d.colorAttachments[0].loadAction = MTLLoadActionDontCare;
			id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
			if (n % 4 == 2) {
				[e setDepthStencilState:depthState(MTLCompareFunctionAlways, YES)];
				draw(e, p, (struct U){ { -1, -1, 1, 1 }, { .2f, .1f, n / 12.0f, 1 }, .95f, { 0 } });
			}
			shapes(e, n == 7 ? 5 : 150, n);
			if (n % 4 == 3) [e setColorStoreAction:MTLStoreActionStore atIndex:0];
			[e endEncoding];
			if (n % 3 == 1) {   /* the same picture gone on with */
				d = pass(t, z);
				d.colorAttachments[0].loadAction = MTLLoadActionLoad;
				e = [cb renderCommandEncoderWithDescriptor:d];
				shapes(e, 80, n + 50);
				[e endEncoding];
			}
			if (n % 5 == 4) {   /* and drawn over anew by another pass of many */
				e = [cb renderCommandEncoderWithDescriptor:pass(t, z)];
				shapes(e, 90, n + 90);
				[e endEncoding];
			}
			e = [cb renderCommandEncoderWithDescriptor:pass(seen, nil)];
			[e setFragmentTexture:t atIndex:0];
			draw(e, look, kFull);
			[e endEncoding];
			err = finish(cb);
			ms += (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
			if (n >= 12 && n % 7) continue;   /* hashing is the processor's time and heat; every seventh still meets every kind of frame */
			for (unsigned part = 0; part < 2; part++) {   /* what a later pass sampled, and what the processor reads in the surface */
				uint64_t one = 14695981039346656037ull;
				if (part == 0) [seen getBytes:px.mutableBytes bytesPerRow:W * 4 fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0];
				else {
					IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL);
					for (unsigned y = 0; y < H; y++) memcpy((char *)px.mutableBytes + y * W * 4, (char *)IOSurfaceGetBaseAddress(surface) + y * row, W * 4);
					IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
				}
				const uint32_t *v = px.bytes;
				for (unsigned i = 0; i < W * H; i++) one = (one ^ v[i]) * 1099511628211ull;
				k = (k ^ one) * 1099511628211ull;
				if (getenv("HM3D_EACH")) printf("surface %u frame %u %s: %016llx\n", c, n, part ? "surface" : "sampled", one);
			}
		}
		result(c == 0 ? "surface-bgra8" : c == 1 ? "surface-srgb" : "surface-small", !err, @"%.2f ms GPU a frame on average, pictures %016llx, %@", ms / frames, k, err);
		if (surface) CFRelease(surface);
	}
}

/* what a vertex and a triangle cost: a grid of 600 x 300 vertices, 358202 triangles, indexed as a mesh, without colour: kept out of the
 * rasterizer, of no area, under a pixel, and with work, a buffer read or varyings a vertex */
static void t_vtxcost(void)
{
	id<MTLTexture> t = sized(MTLPixelFormatBGRA8Unorm, 1125, 2436, 1, NO);
	const unsigned W = 600, H = 300, n = (W - 1) * (H - 1) * 6;
	id<MTLBuffer> ix = [dev newBufferWithLength:n * 4 options:0], at = [dev newBufferWithLength:W * H * 8 options:0];
	uint32_t *p = ix.contents;
	float *g = at.contents;

	for (unsigned y = 0; y < H - 1; y++) for (unsigned x = 0; x < W - 1; x++) {
		const uint32_t a = y * W + x;
		const uint32_t q[6] = { a, a + 1, a + W, a + W, a + 1, a + W + 1 };
		memcpy(p, q, sizeof q), p += 6;
	}
	for (unsigned i = 0; i < W * H; i++) g[2 * i] = i % W, g[2 * i + 1] = i / W;
	const float one[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	id<MTLBuffer> matrix = [dev newBufferWithBytes:one length:sizeof one options:0];
	id<MTLTexture> table = texture(MTLPixelFormatRGBA8Unorm, 32, 32, MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureType3D;
		d.depth = 32;
	});
	const struct { const char *name; NSString *vs, *fs; BOOL off; float size; } cases[] = {
		{ "vtx-off", @"vgrid", nil, YES, 1 }, { "vtx-off-work", @"vwork", nil, YES, 1 }, { "vtx-flat", @"vgrid", @"fone", NO, 0 }, { "vtx-small", @"vgrid", @"fone", NO, 1 },
		{ "vtx-small-work", @"vwork", @"fone", NO, 1 }, { "vtx-small-read", @"vread", @"fone", NO, 1 }, { "vtx-small-wide", @"vwide", @"fwide", NO, 1 },
		{ "vtx-large", @"vgrid", @"fone", NO, 3 }, { "vtx-small-matrix", @"vinst", @"fone", NO, 1 }, { "vtx-small-table", @"vlut", @"flat", NO, 1 },
	};
	for (unsigned c = 0; c < sizeof cases / sizeof *cases; c++) {
		const BOOL off = cases[c].off;
		id<MTLRenderPipelineState> s = pipeline(cases[c].vs, cases[c].fs, MTLPixelFormatInvalid, ^(MTLRenderPipelineDescriptor *d) {
			d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
			d.rasterizationEnabled = !off;
		});
		double best = 1e9;
		NSString *err = nil;
		for (unsigned k = 0; k < 12 && s != nil && err == nil; k++) {
			id<MTLCommandBuffer> cb = [queue commandBuffer];
			id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
			/* a cell SIZE pixels wide and high */
			struct U u = { { -0.9f, -0.9f, cases[c].size * 2 / 1125, cases[c].size * 2 / 2436 }, { 0.5f, 0.25f, 0.5f, 0.25f }, 0.5f, { 0 } };
			[e setRenderPipelineState:s];
			[e setVertexBytes:&u length:sizeof u atIndex:0];
			[e setVertexBuffer:[cases[c].vs isEqual:@"vinst"] ? matrix : at offset:0 atIndex:1];
			[e setVertexTexture:table atIndex:0];
			for (unsigned i = 0; i < 4; i++) [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:n indexType:MTLIndexTypeUInt32 indexBuffer:ix indexBufferOffset:0];
			[e endEncoding];
			err = finish(cb);
			best = MIN(best, (cb.GPUEndTime - cb.GPUStartTime) * 1e3);
		}
		result(cases[c].name, s != nil && !err, @"%.2f ms for 4 meshes: %.1f ns a vertex, %.1f ns a triangle, %@", best, best * 1e6 / (4.0 * W * H), best * 1e6 / (4.0 * n / 3), err);
	}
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

/* one draw into the six faces of a cube and of a depth cube (renderTargetArrayLength): each face its own colour, the layer the
 * fragment stage reads and depth; the draw covers the left half, the right keeps the Clear, which is of every face; the depth
 * cube is then sampled. Then the same pipelines in a pass of one face alone: the layers go nowhere, all six land on it. */
static void t_layers(void)
{
	id<MTLTexture> c = texture(MTLPixelFormatRGBA8Unorm, 64, 64, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureTypeCube;
	});
	id<MTLTexture> z = texture(MTLPixelFormatDepth32Float, 64, 64, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, ^(MTLTextureDescriptor *d) {
		d.textureType = MTLTextureTypeCube;
		d.storageMode = MTLStorageModePrivate;
	});
	id<MTLBuffer> out = [dev newBufferWithLength:64 options:0];
	id<MTLRenderPipelineState> p = pipeline(@"vlayer", @"flayer", MTLPixelFormatDepth32Float, ^(MTLRenderPipelineDescriptor *d) {
		d.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
	});
	NSError *ne = nil;
	id<MTLComputePipelineState> k = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"cubedepth"] error:&ne];
	struct U u = { { -1, -1, 0, 1 }, { 0 }, 0.5f, { 0 } };
	unsigned good = 0, depths = 0;

	for (int layered = 1; layered >= 0; layered--) {
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *r = pass(c, z);
		r.renderTargetArrayLength = layered ? 6 : 0;
		r.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 1, 1);
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
		[e setRenderPipelineState:p];
		[e setDepthStencilState:depthState(layered ? MTLCompareFunctionLess : MTLCompareFunctionAlways, YES)];
		[e setVertexBytes:&u length:sizeof(u) atIndex:0];
		[e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:6];
		[e endEncoding];
		if (layered && k) {
			id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
			[ce setComputePipelineState:k];
			[ce setTexture:z atIndex:0];
			[ce setBuffer:out offset:0 atIndex:0];
			[ce dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
			[ce endEncoding];
		}
		NSString *err = finish(cb);
		if (!layered) {
			/* the pass of face 0: six draws of it, the last (red 6 / 8, layer 0 read) on top; face 1 as it was */
			uint32_t a = pixel(c, 10, 10, 0), b = pixel(c, 10, 10, 1);
			result("layers-one", p && !err && abs((int)(a & 0xff) - 191) < 3 && abs((int)(b & 0xff) - 64) < 3, @"face 0 %08x (red bf), face 1 %08x (red 40), %@", a, b, err);
			break;
		}
		for (unsigned i = 0; i < 6; i++) {
			uint32_t l = pixel(c, 10, 40, i), q = pixel(c, 50, 40, i);
			int want = (int)((i + 1) * 255 / 8);
			BOOL ok = abs((int)(l & 0xff) - want) < 3 && abs((int)(l >> 8 & 0xff) - want) < 3 && q == 0xffff0000;
			good += ok;
			if (!ok) printf("     face %u: left %08x (red and green %02x), right %08x (ffff0000)\n", i, l, want, q);
			/* the face's middle, texel 32: the right half, which the Clear made 1 -- so the draw below covers it all */
		}
		result("layers", p && !err && good == 6, @"%u of 6 faces right, %@", good, err);
	}
	/* depth: every face covered whole, face N at 0.5 + 0.05 N; no fragment function and no colour, as a
	 * point light's shadow pass has it (nothing but the vertex stage names the layer) */
	id<MTLRenderPipelineState> zp = pipeline(@"vlayer", nil, MTLPixelFormatDepth32Float, ^(MTLRenderPipelineDescriptor *d) {
		d.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
		d.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid;
	});
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	MTLRenderPassDescriptor *r = pass(nil, z);
	r.renderTargetArrayLength = 6;
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
	u = kFull;
	[e setRenderPipelineState:zp];
	[e setDepthStencilState:depthState(MTLCompareFunctionLess, YES)];
	[e setVertexBytes:&u length:sizeof(u) atIndex:0];
	[e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:6];
	[e endEncoding];
	id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder];
	if (k) {
		[ce setComputePipelineState:k];
		[ce setTexture:z atIndex:0];
		[ce setBuffer:out offset:0 atIndex:0];
		[ce dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
	}
	[ce endEncoding];
	NSString *err = finish(cb);
	float *f = out.contents;
	for (unsigned i = 0; i < 6; i++) depths += fabsf(f[i] - (0.5f + 0.05f * i)) < 0.001f;
	result("depth-cube", k && zp && !err && depths == 6, @"%.3f %.3f %.3f %.3f %.3f %.3f (0.500 to 0.750), %@ %@", f[0], f[1], f[2], f[3], f[4], f[5], err, ne.localizedDescription);
}

/* a kernel's [[stage_in]]: a float3 and a normalized uchar4 out of one buffer, 16 bytes a vertex from byte 16 on; in order, then by an
 * index buffer that turns the order round */
/* An image written at a mip level chosen at run time (bloom, mipmap generation), read back a level at a time. */
static void t_levels(void)
{
	enum { W = 64, H = 32, LEVELS = 7 };
	id<MTLTexture> t = texture(MTLPixelFormatRGBA32Float, W, H, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite, ^(MTLTextureDescriptor *d) { d.mipmapLevelCount = LEVELS; });
	NSError *ne = nil;
	id<MTLComputePipelineState> fill = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"filllevel"] error:&ne];
	id<MTLComputePipelineState> down = fill ? [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"downlevel"] error:&ne] : nil;

	for (int pass = 0; pass < 2; pass++) {
		const char *name = pass ? "levels-down" : "levels-fill";
		if ((pass ? down : fill) == nil) { result(name, NO, @"no pipeline: %@", ne.localizedDescription); return; }
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
		[e setComputePipelineState:pass ? down : fill];
		[e setTexture:t atIndex:0];
		/* fill: every level, and two past the last, which must change nothing; down: each from the one above it */
		for (uint32_t l = pass; l < (pass ? 4 : LEVELS + 2); l++) {
			[e setBytes:&l length:4 atIndex:0];
			[e dispatchThreadgroups:MTLSizeMake(MAX(W >> l, 1), MAX(H >> l, 1), 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
		}
		[e endEncoding];
		NSString *err = finish(cb), *first = @"";
		unsigned right = 0, all = 0;
		for (unsigned l = 0; l < LEVELS; l++) {
			const unsigned w = MAX(W >> l, 1), h = MAX(H >> l, 1), up = pass && l < 4 ? l : 0;   /* down: level l holds level 0's texel at (x, y) << l */
			float *v = calloc((size_t)w * h, 16);
			[t getBytes:v bytesPerRow:w * 16 fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:l];
			for (unsigned i = 0; i < w * h; i++, all++) {
				const float want[3] = { up ? 1 + 100 * up : l + 1, (i % w) << up, (i / w) << up };
				const BOOL ok = v[4 * i] == want[0] && v[4 * i + 1] == want[1] && v[4 * i + 2] == want[2];
				right += ok;
				if (!ok && first.length == 0) first = [NSString stringWithFormat:@", first wrong level %u (%u,%u): %g %g %g for %g %g %g", l, i % w, i / w, v[4 * i], v[4 * i + 1], v[4 * i + 2], want[0], want[1], want[2]];
			}
			free(v);
		}
		result(name, !err && right == all, @"%u of %u texels right in %d levels%@, %@", right, all, LEVELS, first, err);
	}
}

static void t_stagein(void)
{
	enum { N = 256 };
	id<MTLBuffer> v = [dev newBufferWithLength:16 * (N + 1) options:0], ix = [dev newBufferWithLength:2 * N options:0], o = [dev newBufferWithLength:32 * N options:0];
	unsigned good[2] = { 0, 0 };
	NSString *err = nil;

	for (int i = 0; i < N; i++) {
		float *p = (float *)((char *)v.contents + 16 * (i + 1));
		p[0] = i, p[1] = 2 * i, p[2] = -i;
		((uint32_t *)p)[3] = 0xff000000u | (uint32_t)i << 8 | (uint32_t)(255 - i);
		((uint16_t *)ix.contents)[i] = (uint16_t)(N - 1 - i);
	}
	for (int indexed = 0; indexed < 2; indexed++) {
		MTLComputePipelineDescriptor *d = [MTLComputePipelineDescriptor new];
		MTLStageInputOutputDescriptor *si = [MTLStageInputOutputDescriptor stageInputOutputDescriptor];
		NSError *ne = nil;

		si.attributes[0].format = MTLAttributeFormatFloat3;
		si.attributes[0].bufferIndex = 3;
		si.attributes[1].format = MTLAttributeFormatUChar4Normalized;
		si.attributes[1].offset = 12;
		si.attributes[1].bufferIndex = 3;
		si.layouts[3].stride = 16;
		si.layouts[3].stepFunction = indexed ? MTLStepFunctionThreadPositionInGridXIndexed : MTLStepFunctionThreadPositionInGridX;
		si.indexType = MTLIndexTypeUInt16;
		si.indexBufferIndex = 5;
		d.computeFunction = [lib newFunctionWithName:@"deform"];
		d.stageInputDescriptor = si;
		id<MTLComputePipelineState> k = [dev newComputePipelineStateWithDescriptor:d options:0 reflection:nil error:&ne];
		if (!k) {
			err = ne.localizedDescription;
			break;
		}
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
		[e setComputePipelineState:k];
		[e setBuffer:v offset:16 atIndex:3];
		[e setBuffer:ix offset:0 atIndex:5];
		[e setBuffer:o offset:0 atIndex:0];
		[e setStageInRegion:MTLRegionMake1D(0, N)];
		[e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(16, 1, 1)];
		[e endEncoding];
		err = finish(cb) ?: err;
		for (int i = 0; i < N; i++) {
			const float *r = (float *)((char *)o.contents + 32 * i);
			const int n = indexed ? N - 1 - i : i;
			good[indexed] += r[0] == n && r[1] == 2 * n && r[2] == -n && r[3] == 1 && fabsf(r[4] * 255 - (255 - n)) < 0.01f &&
					 fabsf(r[5] * 255 - n) < 0.01f && r[6] == 0 && r[7] == 1;
		}
	}
	result("stage-in", !err && good[0] == N && good[1] == N, @"%u and %u (indexed) of %d vertices right, %@", good[0], good[1], N, err);
}

/* small threadgroups, which the driver runs several to a wave (HM_CS_PACK): every thread runs once with the ids Metal
 * promises it, and sees its own group's threadgroup memory alone, whatever the shape */
static void t_groups(void)
{
	typedef struct { simd_uint3 g, group, local, size, groups, grid; uint32_t index; } Who;
	static const unsigned shapes[][6] = {	/* groups, threads of each */
		{ 90, 90, 2, 1, 1, 4 }, { 12, 12, 15, 1, 1, 2 }, { 12, 12, 8, 4, 4, 2 }, { 23, 6, 4, 1, 4, 4 }, { 90, 45, 1, 1, 1, 5 }, { 23, 4, 3, 1, 2, 14 },
		{ 1, 1, 45, 4, 4, 2 }, { 7, 11, 5, 3, 1, 2 }, { 500, 1, 1, 1, 1, 1 }, { 1, 300, 1, 2, 3, 1 }, { 33, 9, 1, 8, 8, 1 }, { 67, 1, 1, 16, 1, 1 },
	};
	const unsigned count = sizeof(shapes) / sizeof(shapes[0]);
	unsigned good = 0, ran_ = 0;
	NSMutableString *bad = [NSMutableString string];
	id<MTLComputePipelineState> who = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"who"] error:nil],
				    share = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"share"] error:nil];

	for (unsigned i = 0; who && share && i < 3 * count; i++) {
		const unsigned *s = shapes[i % count], mode = i / count;	/* 0: ids, 1: ids over an uneven grid, 2: shared memory */
		unsigned grid[3], wrong = 0;
		NSString *err;

		for (int a = 0; a < 3; a++) grid[a] = s[a] * s[3 + a] - (mode == 1 && s[3 + a] > 1 ? 1 : 0);
		const size_t n = (size_t)grid[0] * grid[1] * grid[2];
		id<MTLBuffer> o = [dev newBufferWithLength:n * sizeof(Who) options:0], c = [dev newBufferWithLength:n * 4 options:0];
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
		memset(o.contents, 0xa5, o.length);
		memset(c.contents, 0, c.length);
		[e setComputePipelineState:mode == 2 ? share : who];
		[e setBuffer:o offset:0 atIndex:0];
		[e setBuffer:c offset:0 atIndex:1];
		if (mode == 2) [e setThreadgroupMemoryLength:(s[3] * s[4] * s[5] * 4 + 15) & ~15u atIndex:0];
		if (mode == 1) [e dispatchThreads:MTLSizeMake(grid[0], grid[1], grid[2]) threadsPerThreadgroup:MTLSizeMake(s[3], s[4], s[5])];
		else [e dispatchThreadgroups:MTLSizeMake(s[0], s[1], s[2]) threadsPerThreadgroup:MTLSizeMake(s[3], s[4], s[5])];
		[e endEncoding];
		err = finish(cb);
		for (size_t t = 0; t < n; t++) {
			const unsigned g[3] = { (unsigned)(t % grid[0]), (unsigned)(t / grid[0] % grid[1]), (unsigned)(t / grid[0] / grid[1]) };
			if (mode == 2) {
				uint32_t a = 0, b = 0;
				for (unsigned z = 0; z < s[5]; z++) for (unsigned y = 0; y < s[4]; y++) for (unsigned x = 0; x < s[3]; x++) {
					const unsigned k = g[0] / s[3] * s[3] + x + grid[0] * (g[1] / s[4] * s[4] + y + grid[1] * (g[2] / s[5] * s[5] + z));
					a += k + 1;
					b += 3 * k;
				}
				wrong += ((uint32_t *)o.contents)[2 * t] != a || ((uint32_t *)o.contents)[2 * t + 1] != b;
				continue;
			}
			const Who *w = (const Who *)o.contents + t;
			BOOL ok = ((uint32_t *)c.contents)[t] == 1;
			for (int a = 0; a < 3; a++)
				ok = ok && w->g[a] == g[a] && w->group[a] == g[a] / s[3 + a] && w->local[a] == g[a] % s[3 + a] && w->groups[a] == s[a] && w->grid[a] == grid[a] &&
				     (mode == 1 || w->size[a] == s[3 + a]);
			ok = ok && (mode == 1 || w->index == w->local[0] + s[3] * (w->local[1] + s[4] * w->local[2]));
			wrong += !ok;
		}
		ran_++;
		good += !err && !wrong;
		if (err || wrong) [bad appendFormat:@" [%u %ux%ux%u of %ux%ux%u: %u of %zu wrong %@]", mode, s[0], s[1], s[2], s[3], s[4], s[5], wrong, n, err];
	}
	result("groups", ran_ == 3 * count && good == ran_, @"%u of %u dispatches right%@", good, 3 * count, bad);
}

/* SceneKit's deformers run as kernels: a square whose morph target is itself moved to the right must be drawn there */
static void t_morph(void)
{
	SCNVector3 a[4], b[4];
	const uint16_t tri[6] = { 0, 1, 2, 2, 1, 3 };
	int at[2] = { 0, 0 }, seen[2] = { 0, 0 };
	NSString *err = nil;

	for (int i = 0; i < 4; i++) {
		a[i] = SCNVector3Make(-1.5f + (i & 1), -0.5f + (i >> 1), 0);
		b[i] = SCNVector3Make(a[i].x + 2, a[i].y, 0);
	}
	for (int morphed = 0; morphed < 2; morphed++) {
		SCNGeometryElement *el = [SCNGeometryElement geometryElementWithData:[NSData dataWithBytes:tri length:sizeof(tri)]
								       primitiveType:SCNGeometryPrimitiveTypeTriangles primitiveCount:2 bytesPerIndex:2];
		SCNGeometry *g = [SCNGeometry geometryWithSources:@[ [SCNGeometrySource geometrySourceWithVertices:a count:4] ] elements:@[ el ]];
		SCNGeometry *m = [SCNGeometry geometryWithSources:@[ [SCNGeometrySource geometrySourceWithVertices:b count:4] ] elements:@[ el ]];
		SCNScene *scene = [SCNScene scene];
		SCNNode *n = [SCNNode nodeWithGeometry:g], *cam = [SCNNode node];
		CGFloat red[] = { 1, 0, 0, 1 };
		CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();

		g.firstMaterial = [SCNMaterial material];
		g.firstMaterial.diffuse.contents = (__bridge_transfer id)CGColorCreate(cs, red);
		g.firstMaterial.lightingModelName = SCNLightingModelConstant;
		g.firstMaterial.doubleSided = YES;
		n.morpher = [SCNMorpher new];
		n.morpher.targets = @[ m ];
		[n.morpher setWeight:morphed forTargetAtIndex:0];
		cam.camera = [SCNCamera camera];
		cam.position = SCNVector3Make(0, 0, 5);
		[scene.rootNode addChildNode:n];
		[scene.rootNode addChildNode:cam];
		SCNRenderer *r = [SCNRenderer rendererWithDevice:dev options:nil];
		r.scene = scene;
		r.pointOfView = cam;
		id<MTLTexture> t = target();
		for (int f = 0; f < 2; f++) {
			id<MTLCommandBuffer> cb = [queue commandBuffer];
			[r renderAtTime:f viewport:CGRectMake(0, 0, 64, 64) commandBuffer:cb passDescriptor:pass(t, nil)];
			err = finish(cb) ?: err;
		}
		for (int y = 0; y < 64; y++) {
			for (int x = 0; x < 64; x++) {
				if ((pixel(t, x, y, 0) & 0xff) > 128) seen[morphed]++, at[morphed] += x;
			}
		}
		if (seen[morphed]) at[morphed] /= seen[morphed];
	}
	result("scenekit-morph", !err && seen[0] > 40 && seen[1] > 40 && at[0] < 30 && at[1] > 34, @"%d pixels about x %d, morphed %d about x %d, %@", seen[0], at[0],
	       seen[1], at[1], err);
}

static id<MTLDepthStencilState> stencilState(MTLCompareFunction f, MTLStencilOperation op)
{
	MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
	MTLStencilDescriptor *s = [MTLStencilDescriptor new];

	s.stencilCompareFunction = f;
	s.depthStencilPassOperation = op;
	d.frontFaceStencil = d.backFaceStencil = s;
	return [dev newDepthStencilStateWithDescriptor:d];
}
static void useStencil(MTLRenderPassDescriptor *d, id<MTLTexture> s, MTLLoadAction load, uint32_t clear)
{
	d.stencilAttachment.texture = s;
	d.stencilAttachment.loadAction = load;
	d.stencilAttachment.clearStencil = clear;
	d.stencilAttachment.storeAction = MTLStoreActionStore;
}
/* the left half marked 5 in one pass, then green where the stencil is 5 and blue where it is not in another: with a Stencil8 texture
 * beside a depth one, with it alone, and with a multisample Depth32Float_Stencil8 resolved first; the last resolved plane sampled too */
static void t_stencil(void)
{
	static const char *const names[] = { "stencil8", "stencil-alone", "stencil-msaa" };

	for (int way = 0; way < 3; way++) {
		const BOOL ms = way == 2;
		const MTLPixelFormat zf = way == 0 ? MTLPixelFormatDepth32Float : ms ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatInvalid;
		const MTLPixelFormat sf = ms ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatStencil8;
		id<MTLTexture> t = target(), v = target(), one = texture(sf, 64, 64, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView, nil);
		id<MTLTexture> z = zf == MTLPixelFormatInvalid ? nil : ms ? samples(zf) : texture(zf, 64, 64, MTLTextureUsageRenderTarget, nil);
		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *d = pass(ms ? samples(MTLPixelFormatRGBA8Unorm) : t, z);
		void (^more)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { p.stencilAttachmentPixelFormat = sf; };
		struct U left = { { -1, -1, 0, 1 }, { 1, 0, 0, 1 }, 0.25f, { 0 } }, u = kFull;

		useStencil(d, ms ? z : one, MTLLoadActionClear, 3);
		if (ms) {
			d.depthAttachment.storeAction = MTLStoreActionDontCare;
			d.stencilAttachment.storeAction = MTLStoreActionMultisampleResolve;
			d.stencilAttachment.resolveTexture = one;
		}
		id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
		[e setDepthStencilState:stencilState(MTLCompareFunctionAlways, MTLStencilOperationReplace)];
		[e setStencilReferenceValue:5];
		draw(e, pipeline(@"vquad", @"flat", zf, ^(MTLRenderPipelineDescriptor *p) { more(p); p.rasterSampleCount = ms ? 4 : 1; }), left);
		[e endEncoding];
		d = pass(t, ms ? one : z);
		useStencil(d, one, MTLLoadActionLoad, 0);
		e = [cb renderCommandEncoderWithDescriptor:d];
		id<MTLRenderPipelineState> p = pipeline(@"vquad", @"flat", zf, more);
		[e setDepthStencilState:stencilState(MTLCompareFunctionEqual, MTLStencilOperationKeep)];
		[e setStencilReferenceValue:5];
		u.color[0] = 0, u.color[1] = 1, u.color[2] = 0, u.color[3] = 1;
		draw(e, p, u);
		[e setStencilReferenceValue:3];
		u.color[1] = 0, u.color[2] = 1;
		draw(e, p, u);
		[e endEncoding];
		id<MTLTexture> plane = ms ? [one newTextureViewWithPixelFormat:MTLPixelFormatX32_Stencil8] : one;
		e = [cb renderCommandEncoderWithDescriptor:pass(v, nil)];
		[e setFragmentTexture:plane atIndex:0];
		draw(e, pipeline(@"vquad", @"stencilt", MTLPixelFormatInvalid, nil), kFull);
		[e endEncoding];
		NSString *err = finish(cb);
		unsigned good = 0, read = 0;
		for (int y = 0; y < 64; y++) {
			for (int x = 0; x < 64; x++) {
				good += pixel(t, x, y, 0) == (x < 32 ? 0xff00ff00 : 0xffff0000);
				read += (pixel(v, x, y, 0) & 0xff) == (x < 32 ? 50 : 30);
			}
		}
		result(names[way], !err && good == 4096 && read == 4096, @"%u of 4096 pixels by the test, %u sampled right, %@", good, read, err);
	}
}

/* four viewports, one a quarter each, with scissors for the first two: instance N goes through viewport N */
static void t_viewports(void)
{
	id<MTLTexture> t = target();
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, nil)];
	id<MTLRenderPipelineState> p = pipeline(@"vview", @"fview", MTLPixelFormatInvalid, nil);
	MTLViewport v[4] = { { 0, 0, 32, 32, 0, 1 }, { 32, 0, 32, 32, 0, 1 }, { 0, 32, 32, 32, 0, 1 }, { 32, 32, 32, 32, 0, 1 } };
	MTLScissorRect s[4] = { { 0, 0, 64, 64 }, { 32, 0, 16, 32 }, { 0, 0, 64, 64 }, { 0, 0, 64, 64 } };
	struct U u = kFull;
	static const struct { int x, y, n; } at[] = { { 8, 8, 1 }, { 40, 8, 2 }, { 56, 8, 0 }, { 8, 40, 3 }, { 40, 40, 4 } };
	unsigned good = 0;

	[e setRenderPipelineState:p];
	[e setViewports:v count:4];
	[e setScissorRects:s count:4];
	[e setVertexBytes:&u length:sizeof(u) atIndex:0];
	[e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:4];
	[e endEncoding];
	NSString *err = finish(cb);
	for (unsigned i = 0; i < 5; i++) {
		uint32_t q = pixel(t, at[i].x, at[i].y, 0);
		int want = at[i].n * 255 / 8;
		BOOL ok = abs((int)(q & 0xff) - want) < 3 && abs((int)(q >> 8 & 0xff) - want) < 3;
		good += ok;
		if (!ok) printf("     (%d, %d): %08x, red and green %02x wanted\n", at[i].x, at[i].y, q, want);
	}
	result("viewports", p && !err && good == 5, @"%u of 5 places right, %@", good, err);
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
static unsigned scene_dark(SCNLightType type, BOOL shadows, const char *name, BOOL *good, NSString **text)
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
	sun.light.type = type;
	if (type == SCNLightTypeOmni) sun.position = SCNVector3Make(-2.5f, 3, 2.5f);
	sun.light.castsShadow = shadows;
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
	if (out) [px writeToFile:[NSString stringWithFormat:@"%s/%s-%dx%d.rgba", out, name, w, h] atomically:NO];
	*good = !err && nr > 5000 && nb > 1000 && ng > 10000;
	*text = [NSString stringWithFormat:@"red %u, blue %u, lit floor %u, %@", nr, nb, ng, err];
	return dark;
}

/* a scene whose shadow pass was refused still draws: only the floor's dark part tells, against the same scene without */
static void scene_with(SCNLightType type, const char *name)
{
	BOOL good[2];
	NSString *plain = nil, *text = nil;
	unsigned off = scene_dark(type, NO, [NSString stringWithFormat:@"%s-off", name].UTF8String, &good[0], &plain);
	unsigned on = scene_dark(type, YES, name, &good[1], &text);
	result(name, good[0] && good[1] && on > off + 1000, @"dark %u with shadows, %u without; %@", on, off, text);
}

static void t_scene(void) { scene_with(SCNLightTypeDirectional, "scenekit"); }
/* a point light's shadow is a depth cube, drawn in one layered pass when the device says it can */
static void t_omni(void) { scene_with(SCNLightTypeOmni, "scenekit-omni"); }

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
			{ "caps", t_caps }, { "lines", t_lines }, { "clamp", t_clamp }, { "msaa", t_msaa }, { "mstiles", t_mstiles }, { "mscost", t_mscost }, { "drawcost", t_drawcost }, { "vtxcost", t_vtxcost }, { "maptiles", t_maptiles }, { "surface", t_surface }, { "zresolve", t_zresolve }, { "slices", t_slices },
			{ "swizzle", t_swizzle }, { "lod", t_lod }, { "storage", t_storage }, { "early", t_early }, { "noraster", t_noraster }, { "clipdist", t_clipdist }, { "discard", t_discard },
			{ "layers", t_layers }, { "viewports", t_viewports }, { "stencil", t_stencil }, { "stage-in", t_stagein }, { "levels", t_levels }, { "groups", t_groups }, { "morph", t_morph },
			{ "indirect", t_indirect }, { "reflection", t_reflection }, { "scene", t_scene }, { "omni", t_omni },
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
