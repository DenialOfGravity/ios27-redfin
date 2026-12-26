/*
 * sweetfpcd — automatic FairPlay decrypt daemon for iOS 27.3 App Store installs.
 *
 * installd leaves App Store downloads encrypted (LC_ENCRYPTION_INFO_64
 * cryptid=1, SC_Info sinf + supf). Stock iOS runs them only when the
 * device's FairPlay stack can produce the account keys; on this bring-up the
 * owner's account key lives at /var/local/lib/sweetfp/cred.bin (SFPD_CRED),
 * and sweetfpdecrypt's embedded port (swept from the staged iOS 16 arm64
 * binary) decrypts them.
 *
 * The daemon polls /var/containers/Bundle/Application/ (SFPD_ROOT), walking
 * every UUID tree; any Mach-O still carrying cryptid=1 is decrypted via
 * the embedded sweetfpdecrypt engine. Each decrypted binary is replaced with
 * a fresh vnode (temp copy in the same directory + rename, mode/owner
 * preserved): XNU caches a vnode's code signature, so an in-place overwrite
 * of an installed binary makes the next exec die with CS_INVALID.
 *
 * launchd job org.iosonpixel.sweetfpw: RunAtLoad + KeepAlive
 * {SuccessfulExit: false} (iOS 27.3 launchd ignores KeepAlive.PathState
 * without RunAtLoad — phone/store/org.iosonpixel.sapd.plist pattern).
 *
 * Env: SFPD_CRED (default /var/local/lib/sweetfp/cred.bin),
 *      SFPD_ROOT (default /var/containers/Bundle/Application),
 *      SFPD_INTERVAL seconds (default 5). --once: single pass, no loop.
 */
#define SFD_NO_MAIN 1
#include "sweetfp.c"

#include <stdlib.h>
#include <string.h>

static uint64_t scan_root(const char *root) {
	uint64_t before = g_pages;
	DIR *d = opendir(root);
	if (!d) {
		fprintf(stderr, "sweetfpcd: opendir %s: %s\n", root, strerror(errno));
		return 0;
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		const char *nm = de->d_name;
		if (nm[0] == '.') continue;
		char path[4096];
		snprintf(path, sizeof(path), "%s/%s", root, nm);
		struct stat st;
		if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		walk(path); /* recurses; SC_Info dirs trigger decrypt_one */
	}
	closedir(d);
	return g_pages - before;
}

int main(int argc, char **argv) {
	int once = 0;
	for (int i = 1; i < argc; i++)
		if (strcmp(argv[i], "--once") == 0) once = 1;

	const char *credp = getenv("SFPD_CRED");
	if (!credp || !*credp) credp = "/var/local/lib/sweetfp/cred.bin";
	uint64_t csz = 0;
	uint8_t *cred = readfile(credp, &csz);
	if (!cred || csz != 16) {
		fprintf(stderr, "sweetfpcd: credential %s missing or not 16 bytes\n", credp);
		return 2;
	}
	g_cred = cred;

	const char *root = getenv("SFPD_ROOT");
	if (!root || !*root) root = "/var/containers/Bundle/Application";
	int interval = 5;
	const char *iv = getenv("SFPD_INTERVAL");
	if (iv && *iv) interval = atoi(iv);
	if (interval < 1) interval = 1;

	printf("sweetfpcd: root=%s cred=%s interval=%ds\n", root, credp, interval);
	fflush(stdout);
	for (;;) {
		uint32_t reh_before = g_rehashed;
		uint64_t pages = scan_root(root);
		uint32_t reh = g_rehashed - reh_before;
		if (pages > 0 || reh > 0) {
			printf("sweetfpcd: decrypted %llu pages, rehashed %u binaries (total pages=%llu rehashed=%u errors=%u)\n",
			       (unsigned long long)pages, reh, (unsigned long long)g_pages, g_rehashed, g_err);
			fflush(stdout);
		}
		if (once) break;
		sleep((unsigned)interval);
	}
	return 0;
}