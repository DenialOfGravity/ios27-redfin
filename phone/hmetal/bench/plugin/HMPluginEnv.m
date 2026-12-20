/*
 * HMPluginEnv.m — standalone /var/local/hmetal/env, persistent stage-cache,
 * CoreAnimation deep-FB/compression prefs, and luma-boost loader inside HakiosMetal.bundle.
 *
 * Removes any dependency on SweetMetal2.bundle (m2shim.m) / sweetmtl=2 so direct
 * HakiosMetal loading (sweetmtl=3) configures every process identically.
 */
#import "HMPluginInternal.h"
#include "hm_env_parse.h"
#include <dispatch/dispatch.h>

#ifndef HM_ENV_ROOT
#define HM_ENV_ROOT "/var/local/hmetal"
#endif

static volatile int g_hm_luma_boost = 0;

int
hm_plugin_luma_boost(void)
{
	return g_hm_luma_boost;
}

static void
hm_env_apply_ca_prefs_objc(const char *progname, int set, char *did, size_t did_cap)
{
	static const char *const names[3] = {
		"CAEnableDeepFramebuffer",
		"CAEnableFramebufferCompression",
		"CAEnableIOSurfaceCompression",
	};
	NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
	NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
	NSDictionary *cur = [d volatileDomainForName:NSArgumentDomain];
	NSMutableDictionary *args = [NSMutableDictionary dictionaryWithDictionary:(cur != nil ? cur : @{})];
	const bool bbd = progname != NULL && strcmp(progname, "backboardd") == 0;
	int removed = 0;
	int kept = 0;

	for (int i = 0; i < 3; i++) {
		CFStringRef key = CFStringCreateWithCString(NULL, names[i], kCFStringEncodingUTF8);
		CFPropertyListRef stale = CFPreferencesCopyValue(key, kCFPreferencesCurrentApplication,
		                                                 kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
		/*
		 * QuartzCore reads CAEnableDeepFramebuffer once during AppleDisplay creation before Metal loads,
		 * so backboardd persists false when HM_CA_DEEP_FB=0 (default) and deletes it when HM_CA_DEEP_FB=1.
		 * All other keys/processes stay strictly in the volatile NSArgumentDomain.
		 */
		if (i == 0 && bbd) {
			const bool isfalse = stale != NULL && CFGetTypeID(stale) == CFBooleanGetTypeID() &&
			                     !CFBooleanGetValue((CFBooleanRef)stale);
			if (set & 1) {
				if (!isfalse) {
					CFPreferencesSetAppValue(key, kCFBooleanFalse, kCFPreferencesCurrentApplication);
					removed |= 8;
				}
				kept = 1;
			} else if (stale != NULL) {
				CFPreferencesSetAppValue(key, NULL, kCFPreferencesCurrentApplication);
				removed |= 1;
			}
			if (stale != NULL) CFRelease(stale);
			if (set & 1) [args setObject:@NO forKey:(NSString *)key];
			else [args removeObjectForKey:(NSString *)key];
			CFRelease(key);
			continue;
		}
		if (stale != NULL) {
			CFRelease(stale);
			CFPreferencesSetAppValue(key, NULL, kCFPreferencesCurrentApplication);
			removed |= 1 << i;
		}
		if (set & (1 << i)) [args setObject:@NO forKey:(NSString *)key];
		else [args removeObjectForKey:(NSString *)key];
		CFRelease(key);
	}
	if (removed) CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
	[d setVolatileDomain:args forName:NSArgumentDomain];
	if (did != NULL && did_cap > 0) {
		snprintf(did, did_cap, "%s%s%s",
		         (removed & 8) ? ", deep=false persisted for next backboardd start" : "",
		         (!(removed & 8) && kept) ? ", deep=false persisted" : "",
		         (removed & 7) ? ", cleared stale persisted pref" : "");
	}
	[pool release];
}

static void
hm_env_luma_apply(int on)
{
	static void (*set_opt)(int, uint8_t);
	static int (*get_opt)(int);
	static int applied = -1;

	g_hm_luma_boost = on;
	if (on == applied) return;
	applied = on;
	if (set_opt == NULL) set_opt = (void (*)(int, uint8_t))dlsym(RTLD_DEFAULT, "CASetDebugOption");
	if (get_opt == NULL) get_opt = (int (*)(int))dlsym(RTLD_DEFAULT, "CAGetDebugOption");
	if (set_opt == NULL) return;
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		set_opt(91, (uint8_t)(on ? 0 : 1));
		hm_print("luma: boost %s (CASetDebugOption 91 -> %d, readback %d)\n",
		         on ? "on" : "off", on ? 0 : 1, get_opt != NULL ? get_opt(91) : -1);
	});
}

static void
hm_env_backdrop_scale_apply(void)
{
	const char *e = getenv("CA_BACKDROP_SCALE");
	if (e == NULL || e[0] == '\0') return;

	char *end = NULL;
	const float val = strtof(e, &end);
	if (end == e || val < 0.0f) {
		hm_print("backdrop-scale: ignored invalid CA_BACKDROP_SCALE=%s\n", e);
		return;
	}
	void (*set_val)(uint32_t, float) = (void (*)(uint32_t, float))dlsym(RTLD_DEFAULT, "CASetDebugValueFloat");
	float (*get_val)(uint32_t) = (float (*)(uint32_t))dlsym(RTLD_DEFAULT, "CAGetDebugValueFloat");
	if (set_val == NULL) {
		hm_print("backdrop-scale: CASetDebugValueFloat symbol not found (CA_BACKDROP_SCALE=%s)\n", e);
		return;
	}
	char *raw_copy = strdup(e);
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		set_val(3u, val);
		const float rb = get_val != NULL ? get_val(3u) : -1.0f;
		hm_print("backdrop-scale: CA_BACKDROP_SCALE=%s (CASetDebugValueFloat 3 -> %.2f, readback %.2f)\n",
		         raw_copy != NULL ? raw_copy : "?", val, rb);
		free(raw_copy);
	});
}

static void
hm_env_disable_throttle_apply(void)
{
	const char *e = getenv("CA_DISABLE_THROTTLE");
	if (e == NULL || e[0] == '\0') return;

	char *end = NULL;
	const long val = strtol(e, &end, 10);
	if (end == e || (val != 0 && val != 1)) {
		hm_print("disable-throttle: ignored invalid CA_DISABLE_THROTTLE=%s\n", e);
		return;
	}
	void (*set_opt)(int, uint8_t) = (void (*)(int, uint8_t))dlsym(RTLD_DEFAULT, "CASetDebugOption");
	int (*get_opt)(int) = (int (*)(int))dlsym(RTLD_DEFAULT, "CAGetDebugOption");
	if (set_opt == NULL) {
		hm_print("disable-throttle: CASetDebugOption symbol not found (CA_DISABLE_THROTTLE=%s)\n", e);
		return;
	}
	char *raw_copy = strdup(e);
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		set_opt(216, (uint8_t)val);
		const int rb = get_opt != NULL ? get_opt(216) : -1;
		hm_print("disable-throttle: CA_DISABLE_THROTTLE=%s (CASetDebugOption 216 -> %ld, readback %d)\n",
		         raw_copy != NULL ? raw_copy : "?", val, rb);
		free(raw_copy);
	});
}

static void
hm_env_luma_watch_start(const char *luma_path_in)
{
	static dispatch_source_t timer;
	char *path_copy = strdup(luma_path_in);
	if (path_copy == NULL) return;

	hm_env_luma_apply(hm_env_read_luma_file(path_copy));
	timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
	                               dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
	if (timer == NULL) {
		free(path_copy);
		return;
	}
	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
	                          2 * NSEC_PER_SEC, NSEC_PER_SEC / 2);
	dispatch_source_set_event_handler(timer, ^{
		hm_env_luma_apply(hm_env_read_luma_file(path_copy));
	});
	dispatch_resume(timer);
}

void
hm_plugin_env_init(const char *progname)
{
	static dispatch_once_t once;
	const char *name = (progname != NULL && progname[0] != '\0') ? progname : getprogname();
	if (name == NULL || name[0] == '\0') name = "?";

	dispatch_once(&once, ^{
		/* If m2shim already prepared this process, avoid repeating env/CA-pref/timer setup. */
		const char *knob = getenv("HM_LUMA_KNOB");
		if (knob != NULL && knob[0] != '\0') {
			volatile int *p = (volatile int *)(uintptr_t)strtoull(knob, NULL, 16);
			if (p != NULL) g_hm_luma_boost = *p;
			return;
		}

		char user_cache[PATH_MAX];
		size_t n = confstr(_CS_DARWIN_USER_CACHE_DIR, user_cache, sizeof(user_cache));
		if (n == 0 || n > sizeof(user_cache) || user_cache[0] == '\0') {
			hm_env_copy(user_cache, sizeof(user_cache), "/private/var/tmp/");
		}

		struct hm_env_stats stats;
		int ca_bits = 0;
		int luma = 0;
		char env_used[PATH_MAX];
		hm_env_prepare_process(HM_ENV_ROOT, name, user_cache, (unsigned)getuid(),
		                       &stats, &ca_bits, &luma, env_used, sizeof(env_used));
		g_hm_luma_boost = luma;

		char ca_note[160] = "";
		hm_env_apply_ca_prefs_objc(name, ca_bits, ca_note, sizeof(ca_note));

		if (strcmp(name, "backboardd") == 0) {
			char luma_path[PATH_MAX];
			snprintf(luma_path, sizeof(luma_path), "%s/luma-boost", HM_ENV_ROOT);
			hm_env_luma_watch_start(luma_path);
			hm_env_backdrop_scale_apply();
			hm_env_disable_throttle_apply();
		}

		const char *cache_env = getenv("HAKIOS_METAL_CACHE");
		const char *seed_env = getenv("HAKIOS_METAL_CACHE_SEED");
		hm_print("env: %s (%u applied, %u cli-kept%s); cache=%s seed=%s; CA deep=%s fbcomp=%s iosurfcomp=%s%s\n",
		         env_used[0] != '\0' ? env_used : "no env file",
		         stats.applied, stats.skipped_locked,
		         stats.rejected ? ", rejected keys seen" : "",
		         (cache_env != NULL && cache_env[0] != '\0') ? cache_env : "none",
		         (seed_env != NULL && seed_env[0] != '\0') ? seed_env : "none",
		         (ca_bits & 1) ? "false" : "CA",
		         (ca_bits & 2) ? "false" : "CA",
		         (ca_bits & 4) ? "false" : "CA",
		         ca_note);
		if (stats.rejected > 0) {
			hm_print("env: ignored %u disallowed/malformed entry(s) (last: %s)\n",
			         stats.rejected, stats.last_rejected);
		}
	});
}
