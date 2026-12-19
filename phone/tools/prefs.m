/*
 * prefs: read/write CFPreferences through cfprefsd (no `defaults` on iOS).
 *   prefs DOMAIN KEY                        read      (DOMAIN "-g" = global)
 *   prefs DOMAIN KEY bool|int|string VALUE  write
 *   prefs DOMAIN KEY delete
 * Acts as the mobile user (501) when run as root, which is whose preferences apps read.
 */
#import <Foundation/Foundation.h>
#include <errno.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	@autoreleasepool {
		if (argc < 3) {
			fprintf(stderr, "usage: prefs DOMAIN KEY [bool|int|string VALUE | delete]\n");
			return 2;
		}
		if (getuid() == 0) {
			if (setgid(501) != 0 || setuid(501) != 0) {
				perror("prefs: setgid/setuid");
				return 1;
			}
		}
		NSString *domStr = !strcmp(argv[1], "-g") ? nil : [NSString stringWithUTF8String:argv[1]];
		NSString *keyStr = [NSString stringWithUTF8String:argv[2]];
		if ((!strcmp(argv[1], "-g") ? NO : domStr == nil) || keyStr == nil) {
			fprintf(stderr, "prefs: invalid UTF-8 argument\n");
			return 2;
		}
		CFStringRef dom = !strcmp(argv[1], "-g") ? kCFPreferencesAnyApplication
							   : (__bridge CFStringRef)domStr;
		CFStringRef key = (__bridge CFStringRef)keyStr;
		if (argc >= 4) {
			id v = nil;
			if (!strcmp(argv[3], "delete")) {
				v = nil;
			} else if (!strcmp(argv[3], "bool")) {
				if (argc < 5) {
					fprintf(stderr, "prefs: missing bool VALUE\n");
					return 2;
				}
				v = @(!strcmp(argv[4], "1") || !strcasecmp(argv[4], "yes") || !strcasecmp(argv[4], "true"));
			} else if (!strcmp(argv[3], "int")) {
				if (argc < 5) {
					fprintf(stderr, "prefs: missing int VALUE\n");
					return 2;
				}
				char *end = NULL;
				errno = 0;
				long long iv = strtoll(argv[4], &end, 0);
				if (errno != 0 || end == argv[4] || *end != 0) {
					fprintf(stderr, "prefs: invalid int '%s'\n", argv[4]);
					return 2;
				}
				v = @(iv);
			} else if (!strcmp(argv[3], "string")) {
				if (argc < 5) {
					fprintf(stderr, "prefs: missing string VALUE\n");
					return 2;
				}
				NSString *sv = [NSString stringWithUTF8String:argv[4]];
				if (!sv) {
					fprintf(stderr, "prefs: invalid UTF-8 value\n");
					return 2;
				}
				v = sv;
			} else {
				fprintf(stderr, "prefs: unknown type '%s' (expected bool|int|string|delete)\n", argv[3]);
				return 2;
			}
			CFPreferencesSetValue(key, (__bridge CFPropertyListRef)v, dom, kCFPreferencesCurrentUser,
					      kCFPreferencesAnyHost);
			CFPreferencesSynchronize(dom, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
		}
		id cur = CFBridgingRelease(CFPreferencesCopyValue(key, dom, kCFPreferencesCurrentUser, kCFPreferencesAnyHost));
		printf("%s %s = %s\n", argv[1], argv[2], cur ? [[cur description] UTF8String] : "(unset)");
	}
	return 0;
}
