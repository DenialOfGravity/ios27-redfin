/*
 * PWR-21: host test of the redfin battery arithmetic (the same headers the kernel compiles).
 *   c++ -std=c++17 -Wall -Wextra -fsanitize=undefined -I xnu/src tools/tests/battery_model_test.cpp -o /tmp/t && /tmp/t
 */
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include "iokit/Kernel/arm/SweetBatteryModel.h"
#include "bsd/dev/sweet_charge_model.h"
using namespace sweetbatt;

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); puts(""); } } while (0)

static int
ocvOf(int soc, int t, bool chg)         /* inverse of socFromOcv */
{
	int lo = 2900, hi = 4500;
	while (lo < hi) {
		int m = (lo + hi) / 2;
		if (socFromOcv(m, t, chg) < soc) { lo = m + 1; } else { hi = m; }
	}
	return lo;
}

static void
tables(void)
{
	for (int t = -500; t <= 6000; t += 100) {
		for (int c = 0; c < 2; c++) {
			int last = -1;
			for (int mv = 2800; mv <= 4600; mv++) {
				int s = socFromOcv(mv, t, c);
				CHECK(s >= last && s >= 0 && s <= 10000, "t %d mv %d: %d after %d", t, mv, s, last);
				last = s;
			}
			CHECK(last == 10000, "t %d", t);
		}
	}
	int c10 = 0, prev = 100000;
	for (int mv = 107; mv <= 1840; mv++) {
		CHECK(sweet_therm_c10(mv, &c10) == 0 && c10 <= prev, "%d mV %d", mv, c10);
		prev = c10;
	}
	CHECK(sweet_therm_c10(960, &c10) == 0 && c10 == 2400, "%d", c10);
	CHECK(sweet_therm_c10(1875, &c10) && sweet_therm_c10(0, &c10), "open/short");
}

static void
policy(void)
{
	/* never above the stock limits, whatever comes in */
	srand(1);
	sweet_chg_step s;
	sweet_chg_reset(&s);
	int t = 2500, mv = 3700;
	for (int i = 0; i < 2000000; i++) {
		if (rand() % 50 == 0) { t = rand() % 8000 - 1000; }
		if (rand() % 20 == 0) { mv = 3000 + rand() % 1460; }
		bool ok = rand() % 100 != 0;
		sweet_chg_want w = sweet_chg_next(&s, ok, t, mv, rand() % 2500 - 300, rand() % 10 == 0, 2000);
		CHECK(w.fv_mv <= 4450 && w.fv_mv >= 4200 && w.ma <= 2000, "%u %u", w.fv_mv, w.ma);
		if (ok && (t < 0 || t >= 5500)) { CHECK(!w.enable, "%d", t); }
		if (ok && w.enable) {
			int row = 0;
			while (row < 5 && t >= sweet_chg_c10[row + 1]) { row++; }
			unsigned lim = 0;
			for (int k = 0; k < 6; k++) { if (sweet_chg_mv[k] == w.fv_mv) { lim = sweet_chg_ma[row][k]; } }
			CHECK(w.ma <= lim, "t %d fv %u: %u > %u", t, w.fv_mv, w.ma, lim);
		}
		if (failures > 20) { return; }
	}
	/* a whole charge at 25 C reaches the last step in order; row 46..48 C stops at 4.3 V */
	for (int hot = 0; hot < 2; hot++) {
		sweet_chg_reset(&s);
		double soc = 1000;
		int step = 0;
		bool full = false, term = false;
		int temp = hot ? 4700 : 2500;
		for (int i = 0; i < 20000 && !full; i++) {
			static double ma = 0;
			/* past the table's 100 % the resting voltage goes on to rise 12 mV per 1 % */
			double ocv = ocvOf(soc > 10000 ? 10000 : (int)soc, temp, true) + (soc > 10000 ? (soc - 10000) * .12 : 0);
			sweet_chg_want w = sweet_chg_next(&s, true, temp, (int)(ocv + ma * .13), (int)ma, term, 2000);
			CHECK(s.step >= step, "step back %d -> %d", step, s.step);
			step = s.step;
			ma = w.enable ? (w.fv_mv - ocv) / .13 : 0;
			ma = ma > w.ma ? w.ma : ma < 0 ? 0 : ma;
			term = ma < 80;
			full = term && w.final;
			soc += ma * 5 / 3600 / 4000 * 10000;
		}
		printf("charge at %d C: ends at step %d, %.1f %%, full %d\n", temp / 100, step, soc / 100, full);
		CHECK(hot ? (!full && step == 1) : (full && step == 5), "step %d", step);
	}
}

/* A cell with its own capacity, resistance, curve error and current offset, counted for a day of mixed use. */
static void
cell(const char *name, int seedErr, double cap, int curveErr, double rScale, int offset, bool reboot)
{
	Gauge g = {};
	g.capUah = 4148000;
	double soc = 8000, rest = 0, worst = 0, sum = 0;
	g.set(8000 + seedErr, seedErr ? 1500 : 200);
	int n = 0;
	bool wasChg = false;
	for (long t = 0; t < 24 * 3600; t += 5) {
		long h = t / 3600;
		int ma = h < 3 ? -350 - rand() % 500 : h < 9 ? -8 : h < 14 ? -200 - rand() % 700 : h < 15 ? 1500 : h < 20 ? -300 : -6;
		if (soc < 300 && ma < 0) { ma = -5; }
		soc += ma * 5 / 3600. / cap * 10000;
		soc = soc > 10000 ? 10000 : soc < 0 ? 0 : soc;
		if (abs(ma) > 100) { wasChg = ma > 0; rest = 0; } else { rest += 5; }
		int temp = 2500;
		double relax = rest < 600 ? (600 - rest) / 600 * 15 * (wasChg ? 1 : -1) : 0;
		int mv = (int)(ocvOf((int)soc, temp, wasChg) + curveErr + relax + ma * rbatMohm(temp) * rScale / 1000 + rand() % 5 - 2);
		int meas = ma + offset;
		g.count(meas, 5000);
		int ocv = mv - meas * rbatMohm(temp) / 1000;
		g.voltage(socFromOcv(ocv, temp, wasChg), ocvSigma(ocv, meas, (unsigned)rest, temp, wasChg));
		if (reboot && t % 7200 == 0) { int s = g.soc(), e = g.sigma + 50; g.set(s, e); }
		double err = std::fabs(g.soc() - soc) / 100;
		if (t > 9 * 3600) { worst = err > worst ? err : worst; }
		sum += err; n++;
	}
	printf("%-34s mean error %.1f %%, worst after the first rest %.1f %%\n", name, sum / n, worst);
	CHECK(worst < 8, "%s %.1f", name, worst);
}

/* A full cell under load must not get a float voltage below its own. */
static void
loaded(void)
{
	for (int ocv = 4000; ocv <= 4440; ocv += 10) {
		for (int ma = -1500; ma <= 0; ma += 100) {
			sweet_chg_step s;
			sweet_chg_reset(&s);
			sweet_chg_want w = {};
			for (int i = 0; i < 5; i++) { w = sweet_chg_next(&s, true, 2500, ocv + ma * 130 / 1000, ma, false, 2000); }
			CHECK((int)w.fv_mv >= ocv, "ocv %d %d mA: FV %u", ocv, ma, w.fv_mv);
		}
	}
}

static void
empty(void)
{
	Empty e;
	e.reset();
	/* a load dip on a half-full cell: no zero, no shutdown */
	for (int i = 0; i < 20; i++) {
		int v = e.apply(50, i % 5 ? 3700 : 3250, 3800, false);
		CHECK(v >= 1 && !e.critical, "%d", v);
	}
	e.reset();
	for (int i = 0; i < 20; i++) { CHECK(e.apply(20, 3250, 3700, false) >= 1 && !e.critical, "sag"); }
	/* a really empty one reaches 0 after 4 polls below 3300 mV, never on external power */
	e.reset();
	int last = 9;
	for (int mv = 3450; mv >= 3300; mv--) {
		int v = e.apply(8, mv, mv + 40, false);
		CHECK(v <= last && v >= 1, "%d after %d", v, last);
		last = v;
	}
	for (int i = 0; i < 4; i++) { CHECK(!e.critical, "early"); e.apply(1, 3290, 3330, false); }
	CHECK(e.critical, "critical");
	CHECK(e.apply(1, 3290, 3330, true) == 1 && !e.critical, "external");
}

int
main(void)
{
	tables();
	policy();
	loaded();
	empty();
	cell("good", 0, 4148000 / 1000., 0, 1, 0, false);
	cell("wrong seed (+20 %)", 2000, 4148, 0, 1, 0, false);
	cell("wrong seed (-20 %)", -2000, 4148, 0, 1, 0, false);
	cell("worn cell (3500 mAh)", 0, 3500, 0, 1, 0, false);
	cell("curve +12 mV", 0, 4148, 12, 1, 0, false);
	cell("resistance +25 %", 0, 4148, 0, 1.25, 0, false);
	cell("offset 5 mA, reboot every 2 h", 0, 4148, 0, 1, 5, true);
	printf("%s\n", failures ? "FAILED" : "ok");
	return failures != 0;
}
