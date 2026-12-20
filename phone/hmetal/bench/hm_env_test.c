/*
 * hm_env_test.c — host unit tests for HakiosMetal.bundle's standalone
 * HMPluginEnv loader (plugin/hm_env_parse.h).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "hm_env_parse.h"

static int g_fails = 0;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		g_fails++; \
	} \
} while (0)

static void
check_env_at(int line, const char *k, const char *want)
{
	const char *v = getenv(k);
	if (want == NULL) {
		if (v != NULL) {
			fprintf(stderr, "FAIL %s:%d: getenv(%s) = \"%s\", expected NULL\n", __FILE__, line, k, v);
			g_fails++;
		}
	} else if (v == NULL || strcmp(v, want) != 0) {
		fprintf(stderr, "FAIL %s:%d: getenv(%s) = \"%s\", expected \"%s\"\n", __FILE__, line, k, v ? v : "(null)", want);
		g_fails++;
	}
}

#define CHECK_ENV(k, want) check_env_at(__LINE__, (k), (want))

static void
clear_hm_env(void)
{
	char keys[256][64];
	size_t n = 0;
	if (environ != NULL) {
		for (char **ep = environ; *ep != NULL && n < 256; ep++) {
			const char *e = *ep;
			if (strncmp(e, "HM_", 3) == 0 || strncmp(e, "HAKIOS_METAL_", 13) == 0 || strncmp(e, "CA_", 3) == 0 || strncmp(e, "RB_", 3) == 0) {
				const char *eq = strchr(e, '=');
				if (eq != NULL && (size_t)(eq - e) < sizeof(keys[0])) {
					memcpy(keys[n], e, (size_t)(eq - e));
					keys[n][eq - e] = '\0';
					n++;
				}
			}
		}
	}
	for (size_t i = 0; i < n; i++) {
		unsetenv(keys[i]);
	}
}

static void
write_file(const char *dir, const char *rel, const char *body)
{
	char p[PATH_MAX];
	snprintf(p, sizeof(p), "%s/%s", dir, rel);
	FILE *f = fopen(p, "w");
	CHECK(f != NULL);
	if (f != NULL) {
		fputs(body, f);
		fclose(f);
	}
}

int
main(void)
{
	char root_tpl[] = "/tmp/hm-env-test-XXXXXX";
	char *root = mkdtemp(root_tpl);
	CHECK(root != NULL);
	if (root == NULL) return 1;

	char ucache[PATH_MAX], ca_dir[PATH_MAX], cache_dir[PATH_MAX], seed_dir[PATH_MAX];
	snprintf(ucache, sizeof(ucache), "%s/ucache", root);
	snprintf(ca_dir, sizeof(ca_dir), "%s/ca", root);
	snprintf(cache_dir, sizeof(cache_dir), "%s/cache", root);
	snprintf(seed_dir, sizeof(seed_dir), "%s/cache-seed", root);
	CHECK(mkdir(ucache, 0700) == 0);
	CHECK(mkdir(ca_dir, 0700) == 0);
	CHECK(mkdir(seed_dir, 0755) == 0);

	/* 1. Key allowlist & process target matching */
	CHECK(hm_env_key_allowed("HM_UBWC_DISPLAY"));
	CHECK(hm_env_key_allowed("HAKIOS_METAL_CACHE"));
	CHECK(hm_env_key_allowed("CA_DISABLE_FRAMEBUFFER_COMPRESSION"));
	CHECK(hm_env_key_allowed("RB_USE_HEAPS"));
	CHECK(!hm_env_key_allowed("HM_"));
	CHECK(!hm_env_key_allowed("CA_"));
	CHECK(!hm_env_key_allowed("RB_"));
	CHECK(!hm_env_key_allowed("HAKIOS_METAL_"));
	CHECK(!hm_env_key_allowed("PATH"));
	CHECK(!hm_env_key_allowed("DYLD_INSERT_LIBRARIES"));
	CHECK(!hm_env_key_allowed("HM_BAD-KEY"));

	CHECK(hm_env_target_matches("*", "backboardd"));
	CHECK(hm_env_target_matches("*", "Photos"));
	CHECK(hm_env_target_matches("Photos,MobileSlideShow", "Photos"));
	CHECK(hm_env_target_matches("Photos,MobileSlideShow", "MobileSlideShow"));
	CHECK(hm_env_target_matches(" Photos , MobileSlideShow ", "MobileSlideShow"));
	CHECK(!hm_env_target_matches("Photos,MobileSlideShow", "Maps"));

	/* 2. ca/env fallback, scoping, intra-file override, disallowed keys, and read-only shared cache */
	CHECK(mkdir(cache_dir, 0555) == 0); /* read-only shared cache -> process uses ucache + seeds off cache:cache-seed */
	write_file(root, "ca/env",
		"  # comment with leading spaces\r\n"
		"*:HM_POOL_LOG=30\r\n"
		"*:HM_PREWARM=0\n"
		"HM_PREWARM=1\n"
		"HM_DEFER=1\n"
		"backboardd:HM_SPEC_ASYNC=1\n"
		"Photos,MobileSlideShow:HM_GMEM=auto,128\n"
		"com.apple.WebKit.GPU:HM_RT_CACHE=24\n"
		"PATH=/evil\n"
		"DYLD_INSERT_LIBRARIES=/evil.dylib\n"
		"MALFORMED_NO_EQUALS\n"
		"HM_XR10=1\n");

	clear_hm_env();
	struct hm_env_stats st;
	int ca_bits = 0, luma = -1;
	char used[PATH_MAX];
	hm_env_prepare_process(root, "Photos", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
	CHECK(strstr(used, "/ca/env") != NULL);
	CHECK_ENV("HM_POOL_LOG", "30");
	CHECK_ENV("HM_PREWARM", "0");
	CHECK_ENV("HM_DEFER", NULL);
	CHECK_ENV("HM_SPEC_ASYNC", NULL);
	CHECK_ENV("HM_GMEM", "auto,128");
	CHECK_ENV("HM_RT_CACHE", NULL);
	CHECK_ENV("HM_XR10", "0"); /* forced off without HM_XR10_ALLOW=1 */
	CHECK_ENV("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1");
	CHECK_ENV("HAKIOS_METAL_LISTING", "0");
	CHECK(ca_bits == 7);
	CHECK(luma == 0);
	/* note: non-backboardd skipped plain PATH/DYLD/MALFORMED lines before key check */
	if (geteuid() != 0) {
		char want_own[PATH_MAX], want_seed[2 * PATH_MAX];
		snprintf(want_own, sizeof(want_own), "%s/hakios-metal-cache", ucache);
		snprintf(want_seed, sizeof(want_seed), "%s:%s", cache_dir, seed_dir);
		CHECK_ENV("HAKIOS_METAL_CACHE", want_own);
		CHECK_ENV("HAKIOS_METAL_CACHE_SEED", want_seed);
	}

	/* 3. Now make shared cache writable + add root/env (which takes precedence over ca/env) + test backboardd */
	CHECK(chmod(cache_dir, 01777) == 0);
	write_file(root, "env",
		"*:HM_PREWARM=0\n"
		"HM_PREWARM=1\n"
		"HM_UBWC_DISPLAY=1\n"
		"backboardd:HM_RT_CACHE=32\n"
		"backboardd:HM_SPEC_ASYNC=1\n"
		"PATH=/evil\n"
		"DYLD_INSERT_LIBRARIES=/evil.dylib\n"
		"HM_NO_EQUALS\n"
		"HM_XR10=1\n");
	write_file(root, "luma-boost", "1\n");

	clear_hm_env();
	setenv("HM_RT_CACHE", "99", 1); /* pre-existing CLI env must win over backboardd:HM_RT_CACHE=32 */
	hm_env_prepare_process(root, "backboardd", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
	CHECK(strstr(used, "/ca/env") == NULL && strstr(used, "/env") != NULL);
	CHECK_ENV("HM_PREWARM", "1");       /* intra-file override of *:HM_PREWARM=0 */
	CHECK_ENV("HM_UBWC_DISPLAY", "1");
	CHECK_ENV("HM_SPEC_ASYNC", "1");
	CHECK_ENV("HM_RT_CACHE", "99");     /* CLI override preserved */
	CHECK_ENV("HM_XR10", "0");          /* still forced off without HM_XR10_ALLOW=1 */
	CHECK_ENV("HAKIOS_METAL_CACHE", cache_dir);
	CHECK_ENV("HAKIOS_METAL_CACHE_SEED", seed_dir);
	CHECK(st.skipped_locked == 1);
	CHECK(st.rejected == 3);
	CHECK(luma == 1);

	/* 4. HM_XR10_ALLOW=1 & HM_CA_* toggles */
	write_file(root, "env",
		"HM_XR10=1\n"
		"HM_XR10_ALLOW=1\n"
		"HM_CA_DEEP_FB=1\n"
		"*:HM_CA_FB_COMPRESSION=1\n");
	write_file(root, "luma-boost", "0\n");
	clear_hm_env();
	hm_env_prepare_process(root, "backboardd", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
	CHECK_ENV("HM_XR10", "1");
	CHECK_ENV("CA_DISABLE_FRAMEBUFFER_COMPRESSION", NULL);
	CHECK(ca_bits == 4); /* only bit 2 (IOSurface compression) stays false */
	CHECK(luma == 0);

	/* 5. Parse the real hm-env.default shipped in the repo with 0 rejections across target processes */
	if (access("hm-env.default", R_OK) == 0) {
		char cp_cmd[PATH_MAX + 64];
		snprintf(cp_cmd, sizeof(cp_cmd), "cp hm-env.default %s/env", root);
		CHECK(system(cp_cmd) == 0);

		clear_hm_env();
		hm_env_prepare_process(root, "backboardd", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
		CHECK(st.rejected == 0);
		CHECK_ENV("HM_PREWARM", "1");
		CHECK_ENV("HM_UBWC_DISPLAY", "1");
		CHECK_ENV("HM_DEFER", "1");
		CHECK_ENV("HM_SPEC_ASYNC", "1");
		CHECK_ENV("HM_UBWC_RT", "1");
		CHECK_ENV("HM_UBWC_ZERO", "12288");
		CHECK_ENV("HM_RT_CACHE", "32");
		CHECK_ENV("HM_FETCH_LIGHT", "1");
		CHECK_ENV("HM_FETCH_ORDER", "3");
		CHECK_ENV("HM_BARRIER_LIGHT", "1");
		CHECK_ENV("HM_CLEAR_DCE", "2");
		CHECK_ENV("HM_CULL", "3");
		CHECK(ca_bits == 7);

		clear_hm_env();
		hm_env_prepare_process(root, "Maps", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
		CHECK(st.rejected == 0);
		CHECK_ENV("HM_PREWARM", "0");
		CHECK_ENV("HM_UBWC_DISPLAY", NULL);
		CHECK_ENV("HM_GMEM", "auto,128");
		CHECK_ENV("HM_GMEM_DEPTH", "1");
		CHECK_ENV("HM_RT_CACHE", "64");

		clear_hm_env();
		hm_env_prepare_process(root, "Photos", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
		CHECK(st.rejected == 0);
		CHECK_ENV("HM_GMEM", "auto,128");
		CHECK_ENV("HM_GMEM_DEPTH", "1");

		clear_hm_env();
		hm_env_prepare_process(root, "com.apple.WebKit.GPU", ucache, 501, &st, &ca_bits, &luma, used, sizeof(used));
		CHECK(st.rejected == 0);
		CHECK_ENV("HM_RT_CACHE", "24");
	}

	char rm_cmd[PATH_MAX + 32];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", root);
	(void)!system(rm_cmd);

	printf("hm_env_test: %s (%d failures)\n", g_fails ? "FAILED" : "ok", g_fails);
	return g_fails != 0;
}
