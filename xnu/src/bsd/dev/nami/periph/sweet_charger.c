/*
 * redfin (0968): PM7250B SMB5 charger policy. Called every 5 s from the thermal
 * thread (bsd/dev/sweet_thermal.c). Register meanings: Linux smb5-reg.h /
 * smb5-lib.c (redbull). Writes go through sweet_spmi_write() (0967): nothing is
 * written unless boot-arg sweetchg=1; without it the policy runs dry and logs
 * what it would do.
 *
 * On a plugged-in, APSD-done port:
 *   ICL: DCP or CDP 1500 mA; Type-C Rp 1.5 A >= 1500, Rp 3.0 A 2000 mA (cap);
 *        SDP / float / nothing advertised: left to the hardware (500 mA USB 2.0).
 *        Set the smblib HC way: USBIN_CURRENT_LIMIT_CFG 0x1370 = mA / 50, then
 *        USBIN_ICL_OPTIONS 0x1366 bit 0 (USBIN_MODE_CHG) = 1, CMD_ICL_OVERRIDE
 *        0x1342 bit 0 = 0, USBIN_LOAD_CFG 0x1365 bit 4 (ICL_OVERRIDE_AFTER_APSD) = 1
 *        (smblib_icl_override(SW_OVERRIDE_HC_MODE)).
 *   FCC 0x1061 (50 mA steps): 2000 mA (redfin battery profile fastchg 2000 mA),
 *        1000 mA while JEITA soft cold/hot (CHGR_STATUS_7 bits 5:4) or the SMB die
 *        is over its upper bound (DIE_TEMP_STATUS 0x1607 UB/RST/SHDN; the die
 *        temperature itself needs ADC writes) or TEMP_RANGE 0x1606 reports alert /
 *        above range.
 *   FV 0x1070 (3.6 V + 10 mV steps): lowered to 4.45 V if set higher, never raised.
 * The SMB watchdog (WD_CFG 0x1651 / SNARL_BARK_BITE 0x1653), USBIN suspend
 * (0x1340) and CHARGING_ENABLE_CMD (0x1042) are only read. At most 200 writes per
 * boot (a register the hardware keeps resetting must not be hammered).
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <kern/locks.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
extern void IOSleep(unsigned milliseconds);
#include "sweet_spmi.h"
#include "sweet_charge_model.h"

void sweet_charger_tick(void);
void sweet_bcl_tick(void);
void sweet_charger_dump(void);
void sweet_charger_apsd(void);

#define CHG_SID         2
#define CHG_FCC_MA      2000u
#define CHG_FCC_HOT_MA  1000u
#define CHG_FV_MAX      85u     /* 3600 + 85 * 10 = 4450 mV */
#define CHG_WRITES_MAX  200u

static struct {
	bool plugged;
	unsigned icl, fcc, fv;  /* last decision (mA, mA, register) */
	const char *src;
	unsigned writes;
	unsigned spent;         /* PWR-21: writes against the budget; one is forgiven per minute */
	uint64_t forgiven;
	bool budget_gone;
	unsigned ticks;
} chg;

static bool
chg_rd(unsigned addr, uint8_t *v)
{
	return sweet_spmi_read(CHG_SID, addr, v) == 0;
}

/* Write if different; true if the register now holds the value. */
static bool
chg_set(unsigned addr, uint8_t val)
{
	uint8_t cur;
	if (!chg_rd(addr, &cur)) {
		return false;
	}
	if (cur == val) {
		return true;
	}
	if (!sweet_spmi_write_enabled()) {
		return false;
	}
	/* PWR-21: a voltage step or recharge needs writes for as long as the phone is up, so the budget refills. */
	uint64_t now = mach_continuous_time(), minute;
	nanoseconds_to_absolutetime(60ull * NSEC_PER_SEC, &minute);
	while (chg.spent && now - chg.forgiven >= minute) {
		chg.forgiven += minute;
		chg.spent--;
	}
	if (!chg.spent) {
		chg.forgiven = now;
	}
	if (chg.spent >= CHG_WRITES_MAX) {
		if (!chg.budget_gone) {
			printf("SWEET CHG: %u writes too close together: one a minute now (a register keeps changing back?)\n",
			    CHG_WRITES_MAX);
		}
		chg.budget_gone = true;
		return false;
	}
	chg.budget_gone = false;
	chg.spent++;
	chg.writes++;
	return sweet_spmi_write(CHG_SID, addr, val) == 0;
}

static bool
chg_masked(unsigned addr, uint8_t mask, uint8_t val)
{
	uint8_t cur;
	if (!chg_rd(addr, &cur)) {
		return false;
	}
	return chg_set(addr, (uint8_t)((cur & ~mask) | (val & mask)));
}

static const char *
chg_apsd_name(uint8_t r)
{
	return (r & 0x40) ? "QC3" : (r & 0x20) ? "QC2" : (r & 0x10) ? "float" : (r & 0x08) ? "DCP" :
	       (r & 0x04) ? "CDP" : (r & 0x02) ? "OCP" : (r & 0x01) ? "SDP" : "none";
}

static const char *
chg_rp_name(uint8_t snk)
{
	return (snk & 0x02) ? "Rp3.0" : (snk & 0x04) ? "Rp1.5" : (snk & 0x08) ? "Rp-std" : "no-Rp";
}

static bool k9_tick(void);     /* 1123 */

/*
 * ---- PWR-21: PM7250B ADC5 (SID 2, 0x3100), Linux qcom-spmi-adc5.c ----
 *
 * One conversion: USR_DIG_PARAM 0x42 (calibration 5:4, decimation 3:2), FAST_AVG 0x43, CH_SEL 0x44, settle delay
 * 0x45, enable 0x46, request 0x47; then STATUS1 0x08 bits 1:0 = 1 and the 16-bit result at 0x50. Code 0x70e4 is
 * 1875 mV. The QG's SDAM copy of the temperature (0xb148) is only written by Android's driver, so it is
 * frozen here; the thermistor itself is ADC channel 0x4a (100 k pull-up).
 */
#define ADC_BASE        0x3100u
#define ADC_BAT_THERM   0x4au
static LCK_GRP_DECLARE(adc_grp, "sweet_adc5");
static LCK_MTX_DECLARE(adc_mtx, &adc_grp);

/* Raw code -> *mv at the ADC pin; ratiometric for thermistors, absolute for voltages. */
static int
adc_read(unsigned channel, bool therm, int *mv)
{
	const uint8_t set[6] = { therm ? 0x18 : 0x28, 0x80, (uint8_t)channel, therm ? 2 : 0, 0x80, 0x80 };
	int ret = -1;
	uint8_t st = 0, lo = 0, hi = 0;
	lck_mtx_lock(&adc_mtx);
	for (unsigned i = 0; i < sizeof(set); i++) {
		if (sweet_spmi_write_gauge(ADC_BASE + 0x42 + i, set[i]) != 0) {
			goto out;
		}
	}
	for (unsigned i = 0; i < 50; i++) {
		IOSleep(2);
		if (!chg_rd(ADC_BASE + 0x08, &st)) {
			goto out;
		}
		if ((st & 3) == 1) {
			break;
		}
	}
	if ((st & 3) == 1 && chg_rd(ADC_BASE + 0x50, &lo) && chg_rd(ADC_BASE + 0x51, &hi)) {
		unsigned code = lo | ((unsigned)hi << 8);
		if (code != 0x8000) {
			*mv = (int)((int64_t)(int16_t)code * 1875 / 0x70e4);
			ret = 0;
		}
	}
out:
	(void)sweet_spmi_write_gauge(ADC_BASE + 0x46, 0);
	lck_mtx_unlock(&adc_mtx);
	return ret;
}

/*
 * Battery temperature, centi-degC; measured again when the last one is over 4 s old. 0 = ok. -1 = no reading, or one
 * more than 5 C away from the last (within 30 s) that a second conversion does not confirm.
 */
int sweet_battery_temperature(int *c10);
static LCK_MTX_DECLARE(bt_mtx, &adc_grp);
static struct {
	uint64_t when;
	int c10, mv;
	bool ok;
	unsigned reads, fails;
} bt;
static int bt_test;             /* kern.sweet_batt_temp_test: 0 = off, else a pretended temperature in 0.01 C */

int
sweet_battery_temperature(int *c10)
{
	uint64_t now = mach_continuous_time(), ns;
	if (sweet_spmi_init() != 0) {
		return -1;
	}
	lck_mtx_lock(&bt_mtx);
	absolutetime_to_nanoseconds(now - bt.when, &ns);
	if (!bt.when || ns > 4 * NSEC_PER_SEC) {
		int mv = 0, a = 0, b = 0;
		bool ok = adc_read(ADC_BAT_THERM, true, &mv) == 0 && sweet_therm_c10(mv, &a) == 0;
		if (ok && bt.ok && ns < 30 * NSEC_PER_SEC && (a - bt.c10 > 500 || bt.c10 - a > 500)) {
			ok = adc_read(ADC_BAT_THERM, true, &mv) == 0 && sweet_therm_c10(mv, &b) == 0 &&
			    a - b < 200 && b - a < 200;
			a = b;
		}
		bt.reads++;
		if (!ok && (bt.fails++ % 100) == 0) {
			printf("SWEET BATTERY: no battery temperature (thermistor %d mV, status failures %u)\n", mv, bt.fails);
		}
		bt.ok = ok;
		bt.when = now;
		if (ok) {
			bt.c10 = a;
			bt.mv = mv;
		}
	}
	bool ok = bt.ok;
	/* pretending is for a cell that really is at 20..42 C, where every other row of the policy is stricter */
	*c10 = bt_test && ok && bt.c10 >= 2000 && bt.c10 < 4200 ? bt_test : bt.c10;
	lck_mtx_unlock(&bt_mtx);
	return ok ? 0 : -1;
}

/* What SweetBattery tells the charger (state of charge) and asks it (did it just finish a full charge). */
void sweet_charger_set_soc(int centi_percent);
uint32_t sweet_charger_full_count(void);
static int chg_soc = -1;                /* centi-percent, -1 = unknown */
static uint32_t chg_full_count;         /* terminations at the last voltage step, seen as they happened */

void
sweet_charger_set_soc(int centi_percent)
{
	__atomic_store_n(&chg_soc, centi_percent, __ATOMIC_RELAXED);
}

uint32_t
sweet_charger_full_count(void)
{
	return __atomic_load_n(&chg_full_count, __ATOMIC_RELAXED);
}

/*
 * PWR-10: PM7250B BCL (SID 2, 0x1d00, qcom,bcl-v5) active CPU frequency throttling.
 * Reads VBAT/IBAT once per second in ts_thread and caps silver/gold/prime via
 * sweet_cpufreq_bcl_cap() (orthogonal to thermal cap) with hysteresis.
 */
extern int sweet_cpufreq_bcl_cap(unsigned dom, uint32_t max_khz);
extern boolean_t PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);

static const uint32_t bcl_cap_khz[3][3] = {
	{ 0,       0,       0       },  /* level 0: normal */
	{ 0,       1800000, 1800000 },  /* level 1: low-voltage (<3400 mV) or high-discharge (>4500 mA) */
	{ 1500000, 1200000, 1200000 },  /* level 2: critical (<3200 mV) or extreme-discharge (>5500 mA) */
};
static int bcl_throttle = -1;   /* -1 = init from boot-arg sweetbcl (default 1) */
static int bcl_test_lvl = 0;    /* synthetic test level 0..2 via kern.sweet_bcl_test */
static int bcl_level = 0;
static LCK_GRP_DECLARE(bcl_grp, "sweet_bcl");
static LCK_MTX_DECLARE(bcl_lock, &bcl_grp);
static uint32_t bcl_trips = 0;
static uint32_t bcl_cool_ticks = 0;
static uint8_t bcl_last_en = 0, bcl_last_irq = 0;
static int bcl_last_mv = -1, bcl_last_ma = 0;

static void
bcl_apply_level_locked(int nlvl, const char *why)
{
	if (nlvl == bcl_level) {
		return;
	}
	if (nlvl > bcl_level) {
		bcl_trips++;
	}
	printf("SWEET BCL: level %d -> %d (v=%dmV i=%+dmA %s): cap %u/%u/%u MHz\n",
	    bcl_level, nlvl, bcl_last_mv, bcl_last_ma, why,
	    bcl_cap_khz[nlvl][0] / 1000, bcl_cap_khz[nlvl][1] / 1000, bcl_cap_khz[nlvl][2] / 1000);
	bcl_level = nlvl;
	for (unsigned d = 0; d < 3; d++) {
		(void)sweet_cpufreq_bcl_cap(d, bcl_cap_khz[nlvl][d]);
	}
}

void
sweet_bcl_tick(void)
{
	uint8_t en = 0, irq = 0, vr = 0x7f, ir = 0, sub = 0;
	bool ok = chg_rd(0x1d46, &en) && chg_rd(0x1d08, &irq) &&
	    chg_rd(0x1d76, &vr) && chg_rd(0x1d86, &ir) && chg_rd(0x4805, &sub);

	lck_mtx_lock(&bcl_lock);
	if (bcl_throttle < 0) {
		int v = 1;
		PE_parse_boot_argn("sweetbcl", &v, sizeof(v));
		bcl_throttle = v ? 1 : 0;
	}
	if (ok) {
		bcl_last_en = en;
		bcl_last_irq = irq;
		bcl_last_ma = (int)(((int64_t)(int8_t)ir * (sub == 3 ? 39063 : 78127)) / 1000);
		bcl_last_mv = (vr == 0x7f) ? -1 : (int)(((unsigned)vr * 49827u) / 1000u);
	}
	if (!bcl_throttle) {
		bcl_cool_ticks = 0;
		bcl_apply_level_locked(0, "disabled");
		lck_mtx_unlock(&bcl_lock);
		return;
	}
	if (bcl_test_lvl > 0) {
		bcl_cool_ticks = 0;
		bcl_apply_level_locked(bcl_test_lvl, "test");
		lck_mtx_unlock(&bcl_lock);
		return;
	}
	if (!ok || !(en & 0x80) || bcl_last_mv < 0) {
		lck_mtx_unlock(&bcl_lock);
		return;
	}
	int disch_ma = bcl_last_ma > 0 ? bcl_last_ma : 0;
	int want = bcl_level;
	if (bcl_last_mv < 3200 || disch_ma > 5500) {
		want = 2;
		bcl_cool_ticks = 0;
	} else if (bcl_last_mv < 3400 || disch_ma > 4500) {
		if (bcl_level < 1) {
			want = 1;
			bcl_cool_ticks = 0;
		} else if (bcl_level == 2 && bcl_last_mv >= 3350 && disch_ma <= 4800) {
			if (++bcl_cool_ticks >= 3) {
				want = 1;
				bcl_cool_ticks = 0;
			}
		} else {
			bcl_cool_ticks = 0;
		}
	} else if (bcl_level > 0) {
		bool can_drop = (bcl_level == 2) ? (bcl_last_mv >= 3350 && disch_ma <= 4800)
		                                 : (bcl_last_mv >= 3550 && disch_ma <= 3800);
		if (can_drop) {
			if (++bcl_cool_ticks >= 3) {
				want = bcl_level - 1;
				bcl_cool_ticks = 0;
			}
		} else {
			bcl_cool_ticks = 0;
		}
	} else {
		bcl_cool_ticks = 0;
	}
	bcl_apply_level_locked(want, want > bcl_level ? "trip" : "recovered");
	lck_mtx_unlock(&bcl_lock);
}

static int
sysctl_sweet_bcl_throttle SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	lck_mtx_lock(&bcl_lock);
	int val = bcl_throttle < 0 ? 1 : bcl_throttle;
	lck_mtx_unlock(&bcl_lock);
	int changed = 0;
	int err = sysctl_io_number(req, val, sizeof(val), &val, &changed);
	if (err || !changed) {
		return err;
	}
	if (val != 0 && val != 1) {
		return EINVAL;
	}
	lck_mtx_lock(&bcl_lock);
	bcl_throttle = val;
	if (!val) {
		bcl_test_lvl = 0;
		bcl_cool_ticks = 0;
		bcl_apply_level_locked(0, "sysctl-off");
	}
	lck_mtx_unlock(&bcl_lock);
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, bcl_throttle, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_bcl_throttle, "I", "PWR-10: PM7250B BCL active CPU frequency capping (1=on, 0=off)");

static int
sysctl_sweet_bcl_test SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	lck_mtx_lock(&bcl_lock);
	int val = bcl_test_lvl;
	lck_mtx_unlock(&bcl_lock);
	int changed = 0;
	int err = sysctl_io_number(req, val, sizeof(val), &val, &changed);
	if (err || !changed) {
		return err;
	}
	if (val < 0 || val > 2) {
		return EINVAL;
	}
	lck_mtx_lock(&bcl_lock);
	bcl_test_lvl = val;
	bcl_cool_ticks = 0;
	if (bcl_throttle != 0) {
		bcl_apply_level_locked(val, val ? "sysctl-test" : "sysctl-test-clear");
	}
	lck_mtx_unlock(&bcl_lock);
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, bcl_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_bcl_test, "I", "PWR-10: force synthetic BCL throttle level (0=live, 1=warn, 2=crit)");

static int
sysctl_sweet_bcl_state SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char buf[160];
	lck_mtx_lock(&bcl_lock);
	int thr = bcl_throttle < 0 ? 1 : bcl_throttle;
	int lvl = bcl_level;
	int tst = bcl_test_lvl;
	uint32_t trips = bcl_trips;
	int mv = bcl_last_mv, ma = bcl_last_ma;
	uint8_t en = bcl_last_en, irq = bcl_last_irq;
	lck_mtx_unlock(&bcl_lock);
	snprintf(buf, sizeof(buf), "on=%d level=%d test=%d trips=%u v=%dmV i=%+dmA en=%02x irq=%02x cap=%u/%u/%uMHz",
	    thr, lvl, tst, trips, mv, ma, en, irq,
	    bcl_cap_khz[lvl][0] / 1000, bcl_cap_khz[lvl][1] / 1000, bcl_cap_khz[lvl][2] / 1000);
	return sysctl_io_string(req, buf, sizeof(buf), 0, NULL);
}
SYSCTL_PROC(_nami_power, OID_AUTO, bcl_state, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_bcl_state, "A", "PWR-10: PM7250B BCL throttling state and counters");

void
sweet_charger_tick(void)
{
	if (k9_tick()) {
		return;                 /* 1123: kern.sweet_chg=1 owns the charger */
	}
	uint8_t usbin, apsd_st, apsd, snk, st7, die, range, fv;
	if (!chg_rd(0x1310, &usbin) || !chg_rd(0x1307, &apsd_st) || !chg_rd(0x1308, &apsd) ||
	    !chg_rd(0x1506, &snk) || !chg_rd(0x100d, &st7) || !chg_rd(0x1607, &die) ||
	    !chg_rd(0x1606, &range) || !chg_rd(0x1070, &fv)) {
		return;
	}
	chg.ticks++;
	bool plugged = (usbin & 0x10) != 0;
	if (!plugged) {
		if (chg.plugged) {
			printf("SWEET CHG: unplugged\n");
		}
		chg.plugged = false;
		chg.icl = chg.fcc = chg.fv = 0;
		return;
	}
	if (!(apsd_st & 0x01)) {
		return;                 /* APSD (BC1.2 detection) not done yet */
	}
	unsigned icl = 0;
	if (apsd & 0x0c) {
		icl = 1500;             /* DCP / CDP */
	}
	if ((snk & 0x04) && icl < 1500) {
		icl = 1500;
	}
	if (snk & 0x02) {
		icl = 2000;             /* Rp 3.0 A, capped at 2 A */
	}
	bool hot = (st7 & 0x30) || (die & 0x0e) || (range & 0x18);
	unsigned fcc = hot ? CHG_FCC_HOT_MA : CHG_FCC_MA;
	unsigned fv_want = fv > CHG_FV_MAX ? CHG_FV_MAX : fv;
	bool changed = !chg.plugged || icl != chg.icl || fcc != chg.fcc || fv_want != chg.fv;
	chg.plugged = true;
	chg.icl = icl;
	chg.fcc = fcc;
	chg.fv = fv_want;
	chg.src = chg_apsd_name(apsd);

	bool ok = true;
	if (icl) {
		ok &= chg_set(0x1370, (uint8_t)(icl / 50));
		ok &= chg_masked(0x1366, 0x01, 0x01);
		ok &= chg_masked(0x1342, 0x01, 0x00);
		ok &= chg_masked(0x1365, 0x10, 0x10);
	}
	ok &= chg_set(0x1061, (uint8_t)(fcc / 50));
	if (fv_want != fv) {
		ok &= chg_set(0x1070, (uint8_t)fv_want);
	}
	if (changed || (!ok && sweet_spmi_write_enabled() && (chg.ticks % 12) == 0)) {
		printf("SWEET CHG: plugged %s (APSD %02x) %s (snk %02x)%s -> ICL %s%u mA, FCC %u mA, FV %u mV: %s\n",
		    chg.src, apsd, chg_rp_name(snk), snk, hot ? " HOT" : "", icl ? "" : "hardware ", icl ? icl : 500,
		    fcc, 3600 + fv_want * 10, !sweet_spmi_write_enabled() ? "dry run (sweetchg=0)" :
		    ok ? "applied" : "NOT all applied");
	}
}

/* "w chg apsd": rerun BC1.2 detection (CMD_APSD 0x1341 bit 0). */
void
sweet_charger_apsd(void)
{
	printf("SWEET CHG: APSD rerun -> %d\n", chg_masked(0x1341, 0x01, 0x01) ? 0 : -1);
}

static int
chg_word(unsigned addr, int *out)
{
	uint8_t lo, hi;
	if (!chg_rd(addr, &lo) || !chg_rd(addr + 1, &hi)) {
		return -1;
	}
	*out = (int)(int16_t)((unsigned)lo | ((unsigned)hi << 8));
	return 0;
}

/* "w chg": the whole state, decoded. */
void
sweet_charger_dump(void)
{
	static const uint16_t regs[] = { 0x1006, 0x1007, 0x100d, 0x1042, 0x1061, 0x1070, 0x1090, 0x1106, 0x1107,
		                         0x1108, 0x110a, 0x110b, 0x1307, 0x1308, 0x1310, 0x1340, 0x1342, 0x1365,
		                         0x1366, 0x1370, 0x1506, 0x1606, 0x1607, 0x1609, 0x1651, 0x1653 };
	uint8_t v[sizeof(regs) / sizeof(regs[0])];
	char line[256];
	int len = snprintf(line, sizeof(line), "SWEET CHG: regs");
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		if (!chg_rd(regs[i], &v[i])) {
			printf("SWEET CHG: SPMI read %04x failed\n", regs[i]);
			return;
		}
		len += snprintf(line + len, sizeof(line) - len, " %04x=%02x", regs[i], v[i]);
		if (len > 200) {
			printf("%s\n", line);
			len = snprintf(line, sizeof(line), "SWEET CHG: regs");
		}
	}
	printf("%s\n", line);
	/* indices into regs[] */
	uint8_t st1 = v[0], st7 = v[2], en = v[3], fcc = v[4], fv = v[5], jeita = v[6], iclmax = v[7], iclst = v[8];
	uint8_t aicl_icl = v[9], aicl = v[10], usbin = v[14], il = v[15], snk = v[20], range = v[21], die = v[22];
	uint8_t apsd = v[13], icl = v[19], wd = v[24], sbb = v[25];
	static const char *states[] = { "inhibit", "trickle", "pre", "fast", "taper", "terminate", "pause", "disabled" };
	int vraw = 0, iraw = 0;
	uint8_t sub = 0;
	int mv = 0, ma = 0;
	if (!chg_word(0x48c0, &vraw) && !chg_word(0x48c2, &iraw) && chg_rd(0x4805, &sub)) {
		mv = (int)((int64_t)(uint16_t)vraw * 194637 / 1000000);
		ma = (int)(-((int64_t)iraw * (sub == 3 ? 152588 : 305176)) / 1000000);
	}
	printf("SWEET CHG: %s, %s %s, state %s, enable cmd %02x, USBIN suspend %d; ICL cfg %u mA, max %u, now %u, AICL %u mA "
	    "(done %d, soft-ilimit %d)\n", (usbin & 0x10) ? "plugged" : "unplugged", chg_apsd_name(apsd),
	    chg_rp_name(snk), states[st1 & 7], en, il & 1, icl * 50u, iclmax * 50u, iclst * 50u, aicl_icl * 50u,
	    aicl & 1, (aicl >> 6) & 1);
	printf("SWEET CHG: FCC %u mA, FV %u mV, JEITA_EN %02x zone %s, die %02x, temp-range %02x, WD_CFG %02x SBB %02x; "
	    "battery %d mV %d mA; writes %s, %u done; policy ICL %u FCC %u FV %u\n", fcc * 50u, 3600u + fv * 10u, jeita,
	    (st7 & 0x08) ? "too-hot" : (st7 & 0x04) ? "too-cold" : (st7 & 0x20) ? "soft-hot" : (st7 & 0x10) ? "soft-cold" :
	    "normal", die, range, wd, sbb, mv, ma, sweet_spmi_write_enabled() ? "ENABLED" : "off (sweetchg=0)", chg.writes,
	    chg.icl, chg.fcc, chg.fv ? 3600 + chg.fv * 10 : 0);
}

/*
 * ---- 1123: kern.sweet_chg (default 0 = everything above unchanged) ----
 *
 * Evidence (k-a-boot, df-1115 klog0): ABL leaves the SMB5 charging: CHGR_STATUS_1 0x1006 = 03 (fast charge),
 * CHARGING_ENABLE_CMD 0x1042 = 01, FCC 2000 mA, FV 4450 mV, JEITA_EN d0, WD_CFG 0x1651 = 00 (SMB watchdog
 * off, nothing to pet), SBB 0c (bite does not disable charging). On the PC cable APSD says SDP and Type-C
 * Rp-default, so the hardware input limit is USB 2.0 500 mA (USBIN_ICL_OPTIONS 0x1366 = 02 = USB51 500 mA mode,
 * ICL_STATUS 0x1107 = 0a = 500 mA, AICL 500 mA). With the display on iOS draws ~500-700 mA, so the battery sees
 * -50..-200 mA "while charging" (chg= in SweetBattery is external && ibat > 50 mA, not a register).
 *
 * kern.sweet_chg=1: on the first switch-on the touched registers are saved (ABL values); then every tick (5 s):
 *   APSD done + plugged: ICL = DCP / CDP / QC 1500 mA, Type-C Rp 1.5 A or 3.0 A 1500 mA, SDP kern.sweet_chg_sdp_ma
 *     (default 500 = left to the hardware, max 900 = USB 3.x), float / OCP / none: hardware. A non-hardware ICL is set
 *     the smblib SW_OVERRIDE_HC_MODE way: 0x1370 = mA / 50, 0x1366 bit 0 = 1, 0x1342 bit 0 = 0, 0x1365 bit 4 = 1;
 *     "hardware" = those four back to the saved ABL values. AICL stays on (not touched).
 *   FCC 0x1061 = min(ABL's FCC, 2000 mA); 1000 mA while JEITA soft zone / die over bound / temp-range alert.
 *   Unplugged: the four ICL registers and FCC back to the ABL values (the next port starts in hardware mode).
 *   Never written: JEITA, watchdog, safety timer, AICL, anything outside SID 2 0x10/0x13.
 *   PWR-21: FV 0x1070 and FCC follow the stock temperature/voltage steps (sweet_charge_model.h) by the live battery
 *     temperature; CHARGING_ENABLE_CMD 0x1042 = 0 outside 0..55 C; termination current 0x1067/8 = stock 80 mA (ABL
 *     leaves 190 mA, above the 100 mA of the last step); recharge below 97 % counted (stock
 *     google,auto-recharge-soc; the hardware's own is 4.2 V, near 82 %). USBIN suspend 0x1340 only for the bounded
 *     test kern.sweet_chg_suspend_s.
 * kern.sweet_chg=0 again: everything back to the ABL values, run-time writes off.
 * Every write is read back and logged by sweet_spmi_write(). "SWEET CHG30:" every 30 s while kern.sweet_chg=1.
 * kern.sweet_chg_dump=1: read-only dump of SID 2 peripherals 0x10 0x11 0x12 0x13 0x15 0x16 (0x00-0xff) + "w chg".
 */
static LCK_GRP_DECLARE(k9_grp, "sweet_chg");
static LCK_MTX_DECLARE(k9_mtx, &k9_grp);
static int k9_on = 1;
static int k9_sdp_ma = 900;
static int k9_rp3_ma = 2000;            /* PWR-04: Type-C Rp 3.0 A input limit (1500..3000 mA, default 2000; AICL stays on) */
static bool k9_saved;
static unsigned k9_ticks;
static const uint16_t k9_regs[] = { 0x1370, 0x1366, 0x1342, 0x1365, 0x1061, 0x1070, 0x1067, 0x1068 };
#define K9_ICL_REGS     4       /* the first four; the rest is what charges the cell */
static uint8_t k9_abl[sizeof(k9_regs) / sizeof(k9_regs[0])];
static struct {
	bool plugged, hc;
	unsigned icl, fcc;
	uint8_t apsd, snk;
	uint8_t state;          /* CHGR_STATUS_1 of the last tick, 0xff = none */
	uint64_t recharged;     /* last software recharge */
	struct sweet_chg_step step;
	struct sweet_chg_want want;
} k9;

/* kern.sweet_chg_suspend_s / _pause_s: a discharge test that ends by itself (k9_mtx). */
static struct {
	unsigned addr;          /* 0x1340 = USB input suspended, 0x1042 = charging off, 0 = no test */
	uint64_t end;           /* continuous time */
} chg_test;
#define CHG_TEST_MAX_S  14400
#define CHG_TEST_MIN_SOC 3000

static bool
k9_save(void)
{
	if (k9_saved) {
		return true;
	}
	for (unsigned i = 0; i < sizeof(k9_regs) / sizeof(k9_regs[0]); i++) {
		if (!chg_rd(k9_regs[i], &k9_abl[i])) {
			printf("SWEET CHG: 1123 cannot read %04x: kern.sweet_chg stays 0\n", k9_regs[i]);
			return false;
		}
	}
	k9_saved = true;
	printf("SWEET CHG: 1123 saved ABL values 1370=%02x (ICL cfg %u mA) 1366=%02x 1342=%02x 1365=%02x 1061=%02x (FCC %u mA)\n",
	    k9_abl[0], k9_abl[0] * 50u, k9_abl[1], k9_abl[2], k9_abl[3], k9_abl[4], k9_abl[4] * 50u);
	return true;
}

/* The four ICL registers (and FCC if all) back to ABL's values. */
static bool
k9_restore(bool all, const char *why)
{
	if (!k9_saved) {
		return true;
	}
	bool ok = true;
	for (unsigned i = 0; i < (all ? sizeof(k9_regs) / sizeof(k9_regs[0]) : K9_ICL_REGS); i++) {
		uint8_t cur;
		if (chg_rd(k9_regs[i], &cur) && cur != k9_abl[i]) {
			ok &= chg_set(k9_regs[i], k9_abl[i]);
		}
	}
	k9.hc = false;
	if (all) {
		ok &= chg_masked(0x1042, 0x01, 0x01);
		k9.fcc = 0;
	}
	printf("SWEET CHG: 1123 ABL values back (%s%s): %s\n", all ? "ICL + FCC, " : "ICL, ", why, ok ? "ok" : "NOT all");
	return ok;
}

/* Charging on or off. Off is a safety stop: it does not count against the write budget. */
static bool
chg_enable(bool on)
{
	uint8_t cur;
	if (!on) {
		if (!chg_rd(0x1042, &cur)) {
			cur = 0x01;
		}
		return !(cur & 1) || sweet_spmi_write(CHG_SID, 0x1042, cur & ~1) == 0;
	}
	return chg_masked(0x1042, 0x01, 0x01);
}

static int
chg_mv_ma(int *mv, int *ma)
{
	int vraw = 0, iraw = 0;
	uint8_t sub = 0;
	if (chg_word(0x48c0, &vraw) || chg_word(0x48c2, &iraw) || !chg_rd(0x4805, &sub)) {
		return -1;
	}
	*mv = (int)((int64_t)(uint16_t)vraw * 194637 / 1000000);
	*ma = (int)(-((int64_t)iraw * (sub == 3 ? 152588 : 305176)) / 1000000);
	return 0;
}

/* PWR-21: the cell's side of the charger, every tick with a cable in. k9_mtx. */
static bool
k9_cell(bool hot)
{
	int mv = 0, ma = 0, c10 = 0;
	uint8_t st1, fv, fcc, il;
	if (chg_rd(0x1340, &il) && (il & 1)) {
		return true;            /* discharge test: the charger has no input to decide about */
	}
	if (chg_mv_ma(&mv, &ma) || !chg_rd(0x1006, &st1) || !chg_rd(0x1070, &fv) || !chg_rd(0x1061, &fcc)) {
		return false;
	}
	bool temp_ok = sweet_battery_temperature(&c10) == 0;
	uint8_t state = st1 & 7;
	bool terminated = state == 5;
	int row = k9.step.row, step = k9.step.step;
	struct sweet_chg_want w = sweet_chg_next(&k9.step, temp_ok, c10, mv, ma, terminated,
	    hot ? CHG_FCC_HOT_MA : CHG_FCC_MA);
	bool pause = chg_test.addr == 0x1042;
	bool ok = true;
	if (!w.enable) {
		ok &= chg_enable(false);
	}
	/* stock termination: 80 mA = -80 * 32767 / 10000 on the charger's ADC scale; the high byte first (112 mA) */
	ok &= chg_set(0x1067, 0xfe) && chg_set(0x1068, 0xfa);
	uint8_t want_fv = (uint8_t)((w.fv_mv - 3600) / 10), want_fcc = (uint8_t)(w.ma / 50);
	/* whichever limit falls goes first, so the pair never exceeds both the old and the new step */
	bool lim;
	if (want_fcc <= fcc) {
		lim = chg_set(0x1061, want_fcc) && chg_set(0x1070, want_fv);
	} else {
		lim = chg_set(0x1070, want_fv) && chg_set(0x1061, want_fcc);
	}
	if (!lim && (want_fcc < fcc || want_fv < fv)) {
		printf("SWEET CHG: a lower limit was not accepted (FCC %02x FV %02x): charging off\n", want_fcc, want_fv);
		(void)chg_enable(false);
		return false;
	}
	ok &= lim;
	if (k9.step.row != row || k9.step.step != step) {
		printf("SWEET CHG: step %d/%d -> %d/%d: %s, FV %u mV, FCC %u mA (battery %d mV %+d mA, %s%d.%d C)\n", row, step,
		    k9.step.row, k9.step.step, w.enable ? "charging allowed" : "CHARGING OFF (temperature)", w.fv_mv, w.ma,
		    mv, ma, temp_ok ? "" : "no reading, last ", c10 / 100, (c10 < 0 ? -c10 : c10) % 100 / 10);
	}
	if (terminated && k9.state != 5 && k9.state != 0xff && w.final && k9.want.final && mv >= 4400) {
		__atomic_add_fetch(&chg_full_count, 1, __ATOMIC_RELAXED);
		printf("SWEET CHG: battery full (terminated at %d mV %+d mA)\n", mv, ma);
	}
	if (w.enable && !pause) {
		int soc = __atomic_load_n(&chg_soc, __ATOMIC_RELAXED);
		uint64_t now = mach_continuous_time(), ns;
		absolutetime_to_nanoseconds(now - k9.recharged, &ns);
		bool again = terminated && soc >= 0 && soc < 9700 && k9.state == 5 && (w.restart || want_fv > fv ||
		    (w.final && (!k9.recharged || ns > 600 * NSEC_PER_SEC)));
		if (again) {
			k9.recharged = now;
			printf("SWEET CHG: recharge at %d.%02d %% (%d mV, FV %u mV)\n", soc / 100, soc % 100, mv, w.fv_mv);
			(void)chg_enable(false);
			IOSleep(50);
		}
		ok &= chg_enable(true);
	}
	k9.state = state;
	k9.want = w;
	k9.fcc = w.ma;
	return ok;
}

/* USB input back on and charging back to the policy; false = a register did not take it, try again. k9_mtx. */
static bool
chg_test_end(const char *why)
{
	uint8_t cur;
	bool ok = chg_rd(0x1340, &cur) && (!(cur & 1) || sweet_spmi_write(CHG_SID, 0x1340, cur & ~1) == 0);
	if (chg_test.addr == 0x1042 && (k9.step.row != -1 || !k9.plugged)) {
		ok = chg_rd(0x1042, &cur) && ((cur & 1) || sweet_spmi_write(CHG_SID, 0x1042, cur | 1) == 0) && ok;
	}
	printf("SWEET CHG: discharge test over (%s): %s\n", why, ok ? "restored" : "NOT restored, trying again");
	if (ok) {
		chg_test.addr = 0;
	}
	return ok;
}

/* From the 1 s thread: ends the test at its time, or before that when the cell is low, hot or cold. */
static void
chg_test_poll(void)
{
	if (!__atomic_load_n(&chg_test.addr, __ATOMIC_RELAXED)) {
		return;
	}
	lck_mtx_lock(&k9_mtx);
	if (chg_test.addr) {
		int mv = 0, ma = 0, c10 = 0, soc = __atomic_load_n(&chg_soc, __ATOMIC_RELAXED);
		const char *why = NULL;
		if (mach_continuous_time() >= chg_test.end) {
			why = "time";
		} else if (soc < CHG_TEST_MIN_SOC) {
			why = "30 %";
		} else if (chg_mv_ma(&mv, &ma) || mv < 3550) {
			why = "3550 mV";
		} else if (sweet_battery_temperature(&c10) || c10 < 500 || c10 > 4300) {
			why = "temperature";
		}
		if (why) {
			(void)chg_test_end(why);
		}
	}
	lck_mtx_unlock(&k9_mtx);
}

static void
k9_line(void)
{
	uint8_t st1 = 0, en = 0, fcc = 0, fv = 0, st7 = 0, range = 0, die = 0, icfg = 0, iopt = 0, iclst = 0, aicl = 0;
	uint8_t usbin = 0, apsd = 0, snk = 0, sub = 0;
	int vraw = 0, iraw = 0, mv = 0, ma = 0, c10 = 0;
	if (!chg_rd(0x1006, &st1) || !chg_rd(0x1042, &en) || !chg_rd(0x1061, &fcc) || !chg_rd(0x1070, &fv) ||
	    !chg_rd(0x100d, &st7) || !chg_rd(0x1606, &range) || !chg_rd(0x1607, &die) || !chg_rd(0x1370, &icfg) ||
	    !chg_rd(0x1366, &iopt) || !chg_rd(0x1107, &iclst) || !chg_rd(0x1108, &aicl) || !chg_rd(0x1310, &usbin) ||
	    !chg_rd(0x1308, &apsd) || !chg_rd(0x1506, &snk)) {
		printf("SWEET CHG30: SPMI read failed\n");
		return;
	}
	if (!chg_word(0x48c0, &vraw) && !chg_word(0x48c2, &iraw) && chg_rd(0x4805, &sub)) {
		mv = (int)((int64_t)(uint16_t)vraw * 194637 / 1000000);
		ma = (int)(-((int64_t)iraw * (sub == 3 ? 152588 : 305176)) / 1000000);
	}
	static const char *states[] = { "inhibit", "trickle", "pre", "fast", "taper", "terminate", "pause", "disabled" };
	bool temp_ok = sweet_battery_temperature(&c10) == 0;
	printf("SWEET CHG30: %s %s %s, ICL %s cfg %u now %u AICL %u mA, FCC %u FV %u, %s (en %02x), zone %s range %02x "
	    "die %02x, batt %d mV %+d mA, %s%d.%d C, step %d/%d, writes %u\n",
	    (usbin & 0x10) ? "plugged" : "unplugged", chg_apsd_name(apsd), chg_rp_name(snk),
	    (iopt & 1) ? "HC" : (iopt & 2) ? "usb500" : "usb100", icfg * 50u, iclst * 50u, aicl * 50u, fcc * 50u,
	    3600u + fv * 10u, states[st1 & 7], en,
	    (st7 & 0x08) ? "too-hot" : (st7 & 0x04) ? "too-cold" : (st7 & 0x20) ? "soft-hot" : (st7 & 0x10) ? "soft-cold" :
	    "normal", range, die, mv, ma, temp_ok ? "" : "no temperature, last ", c10 / 100,
	    (c10 < 0 ? -c10 : c10) % 100 / 10, k9.step.row, k9.step.step, chg.writes);
}

/* Taking over: a USB suspend or charging-off left behind by an earlier kernel's test goes, k9_mtx. */
static void
k9_heal(void)
{
	sweet_chg_reset(&k9.step);
	k9.state = 0xff;
	k9.recharged = 0;
	(void)chg_masked(0x1340, 0x01, 0x00);
}

static bool
k9_tick(void)
{
	if (__atomic_load_n(&k9_on, __ATOMIC_RELAXED) && !__atomic_load_n(&k9_saved, __ATOMIC_RELAXED)) {
		if (sweet_spmi_init() != 0) {
			return false;
		}
	}
	lck_mtx_lock(&k9_mtx);
	if (!k9_on) {
		lck_mtx_unlock(&k9_mtx);
		return false;
	}
	if (!k9_saved) {
		if (!k9_save()) {
			k9_on = 0;
			lck_mtx_unlock(&k9_mtx);
			return false;
		}
		sweet_spmi_write_runtime(1);
		k9_ticks = 0;
		k9.plugged = false;
		k9.icl = k9.fcc = 0;
		k9_heal();
		printf("SWEET CHG: 1123 kern.sweet_chg=1 (default; SDP %d mA, FCC cap %u mA, watchdog untouched)\n",
		    k9_sdp_ma, CHG_FCC_MA);
	}
	uint8_t usbin, apsd_st, apsd, snk, st7, die, range;
	if (!chg_rd(0x1310, &usbin) || !chg_rd(0x1307, &apsd_st) || !chg_rd(0x1308, &apsd) ||
	    !chg_rd(0x1506, &snk) || !chg_rd(0x100d, &st7) || !chg_rd(0x1607, &die) || !chg_rd(0x1606, &range)) {
		lck_mtx_unlock(&k9_mtx);
		return true;
	}
	bool log30 = (k9_ticks++ % 6) == 0;
	bool plugged = (usbin & 0x10) != 0;
	if (!plugged) {
		if (k9.plugged) {
			printf("SWEET CHG: 1123 unplugged\n");
			k9_restore(false, "unplugged");
			/* the next cable starts gently until the first tick has seen the cell */
			(void)chg_set(0x1061, 1000 / 50);
			if (chg_test.addr != 0x1042) {
				(void)chg_enable(true);
			}
			sweet_chg_reset(&k9.step);
			k9.want = (struct sweet_chg_want){ 0 };
		}
		k9.plugged = false;
		k9.state = 0xff;
		k9.icl = 0;
		goto out;
	}
	bool hot = (st7 & 0x30) || (die & 0x0e) || (range & 0x18);
	unsigned fcc_was = k9.fcc;
	bool ok = k9_cell(hot);
	unsigned fcc = k9.fcc;
	if (!(apsd_st & 0x01) && !(snk & 0x06)) {
		k9.plugged = true;
		goto out;               /* APSD not done and no Type-C Rp 1.5/3.0 A: hardware */
	}
	unsigned icl = 0;               /* 0 = hardware (ABL's mode) */
	if ((apsd_st & 0x01) && (apsd & 0x6c)) {
		icl = 1500;             /* DCP, CDP, QC2/QC3 (a DCP) */
	}
	if ((snk & 0x04) && icl < 1500) {
		icl = 1500;             /* Type-C Rp 1.5 A */
	}
	if (snk & 0x02) {
		unsigned rp3 = (unsigned)k9_rp3_ma;
		if (rp3 > icl) {
			icl = rp3;      /* Type-C Rp 3.0 A (default 2000 mA, configurable up to 3000 mA; AICL stays on) */
		}
	}
	if (!icl && (apsd_st & 0x01) && (apsd & 0x01) && k9_sdp_ma > 500) {
		icl = (unsigned)k9_sdp_ma;
	}
	bool changed = !k9.plugged || icl != k9.icl || fcc != fcc_was || apsd != k9.apsd || snk != k9.snk;
	if (icl) {
		ok &= chg_set(0x1370, (uint8_t)(icl / 50));
		ok &= chg_masked(0x1366, 0x01, 0x01);
		ok &= chg_masked(0x1342, 0x01, 0x00);
		ok &= chg_masked(0x1365, 0x10, 0x10);
		k9.hc = true;
	} else if (k9.hc) {
		ok &= k9_restore(false, "port back to hardware ICL");
	}
	if (changed || (!ok && (k9_ticks % 12) == 1)) {
		printf("SWEET CHG: 1123 %s (APSD %02x) %s (snk %02x)%s -> ICL %s%u mA, FCC %u mA (cap %u), FV %u mV: %s\n",
		    chg_apsd_name(apsd), apsd, chg_rp_name(snk), snk, hot ? " HOT" : "", icl ? "" : "hardware ",
		    icl ? icl : 500, fcc, CHG_FCC_MA, k9.want.fv_mv, ok ? "applied" : "NOT all applied");
	}
	k9.plugged = true;
	k9.icl = icl;
	k9.apsd = apsd;
	k9.snk = snk;
out:
	if (log30) {
		k9_line();
	}
	lck_mtx_unlock(&k9_mtx);
	return true;
}

static int
sysctl_sweet_chg SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = k9_on, changed = 0;
	int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value != 0 && value != 1) {
		return EINVAL;
	}
	if (sweet_spmi_init() != 0) {
		return ENXIO;
	}
	lck_mtx_lock(&k9_mtx);
	if (value && !k9_on) {
		if (!k9_save()) {
			lck_mtx_unlock(&k9_mtx);
			return EIO;
		}
		sweet_spmi_write_runtime(1);
		k9_on = 1;
		k9_ticks = 0;
		k9.plugged = false;
		k9.icl = k9.fcc = 0;
		k9_heal();
		printf("SWEET CHG: 1123 kern.sweet_chg=1 (SDP %d mA, FCC cap %u mA, watchdog untouched)\n",
		    k9_sdp_ma, CHG_FCC_MA);
	} else if (!value && k9_on) {
		if (chg_test.addr && !chg_test_end("kern.sweet_chg=0")) {
			lck_mtx_unlock(&k9_mtx);
			return EIO;
		}
		k9_on = 0;
		k9_restore(true, "kern.sweet_chg=0");
		sweet_spmi_write_runtime(0);
		k9.plugged = false;
	}
	lck_mtx_unlock(&k9_mtx);
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, chg, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, sysctl_sweet_chg, "I",
    "1123: 1 = kernel keeps USB charging set up (ICL from port type, FCC <= ABL, default); 0 = ABL's setup");

static int
sysctl_sweet_chg_sdp_ma SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = k9_sdp_ma, changed = 0;
	int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value < 500 || value > 900 || (value % 50) != 0) {
		return EINVAL;
	}
	k9_sdp_ma = value;
	printf("SWEET CHG: 1123 SDP input limit %d mA%s\n", value, value > 500 ? " (above USB 2.0; AICL still on)" : "");
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, chg_sdp_ma, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, sysctl_sweet_chg_sdp_ma,
    "I", "1123: SDP (PC port) input limit with kern.sweet_chg=1: 500 (hardware) .. 900 mA (default 900)");

static int
sysctl_sweet_chg_rp3_ma SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = k9_rp3_ma, changed = 0;
	int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value < 1500 || value > 3000 || (value % 50) != 0) {
		return EINVAL;
	}
	k9_rp3_ma = value;
	printf("SWEET CHG: PWR-04 Type-C Rp 3.0 A input limit %d mA (AICL stays on)\n", value);
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, chg_rp3_ma, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, sysctl_sweet_chg_rp3_ma,
    "I", "PWR-04: Type-C Rp 3.0 A input limit with kern.sweet_chg=1: 1500..3000 mA (default 2000)");

/*
 * PWR-04, PWR-21: what the port offers, for SweetBattery (iOS AdapterDetails): its advertised current (not the
 * momentary input limit, which AICL moves), and Apple's IOPSKeys.h family of what was detected. No USB PD here:
 * a PD charger is seen as its Type-C resistor. 1 = plugged, 0 = not, -1 = unknown.
 */
int sweet_charger_get_adapter(unsigned *ma, unsigned *vbus_mv, uint32_t *family, const char **desc);
int
sweet_charger_get_adapter(unsigned *ma, unsigned *vbus_mv, uint32_t *family, const char **desc)
{
	uint8_t usbin = 0, apsd_st = 0, apsd = 0, snk = 0;
	if (sweet_spmi_init() != 0 || !chg_rd(0x1310, &usbin) || !chg_rd(0x1307, &apsd_st) ||
	    !chg_rd(0x1308, &apsd) || !chg_rd(0x1506, &snk)) {
		return -1;
	}
	if (!(usbin & 0x10)) {
		return 0;
	}
	*vbus_mv = 5000;
	if (snk & 0x06) {
		*ma = (snk & 0x02) ? 3000 : 1500;
		*family = 0xe0004009u;          /* Type-C current */
		*desc = "usb type-c";
	} else if (!(apsd_st & 1)) {
		*ma = 500;
		*family = 0xe0004007u;          /* unknown USB */
		*desc = "usb";
	} else if (apsd & 0x68) {
		*ma = 1500;
		*family = 0xe0004004u;          /* DCP */
		*desc = "usb charger";
	} else if (apsd & 0x04) {
		*ma = 1500;
		*family = 0xe0004005u;          /* CDP */
		*desc = "usb charging host";
	} else if (apsd & 0x01) {
		*ma = 500;
		*family = 0xe0004000u;          /* SDP */
		*desc = "usb host";
	} else {
		*ma = 500;
		*family = 0xe0004007u;
		*desc = "usb";
	}
	return 1;
}

static int
sysctl_sweet_chg_state SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	if (sweet_spmi_init() != 0) {
		return ENXIO;
	}
	uint8_t st1 = 0, fcc = 0, fv = 0, st7 = 0, icfg = 0, iclst = 0, aicl = 0;
	uint8_t usbin = 0, apsd = 0, snk = 0, misc = 0, sub = 0, en = 0, il = 0;
	uint8_t pd_type = 0, pd_sub = 0, dcin = 0, dcin_icl = 0;
	int vraw = 0, iraw = 0, mv = 0, ma = 0, c10 = 0;
	if (!chg_rd(0x1006, &st1) || !chg_rd(0x1061, &fcc) || !chg_rd(0x1070, &fv) ||
	    !chg_rd(0x100d, &st7) || !chg_rd(0x1370, &icfg) || !chg_rd(0x1107, &iclst) ||
	    !chg_rd(0x1108, &aicl) || !chg_rd(0x1310, &usbin) || !chg_rd(0x1308, &apsd) ||
	    !chg_rd(0x1506, &snk) || !chg_rd(0x150b, &misc) || !chg_rd(0x1042, &en) ||
	    !chg_rd(0x1340, &il)) {
		return EIO;
	}
	(void)chg_rd(0x1704, &pd_type);
	(void)chg_rd(0x1705, &pd_sub);
	(void)chg_rd(0x1410, &dcin);
	(void)chg_rd(0x1470, &dcin_icl);
	if (!chg_word(0x48c0, &vraw) && !chg_word(0x48c2, &iraw) && chg_rd(0x4805, &sub)) {
		mv = (int)((int64_t)(uint16_t)vraw * 194637 / 1000000);
		ma = (int)(-((int64_t)iraw * (sub == 3 ? 152588 : 305176)) / 1000000);
	}
	static const char *states[] = { "inhibit", "trickle", "pre", "fast", "taper", "terminate", "pause", "disabled" };
	bool temp_ok = sweet_battery_temperature(&c10) == 0;
	const char *zone = (st7 & 0x08) ? "too-hot" : (st7 & 0x04) ? "too-cold" :
	    (st7 & 0x20) ? "soft-hot" : (st7 & 0x10) ? "soft-cold" : "normal";
	/* PWR-08: read-only PM7250B BCL (SID 2, 0x1d00, qcom,bcl-v5) telemetry. */
	uint8_t bcl_en = 0, bcl_irq = 0, bcl_vr = 0x7f, bcl_ir = 0;
	bool bcl_ok = chg_rd(0x1d46, &bcl_en) && chg_rd(0x1d08, &bcl_irq) &&
	    chg_rd(0x1d76, &bcl_vr) && chg_rd(0x1d86, &bcl_ir);
	char bcl_str[80];
	if (bcl_ok) {
		int bcl_ibat_ma = (int)(((int64_t)(int8_t)bcl_ir * (sub == 3 ? 39063 : 78127)) / 1000);
		if (bcl_vr == 0x7f) {
			snprintf(bcl_str, sizeof(bcl_str), " bcl=en:%02x,irq:%02x,v:na,i:%+dmA",
			    bcl_en, bcl_irq, bcl_ibat_ma);
		} else {
			int bcl_vbat_mv = (int)(((unsigned)bcl_vr * 49827u) / 1000u);
			snprintf(bcl_str, sizeof(bcl_str), " bcl=en:%02x,irq:%02x,v:%dmV,i:%+dmA",
			    bcl_en, bcl_irq, bcl_vbat_mv, bcl_ibat_ma);
		}
	} else {
		bcl_str[0] = '\0';
	}
	char buf[384];
	snprintf(buf, sizeof(buf),
	    "plugged=%d port=%s rp=%s cc=%s state=%s icl=%u/%u/%umA fcc=%umA fv=%umV batt=%dmV(%+dmA) "
	    "temp=%d.%dC%s zone=%s step=%d/%d en=%d suspend=%d full=%u pdphy=%02x:%02x dcin=%d(%umA)%s",
	    (usbin & 0x10) ? 1 : 0, chg_apsd_name(apsd), chg_rp_name(snk), (misc & 1) ? "CC2" : "CC1",
	    states[st1 & 7], icfg * 50u, iclst * 50u, aicl * 50u, fcc * 50u, 3600u + fv * 10u,
	    mv, ma, c10 / 100, (c10 < 0 ? -c10 : c10) % 100 / 10, temp_ok ? "" : "(old)", zone,
	    k9.step.row, k9.step.step, en & 1, il & 1, chg_full_count, pd_type, pd_sub,
	    (dcin & 0x10) ? 1 : 0, dcin_icl * 50u, bcl_str);
	return sysctl_io_string(req, buf, sizeof(buf), 0, NULL);
}
SYSCTL_PROC(_nami_power, OID_AUTO, chg_state, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_chg_state, "A", "PWR-04: PM7250B charger, Type-C, battery, and PD PHY status");

static int
sysctl_sweet_chg_dump SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = 0, changed = 0;
	int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed || value != 1) {
		return error;
	}
	if (sweet_spmi_init() != 0) {
		return ENXIO;
	}
	static const uint8_t periph[] = { 0x10, 0x11, 0x12, 0x13, 0x15, 0x16, 0x1d };
	for (unsigned p = 0; p < sizeof(periph); p++) {
		for (unsigned row = 0; row < 0x100; row += 16) {
			char line[120];
			int len = snprintf(line, sizeof(line), "SWEET CHGDUMP: %02x%02x:", periph[p], row);
			for (unsigned o = row; o < row + 16; o++) {
				uint8_t v;
				if (chg_rd(((unsigned)periph[p] << 8) | o, &v)) {
					len += snprintf(line + len, sizeof(line) - len, " %02x", v);
				} else {
					len += snprintf(line + len, sizeof(line) - len, " ??");
				}
			}
			printf("%s\n", line);
		}
	}
	sweet_charger_dump();
	printf("SWEET CHG: 1123 kern.sweet_chg=%d, ABL values %s\n", k9_on, k9_saved ? "saved" : "not saved yet");
	return 0;
}
SYSCTL_PROC(_nami_power, OID_AUTO, chg_dump, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, sysctl_sweet_chg_dump, "I",
    "1123: write 1 = read-only dump of the PM7250B charger registers to the klog");

static int
sysctl_sweet_batt SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	if (sweet_spmi_init() != 0) {
		return ENXIO;
	}
	int vraw = 0, iraw = 0;
	uint8_t sub = 0, usbin = 0;
	if (chg_word(0x48c0, &vraw) || chg_word(0x48c2, &iraw) || !chg_rd(0x4805, &sub) || !chg_rd(0x1310, &usbin)) {
		return EIO;
	}
	int mv = (int)((int64_t)(uint16_t)vraw * 194637 / 1000000);
	int ma = (int)(-((int64_t)iraw * (sub == 3 ? 152588 : 305176)) / 1000000);
	char s[64];
	int n = snprintf(s, sizeof(s), "%d mV %+d mA (%s)", mv, ma, (usbin & 0x10) ? "plugged" : "unplugged");
	size_t outlen = (n >= 0 && (size_t)n < sizeof(s)) ? (size_t)n + 1 : sizeof(s);
	return SYSCTL_OUT(req, s, outlen);
}
SYSCTL_PROC(_nami_power, OID_AUTO, batt, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_sweet_batt, "A",
    "PM7250B battery voltage, current, and USBIN plug state");

/*
 * ---- PWR-21: external power signal (used by the sleep code, PWR-20) ----
 *
 * USBIN_INT_RT_STS 0x1310 bit 4 (USBIN_PLUGIN) is the comparator on the USBIN pin: it says whether a cable
 * supplies VBUS, whatever the charger does with it (still 1 while charging or the USB input is suspended).
 * A thread reads that one register once a second while the CPUs are awake and keeps the result here.
 *
 * sweet_power_external()          1 = VBUS present, 0 = none, -1 = not read yet. Any context: one atomic load.
 * sweet_power_external_refresh()  the same after reading the register now. Thread context (SPMI, a mutex).
 * sweet_pm_notify_external_changed(external)  called on every change, first reading included, from the thread
 *                                 that saw it (the poll thread or a refresh caller) with no lock held.
 */
int sweet_power_external(void);
int sweet_power_external_refresh(void);
void sweet_power_external_start(void);
extern void sweet_pm_notify_external_changed(int external);
extern void sweet_battery_kick(void);   /* SweetBattery.cpp: poll now, iOS sees the cable at once */

static LCK_MTX_DECLARE(ext_mtx, &k9_grp);
static int ext_state = -1;
static int ext_notified = -1;           /* ext_mtx */
static bool ext_notifying;              /* ext_mtx: one thread delivers, so changes arrive in order */
static int ext_started;
static uint32_t ext_changes;

/* Replaced by the real one in IOPMrootDomain.cpp (PWR-20). */
__attribute__((weak, noinline)) void
sweet_pm_notify_external_changed(__unused int external)
{
}

int
sweet_power_external(void)
{
	return __atomic_load_n(&ext_state, __ATOMIC_RELAXED);
}

int
sweet_power_external_refresh(void)
{
	uint8_t usbin;
	if (sweet_spmi_init() != 0) {
		return sweet_power_external();
	}
	lck_mtx_lock(&ext_mtx);
	if (chg_rd(0x1310, &usbin)) {   /* a failed read keeps the last state */
		__atomic_store_n(&ext_state, (usbin & 0x10) ? 1 : 0, __ATOMIC_RELAXED);
	}
	if (!ext_notifying) {
		ext_notifying = true;
		while (ext_notified != ext_state) {
			int now = ext_notified = ext_state;
			ext_changes++;
			lck_mtx_unlock(&ext_mtx);
			printf("SWEET CHG: external power %s\n", now ? "present" : "gone");
			sweet_pm_notify_external_changed(now);
			sweet_battery_kick();
			lck_mtx_lock(&ext_mtx);
		}
		ext_notifying = false;
	}
	int ret = ext_state;
	lck_mtx_unlock(&ext_mtx);
	return ret;
}

static void
ext_thread(__unused void *arg, __unused wait_result_t wr)
{
	static int chan;
	for (;;) {
		(void)sweet_power_external_refresh();
		chg_test_poll();
		uint64_t deadline, leeway;
		clock_interval_to_deadline(1000, NSEC_PER_MSEC, &deadline);
		nanoseconds_to_absolutetime(250 * NSEC_PER_MSEC, &leeway);
		(void)assert_wait_deadline_with_leeway(&chan, THREAD_UNINT, TIMEOUT_URGENCY_SYS_BACKGROUND, deadline,
		    leeway);
		thread_block(THREAD_CONTINUE_NULL);
	}
}

/* Called once from SweetBattery::start(). */
void
sweet_power_external_start(void)
{
	thread_t thread;
	if (__atomic_exchange_n(&ext_started, 1, __ATOMIC_ACQ_REL)) {
		return;
	}
	if (kernel_thread_start(ext_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		__atomic_store_n(&ext_started, 0, __ATOMIC_RELEASE);
		printf("SWEET CHG: no external power thread\n");
	}
}

SYSCTL_INT(_nami_power, OID_AUTO, external, CTLFLAG_RD | CTLFLAG_LOCKED, &ext_state, 0,
    "PWR-21: cable supplies VBUS: 1 yes, 0 no, -1 not read yet (cached, 1 s)");
SYSCTL_UINT(_nami_power, OID_AUTO, external_changes, CTLFLAG_RD | CTLFLAG_LOCKED, &ext_changes, 0,
    "PWR-21: times kern.sweet_power_external changed, first reading included");

/* PWR-21: discharge tests with the cable in; both end by themselves (chg_test_poll). */
static int
sysctl_sweet_chg_test SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1)
	int value = 0, changed = 0, err;
	uint8_t cur;
	lck_mtx_lock(&k9_mtx);
	if (chg_test.addr == (unsigned)arg2) {
		uint64_t now = mach_continuous_time(), ns = 0;
		if (chg_test.end > now) {
			absolutetime_to_nanoseconds(chg_test.end - now, &ns);
		}
		value = (int)(ns / NSEC_PER_SEC) + 1;
	}
	lck_mtx_unlock(&k9_mtx);
	err = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (err || !changed) {
		return err;
	}
	if (value < 0 || value > CHG_TEST_MAX_S) {
		return EINVAL;
	}
	lck_mtx_lock(&k9_mtx);
	if (!k9_on || !k9_saved || !ext_started) {
		err = ENXIO;
	} else if (value == 0) {
		err = chg_test.addr && !chg_test_end("asked") ? EIO : 0;
	} else if (__atomic_load_n(&chg_soc, __ATOMIC_RELAXED) < CHG_TEST_MIN_SOC + 200) {
		err = EPERM;
	} else if (chg_test.addr && chg_test.addr != (unsigned)arg2) {
		err = EBUSY;
	} else {
		uint64_t abs;
		nanoseconds_to_absolutetime((uint64_t)value * NSEC_PER_SEC, &abs);
		chg_test.end = mach_continuous_time() + abs;
		chg_test.addr = (unsigned)arg2; /* before the write: from here the 1 s thread undoes it */
		uint8_t bit = arg2 == 0x1340 ? 1 : 0;
		if (!chg_rd((unsigned)arg2, &cur) ||
		    sweet_spmi_write(CHG_SID, (unsigned)arg2, (uint8_t)((cur & ~1) | bit)) != 0) {
			(void)chg_test_end("write failed");
			err = EIO;
		} else {
			printf("SWEET CHG: discharge test: %s for %d s\n", bit ? "USB input suspended" : "charging off", value);
		}
	}
	lck_mtx_unlock(&k9_mtx);
	return err;
}
SYSCTL_PROC(_nami_power, OID_AUTO, chg_suspend_s, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0x1340,
    sysctl_sweet_chg_test, "I", "PWR-21: run from the battery with the cable in for N s (test; ends below 30 % etc.; 0 = stop)");
SYSCTL_PROC(_nami_power, OID_AUTO, chg_pause_s, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0x1042,
    sysctl_sweet_chg_test, "I", "PWR-21: do not charge for N s, the phone runs from USB (test; 0 = stop)");

SYSCTL_INT(_nami_power, OID_AUTO, batt_temp_test, CTLFLAG_RW | CTLFLAG_LOCKED, &bt_test, 0,
    "PWR-21: test: pretend this battery temperature, 0.01 C (0 = the real one)");

static int
sysctl_sweet_batt_adc SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int therm = 0, vbat = 0, usb = 0, c10 = 0, mv = 0, ma = 0;
	char s[160];
	if (sweet_spmi_init() != 0) {
		return ENXIO;
	}
	bool tok = adc_read(ADC_BAT_THERM, true, &therm) == 0 && sweet_therm_c10(therm, &c10) == 0;
	bool vok = adc_read(0x84, false, &vbat) == 0;   /* VBAT_SNS, divided by 3 */
	(void)chg_mv_ma(&mv, &ma);
	bool uok = adc_read(0x08, false, &usb) == 0;    /* USB_IN_V, divided by 16 */
	int n = snprintf(s, sizeof(s), "therm=%dmV temp=%d.%02dC(%s) vbat_adc=%dmV(%s) vbat_qg=%dmV(%+dmA) vusb=%dmV(%s) "
	    "reads=%u fails=%u", therm, c10 / 100, (c10 < 0 ? -c10 : c10) % 100, tok ? "ok" : "bad", vbat * 3,
	    vok ? "ok" : "bad", mv, ma, usb * 16, uok ? "ok" : "bad", bt.reads, bt.fails);
	return SYSCTL_OUT(req, s, (size_t)n + 1);
}
SYSCTL_PROC(_nami_power, OID_AUTO, batt_adc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, sysctl_sweet_batt_adc,
    "A", "PWR-21: battery thermistor, battery and USB voltage measured now by the PM7250B ADC5");

/*
 * PWR-21: raw register pages for diagnosis, read only: kern.sweet_pmic_page=0x10 (SID 2 peripheral), then read
 * kern.sweet_pmic_regs (256 bytes, 16 rows). Peripherals outside sweet_spmi_read()'s list show "??".
 */
static int pmic_page = 0x10;
SYSCTL_INT(_nami_power, OID_AUTO, pmic_page, CTLFLAG_RW | CTLFLAG_LOCKED, &pmic_page, 0,
    "PWR-21: PM7250B peripheral (address bits 15:8) shown by kern.sweet_pmic_regs");

static int
sysctl_sweet_pmic_regs SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	static char buf[16 * 56 + 1];
	if (sweet_spmi_init() != 0) {
		return ENXIO;
	}
	lck_mtx_lock(&k9_mtx);
	int len = 0;
	unsigned page = (unsigned)pmic_page & 0xffu;
	for (unsigned o = 0; o < 0x100; o++) {
		uint8_t v;
		if ((o & 15) == 0) {
			len += snprintf(buf + len, sizeof(buf) - len, "%s%02x%02x:", o ? "\n" : "", page, o);
		}
		if (chg_rd((page << 8) | o, &v)) {
			len += snprintf(buf + len, sizeof(buf) - len, " %02x", v);
		} else {
			len += snprintf(buf + len, sizeof(buf) - len, " ??");
		}
	}
	int err = SYSCTL_OUT(req, buf, (size_t)len + 1);
	lck_mtx_unlock(&k9_mtx);
	return err;
}
SYSCTL_PROC(_nami_power, OID_AUTO, pmic_regs, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0,
    sysctl_sweet_pmic_regs, "A", "PWR-21: read-only dump of the PM7250B peripheral in kern.sweet_pmic_page");
#endif /* ARM64_BOARD_CONFIG_SWEET */
