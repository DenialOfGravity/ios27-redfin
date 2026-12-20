/*
 * hm_env_parse.h — standalone pure-C parser and cache/CA-pref configuration
 * for /var/local/hmetal/env, shared by HakiosMetal.bundle (HMPluginEnv.m) and
 * host unit tests (bench/hm_env_test.c).
 */
#ifndef HM_ENV_PARSE_H
#define HM_ENV_PARSE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;

#define HM_ENV_MAX_LOCKED 128
#define HM_ENV_KEY_CAP    64

struct hm_env_locked {
	size_t count;
	char keys[HM_ENV_MAX_LOCKED][HM_ENV_KEY_CAP];
};

struct hm_env_stats {
	unsigned applied;
	unsigned skipped_locked;
	unsigned rejected;
	char last_rejected[64];
};

static inline void
hm_env_copy(char *dst, size_t cap, const char *src)
{
	if (cap == 0) return;
	if (src == NULL) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static inline const char *
hm_env_first_readable(const char *a, const char *b)
{
	if (a != NULL && a[0] != '\0' && access(a, R_OK) == 0) return a;
	if (b != NULL && b[0] != '\0' && access(b, R_OK) == 0) return b;
	return NULL;
}

static inline bool
hm_env_dir_writable(const char *dir)
{
	struct stat st;
	return dir != NULL && dir[0] != '\0' && stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && access(dir, W_OK | X_OK) == 0;
}

static inline bool
hm_env_dir_readable(const char *dir)
{
	struct stat st;
	return dir != NULL && dir[0] != '\0' && stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && access(dir, R_OK | X_OK) == 0;
}

static inline bool
hm_env_key_allowed(const char *key)
{
	if (key == NULL) return false;
	size_t prefix = 0;
	if (strncmp(key, "HAKIOS_METAL_", 13) == 0) prefix = 13;
	else if (strncmp(key, "HM_", 3) == 0) prefix = 3;
	else if (strncmp(key, "CA_", 3) == 0) prefix = 3;
	else if (strncmp(key, "RB_", 3) == 0) prefix = 3;
	else return false;
	if (key[prefix] == '\0') return false;
	for (const char *p = key + prefix; *p != '\0'; p++) {
		const char c = *p;
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
		if (!ok) return false;
	}
	return true;
}

/* Match selector ("*" or comma-separated process names "Photos,MobileSlideShow") against progname. */
static inline bool
hm_env_target_matches(const char *selector, const char *progname)
{
	if (selector == NULL || progname == NULL || progname[0] == '\0') return false;
	while (*selector == ' ' || *selector == '\t') selector++;
	if (strcmp(selector, "*") == 0) return true;
	const size_t plen = strlen(progname);
	const char *p = selector;
	while (*p != '\0') {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (*p == '\0') break;
		const char *end = p;
		while (*end != '\0' && *end != ',') end++;
		const char *trim = end;
		while (trim > p && (trim[-1] == ' ' || trim[-1] == '\t')) trim--;
		if ((size_t)(trim - p) == plen && strncmp(p, progname, plen) == 0) return true;
		p = end;
	}
	return false;
}

static inline void
hm_env_snapshot_locked(struct hm_env_locked *locked)
{
	locked->count = 0;
	if (environ == NULL) return;
	for (char **ep = environ; *ep != NULL && locked->count < HM_ENV_MAX_LOCKED; ep++) {
		const char *entry = *ep;
		const char *eq = strchr(entry, '=');
		if (eq == NULL) continue;
		const size_t klen = (size_t)(eq - entry);
		if (klen == 0 || klen >= HM_ENV_KEY_CAP) continue;
		char key[HM_ENV_KEY_CAP];
		memcpy(key, entry, klen);
		key[klen] = '\0';
		if (!hm_env_key_allowed(key)) continue;
		hm_env_copy(locked->keys[locked->count++], HM_ENV_KEY_CAP, key);
	}
}

static inline bool
hm_env_is_locked(const struct hm_env_locked *locked, const char *key)
{
	if (locked == NULL || key == NULL) return false;
	for (size_t i = 0; i < locked->count; i++) {
		if (strcmp(locked->keys[i], key) == 0) return true;
	}
	return false;
}

/*
 * Parse an hmetal/env file:
 *   KEY=VALUE                 backboardd only
 *   *:KEY=VALUE               every HakiosMetal process (backboardd included)
 *   NAME[,NAME2]:KEY=VALUE    process(es) matching getprogname()
 * Pre-existing CLI env keys in `locked` are preserved, while later lines in the
 * same file override earlier lines (e.g. *:HM_PREWARM=0 then HM_PREWARM=1).
 */
static inline bool
hm_env_apply_file(const char *env_path, const char *progname, const struct hm_env_locked *locked, struct hm_env_stats *stats)
{
	if (stats != NULL) memset(stats, 0, sizeof(*stats));
	if (env_path == NULL || progname == NULL) return false;
	FILE *f = fopen(env_path, "r");
	if (f == NULL) return false;

	const bool bbd = strcmp(progname, "backboardd") == 0;
	char buf[512];
	while (fgets(buf, sizeof(buf), f) != NULL) {
		buf[strcspn(buf, "\r\n")] = '\0';
		char *line = buf;
		while (*line == ' ' || *line == '\t') line++;
		if (line[0] == '\0' || line[0] == '#') continue;

		char *eq = strchr(line, '=');
		char *colon = strchr(line, ':');
		char *key = line;
		if (colon != NULL && (eq == NULL || colon < eq)) {
			*colon = '\0';
			if (!hm_env_target_matches(line, progname)) continue;
			key = colon + 1;
			while (*key == ' ' || *key == '\t') key++;
		} else if (!bbd) {
			continue;
		}

		if (eq == NULL) {
			if (stats != NULL) {
				stats->rejected++;
				hm_env_copy(stats->last_rejected, sizeof(stats->last_rejected), key);
			}
			continue;
		}
		*eq = '\0';
		char *ktrim = eq;
		while (ktrim > key && (ktrim[-1] == ' ' || ktrim[-1] == '\t')) ktrim--;
		*ktrim = '\0';

		if (!hm_env_key_allowed(key)) {
			if (stats != NULL) {
				stats->rejected++;
				hm_env_copy(stats->last_rejected, sizeof(stats->last_rejected), key);
			}
			continue;
		}
		if (hm_env_is_locked(locked, key)) {
			if (stats != NULL) stats->skipped_locked++;
			continue;
		}
		setenv(key, eq + 1, 1);
		if (stats != NULL) stats->applied++;
	}
	fclose(f);
	return true;
}

/*
 * Bitmask of CA preferences forced to false (0 = force false, 1 = leave CA's own):
 *   bit 0 (1): CAEnableDeepFramebuffer       (HM_CA_DEEP_FB, default 0)
 *   bit 1 (2): CAEnableFramebufferCompression (HM_CA_FB_COMPRESSION, default 0)
 *   bit 2 (4): CAEnableIOSurfaceCompression  (HM_CA_IOSURFACE_COMPRESSION, default 0)
 */
static inline int
hm_env_ca_pref_bits(const struct hm_env_locked *locked)
{
	int set = 0;
	const char *e;
	if ((e = getenv("HM_CA_DEEP_FB")) == NULL || atoi(e) == 0) set |= 1;
	if ((e = getenv("HM_CA_FB_COMPRESSION")) == NULL || atoi(e) == 0) set |= 2;
	if ((e = getenv("HM_CA_IOSURFACE_COMPRESSION")) == NULL || atoi(e) == 0) set |= 4;
	if (!hm_env_is_locked(locked, "CA_DISABLE_FRAMEBUFFER_COMPRESSION")) {
		if (set & 2) setenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1", 1);
		else unsetenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION");
	}
	return set;
}

/*
 * Configure HAKIOS_METAL_CACHE and HAKIOS_METAL_CACHE_SEED:
 * - Processes that can write `shared_cache` (/var/local/hmetal/cache) use it directly
 *   and read `shared_seed` (/var/local/hmetal/cache-seed) as seed.
 * - Processes that cannot write `shared_cache` write `<user_cache_base>/hakios-metal-cache`
 *   (falling back to `/private/var/tmp/hakios-metal-cache-<uid>`) and read both
 *   `shared_cache` and `shared_seed` through HAKIOS_METAL_CACHE_SEED.
 */
static inline void
hm_env_setup_cache(const char *shared_cache, const char *shared_seed, const char *user_cache_base, unsigned uid)
{
	if (shared_cache != NULL && shared_cache[0] != '\0') {
		if (mkdir(shared_cache, 01777) == 0) {
			(void)chmod(shared_cache, 01777);
		}
	}
	if (hm_env_dir_writable(shared_cache)) {
		setenv("HAKIOS_METAL_CACHE", shared_cache, 0);
		if (hm_env_dir_readable(shared_seed)) {
			setenv("HAKIOS_METAL_CACHE_SEED", shared_seed, 0);
		}
		return;
	}

	char own[PATH_MAX];
	own[0] = '\0';
	if (user_cache_base != NULL && user_cache_base[0] != '\0') {
		const size_t n = strlen(user_cache_base);
		const bool slash = user_cache_base[n - 1] == '/';
		snprintf(own, sizeof(own), "%s%shakios-metal-cache", user_cache_base, slash ? "" : "/");
		(void)mkdir(own, 0700);
	}
	if (!hm_env_dir_writable(own)) {
		snprintf(own, sizeof(own), "/private/var/tmp/hakios-metal-cache-%u", uid);
		(void)mkdir(own, 0700);
	}
	setenv("HAKIOS_METAL_CACHE", hm_env_dir_writable(own) ? own : "", 0);

	const bool have_cache = hm_env_dir_readable(shared_cache);
	const bool have_seed = hm_env_dir_readable(shared_seed);
	if (have_cache || have_seed) {
		char seed[2 * PATH_MAX];
		if (have_cache && have_seed) snprintf(seed, sizeof(seed), "%s:%s", shared_cache, shared_seed);
		else snprintf(seed, sizeof(seed), "%s", have_cache ? shared_cache : shared_seed);
		setenv("HAKIOS_METAL_CACHE_SEED", seed, 0);
	}
}

static inline int
hm_env_read_luma_file(const char *path)
{
	if (path == NULL || path[0] == '\0') return 0;
	FILE *f = fopen(path, "r");
	if (f == NULL) return 0;
	const int c = fgetc(f);
	fclose(f);
	return c == '1' ? 1 : 0;
}

static inline void
hm_env_prepare_process(const char *hm_dir, const char *progname, const char *user_cache_base, unsigned uid,
                       struct hm_env_stats *out_stats, int *out_ca_bits, int *out_luma, char *out_env_used, size_t env_used_cap)
{
	const char *name = (progname != NULL && progname[0] != '\0') ? progname : "?";
	const bool bbd = strcmp(name, "backboardd") == 0;
	struct hm_env_locked locked;
	hm_env_snapshot_locked(&locked);

	if (!bbd && !hm_env_is_locked(&locked, "HM_PREWARM")) {
		setenv("HM_PREWARM", "0", 1);
	}

	char env0[PATH_MAX], env1[PATH_MAX], cache_dir[PATH_MAX], seed_dir[PATH_MAX], luma_path[PATH_MAX];
	snprintf(env0, sizeof(env0), "%s/env", hm_dir);
	snprintf(env1, sizeof(env1), "%s/ca/env", hm_dir);
	snprintf(cache_dir, sizeof(cache_dir), "%s/cache", hm_dir);
	snprintf(seed_dir, sizeof(seed_dir), "%s/cache-seed", hm_dir);
	snprintf(luma_path, sizeof(luma_path), "%s/luma-boost", hm_dir);

	const char *env_path = hm_env_first_readable(env0, env1);
	if (out_env_used != NULL && env_used_cap > 0) {
		hm_env_copy(out_env_used, env_used_cap, env_path != NULL ? env_path : "");
	}
	if (env_path != NULL) {
		hm_env_apply_file(env_path, name, &locked, out_stats);
	} else if (out_stats != NULL) {
		memset(out_stats, 0, sizeof(*out_stats));
	}

	const char *xr_allow = getenv("HM_XR10_ALLOW");
	if (xr_allow == NULL || atoi(xr_allow) == 0) {
		setenv("HM_XR10", "0", 1);
	}

	const int ca_bits = hm_env_ca_pref_bits(&locked);
	if (out_ca_bits != NULL) *out_ca_bits = ca_bits;

	hm_env_setup_cache(cache_dir, seed_dir, user_cache_base, uid);
	setenv("HAKIOS_METAL_LISTING", "0", 0);

	const int luma = hm_env_read_luma_file(luma_path);
	if (out_luma != NULL) *out_luma = luma;
}

#endif /* HM_ENV_PARSE_H */
