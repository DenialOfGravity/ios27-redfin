/*
 * mpstest (GPU-43): MetalPerformanceShaders' network kernels, one at a time, against the same arithmetic on the CPU, on one plug-in
 * bundle loaded into this process alone. What a wrong Vision answer is made of. Nothing of the system is changed.
 *   mpstest [NAME-PART]           the tests whose name has it (all without); one line each, "ok" or "FAIL" with the worst error
 *   MPST_BUNDLE=PATH              the bundle (default /var/local/hmetal/lib/HakiosMetal.bundle); HM_* variables apply
 *   MPST_DUMP=DIR                 every compute function there as AIR bitcode (NAME-N.air), for air2nir on the build host
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <MetalPerformanceShaders/MetalPerformanceShaders.h>
#import <IOKit/IOKitLib.h>
#import <objc/message.h>
#import <objc/runtime.h>

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static int ran, failed;
static const char *only;

typedef __fp16 half;
typedef struct { int w, h, c; float *p; } T;   /* H, W, C order */
static T tensor(int w, int h, int c) { return (T) { w, h, c, calloc((size_t)w * h * c, 4) }; }
static float *at(T t, int x, int y, int c) { return &t.p[((size_t)y * t.w + x) * t.c + c]; }
static uint32_t seed = 1;
static float rnd(void) { seed = seed * 1664525u + 1013904223u; return (float)(int)(seed >> 16 & 0xff) / 128.f - 1.f; }   /* exact in a half */
static T noise(int w, int h, int c)
{
	T t = tensor(w, h, c);
	for (size_t i = 0; i < (size_t)w * h * c; i++) t.p[i] = rnd();
	return t;
}

static MPSImage *image(T t, BOOL f32, BOOL fill)
{
	MPSImageDescriptor *d = [MPSImageDescriptor imageDescriptorWithChannelFormat:f32 ? MPSImageFeatureChannelFormatFloat32 : MPSImageFeatureChannelFormatFloat16
									       width:t.w height:t.h featureChannels:t.c];
	d.storageMode = MTLStorageModeShared;
	MPSImage *im = [[MPSImage alloc] initWithDevice:dev imageDescriptor:d];
	if (!fill) return im;
	const size_t n = (size_t)t.w * t.h * t.c;
	if (f32) {
		[im writeBytes:t.p dataLayout:MPSDataLayoutHeightxWidthxFeatureChannels imageIndex:0];
	} else {
		half *v = malloc(n * 2);
		for (size_t i = 0; i < n; i++) v[i] = t.p[i];
		[im writeBytes:v dataLayout:MPSDataLayoutHeightxWidthxFeatureChannels imageIndex:0];
		free(v);
	}
	return im;
}

static BOOL wanted(NSString *name) { return only == NULL || [name containsString:@(only)]; }

static void judge(NSString *name, MPSImage *im, T want, id<MTLCommandBuffer> cb, float tolerance)
{
	[cb commit];
	[cb waitUntilCompleted];
	const size_t n = (size_t)want.w * want.h * want.c;
	T got = tensor(want.w, want.h, want.c);
	if (im.featureChannelFormat == MPSImageFeatureChannelFormatFloat32) {
		[im readBytes:got.p dataLayout:MPSDataLayoutHeightxWidthxFeatureChannels imageIndex:0];
	} else {
		half *v = malloc(n * 2);
		[im readBytes:v dataLayout:MPSDataLayoutHeightxWidthxFeatureChannels imageIndex:0];
		for (size_t i = 0; i < n; i++) got.p[i] = v[i];
		free(v);
	}
	double top = 0, worst = 0;
	size_t bad = 0, first = n;
	for (size_t i = 0; i < n; i++) top = fmax(top, fabs(want.p[i]));
	for (size_t i = 0; i < n; i++) {
		double e = fabs((double)got.p[i] - want.p[i]);
		if (!(e <= tolerance * fmax(top, 1e-3))) {
			bad++;
			if (first == n) first = i;
		}
		if (!(e <= worst)) worst = e;
	}
	const BOOL ok = bad == 0 && cb.error == nil;
	ran++;
	failed += !ok;
	printf("%s %-46s worst %.5f of %.3f", ok ? "ok  " : "FAIL", name.UTF8String, worst, top);
	if (bad) {
		const int c = (int)(first % want.c), x = (int)(first / want.c % want.w), y = (int)(first / want.c / want.w);
		size_t cc[8] = { 0 };
		for (size_t i = 0; i < n; i++) cc[i % want.c % 8] += !(fabs((double)got.p[i] - want.p[i]) <= tolerance * fmax(top, 1e-3));
		printf("; %zu of %zu wrong, first x %d y %d c %d: %.4f for %.4f; by channel %% 8: %zu %zu %zu %zu %zu %zu %zu %zu", bad, n, x, y, c, got.p[first],
		       want.p[first], cc[0], cc[1], cc[2], cc[3], cc[4], cc[5], cc[6], cc[7]);
	}
	if (cb.error) printf("; %s", cb.error.localizedDescription.UTF8String);
	printf("\n");
	fflush(stdout);
	free(got.p);
}

@interface Weights : NSObject <MPSCNNConvolutionDataSource> {
@public
	MPSCNNConvolutionDescriptor *_d;
	float *_w, *_b;
	void *_as;
	MPSDataType _type;
	vector_float2 *_ranges;
	float *_table;
}
@end
@implementation Weights
- (MPSDataType)dataType { return _type; }
- (MPSCNNConvolutionDescriptor *)descriptor { return _d; }
- (void *)weights { return _as; }
- (float *)biasTerms { return _b; }
- (vector_float2 *)rangesForUInt8Kernel { return _ranges; }
- (float *)lookupTableForUInt8Kernel { return _table; }
- (MPSCNNWeightsQuantizationType)weightsQuantizationType
{
	return _ranges ? MPSCNNWeightsQuantizationTypeLinear : _table ? MPSCNNWeightsQuantizationTypeLookupTable : MPSCNNWeightsQuantizationTypeNone;
}
- (BOOL)load { return YES; }
- (void)purge { }
- (NSString *)label { return @"mpstest"; }
- (id)copyWithZone:(NSZone *)z { (void)z; return self; }
@end

static int joinAt, joinOf;   /* a branch's convolution: written at this channel of an image of that many, the rest left alone */

static void conv(int kw, int kh, int in, int out, int stride, int groups, int dilation, BOOL depthwise, int w, int h, BOOL f32, int weights, int neuron)
{
	NSString *name = [NSString stringWithFormat:@"%s%dx%d in%d out%d s%d g%d d%d %dx%d%s%s%s", depthwise ? "dw" : "conv", kw, kh, in, out, stride, groups, dilation, w, h,
						    f32 ? " f32" : "", ((const char *[]) { "", " w16", " q8-range", " q8-table" })[weights], neuron ? " relu" : ""];
	if (joinOf) name = [name stringByAppendingFormat:@" join %d/%d", joinAt, joinOf];
	if (!wanted(name)) return;
	seed = 7;
	MPSCNNConvolutionDescriptor *d = [(depthwise ? [MPSCNNDepthWiseConvolutionDescriptor class] : [MPSCNNConvolutionDescriptor class])
	    cnnConvolutionDescriptorWithKernelWidth:kw kernelHeight:kh inputFeatureChannels:in outputFeatureChannels:out];
	const int per = depthwise ? 1 : in / groups;
	const size_t n = (size_t)out * kh * kw * per;
	Weights *s = [Weights new];

	d.strideInPixelsX = d.strideInPixelsY = stride;
	d.dilationRateX = d.dilationRateY = dilation;
	if (!depthwise) d.groups = groups;
	if (neuron) d.fusedNeuronDescriptor = [MPSNNNeuronDescriptor cnnNeuronDescriptorWithType:MPSCNNNeuronTypeReLU a:0];
	s->_d = d;
	s->_w = malloc(n * 4);
	s->_b = malloc((size_t)out * 4);
	for (size_t i = 0; i < n; i++) s->_w[i] = rnd() * 0.25f;
	for (int i = 0; i < out; i++) s->_b[i] = rnd();
	s->_type = weights == 1 ? MPSDataTypeFloat16 : weights ? MPSDataTypeUInt8 : MPSDataTypeFloat32;
	s->_as = s->_w;
	if (weights > 1) {   /* a byte a weight: each output channel's own range, or one table of 256 for all */
		uint8_t *v = malloc(n);
		const size_t each = n / out;
		if (weights == 2) s->_ranges = malloc(sizeof(vector_float2) * out); else s->_table = malloc(4 * 256);
		for (int i = 0; weights == 3 && i < 256; i++) s->_table[i] = sinf(i * 0.1f) * 0.25f;
		for (int o = 0; o < out; o++) {
			const float lo = -0.25f - o * 0.01f, hi = 0.25f + o * 0.02f;
			if (weights == 2) s->_ranges[o] = (vector_float2) { lo, hi };
			for (size_t i = 0; i < each; i++) {
				const uint8_t q = v[o * each + i] = (uint8_t)(rnd() * 128 + 128);
				s->_w[o * each + i] = weights == 2 ? lo + (hi - lo) * q / 255 : s->_table[q];
			}
		}
		s->_as = v;
	}
	if (weights == 1) {
		half *v = malloc(n * 2);
		for (size_t i = 0; i < n; i++) v[i] = s->_w[i];
		s->_as = v;
	}
	T a = noise(w, h, in), r = tensor((w + stride - 1) / stride, (h + stride - 1) / stride, out);
	for (int y = 0; y < r.h; y++) for (int x = 0; x < r.w; x++) for (int o = 0; o < out; o++) {
		double sum = s->_b[o];
		const int g = depthwise ? o * in / out : o / (out / groups) * per;
		for (int j = 0; j < kh; j++) for (int i = 0; i < kw; i++) {
			const int sx = x * stride + (i - kw / 2) * dilation, sy = y * stride + (j - kh / 2) * dilation;
			if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
			for (int c = 0; c < per; c++) sum += (double)s->_w[(((size_t)o * kh + j) * kw + i) * per + c] * *at(a, sx, sy, g + c);
		}
		*at(r, x, y, o) = neuron && sum < 0 ? 0 : sum;
	}
	MPSCNNConvolution *k = [[MPSCNNConvolution alloc] initWithDevice:dev weights:s];
	MPSImage *joined = nil;
	if (joinOf) {
		T all = noise(r.w, r.h, joinOf);
		k.destinationFeatureChannelOffset = joinAt;
		MPSImage *was = image(all, f32, YES);
		for (int y = 0; y < r.h; y++) for (int x = 0; x < r.w; x++) for (int o = 0; o < out; o++) *at(all, x, y, joinAt + o) = *at(r, x, y, o);
		free(r.p), r = all, joined = was;
	}
	MPSImage *src = image(a, f32, YES), *dst = joined ?: image(r, f32, NO);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	k.edgeMode = MPSImageEdgeModeZero;
	[k encodeToCommandBuffer:cb sourceImage:src destinationImage:dst];
	judge(name, dst, r, cb, 0.01f);
	free(a.p), free(r.p);
}

static void binary(NSString *name, MPSCNNArithmetic *k, float (^f)(float, float), int c, BOOL one)
{
	if (!wanted(name)) return;
	seed = 9;
	T a = noise(14, 14, c), b = one ? noise(1, 1, c) : noise(14, 14, c), r = tensor(14, 14, c);
	for (int y = 0; y < 14; y++) for (int x = 0; x < 14; x++) for (int i = 0; i < c; i++) *at(r, x, y, i) = f(*at(a, x, y, i), *at(b, one ? 0 : x, one ? 0 : y, i));
	if (one) k.secondaryStrideInPixelsX = k.secondaryStrideInPixelsY = 0;
	MPSImage *A = image(a, NO, YES), *B = image(b, NO, YES), *R = image(r, NO, NO);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	[k encodeToCommandBuffer:cb primaryImage:A secondaryImage:B destinationImage:R];
	judge(name, R, r, cb, 0.005f);
}

static void pool(NSString *name, BOOL max, int k, int stride, int w, int c)
{
	if (!wanted(name)) return;
	seed = 11;
	const int rw = (w + stride - 1) / stride;
	T a = noise(w, w, c), r = tensor(rw, rw, c);
	MPSCNNPooling *p = [(max ? [MPSCNNPoolingMax class] : [MPSCNNPoolingAverage class]) alloc];
	p = [p initWithDevice:dev kernelWidth:k kernelHeight:k strideInPixelsX:stride strideInPixelsY:stride];
	p.edgeMode = MPSImageEdgeModeClamp;
	const int off = k / 2;
	for (int y = 0; y < rw; y++) for (int x = 0; x < rw; x++) for (int i = 0; i < c; i++) {
		double sum = 0, top = -1e9;
		int n = 0;
		for (int j = 0; j < k; j++) for (int l = 0; l < k; l++) {
			int sx = x * stride + l - off, sy = y * stride + j - off;
			if (sx < 0 || sy < 0 || sx >= w || sy >= w) continue;   /* clamp: the window shrinks to the image */
			sum += *at(a, sx, sy, i), n++;
			top = fmax(top, *at(a, sx, sy, i));
		}
		*at(r, x, y, i) = max ? top : sum / n;
	}
	MPSImage *A = image(a, NO, YES), *R = image(r, NO, NO);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	[p encodeToCommandBuffer:cb sourceImage:A destinationImage:R];
	judge(name, R, r, cb, 0.005f);
}

static void unary(NSString *name, MPSCNNKernel *k, T a, T r, float tolerance)
{
	MPSImage *A = image(a, NO, YES), *R = image(r, NO, NO);
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	[k encodeToCommandBuffer:cb sourceImage:A destinationImage:R];
	judge(name, R, r, cb, tolerance);
}

/* MPST_DUMP */
typedef id (*MakePipeline)(id, SEL, MTLComputePipelineDescriptor *, NSUInteger, id *, NSError **) NS_RETURNS_RETAINED;
typedef id (*MakeSimple)(id, SEL, id<MTLFunction>, NSError **) NS_RETURNS_RETAINED;
static MakePipeline was;
static MakeSimple wasSimple;
static void dump(id<MTLFunction> f)
{
	static int n;
	NSData *air = ((NSData *(*)(id, SEL))objc_msgSend)(f, sel_registerName("bitcodeData"));
	[air writeToFile:[NSString stringWithFormat:@"%s/%@-%d.air", getenv("MPST_DUMP"), f.name, n++] atomically:NO];
}
static id dumped(id self, SEL _cmd, MTLComputePipelineDescriptor *d, NSUInteger o, id *r, NSError **e) NS_RETURNS_RETAINED;
static id dumped(id self, SEL _cmd, MTLComputePipelineDescriptor *d, NSUInteger o, id *r, NSError **e) { dump(d.computeFunction); return was(self, _cmd, d, o, r, e); }
static id dumpedSimple(id self, SEL _cmd, id<MTLFunction> f, NSError **e) NS_RETURNS_RETAINED;
static id dumpedSimple(id self, SEL _cmd, id<MTLFunction> f, NSError **e) { dump(f); return wasSimple(self, _cmd, f, e); }

int main(int argc, char **argv)
{
	@autoreleasepool {
		if (argc > 1) only = argv[1];
		setenv("HAKIOS_METAL_ALL", "1", 1);
		NSBundle *b = [NSBundle bundleWithPath:@(getenv("MPST_BUNDLE") ?: "/var/local/hmetal/lib/HakiosMetal.bundle")];
		NSError *e = nil;
		Class c = [b loadAndReturnError:&e] ? NSClassFromString(@"HakiosMetalDevice") : Nil;
		io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOAcceleratorES"));

		if (c == Nil || s == IO_OBJECT_NULL) {
			printf("no device class (%s) or no IOAcceleratorES (%u)\n", e.description.UTF8String, s);
			return 2;
		}
		dev = ((id (*)(id, SEL, mach_port_t))objc_msgSend)([c alloc], sel_registerName("initWithAcceleratorPort:"), s);
		for (NSString *n in @[ @"initLimits", @"initGPUFamilySupport", @"initFeatureQueries" ]) {
			SEL sel = NSSelectorFromString(n);
			if ([(id)dev respondsToSelector:sel]) ((void (*)(id, SEL))objc_msgSend)((id)dev, sel);
		}
		queue = [dev newCommandQueue];
		if (getenv("MPST_DUMP")) {
			was = (MakePipeline)method_setImplementation(class_getInstanceMethod(c, @selector(newComputePipelineStateWithDescriptor:options:reflection:error:)), (IMP)dumped);
			wasSimple = (MakeSimple)method_setImplementation(class_getInstanceMethod(c, @selector(newComputePipelineStateWithFunction:error:)), (IMP)dumpedSimple);
		}
		printf("device %s, MPS says %s\n", dev.name.UTF8String, MPSSupportsMTLDevice(dev) ? "supported" : "not supported");

		/* kernel sizes, channels, strides as image networks have them */
		static const int shapes[][5] = { { 1, 1, 16, 16, 1 }, { 1, 1, 4, 4, 1 }, { 1, 1, 24, 96, 1 }, { 1, 1, 320, 64, 1 }, { 3, 3, 3, 16, 2 }, { 3, 3, 4, 4, 1 },
						 { 3, 3, 16, 32, 1 }, { 3, 3, 32, 64, 2 }, { 5, 5, 16, 16, 1 }, { 5, 5, 3, 24, 2 }, { 7, 7, 8, 8, 1 }, { 7, 7, 3, 64, 2 },
						 { 3, 1, 8, 8, 1 }, { 1, 3, 8, 8, 1 }, { 2, 2, 8, 8, 2 }, { 9, 9, 4, 4, 1 }, { 3, 3, 5, 7, 1 } };
		for (unsigned i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++)
			conv(shapes[i][0], shapes[i][1], shapes[i][2], shapes[i][3], shapes[i][4], 1, 1, NO, 17, 14, NO, NO, 0);
		conv(3, 3, 16, 16, 1, 1, 1, NO, 14, 14, YES, NO, 0);
		conv(1, 1, 16, 16, 1, 1, 1, NO, 14, 14, NO, YES, 0);
		conv(3, 3, 16, 16, 1, 1, 1, NO, 14, 14, NO, YES, 1);
		conv(3, 3, 16, 32, 1, 4, 1, NO, 14, 14, NO, NO, 0);
		conv(3, 3, 32, 32, 1, 2, 1, NO, 14, 14, NO, NO, 1);
		conv(3, 3, 16, 16, 1, 1, 2, NO, 20, 20, NO, NO, 0);
		conv(1, 1, 64, 1000, 1, 1, 1, NO, 1, 1, NO, NO, 0);
		for (int k = 3; k <= 7; k += 2) for (int st = 1; st <= 2; st++) conv(k, k, 32, 32, st, 1, 1, YES, 28, 28, NO, NO, 0);
		for (int q = 2; q <= 3; q++) {
			conv(1, 1, 16, 16, 1, 1, 1, NO, 14, 14, NO, q, 0);
			conv(3, 3, 16, 32, 1, 1, 1, NO, 14, 14, NO, q, 0);
			conv(1, 1, 24, 96, 1, 1, 1, NO, 14, 14, NO, q, 1);
			conv(1, 1, 320, 64, 1, 1, 1, NO, 7, 7, NO, q, 0);
		}
		conv(3, 3, 6, 6, 1, 1, 1, YES, 9, 9, NO, YES, 1);
		conv(3, 3, 16, 16, 1, 1, 2, YES, 20, 20, NO, NO, 0);

		joinOf = 256;
		for (joinAt = 0; joinAt < 256; joinAt += 64) {
			conv(1, 1, 192, 64, 1, 1, 1, NO, 35, 35, NO, 0, 1);
			conv(3, 3, 96, 32, 1, 1, 1, NO, 35, 35, NO, 3, 1);
		}
		joinOf = joinAt = 0;

		for (int n = 4; n <= 24 && !getenv("MPST_NO_ARITH"); n += 10) {   /* (MPS aborts when their pipeline is refused) */
			binary([NSString stringWithFormat:@"add c%d", n], [[MPSCNNAdd alloc] initWithDevice:dev], ^(float x, float y) { return x + y; }, n, NO);
			binary([NSString stringWithFormat:@"multiply c%d", n], [[MPSCNNMultiply alloc] initWithDevice:dev], ^(float x, float y) { return x * y; }, n, NO);
			binary([NSString stringWithFormat:@"multiply by 1x1 c%d", n], [[MPSCNNMultiply alloc] initWithDevice:dev], ^(float x, float y) { return x * y; }, n, YES);
		}
		pool(@"pool max 2 s2", YES, 2, 2, 16, 8);
		pool(@"pool max 3 s2", YES, 3, 2, 17, 8);
		pool(@"pool max 3 s1", YES, 3, 1, 16, 8);
		pool(@"pool average 3 s1", NO, 3, 1, 16, 8);
		pool(@"pool average 2 s2", NO, 2, 2, 16, 24);

		seed = 21;
		T a = noise(8, 8, 24), m = tensor(1, 1, 24);
		for (int i = 0; i < 24; i++) { double v = 0; for (int j = 0; j < 64; j++) v += *at(a, j % 8, j / 8, i); *at(m, 0, 0, i) = v / 64; }
		if (wanted(@"mean")) unary(@"mean 8x8 c24", [[MPSNNReduceFeatureChannelsMean alloc] initWithDevice:dev] ? (MPSCNNKernel *)({
			MPSCNNPoolingAverage *p = [[MPSCNNPoolingAverage alloc] initWithDevice:dev kernelWidth:8 kernelHeight:8 strideInPixelsX:8 strideInPixelsY:8];
			p.offset = (MPSOffset) { 4, 4, 0 }; p; }) : nil, a, m, 0.005f);
		T v = noise(1, 1, 40), q = tensor(1, 1, 40);
		double sum = 0;
		for (int i = 0; i < 40; i++) sum += exp(*at(v, 0, 0, i));
		for (int i = 0; i < 40; i++) *at(q, 0, 0, i) = exp(*at(v, 0, 0, i)) / sum;
		if (wanted(@"softmax")) unary(@"softmax c40", [[MPSCNNSoftMax alloc] initWithDevice:dev], v, q, 0.01f);
		static const struct { MPSCNNNeuronType t; const char *n; } neurons[] = { { MPSCNNNeuronTypeReLU, "relu" }, { MPSCNNNeuronTypeSigmoid, "sigmoid" }, { MPSCNNNeuronTypeTanH, "tanh" },
			{ MPSCNNNeuronTypeHardSigmoid, "hardsigmoid" }, { MPSCNNNeuronTypeReLUN, "relun" }, { MPSCNNNeuronTypeLinear, "linear" }, { MPSCNNNeuronTypeAbsolute, "abs" } };
		for (unsigned i = 0; i < sizeof(neurons) / sizeof(neurons[0]); i++) {
			NSString *name = [NSString stringWithFormat:@"neuron %s", neurons[i].n];
			T r = tensor(8, 8, 24);
			for (int j = 0; j < 8 * 8 * 24; j++) {
				const float x = a.p[j];
				r.p[j] = i == 0 ? (x < 0 ? 0 : x) : i == 1 ? 1 / (1 + expf(-x)) : i == 2 ? 1.f * tanhf(0.5f * x) : i == 3 ? fminf(fmaxf(x * 0.25f + 0.5f, 0), 1) :
					 i == 4 ? fminf(x < 0 ? 0 : x, 0.5f) : i == 5 ? 0.25f * x + 0.5f : fabsf(x);
			}
			MPSNNNeuronDescriptor *nd = i == 0 ? [MPSNNNeuronDescriptor cnnNeuronDescriptorWithType:neurons[i].t a:0] :
						    i == 2 ? [MPSNNNeuronDescriptor cnnNeuronDescriptorWithType:neurons[i].t a:1 b:0.5f] :
						    i == 4 ? [MPSNNNeuronDescriptor cnnNeuronDescriptorWithType:neurons[i].t a:0 b:0.5f] :
							     [MPSNNNeuronDescriptor cnnNeuronDescriptorWithType:neurons[i].t a:0.25f b:0.5f];
			if (wanted(name)) unary(name, [[MPSCNNNeuron alloc] initWithDevice:dev neuronDescriptor:nd], a, r, 0.005f);
		}
		printf("%d tests, %d failed\n", ran, failed);
	}
	return failed != 0;
}
