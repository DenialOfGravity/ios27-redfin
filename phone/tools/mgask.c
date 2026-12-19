/*
 * mgask (SYS-03): what MobileGestalt answers on this phone, as an app would see it.
 *   mgask KEY...       MGCopyAnswer(KEY) per key: "KEY = <CFCopyDescription>" (or "KEY = (null)")
 * KEY is the plain name (DeviceSupportsClosedLoopHaptics, ProductType, ...) or its obfuscated form; the
 * obfuscated form of a name is base64(md5("MGCopyAnswer" NAME))[:22] (the keys of CacheExtra in
 * systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist).
 * Answers come from that cache when it is valid, so a device-tree change needs the cache moved aside first.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <stdio.h>

int
main(int argc, char **argv)
{
	void *h = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_NOW);
	CFTypeRef (*ask)(CFStringRef, CFDictionaryRef) = h ? (CFTypeRef (*)(CFStringRef, CFDictionaryRef))dlsym(h, "MGCopyAnswer") : NULL;
	if (!ask) {
		fprintf(stderr, "mgask: no MGCopyAnswer: %s\n", dlerror());
		return 1;
	}
	if (argc < 2) {
		fprintf(stderr, "usage: mgask KEY...\n");
		return 2;
	}
	for (int i = 1; i < argc; i++) {
		CFStringRef k = CFStringCreateWithCString(NULL, argv[i], kCFStringEncodingUTF8);
		if (!k) {
			fprintf(stderr, "mgask: invalid UTF-8 key\n");
			return 2;
		}
		CFTypeRef v = ask(k, NULL);
		char buf[4096] = "(null)";
		if (v) {
			CFStringRef d = CFCopyDescription(v);
			if (d) {
				if (!CFStringGetCString(d, buf, sizeof(buf), kCFStringEncodingUTF8))
					snprintf(buf, sizeof(buf), "(unprintable)");
				CFRelease(d);
			}
			CFRelease(v);
		}
		printf("%s = %s\n", argv[i], buf);
		CFRelease(k);
	}
	return 0;
}
