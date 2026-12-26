/*
 * runmobile — run a command as the mobile user (501) from a root shell.
 * Same setgid/setuid pattern as phone/tools/prefs.m; used by STR-01 to
 * launch decrypted App Store binaries (and their XPC peers) as mobile
 * without su/launchctl on the phone.
 * Usage: runmobile CMD [ARGS...]
 */
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: runmobile CMD [ARGS...]\n");
		return 2;
	}
	if (setgid(501) != 0 || setuid(501) != 0) {
		perror("runmobile: setgid/setuid");
		return 1;
	}
	execvp(argv[1], argv + 1);
	perror("runmobile: execvp");
	return 1;
}