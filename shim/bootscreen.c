/*
 * Boot screen. The fish's place is the share of the kernel already copied, so
 * it is a progress bar and not a timer. Only cells that change are drawn: the
 * framebuffer is uncached and drawing must not slow the boot down.
 */
#include "bootscreen.h"
#include "console.h"
#include "log.h"

#define BG	0xff000000U
#define FIN	0xffff3b30U	/* red */
#define BODY	0xffff9f8fU
#define WATER	0xff3a6ea5U
#define DIM	0xff8e8e93U

#define COLS	27
#define FISH	7
#define ROW_Y	1130
#define ROW_S	4		/* 32 x 64 pixel cells */
#define ROW_X	((FB_W - COLS * 8 * ROW_S) / 2)
#define TEXT_S	3
#define TEXT_W	(FB_W / (8 * TEXT_S))

static char row_ch[COLS], line_ch[TEXT_W];
static uint32_t row_fg[COLS];
static int fish_at, percent = -1, dead, on;

static void cell(int col, char c, uint32_t fg)
{
	if (row_ch[col] == c && row_fg[col] == fg)
		return;
	row_ch[col] = c;
	row_fg[col] = fg;
	con_glyph(ROW_X + col * 8 * ROW_S, ROW_Y, ROW_S, c, fg, BG);
}

static void draw_row(void)
{
	static const char fish[] = "><(((o>";

	for (int c = 0; c < COLS; c++) {
		int f = c - fish_at;
		if (f >= 0 && f < FISH)
			cell(c, dead && fish[f] == 'o' ? 'x' : fish[f], f < 2 || dead ? FIN : BODY);
		else if (f < 0)
			cell(c, -f % 4 == 2 ? '~' : ' ', WATER);
		else
			cell(c, f > FISH && (COLS - c) % 2 ? '.' : ' ', DIM);
	}
}

/* Centred line; what is already on screen is kept. */
static void line(const char *s, uint32_t fg)
{
	int n = 0;
	while (n < TEXT_W && s[n])
		n++;
	int left = (TEXT_W - n) / 2;
	for (int c = 0; c < TEXT_W; c++) {
		char ch = c >= left && c < left + n ? s[c - left] : ' ';
		if (line_ch[c] == ch)
			continue;
		line_ch[c] = ch;
		con_glyph(c * 8 * TEXT_S, ROW_Y + 130, TEXT_S, ch, fg, BG);
	}
}

void bs_start(void)
{
	static const char title[] = "ios27-redfin is booting";
	const int n = sizeof(title) - 1;

	con_clear(BG);
	for (int i = 0; i < COLS; i++)
		row_ch[i] = 0;
	for (int i = 0; i < TEXT_W; i++)
		line_ch[i] = ' ';
	for (int i = 0; i < n; i++)
		con_glyph((FB_W - n * 8 * ROW_S) / 2 + i * 8 * ROW_S, ROW_Y - 160, ROW_S, title[i], WHITE, BG);
	on = 1;
	draw_row();
}

void bs_status(const char *what)
{
	if (on)
		line(what, DIM);
}

void bs_progress(uint64_t done, uint64_t total)
{
	if (!on || !total)
		return;
	int pc = (int)(done * 100 / total), at = (int)(done * (COLS - FISH) / total);
	if (pc != percent) {
		char buf[32];
		percent = pc;
		fmt_snprintf(buf, sizeof(buf), "loading kernel %3d%%", pc);
		line(buf, DIM);
	}
	if (at != fish_at) {
		fish_at = at;
		draw_row();
	}
}

void bs_error(const char *why)
{
	if (!on)
		return;
	dead = 1;
	draw_row();
	for (int c = 0; c < TEXT_W; c++)	/* repaint all of it in the new colour */
		line_ch[c] = 0;
	line(why, YELLOW);
	/* The last lines of the log, below the message. */
	unsigned start = log_len, lines = 0;
	while (start > 0 && lines < 14)
		if (log_buf[--start] == '\n')
			lines++;
	con_at((ROW_Y + 260 - CON_TOP) / CON_CH_H, BG);
	con_text(log_buf + start, log_len - start, WHITE);
}
