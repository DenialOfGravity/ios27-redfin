/* Draws the kernel's boot fish on the PC: cc -o t tools/tests/bootfish-render.c && ./t OUTDIR -> frame0..3.ppm */
#include <stdio.h>
#include <stdlib.h>
#include "../../xnu/src/bsd/dev/sweet_bootfish_art.h"
int main(int argc, char **argv)
{
	uint32_t *fb = malloc(1080 * 2340 * 4);
	for (int i = 0; i < 1080 * 2340; i++)
		fb[i] = 0xff000000U;
	int at[BOOTFISH_CELLS] = { 0 };
	for (int n = 0; n < 2 * BOOTFISH_FRAMES; n++) {         /* second round: leftovers of the first would show */
		for (int i = 0; i < BOOTFISH_CELLS; i++) {
			int to = bootfish_dy[n % BOOTFISH_FRAMES][i];
			bootfish_cell(fb, 1080, i, at[i], to);
			at[i] = to;
		}
		char name[512];
		snprintf(name, sizeof(name), "%s/frame%d.ppm", argc > 1 ? argv[1] : ".", n % BOOTFISH_FRAMES);
		FILE *o = fopen(name, "wb");
		fprintf(o, "P6\n1080 400\n255\n");
		for (int i = 900 * 1080; i < 1300 * 1080; i++) {
			fputc(fb[i] >> 16, o); fputc(fb[i] >> 8, o); fputc(fb[i], o);
		}
		fclose(o);
	}
	return 0;
}
