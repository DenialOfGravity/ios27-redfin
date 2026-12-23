/*
 * PWR-21: charge policy of the redfin cell as pure functions, shared by sweet_charger.c and
 * tools/tests/battery_model_test.cpp. Temperatures in centi-degC, current into the battery positive.
 */
#ifndef SWEET_CHARGE_MODEL_H
#define SWEET_CHARGE_MODEL_H
#include <stdint.h>
#include <stdbool.h>

/*
 * Battery thermistor: mV on the 1875 mV ratiometric scale at -40, -38 .. 98 C (Linux qcom-vadc-common.c
 * adcmap_batt_therm_100k, GPL-2.0, values only).
 */
static const uint16_t sweet_therm_mv[] = {
	1840, 1835, 1828, 1821, 1813, 1803, 1793, 1781, 1768, 1753, 1737, 1719, 1700, 1679,
	1655, 1630, 1603, 1574, 1543, 1510, 1475, 1438, 1400, 1360, 1318, 1276, 1232, 1187,
	1142, 1097, 1051, 1005, 960, 915, 871, 828, 786, 745, 705, 666, 629, 594,
	560, 527, 497, 467, 439, 413, 388, 365, 343, 322, 302, 284, 267, 251,
	235, 221, 208, 195, 184, 173, 163, 153, 144, 136, 128, 120, 114, 107,
};
#define SWEET_THERM_N ((int)(sizeof(sweet_therm_mv) / sizeof(sweet_therm_mv[0])))

/* 0 = ok; -1 = outside the table (open or shorted thermistor). */
static inline int
sweet_therm_c10(int mv, int *c10)
{
	if (mv > sweet_therm_mv[0] || mv < sweet_therm_mv[SWEET_THERM_N - 1]) {
		return -1;
	}
	int i = 1;
	while (mv < sweet_therm_mv[i]) {
		i++;
	}
	int hi = sweet_therm_mv[i - 1], lo = sweet_therm_mv[i];
	*c10 = -4000 + (i - 1) * 200 + (hi - mv) * 200 / (hi - lo);
	return 0;
}

/*
 * Charge limits of the stock device tree (google,battery: chg-temp-limits, chg-cv-limits, chg-cc-limits in % of
 * 4000 mAh): current by temperature row and voltage step. 0 = no charging there; so is anything outside 0..55 C.
 */
#define SWEET_CHG_ROWS  6
#define SWEET_CHG_STEPS 6
static const int sweet_chg_c10[SWEET_CHG_ROWS + 1] = { 0, 1000, 2000, 4200, 4600, 4800, 5500 };
static const uint16_t sweet_chg_mv[SWEET_CHG_STEPS] = { 4200, 4300, 4390, 4410, 4430, 4450 };
static const uint16_t sweet_chg_ma[SWEET_CHG_ROWS][SWEET_CHG_STEPS] = {
	{ 1200,  400,    0,    0,   0,   0 },   /*  0..10 C */
	{ 2000, 1200, 1200, 1200, 600, 120 },   /* 10..20 C */
	{ 4000, 2800, 2040, 1200, 600, 120 },   /* 20..42 C */
	{ 3200, 2000, 2000, 1200, 600, 120 },   /* 42..46 C */
	{ 2000, 2000,    0,    0,   0,   0 },   /* 46..48 C */
	{ 1200,    0,    0,    0,   0,   0 },   /* 48..55 C */
};

/*
 * Temperature row, -1 = do not charge. A stricter row applies at once; going back toward 20..42 C needs 1 C of
 * margin, so a cell sitting on a limit does not toggle. `last` = the row in use, -2 = none yet.
 */
static inline int
sweet_chg_row(int c10, int last)
{
	if (c10 < sweet_chg_c10[0] || c10 >= sweet_chg_c10[SWEET_CHG_ROWS]) {
		return -1;
	}
	int row = 0;
	while (row < SWEET_CHG_ROWS - 1 && c10 >= sweet_chg_c10[row + 1]) {
		row++;
	}
	if (last == -1 && (c10 < sweet_chg_c10[0] + 100 || c10 >= sweet_chg_c10[SWEET_CHG_ROWS] - 100)) {
		return -1;
	}
	if (last >= 0 && last < row && row <= 2 && c10 < sweet_chg_c10[row] + 100) {
		return row - 1;
	}
	if (last > row && row >= 2 && c10 >= sweet_chg_c10[row + 1] - 100) {
		return row + 1;
	}
	return row;
}

struct sweet_chg_step {
	int row;                /* -2 = none yet */
	int step;               /* voltage step, -1 = none yet */
	unsigned settle;        /* polls in a row that would allow the next step */
};

struct sweet_chg_want {
	bool enable;
	bool restart;           /* the charger ended a step that was not the last: stop and start it */
	bool final;             /* a termination now means a full battery */
	unsigned fv_mv, ma;     /* valid (safe) even with enable = false */
};

static inline void
sweet_chg_reset(struct sweet_chg_step *s)
{
	s->row = -2;
	s->step = -1;
	s->settle = 0;
}

/*
 * One poll (5 s). The step starts at the first voltage above the battery's and moves up after 3 polls within 30 mV
 * of its voltage with a current the next step allows, or when the charger terminates there. It is chosen again when
 * the temperature row changes, and when the battery has fallen 100 mV below the previous step.
 * The choice uses the voltage without the load on it (130 mOhm): a float voltage under the cell's own makes the
 * charger stand aside and the phone run from the battery with a cable in, and a full cell sags 200 mV at 1.2 A.
 * Without a temperature reading the 10..20 C row is used; the charger's own JEITA stop stays in force.
 */
static inline struct sweet_chg_want
sweet_chg_next(struct sweet_chg_step *s, bool temp_ok, int c10, int mv, int ma, bool terminated, unsigned cap_ma)
{
	struct sweet_chg_want w = { false, false, false, sweet_chg_mv[0], 0 };
	int row = temp_ok ? sweet_chg_row(c10, s->row) : 1;
	if (row != s->row) {
		s->row = row;
		s->step = -1;
	}
	if (row < 0) {
		s->step = -1;
		w.ma = 500;
		return w;
	}
	int open_mv = ma < 0 ? mv - ma * 130 / 1000 : mv;
	if (s->step < 0 || (s->step > 0 && open_mv < sweet_chg_mv[s->step - 1] - 100)) {
		s->step = 0;
		s->settle = 0;
	}
	while (s->step < SWEET_CHG_STEPS - 1 && open_mv > sweet_chg_mv[s->step] + (ma > 0 ? 15 : 0)) {
		s->step++;      /* 15 mV: the charger regulates to within that of the step it is on */
		s->settle = 0;
	}
	const uint16_t *lim = sweet_chg_ma[row];
	int next = s->step + 1;
	if (next < SWEET_CHG_STEPS && lim[next] && lim[s->step]) {
		bool near = mv >= sweet_chg_mv[s->step] - 30 && ma >= 0 && ma <= lim[next];
		s->settle = near || terminated ? s->settle + 1 : 0;
		if (s->settle >= 3) {
			s->settle = 0;
			s->step = next;
			w.restart = terminated;
		}
	}
	w.fv_mv = sweet_chg_mv[s->step];
	w.enable = lim[s->step] != 0;
	w.ma = w.enable ? lim[s->step] : 500;
	if (w.ma > cap_ma) {
		w.ma = cap_ma;
	}
	w.final = s->step == SWEET_CHG_STEPS - 1;
	return w;
}
#endif /* SWEET_CHARGE_MODEL_H */
