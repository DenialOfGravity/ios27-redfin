/*
 * The boot fish: glyphs, colours and place are those of shim/bootscreen.c, which draws the still picture this
 * animates. Plain C without kernel headers so that tools/tests/bootfish-render.c can draw it on the PC.
 */
#ifndef _SWEET_BOOTFISH_ART_H_
#define _SWEET_BOOTFISH_ART_H_
#include <stdint.h>

#define BOOTFISH_CELLS  7
#define BOOTFISH_FRAMES 4
#define BOOTFISH_S      8                                       /* 64 x 128 pixel cells */
#define BOOTFISH_X      ((1080 - BOOTFISH_CELLS * 8 * BOOTFISH_S) / 2)
#define BOOTFISH_Y      1010

static const uint8_t bootfish_glyph[4][16] = {
	{ 0, 0, 0, 0x60, 0x30, 0x18, 0x0c, 0x06, 0x0c, 0x18, 0x30, 0x60 },              /* > */
	{ 0, 0, 0, 0x06, 0x0c, 0x18, 0x30, 0x60, 0x30, 0x18, 0x0c, 0x06 },              /* < */
	{ 0, 0, 0x0c, 0x18, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x18, 0x0c },           /* ( */
	{ 0, 0, 0, 0, 0, 0x7c, 0xc6, 0xc6, 0xc6, 0xc6, 0xc6, 0x7c },                    /* o */
};
static const uint8_t bootfish_row[BOOTFISH_CELLS] = { 0, 1, 2, 2, 2, 3, 0 };    /* ><(((o> */

/* Pixels each cell sits below its place: a wave from the head (which barely bobs) to the tail. */
static const int8_t bootfish_dy[BOOTFISH_FRAMES][BOOTFISH_CELLS] = {
	{   0,   0,   6,   6,   3,  0,  0 },
	{  18,  13,   6,   0,  -3, -4, -4 },
	{   0,   0,  -6,  -6,  -3,  0,  0 },
	{ -18, -13,  -6,   0,   3,  4,  4 },
};

/* Moves cell i from offset `from` to offset `to`; every pixel is written once, so nothing flickers. */
static inline void
bootfish_cell(volatile uint32_t *fb, uint32_t stride_px, int i, int from, int to)
{
	const uint8_t *g = bootfish_glyph[bootfish_row[i]];
	uint32_t fg = i < 2 ? 0xffff3b30U : 0xffff9f8fU;
	int top = from < to ? from : to, bottom = (from > to ? from : to) + 16 * BOOTFISH_S;

	for (int y = top; y < bottom; y++) {
		volatile uint32_t *line = fb + (uint32_t)(BOOTFISH_Y + y) * stride_px + BOOTFISH_X + i * 8 * BOOTFISH_S;
		int gy = y - to;
		uint8_t bits = gy >= 0 && gy < 16 * BOOTFISH_S ? g[gy / BOOTFISH_S] : 0;
		for (int x = 0; x < 8 * BOOTFISH_S; x++) {
			line[x] = (bits & (0x80 >> (x / BOOTFISH_S))) ? fg : 0xff000000U;
		}
	}
}
#endif
