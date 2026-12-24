/*
 * icostress (SYS-05): draw app icons over and over in this process, as iconservicesagent does, and count the ones that
 * differ. Nothing is stored in the icon cache.
 *   icostress ROUNDS [OUTDIR]     HM_* variables in the environment apply (HM_FETCH_ORDER=0 icostress 40)
 *   ICOSTRESS_SAVE=DIR            keep the most common picture of each icon there (made with HM_GMEM=0: the reference)
 *   ICOSTRESS_REF=DIR             compare with those instead of this run's most common ones
 *   ICOSTRESS_ONLY=Music,Home     those icons alone
 * "0 damaged" alone says the pictures agree with each other, not that they are right: a fault that is the same every
 * round goes uncounted. Look at the saved ones, and compare HM_GMEM=0 with HM_GMEM_OFF=8 (every pass in tiles).
 * Each picture is compared with the most common result for that icon and size; a differing one is reported with
 * the letters of the rounds (A = first kind seen) and the number of pixels off by more than 8/255 and, with OUTDIR, saved as raw RGBA8 (at most 24) beside the common one.
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <unistd.h>
#include <mach/mach_time.h>
#define MSG(T, ...) ((T (*)(id, SEL, ##__VA_ARGS__))objc_msgSend)

static NSData *draw(NSString *bid, double pt)
{
	/* the home screen's Clock is a dial without hands, a type icon SpringBoardHome asks for by this name */
	id icon = [bid hasPrefix:@"com.apple.application-icon."]
	    ? MSG(id, id)([NSClassFromString(@"ISTypeIcon") alloc], sel_registerName("initWithType:"), bid)
	    : MSG(id, id)([NSClassFromString(@"ISBundleIdentifierIcon") alloc], sel_registerName("initWithBundleIdentifier:"), bid);
	id d = MSG(id, CGSize, double)([NSClassFromString(@"ISImageDescriptor") alloc], sel_registerName("initWithSize:scale:"), CGSizeMake(pt, pt), 3.0);
	MSG(void, BOOL)(d, sel_registerName("setIgnoreCache:"), YES);
	id r = [NSClassFromString(@"ISGenerationRequest") new];
	MSG(void, id)(r, sel_registerName("setIcon:"), icon);
	MSG(void, id)(r, sel_registerName("setImageDescriptor:"), d);
	id im = MSG(id)(r, sel_registerName("generateImage"));
	CGImageRef cg = im ? MSG(CGImageRef)(im, sel_registerName("cgImage")) : NULL;
	if (!cg) return nil;
	size_t w = CGImageGetWidth(cg), h = CGImageGetHeight(cg);
	NSMutableData *o = [NSMutableData dataWithLength:w * h * 4];
	CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
	CGContextRef c = CGBitmapContextCreate(o.mutableBytes, w, h, 8, w * 4, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
	CGContextDrawImage(c, CGRectMake(0, 0, w, h), cg);
	CGContextRelease(c); CGColorSpaceRelease(cs);
	return o;
}

/* a crash prints where it was: the phone writes no report for this tool */
static void crashed(int sig, siginfo_t *si, void *uc)
{
	void *pc[64]; char line[80];
	int n = backtrace(pc, 64);
	write(1, line, (size_t)snprintf(line, sizeof line, "CRASH signal %d at %p\n", sig, si->si_addr));
	backtrace_symbols_fd(pc, n, 1);
	_exit(99);
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO };
	sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGABRT, &sa, NULL); sigaction(SIGTRAP, &sa, NULL);
	setprogname("iconservicesagent");       /* HakiosMetal picks its processes by name */
	int rounds = argc > 1 ? atoi(argv[1]) : 10, saved = 0, bad = 0, total = 0, none = 0, slight = 0;
	const char *out = argc > 2 ? argv[2] : NULL;
	dlopen("/System/Library/PrivateFrameworks/IconServices.framework/IconServices", RTLD_NOW);
	NSArray *ids = @[@"com.apple.Music", @"com.apple.mobiletimer", @"com.apple.mobilesafari", @"com.apple.AppStore",
	    @"com.apple.weather", @"com.apple.shortcuts", @"com.apple.Preferences", @"com.apple.Maps", @"com.apple.mobilenotes",
	    @"com.apple.Health", @"com.apple.mobilemail", @"com.apple.reminders", @"com.apple.Home", @"com.apple.Passbook",
	    @"com.apple.application-icon.clock.base", @"com.apple.mobileslideshow", @"com.apple.facetime"];
	const char *only = getenv("ICOSTRESS_ONLY"), *ref = getenv("ICOSTRESS_REF"), *save = getenv("ICOSTRESS_SAVE");
	if (only) {
		NSArray *want = [@(only) componentsSeparatedByString:@","];
		ids = [ids filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSString *b, NSDictionary *v) { return [want containsObject:[b pathExtension]]; }]];
	}
	double pts[2] = { 28, 64 };
	NSMutableDictionary<NSString *, NSCountedSet *> *seen = [NSMutableDictionary new];
	NSMutableDictionary<NSString *, NSArray *> *order = [NSMutableDictionary new];
	NSMutableDictionary<NSString *, NSString *> *trail = [NSMutableDictionary new];
	mach_timebase_info_data_t tb; mach_timebase_info(&tb);
	uint64_t t0 = mach_absolute_time();
	for (int i = 0; i < rounds; i++) for (NSString *b in ids) for (int s = 0; s < 2; s++) @autoreleasepool {
		NSData *d = draw(b, pts[s]);
		if (!d) { none++; continue; }
		NSString *k = [NSString stringWithFormat:@"%@-%.0f", [b pathExtension], pts[s] * 3];
		if (!seen[k]) seen[k] = [NSCountedSet new];
		[seen[k] addObject:d]; total++;
		NSString *dk = [NSString stringWithFormat:@"%@#%lu", k, (unsigned long)[order[k] ?: @[] indexOfObject:d]];
		if ([dk hasSuffix:[NSString stringWithFormat:@"#%lu", (unsigned long)NSNotFound]]) order[k] = [order[k] ?: @[] arrayByAddingObject:d];
		trail[k] = [trail[k] ?: @"" stringByAppendingFormat:@"%c", (char)('A' + MIN(25, [order[k] indexOfObject:d]))];
	}
	double sec = (mach_absolute_time() - t0) * (double)tb.numer / tb.denom / 1e9;
	for (NSString *k in [seen.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
		NSData *best = nil;
		for (NSData *d in seen[k]) if (!best || [seen[k] countForObject:d] > [seen[k] countForObject:best]) best = d;
		if (save) [best writeToFile:[NSString stringWithFormat:@"%s/%@.ref", save, k] atomically:NO];
		if (ref) best = [NSData dataWithContentsOfFile:[NSString stringWithFormat:@"%s/%@.ref", ref, k]] ?: best;
		for (NSData *d in seen[k]) {
			if ([d isEqual:best]) continue;
			if (d.length != best.length) { printf("%s: size changed\n", k.UTF8String); continue; }
			const uint8_t *p = d.bytes, *q = best.bytes; int n = 0, mx = 0;
			for (NSUInteger j = 0; j < d.length; j += 4) { int m = 0; for (int c = 0; c < 4; c++) m = MAX(m, abs(p[j + c] - q[j + c])); n += m > 8; mx = MAX(mx, m); }
			int cnt = (int)[seen[k] countForObject:d];
			if (n < 3) { slight += cnt; continue; }
			bad += cnt;
			printf("%s: rounds %s, %c against %c: %d px off, max %d\n", k.UTF8String, trail[k].UTF8String, (char)('A' + MIN(25, [order[k] indexOfObject:d])), [order[k] containsObject:best] ? (char)('A' + MIN(25, [order[k] indexOfObject:best])) : '*', n, mx);
			if (out && saved < 24) {
				[d writeToFile:[NSString stringWithFormat:@"%s/%@-%c.rgba", out, k, (char)('A' + saved++ * 0 + MIN(25, [order[k] indexOfObject:d]))] atomically:NO];
				[best writeToFile:[NSString stringWithFormat:@"%s/%@-%c.rgba", out, k, (char)('A' + MIN(25, [order[k] indexOfObject:best]))] atomically:NO];
			}
		}
	}
	printf("icostress: %d pictures, %d damaged, %d slightly different, %d not drawn, %.1f s (HM_FETCH_ORDER=%s)\n", total, bad, slight, none, sec, getenv("HM_FETCH_ORDER") ?: "default");
	return 0;
}
