/*
 * Boot screen: a still picture. Loading takes under a second; what follows is XNU starting, which keeps its
 * text off the screen (kBootFlagsSweetQuiet) and makes the fish swim (xnu/src/bsd/dev/sweet_bootfish.c, same place
 * and glyphs) until iOS draws its first frame.
 */
#include "bootscreen.h"
#include "console.h"
#include "log.h"

#define BG	0xff000000U
#define FIN	0xffff3b30U	/* red */
#define BODY	0xffff9f8fU

#define FISH_S	8		/* 64 x 128 pixel cells */
#define FISH_Y	1010
#define TEXT_S	3
#define TEXT_Y	1210
#define WHY_S	3
#define WHY_Y	1330
#define LOG_Y	1440
#define LOG_LINES 14

static int on;

static int length(const char *s)
{
	int n = 0;
	while (s[n])
		n++;
	return n;
}

static void centred(const char *s, int y, int scale, uint32_t fg)
{
	int n = length(s), x = (FB_W - n * 8 * scale) / 2;
	for (int i = 0; i < n; i++)
		con_glyph(x + i * 8 * scale, y, scale, s[i], fg, BG);
}

static void fish(int dead)
{
	static const char row[] = "><(((o>";
	const int n = sizeof(row) - 1, x = (FB_W - n * 8 * FISH_S) / 2;

	for (int i = 0; i < n; i++) {
		char c = dead && row[i] == 'o' ? 'x' : row[i];
		uint32_t fg = i < 2 || dead ? FIN : BODY;
		con_glyph(x + i * 8 * FISH_S, FISH_Y, FISH_S, c, fg, BG);
	}
}

void bs_start(void)
{
	con_clear(BG);
	fish(0);
	centred("ios27-redfin is booting", TEXT_Y, TEXT_S, WHITE);
	on = 1;
}

void bs_error(const char *why)
{
	if (!on)
		return;
	con_clear(BG);
	fish(1);
	centred("ios27-redfin could not boot", TEXT_Y, TEXT_S, WHITE);
	centred(why, WHY_Y, WHY_S, YELLOW);
	/* The last lines of the log. */
	unsigned start = log_len, lines = 0;
	while (start > 0 && lines <= LOG_LINES)
		if (log_buf[--start] == '\n')
			lines++;
	con_at((LOG_Y - CON_TOP) / CON_CH_H, BG);
	con_text(log_buf + start, log_len - start, WHITE);
}
