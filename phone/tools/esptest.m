/*
 * esptest (GPU-43): one of Apple's Espresso networks on the CPU engine and on the GPU engine, compared layer by layer, so
 * that a wrong kernel is found by name. The GPU engine draws through our Metal driver (MPS and Espresso's own kernels).
 *   esptest NET.espresso.net              the network's own outputs only (as an app runs it)
 *   esptest NET all                       every layer declared as an output (that stops Espresso from joining layers)
 *   esptest NET name[,name...]            these layers too
 * ESPT_ROUNDS=N: build and run the GPU side N times. ESPT_BUNDLE=DIR: this driver, not the installed one.
 * ESPT_SAME=1: GPU engine only, first run against later ones. Prints the first ESPT_LINES (25) layers that differ.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <math.h>

typedef struct { void *plan; int index; } Net;   /* espresso_network_t, passed in two registers */
typedef struct {   /* espresso_buffer_t, 0xa8 bytes on 24C69 (espresso_buffer_get_size, _unpack_tensor_shape) */
	void *data;
	size_t rank, dim[4], stride[4];
	size_t width, height, channels, batch, sequence;
	size_t stride_width, stride_height, stride_channels, stride_batch, stride_sequence;
	int storage, pad;
} Buffer;
_Static_assert(sizeof(Buffer) == 0xa8, "espresso_buffer_t");
enum { FLOAT32 = 0x10020, FLOAT16 = 0x10010, INPUT = 0x10000, OUTPUT = 0x20000, NCHW = 0x10000, OURS = 0x20000 };   /* OURS: the caller's memory; 0x10000 there returns the engine's, gone with the plan */   /* (another layout value is ignored without an error: nothing is bound) */

static void *(*create_context)(int engine, int device);
static void *(*create_plan)(void *ctx, int flags);
static int (*add_network)(void *plan, const char *path, int storage, Net *net);
static int (*bind_buffer)(void *plan, int index, const char *name, Buffer *b, int direction, int memory, int layout);
static int (*declare_output)(void *plan, int index, const char *name);
static int (*build)(void *plan);
static int (*execute)(void *plan);
static int (*plan_destroy)(void *plan);
static int (*context_destroy)(void *ctx);
static const char *(*last_error)(void);

static Buffer buffer(NSDictionary *shape)
{
	Buffer b = { 0 };
	b.width = [shape[@"w"] unsignedLongValue] ?: 1, b.height = [shape[@"h"] unsignedLongValue] ?: 1;
	b.channels = [shape[@"k"] unsignedLongValue] ?: 1, b.batch = [shape[@"n"] unsignedLongValue] ?: 1, b.sequence = 1;
	b.stride_width = 1, b.stride_height = b.width, b.stride_channels = b.width * b.height;
	b.stride_batch = b.stride_channels * b.channels, b.stride_sequence = b.stride_batch * b.batch;
	b.dim[0] = b.width, b.dim[1] = b.height, b.dim[2] = b.channels, b.dim[3] = b.batch;
	b.stride[0] = 1, b.stride[1] = b.stride_height, b.stride[2] = b.stride_channels, b.stride[3] = b.stride_batch;
	b.storage = FLOAT32;
	b.data = calloc(b.stride_sequence, 4);
	return b;
}
#define TRY(what, call) do { int r_ = (call); if (r_ != 0) { printf("%s: %s gave %d (%s)\n", who, what, r_, last_error ? last_error() : "?"); return NO; } } while (0)

static BOOL run(const char *who, int engine, const char *path, NSArray *inputs, Buffer *in, NSArray *names, Buffer *out, NSSet *own)
{
	void *ctx = create_context(engine, -1), *plan = ctx ? create_plan(ctx, 0) : NULL;
	Net net = { 0 };
	if (plan == NULL) return printf("%s: no context or plan (%s)\n", who, last_error ? last_error() : "?"), NO;
	TRY("add_network", add_network(plan, path, engine == 0 ? FLOAT32 : FLOAT16, &net));
	for (NSString *n in names) if (![own containsObject:n]) TRY(n.UTF8String, declare_output(net.plan, net.index, n.UTF8String));
	TRY("build", build(plan));
	for (NSUInteger i = 0; i < inputs.count; i++) TRY([inputs[i] UTF8String], bind_buffer(net.plan, net.index, [inputs[i] UTF8String], &in[i], INPUT, OURS, NCHW));
	for (NSUInteger i = 0; i < names.count; i++) TRY([names[i] UTF8String], bind_buffer(net.plan, net.index, [names[i] UTF8String], &out[i], OUTPUT, OURS, NCHW));
	const CFAbsoluteTime t = CFAbsoluteTimeGetCurrent();
	TRY("execute", execute(plan));
	printf("%s: ran in %.0f ms\n", who, (CFAbsoluteTimeGetCurrent() - t) * 1e3);
	plan_destroy(plan), context_destroy(ctx);
	return YES;
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		if (argc < 2) return 2;
		setlinebuf(stdout);
		setprogname("Calculator");   /* a name HakiosMetal shows the device to (HM_SHOWN) */
		void *h = dlopen("/System/Library/PrivateFrameworks/Espresso.framework/Espresso", RTLD_NOW);
#define SYM(v, n) if (!(*(void **)&v = dlsym(h, n))) printf("no %s\n", n)
		SYM(create_context, "espresso_create_context"); SYM(create_plan, "espresso_create_plan"); SYM(add_network, "espresso_plan_add_network");
		SYM(bind_buffer, "espresso_network_bind_buffer"); SYM(declare_output, "espresso_network_declare_output"); SYM(build, "espresso_plan_build");
		SYM(execute, "espresso_plan_execute_sync"); SYM(plan_destroy, "espresso_plan_destroy"); SYM(context_destroy, "espresso_context_destroy");
		SYM(last_error, "espresso_get_last_error");

		NSString *path = @(argv[1]);
		NSDictionary *net = [NSJSONSerialization JSONObjectWithData:[NSData dataWithContentsOfFile:path] options:0 error:NULL];
		NSDictionary *shapes = [NSJSONSerialization JSONObjectWithData:[NSData dataWithContentsOfFile:[path.stringByDeletingPathExtension stringByAppendingString:@".shape"]] options:0 error:NULL][@"layer_shapes"];
		NSMutableOrderedSet *tops = [NSMutableOrderedSet new], *used = [NSMutableOrderedSet new];
		NSMutableDictionary *layer = [NSMutableDictionary new];
		NSMutableSet *own = [NSMutableSet new];
		for (NSDictionary *l in net[@"layers"]) {
			for (NSString *t in [l[@"top"] componentsSeparatedByString:@","]) {
				[tops addObject:t], layer[t] = l;
				if ([l[@"attributes"][@"is_output"] intValue]) [own addObject:t];
			}
			if ([l[@"bottom"] length]) [used addObjectsFromArray:[l[@"bottom"] componentsSeparatedByString:@","]];
		}
		for (NSString *t in tops) if (![used containsObject:t]) [own addObject:t];
		NSMutableOrderedSet *inputs = [used mutableCopy];
		[inputs minusOrderedSet:tops];
		NSMutableArray *names = [NSMutableArray new];
		NSArray *ask = argc > 2 ? [@(argv[2]) componentsSeparatedByString:@","] : @[];
		for (NSString *t in tops)
			if (shapes[t] && ([own containsObject:t] || [ask containsObject:t] || (argc > 2 && !strcmp(argv[2], "all")))) [names addObject:t];
		printf("%lu layers, input %s, %lu outputs compared, GPU %s\n", (unsigned long)[net[@"layers"] count], inputs.array.description.UTF8String, (unsigned long)names.count,
		       MTLCreateSystemDefaultDevice().name.UTF8String ?: "none");

		Buffer in[8], *a = calloc(names.count, sizeof *a), *b = calloc(names.count, sizeof *b);
		uint32_t seed = 5;
		for (NSUInteger i = 0; i < inputs.count && i < 8; i++) {   /* smooth shapes and some noise, -1 to 1, as a picture is */
			in[i] = buffer(shapes[inputs[i]]);
			float *p = in[i].data;
			for (size_t c = 0; c < in[i].channels; c++) for (size_t y = 0; y < in[i].height; y++) for (size_t x = 0; x < in[i].width; x++) {
				seed = seed * 1664525u + 1013904223u;
				*p++ = 0.8f * sinf(x * 0.03f * (c + 1)) * cosf(y * 0.05f + c) + 0.2f * ((float)(seed >> 16 & 0xff) / 128.f - 1.f);
			}
		}
		for (NSUInteger i = 0; i < names.count; i++) a[i] = buffer(shapes[names[i]]), b[i] = buffer(shapes[names[i]]);
		const int rounds = atoi(getenv("ESPT_ROUNDS") ?: "1"), lines = atoi(getenv("ESPT_LINES") ?: "25");
		const int gpu = atoi(getenv("ESPT_ENGINE") ?: "5");
		if (!run("first", getenv("ESPT_SAME") ? gpu : 0, path.UTF8String, inputs.array, in, names, a, own)) return 1;
		int bad = 0;
		for (int r = 0; r < rounds; r++) {
			if (!run("GPU", gpu, path.UTF8String, inputs.array, in, names, b, own)) return 1;
			bad = 0;
			for (NSUInteger i = 0; i < names.count; i++) {
				const float *p = a[i].data, *q = b[i].data;
				double top = 1e-6, worst = 0;
				size_t n = a[i].stride_sequence, at = 0, wrong = 0;
				for (size_t j = 0; j < n; j++) top = fmax(top, fabsf(p[j]));
				if (top <= 1e-6) {   /* nothing to compare with: never count it as equal */
					printf("BLANK %lu %s: the reference is all zero\n", (unsigned long)i, [names[i] UTF8String]);
					bad++;
					continue;
				}
				for (size_t j = 0; j < n; j++) {
					const double d = isfinite(q[j]) ? fabs(p[j] - q[j]) : 1e30;
					if (d > worst) worst = d, at = j;
					wrong += d > 0.02 * top;
				}
				if (worst <= 0.02 * top && names.count > 6) continue;
				if (worst > 0.02 * top) bad++;
				if (bad > lines) continue;
				NSDictionary *l = layer[names[i]];
				printf("%s %3lu %-22s %s %zux%zux%zu: %zu of %zu wrong, worst %.4g of %.4g at c%zu y%zu x%zu (%.4g for %.4g)%s%s\n", worst > 0.02 * top ? "DIFF" : "same", (unsigned long)i,
				       [NSString stringWithFormat:@"%@%@", l[@"type"], l[@"operation"] ? [NSString stringWithFormat:@" op %@", l[@"operation"]] : l[@"mode"] ? [NSString stringWithFormat:@" mode %@", l[@"mode"]] : @""].UTF8String,
				       [names[i] UTF8String], a[i].width, a[i].height, a[i].channels, wrong, n, worst, top, at / a[i].stride_channels,
				       at % a[i].stride_channels / a[i].width, at % a[i].width, q[at], p[at], " from ", [l[@"bottom"] UTF8String]);
			}
			printf("round %d: %d of %lu layers differ\n", r, bad, (unsigned long)names.count);
		}
		fflush(stdout);
		_exit(bad != 0);
	}
}
