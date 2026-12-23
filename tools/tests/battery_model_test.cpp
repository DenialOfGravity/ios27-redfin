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
	Polar pol;
	pol.reset();
	double soc = 8000, rest = 0, worst = 0, sum = 0, u1 = 0, u2 = 0;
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
		/* 20 mOhm settling in 3 minutes and 30 mOhm in 25, less what rbatMohm() already counts of it */
		u1 += (ma * .020 - u1) * 5 / 180;
		u2 += (ma * .030 - u2) * 5 / 1500;
		double relax = u1 + u2 - ma * .050;
		int mv = (int)(ocvOf((int)soc, temp, wasChg) + curveErr + relax + ma * rbatMohm(temp) * rScale / 1000 + rand() % 5 - 2);
		int meas = ma + offset;
		g.count(meas, 5000);
		pol.update(meas, 5000);
		int ocv = mv - meas * rbatMohm(temp) / 1000;
		g.voltage(socFromOcv(ocv, temp, wasChg), ocvSigma(ocv, meas, pol.mv(meas), (unsigned)rest, temp, wasChg), pol.mv(meas));
		if (reboot && t % 7200 == 0) { int s = g.soc(), e = g.sigma + 50; g.set(s, e); }
		double err = std::fabs(g.soc() - soc) / 100;
		if (t > 9 * 3600) { worst = err > worst ? err : worst; }
		sum += err; n++;
	}
	printf("%-34s mean error %.1f %%, worst after the first rest %.1f %%\n", name, sum / n, worst);
	CHECK(worst < 8, "%s %.1f", name, worst);
}

/*
 * Two runs of this phone (PWR-23), as { s, mean mA since the line before, mA, resting voltage estimate, centi-C }.
 * kOwner: use, charging, then 50 minutes at 0.4 A. kLoad: 78 minutes at 1.2 A from a full charge, then rest.
 * The old rule took the voltage seconds after a current change: +4.1 % in the first, -2.9 % in the second.
 */
struct Sample { int t, mean, ma, ocv, c10; };
static const Sample kOwner[] = {
	{ 46, 2009, 2009, 4094, 3250 }, { 102, 1234, 677, 4140, 3290 }, { 167, 1091, 1381, 4120, 3279 },
	{ 582, 1728, -1556, 4302, 3270 }, { 643, -889, -602, 4214, 3300 }, { 703, -567, -572, 4205, 3329 },
	{ 950, -532, -779, 4185, 3390 }, { 1011, -939, -898, 4177, 3410 }, { 1071, -1456, -1165, 4163, 3470 },
	{ 1132, -1358, -1218, 4155, 3560 }, { 1192, -1111, -1111, 4153, 3590 }, { 1248, 725, 1495, 4108, 3490 },
	{ 1435, 1591, 1651, 4165, 3329 }, { 1500, 1664, 1574, 4186, 3279 }, { 1566, 1619, 1566, 4205, 3229 },
	{ 1697, 1233, 1217, 4232, 3120 }, { 1762, 1210, 1226, 4243, 3080 }, { 1822, 1236, 1227, 4252, 3040 },
	{ 1854, 1030, 375, 4289, 3040 }, { 1879, -420, -420, 4270, 3070 }, { 1939, -419, -412, 4250, 3030 },
	{ 2005, -387, -401, 4239, 2980 }, { 2071, -410, -404, 4232, 2920 }, { 2136, -410, -404, 4225, 2870 },
	{ 2323, -408, -404, 4210, 2750 }, { 2393, -402, -406, 4204, 2720 }, { 2464, -402, -399, 4199, 2680 },
	{ 2897, -403, -410, 4174, 2540 }, { 3018, -407, -414, 4167, 2520 }, { 3079, -420, -414, 4164, 2510 },
	{ 3139, -395, -417, 4161, 2500 }, { 3200, -444, -454, 4160, 2490 }, { 3270, -402, -406, 4155, 2480 },
	{ 3331, -419, -409, 4152, 2480 }, { 3401, -402, -404, 4149, 2470 }, { 3462, -419, -415, 4147, 2460 },
	{ 3522, -420, -405, 4143, 2460 }, { 3583, -395, -412, 4140, 2450 }, { 3648, -433, -414, 4137, 2440 },
	{ 3709, -419, -423, 4136, 2440 }, { 3961, -415, -418, 4124, 2430 }, { 4268, -418, -421, 4111, 2420 },
	{ 4329, -419, -416, 4110, 2410 }, { 4389, -420, -422, 4106, 2410 }, { 4455, -410, -411, 4105, 2410 },
	{ 4516, -444, -425, 4102, 2410 }, { 4581, -410, -405, 4099, 2410 }, { 4642, -419, -413, 4097, 2400 },
	{ 4702, -419, -414, 4094, 2400 }, { 4823, -419, -422, 4090, 2400 }, { 4884, -419, -449, 4089, 2400 },
};
static const Sample kLoad[] = {
	{ 107, 0, 0, 4434, 2650 }, { 414, -1395, -797, 4366, 2940 }, { 474, -866, -865, 4361, 2970 },
	{ 776, -1192, -1292, 4330, 3210 }, { 842, -1278, -1013, 4321, 3279 }, { 962, -1298, -1339, 4327, 3410 },
	{ 1023, -1285, -1201, 4321, 3460 }, { 1083, -1261, -1275, 4321, 3490 }, { 1149, -1301, -1450, 4321, 3540 },
	{ 1214, -1347, -1277, 4311, 3590 }, { 1280, -1255, -1309, 4310, 3600 }, { 1340, -1261, -1278, 4303, 3629 },
	{ 1410, -1251, -1256, 4298, 3650 }, { 1476, -1255, -1303, 4296, 3660 }, { 1536, -1236, -1300, 4292, 3679 },
	{ 1607, -1230, -1208, 4281, 3679 }, { 1667, -1236, -1205, 4277, 3700 }, { 1738, -1272, -1384, 4275, 3710 },
	{ 1798, -1286, -1200, 4264, 3720 }, { 1863, -1233, -1127, 4256, 3710 }, { 1929, -1233, -1201, 4253, 3729 },
	{ 1989, -1261, -1264, 4248, 3750 }, { 2050, -1236, -1248, 4241, 3740 }, { 2110, -1236, -1320, 4238, 3740 },
	{ 2170, -1236, -1167, 4227, 3729 }, { 2236, -1278, -1306, 4224, 3729 }, { 2296, -1211, -1236, 4217, 3729 },
	{ 2362, -1187, -1087, 4205, 3720 }, { 2422, -1211, -1338, 4206, 3729 }, { 2487, -1278, -1272, 4196, 3720 },
	{ 2548, -1261, -1241, 4186, 3720 }, { 2613, -1255, -1291, 4183, 3740 }, { 2674, -1236, -961, 4164, 3720 },
	{ 2734, -1261, -1240, 4166, 3740 }, { 2800, -1255, -1255, 4161, 3740 }, { 2865, -1278, -1262, 4154, 3729 },
	{ 2925, -1261, -1292, 4148, 3750 }, { 2986, -1261, -1267, 4142, 3740 }, { 3046, -1285, -1260, 4134, 3740 },
	{ 3107, -1286, -1267, 4128, 3740 }, { 3172, -1233, -1221, 4119, 3729 }, { 3237, -1255, -1194, 4111, 3750 },
	{ 3303, -1255, -1283, 4107, 3729 }, { 3363, -1233, -1263, 4102, 3740 }, { 3429, -1187, -1191, 4092, 3720 },
	{ 3489, -1212, -1297, 4090, 3720 }, { 3685, -1240, -1163, 4065, 3700 }, { 4068, -992, -904, 4032, 3540 },
	{ 4133, -913, -955, 4028, 3500 }, { 4194, -915, -916, 4023, 3470 }, { 4259, -913, -872, 4016, 3440 },
	{ 4390, -1039, -1255, 4009, 3410 }, { 4450, -1211, -1159, 3999, 3420 }, { 4511, -1063, -1266, 4000, 3440 },
	{ 4571, -1162, -1160, 3990, 3429 }, { 4697, -1151, -1189, 3980, 3460 }, { 4762, -1164, -1181, 3974, 3470 },
	{ 4833, -617, -424, 3944, 3470 }, { 4888, -617, 6, 3955, 3429 }, { 4949, 544, 1150, 3941, 3390 },
	{ 5014, 1278, 1437, 3960, 3410 }, { 5079, 1347, 1272, 3987, 3429 },
};

/* Final charge, from `soc` +- `sigma`. The voltage between two lines is interpolated where the current was steady. */
static int
replay(const Sample *s, unsigned n, int cap, int soc, int sigma, int *worst)
{
	Gauge g = {};
	Polar pol;
	pol.reset();
	g.capUah = cap * 1000ll;
	g.set(soc, sigma);
	int64_t uah = g.uah, uahMax = g.capUah;
	bool chg = s[0].ma > 0;
	*worst = 0;
	for (unsigned i = 1; i < n; i++) {
		bool steady = absi(s[i].ma - s[i - 1].ma) < 100 && absi(s[i].mean - s[i].ma) < 100;
		for (int t = s[i - 1].t; t < s[i].t; t += 5) {
			int ms = (s[i].t - t < 5 ? s[i].t - t : 5) * 1000, now = t + ms / 1000;
			bool line = now >= s[i].t;
			int ma = s[i].mean;
			g.count(ma, ms);
			uah += (int64_t)ma * ms / 3600;
			uah = uah > uahMax ? uahMax : uah;
			pol.update(ma, ms);
			if (absi(ma) > 100) { chg = ma > 0; }
			if (!line && !steady) { continue; }
			ma = line ? s[i].ma : ma;
			bool c = absi(ma) > 100 ? ma > 0 : chg;
			int ocv = s[i - 1].ocv + (s[i].ocv - s[i - 1].ocv) * (now - s[i - 1].t) / (s[i].t - s[i - 1].t);
			int v = socFromOcv(ocv, s[i].c10, c);
			int vs = ocvSigma(ocv, ma, pol.mv(ma), 0, s[i].c10, c), before = g.soc();
			if (g.voltage(v, vs, pol.mv(ma)) && getenv("TRACE")) {
				printf("  %d s: %d -> %d by %d +- %d\n", now, before, g.soc(), v, vs);
			}
		}
		int off = absi(g.soc() - (int)(uah * 10000 / g.capUah));
		*worst = off > *worst ? off : *worst;
	}
	return g.soc();
}

static void
recorded(void)
{
	const unsigned nOwner = sizeof(kOwner) / sizeof(kOwner[0]), nLoad = sizeof(kLoad) / sizeof(kLoad[0]);
	int worst, soc = replay(kOwner, nOwner, 4148, 7403, 350, &worst);
	printf("recorded use: ends at %.1f %% (settled voltage 73.1), at most %.1f %% from the bare count\n", soc / 100., worst / 100.);
	CHECK(absi(soc - 7310) <= 200 && worst <= 200, "%d %d", soc, worst);
	soc = replay(kLoad, nLoad, 4148, 10000, 250, &worst);
	printf("recorded load: ends at %.1f %%, at most %.1f %% from the bare count\n", soc / 100., worst / 100.);
	CHECK(worst <= 250, "%d %d", soc, worst);
	/* a wrong start is found from a long steady discharge, without waiting for a rest */
	for (int e = -1000; e <= 1000; e += 2000) {
		soc = replay(kOwner, nOwner, 4148, 7403 + e, 1200, &worst);
		printf("recorded use, start %+d %% off: ends at %.1f %%\n", e / 100, soc / 100.);
		CHECK(absi(soc - 7310) <= 350, "%d: %d", e, soc);
	}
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

static void
record(void)
{
	Record o = {};
	for (int i = 0; i < 200000; i++) {
		Record r = { (unsigned)rand() % 10001, (unsigned)rand() % 3001, (unsigned)rand() * 2u + 1, (unsigned)rand() % 65536,
			rand() % 4 ? 2000 + (unsigned)rand() % 255 * 10 : 0, (uint8_t)(rand() & 3), (uint8_t)rand() };
		uint8_t b[kRecordLen];
		recordPack(&r, b);
		uint32_t age = (uint32_t)rand() % 60000000, now = r.rtc + age;
		if (now < r.rtc) { continue; }
		CHECK(recordParse(b, now, &o) && o.soc == r.soc && o.sigma == r.sigma / 20 * 20 && o.cycles == r.cycles &&
		    o.capMah == r.capMah && o.seq == r.seq && o.android == r.android, "record %d", i);
		CHECK((r.rtc >> 2 & 0xffffff) == 0 || r.rtc - o.rtc < 4, "rtc %u %u now %u", r.rtc, o.rtc, now);
		b[rand() % 11] ^= (uint8_t)(1 << rand() % 8);
		CHECK(!recordParse(b, now, &o), "damaged record accepted");
		if (failures > 20) { return; }
	}
	uint8_t old[11] = { 'S', 7, 0x28, 0x1e, 20, 1, 2, 3, 0, 9, 0 }, zero[11] = {};
	old[10] = crc8(old, 10, 0xff);
	CHECK(recordParse(old, 0x40000, &o) && o.soc == 7720 && o.rtc == 0x30201 && o.cycles == 0 && o.seq == 3, "old format");
	CHECK(!recordParse(zero, 5, &o), "empty");
}

int
main(void)
{
	tables();
	policy();
	loaded();
	empty();
	recorded();
	record();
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
