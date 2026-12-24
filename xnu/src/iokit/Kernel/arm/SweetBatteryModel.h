/*
 * PWR-21: the arithmetic of the redfin fuel gauge (SweetBattery.cpp), free of kernel calls so that
 * tools/tests/battery_model_test.cpp runs the same code on the host. Integers only.
 *
 * Charge is counted by the PM7250B QG hardware and corrected from the resting voltage. Units: soc in centi-percent
 * (0..10000), temperature in centi-degC, current in mA (positive = into the battery).
 */
#ifndef SWEET_BATTERY_MODEL_H
#define SWEET_BATTERY_MODEL_H
#include <stdint.h>

namespace sweetbatt {

/*
 * Open-circuit voltage, mV, at 0/10/25/40/50 C: mean of the two redfin cells in the stock device tree
 * (qcom,4228969_Google_R3_LSN_4000mAh and 4433119_Google_R3_COS_4000mAh). Linux reads pc-temp-v1-lut while
 * charging and pc-temp-v2-lut otherwise (qg-battery-profile.c lookup_soc_ocv); they are up to 45 mV apart.
 */
static const uint8_t kSocPct[56] = {
	 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44,
	46, 48, 50, 52, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 78, 80, 82, 84, 86, 88, 90, 92, 94, 96, 98, 100,
};
static const int kTempC10[5] = { 0, 1000, 2500, 4000, 5000 };
static const uint16_t kOcvDischarge[56][5] = {
	{ 2958, 2951, 2951, 2955, 2952 }, /*   0% */
	{ 3261, 3295, 3311, 3323, 3313 }, /*   1% */
	{ 3449, 3441, 3447, 3450, 3441 }, /*   2% */
	{ 3542, 3534, 3535, 3536, 3528 }, /*   3% */
	{ 3604, 3598, 3599, 3599, 3591 }, /*   4% */
	{ 3641, 3640, 3647, 3647, 3639 }, /*   5% */
	{ 3658, 3659, 3672, 3672, 3666 }, /*   6% */
	{ 3665, 3667, 3679, 3678, 3673 }, /*   7% */
	{ 3670, 3672, 3681, 3681, 3676 }, /*   8% */
	{ 3675, 3675, 3683, 3682, 3677 }, /*   9% */
	{ 3679, 3679, 3685, 3683, 3678 }, /*  10% */
	{ 3689, 3688, 3690, 3687, 3682 }, /*  12% */
	{ 3700, 3703, 3705, 3702, 3696 }, /*  14% */
	{ 3712, 3718, 3719, 3715, 3709 }, /*  16% */
	{ 3723, 3730, 3731, 3726, 3721 }, /*  18% */
	{ 3734, 3740, 3741, 3735, 3730 }, /*  20% */
	{ 3742, 3750, 3749, 3743, 3738 }, /*  22% */
	{ 3750, 3757, 3757, 3752, 3747 }, /*  24% */
	{ 3757, 3763, 3764, 3762, 3758 }, /*  26% */
	{ 3763, 3768, 3771, 3772, 3769 }, /*  28% */
	{ 3769, 3773, 3778, 3781, 3779 }, /*  30% */
	{ 3774, 3777, 3785, 3788, 3788 }, /*  32% */
	{ 3779, 3782, 3792, 3795, 3795 }, /*  34% */
	{ 3784, 3788, 3798, 3802, 3802 }, /*  36% */
	{ 3789, 3794, 3805, 3809, 3809 }, /*  38% */
	{ 3794, 3803, 3813, 3816, 3817 }, /*  40% */
	{ 3799, 3813, 3821, 3825, 3825 }, /*  42% */
	{ 3807, 3824, 3831, 3834, 3835 }, /*  44% */
	{ 3816, 3835, 3841, 3844, 3845 }, /*  46% */
	{ 3827, 3847, 3852, 3854, 3856 }, /*  48% */
	{ 3843, 3859, 3864, 3866, 3867 }, /*  50% */
	{ 3860, 3873, 3878, 3880, 3881 }, /*  52% */
	{ 3876, 3889, 3895, 3899, 3901 }, /*  54% */
	{ 3893, 3905, 3915, 3921, 3924 }, /*  56% */
	{ 3911, 3924, 3936, 3943, 3945 }, /*  58% */
	{ 3930, 3944, 3959, 3963, 3964 }, /*  60% */
	{ 3950, 3966, 3981, 3983, 3983 }, /*  62% */
	{ 3971, 3989, 4000, 4001, 4001 }, /*  64% */
	{ 3994, 4013, 4018, 4019, 4020 }, /*  66% */
	{ 4017, 4035, 4037, 4038, 4039 }, /*  68% */
	{ 4042, 4056, 4057, 4058, 4059 }, /*  70% */
	{ 4064, 4077, 4078, 4079, 4080 }, /*  72% */
	{ 4085, 4099, 4100, 4101, 4102 }, /*  74% */
	{ 4106, 4121, 4122, 4123, 4124 }, /*  76% */
	{ 4129, 4144, 4145, 4146, 4147 }, /*  78% */
	{ 4154, 4168, 4169, 4169, 4171 }, /*  80% */
	{ 4179, 4192, 4192, 4193, 4194 }, /*  82% */
	{ 4203, 4216, 4217, 4218, 4218 }, /*  84% */
	{ 4228, 4241, 4241, 4242, 4243 }, /*  86% */
	{ 4253, 4266, 4266, 4266, 4267 }, /*  88% */
	{ 4279, 4291, 4290, 4290, 4291 }, /*  90% */
	{ 4303, 4315, 4314, 4314, 4314 }, /*  92% */
	{ 4327, 4338, 4336, 4336, 4337 }, /*  94% */
	{ 4355, 4363, 4361, 4360, 4361 }, /*  96% */
	{ 4387, 4391, 4389, 4386, 4386 }, /*  98% */
	{ 4423, 4422, 4418, 4413, 4413 }, /* 100% */
};
static const uint16_t kOcvCharge[56][5] = {
	{ 3000, 3000, 3000, 3000, 3000 }, /*   0% */
	{ 3383, 3376, 3384, 3378, 3368 }, /*   1% */
	{ 3514, 3505, 3502, 3495, 3486 }, /*   2% */
	{ 3593, 3584, 3580, 3571, 3562 }, /*   3% */
	{ 3650, 3642, 3636, 3628, 3619 }, /*   4% */
	{ 3691, 3684, 3678, 3670, 3662 }, /*   5% */
	{ 3707, 3702, 3698, 3691, 3685 }, /*   6% */
	{ 3712, 3707, 3702, 3696, 3690 }, /*   7% */
	{ 3716, 3710, 3704, 3697, 3691 }, /*   8% */
	{ 3720, 3712, 3706, 3699, 3693 }, /*   9% */
	{ 3725, 3716, 3708, 3701, 3696 }, /*  10% */
	{ 3737, 3726, 3718, 3711, 3704 }, /*  12% */
	{ 3751, 3741, 3734, 3726, 3719 }, /*  14% */
	{ 3766, 3757, 3749, 3741, 3735 }, /*  16% */
	{ 3780, 3771, 3763, 3755, 3748 }, /*  18% */
	{ 3792, 3782, 3775, 3766, 3759 }, /*  20% */
	{ 3800, 3793, 3786, 3777, 3769 }, /*  22% */
	{ 3807, 3802, 3794, 3785, 3778 }, /*  24% */
	{ 3812, 3807, 3800, 3791, 3785 }, /*  26% */
	{ 3816, 3811, 3804, 3797, 3792 }, /*  28% */
	{ 3820, 3815, 3809, 3802, 3798 }, /*  30% */
	{ 3824, 3818, 3813, 3807, 3804 }, /*  32% */
	{ 3828, 3821, 3817, 3813, 3811 }, /*  34% */
	{ 3833, 3825, 3823, 3819, 3817 }, /*  36% */
	{ 3839, 3829, 3829, 3826, 3824 }, /*  38% */
	{ 3845, 3834, 3836, 3833, 3832 }, /*  40% */
	{ 3852, 3839, 3843, 3842, 3841 }, /*  42% */
	{ 3860, 3846, 3851, 3851, 3850 }, /*  44% */
	{ 3868, 3856, 3859, 3861, 3861 }, /*  46% */
	{ 3877, 3870, 3868, 3872, 3872 }, /*  48% */
	{ 3887, 3885, 3878, 3883, 3884 }, /*  50% */
	{ 3898, 3903, 3890, 3897, 3899 }, /*  52% */
	{ 3909, 3920, 3910, 3919, 3921 }, /*  54% */
	{ 3921, 3936, 3938, 3944, 3945 }, /*  56% */
	{ 3934, 3951, 3961, 3964, 3964 }, /*  58% */
	{ 3947, 3966, 3978, 3981, 3982 }, /*  60% */
	{ 3961, 3982, 3994, 3998, 3999 }, /*  62% */
	{ 3976, 3999, 4011, 4016, 4018 }, /*  64% */
	{ 3991, 4016, 4030, 4035, 4036 }, /*  66% */
	{ 4008, 4035, 4049, 4055, 4056 }, /*  68% */
	{ 4026, 4054, 4069, 4075, 4076 }, /*  70% */
	{ 4044, 4074, 4089, 4096, 4098 }, /*  72% */
	{ 4064, 4094, 4111, 4118, 4120 }, /*  74% */
	{ 4083, 4116, 4133, 4141, 4143 }, /*  76% */
	{ 4104, 4138, 4156, 4164, 4166 }, /*  78% */
	{ 4125, 4160, 4179, 4188, 4190 }, /*  80% */
	{ 4146, 4183, 4203, 4212, 4215 }, /*  82% */
	{ 4168, 4207, 4228, 4237, 4239 }, /*  84% */
	{ 4190, 4231, 4253, 4261, 4264 }, /*  86% */
	{ 4214, 4256, 4277, 4286, 4288 }, /*  88% */
	{ 4237, 4280, 4302, 4310, 4312 }, /*  90% */
	{ 4261, 4305, 4326, 4333, 4335 }, /*  92% */
	{ 4285, 4329, 4349, 4356, 4357 }, /*  94% */
	{ 4310, 4352, 4372, 4378, 4379 }, /*  96% */
	{ 4336, 4375, 4394, 4401, 4402 }, /*  98% */
	{ 4360, 4400, 4419, 4427, 4428 }, /* 100% */
};

static inline int
clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static inline int
absi(int v)
{
	return v < 0 ? -v : v;
}

static inline uint32_t
isqrt(uint64_t v)
{
	uint64_t r = 0, bit = 1ull << 62;
	while (bit > v) {
		bit >>= 2;
	}
	while (bit) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return (uint32_t)r;
}

/* One table cell row, interpolated over temperature. */
static inline int
ocvRow(const uint16_t table[56][5], unsigned row, int tempC10)
{
	if (tempC10 <= kTempC10[0]) {
		return table[row][0];
	}
	for (unsigned c = 1; c < 5; ++c) {
		if (tempC10 <= kTempC10[c]) {
			int v0 = table[row][c - 1], v1 = table[row][c];
			return v0 + (v1 - v0) * (tempC10 - kTempC10[c - 1]) / (kTempC10[c] - kTempC10[c - 1]);
		}
	}
	return table[row][4];
}

/* Open-circuit voltage -> state of charge, centi-percent. */
static inline int
socFromOcv(int mv, int tempC10, bool charging)
{
	const uint16_t (*table)[5] = charging ? kOcvCharge : kOcvDischarge;
	int prev = ocvRow(table, 0, tempC10);
	if (mv <= prev) {
		return 0;
	}
	for (unsigned i = 1; i < 56; ++i) {
		int cur = ocvRow(table, i, tempC10);
		if (mv < cur) {
			int ds = (kSocPct[i] - kSocPct[i - 1]) * 100;
			return kSocPct[i - 1] * 100 + (mv - prev) * ds / (cur - prev);
		}
		prev = cur;
	}
	return 10000;
}

/* Cell + board resistance, mOhm (pc-temp-z1-lut). */
static inline int
rbatMohm(int tempC10)
{
	static const int r[5] = { 140, 131, 122, 119, 118 };
	if (tempC10 <= kTempC10[0]) {
		return r[0];
	}
	for (unsigned i = 1; i < 5; ++i) {
		if (tempC10 <= kTempC10[i]) {
			return r[i - 1] + (r[i] - r[i - 1]) * (tempC10 - kTempC10[i - 1]) / (kTempC10[i] - kTempC10[i - 1]);
		}
	}
	return r[4];
}

/*
 * Polarisation: after the current changes the cell's voltage moves on for the better part of an hour (up while
 * charging, down on battery) beyond current x resistance. Two running means of the current show how much of that is
 * still to come. Measured on this phone (PWR-23): unplugged after charging at 1.2 A, the voltage said 67 mV (6 %) too
 * much, 5 minutes later 40 mV, 30 minutes later 5 mV.
 */
struct Polar {
	int fast, slow;         /* mean current, mA: 3 and 15 minutes */
	int unknown;            /* mA: what may have flowed before the first poll, fading over 15 minutes */

	void reset(void)
	{
		fast = slow = 0;
		unknown = 600;
	}
	void update(int ma, uint64_t ms)
	{
		int64_t dt = ms > 7200000 ? 7200000 : (int64_t)ms;
		fast += (int)((ma - fast) * dt / (180000 + dt));
		int64_t d = (ma - slow) * dt, step = d / (900000 + dt);
		slow += step ? (int)step : d > 0 ? 1 : d < 0 ? -1 : 0;
		unknown -= (int)((unknown * dt + 899999) / (900000 + dt));
		unknown = unknown < 0 ? 0 : unknown;
	}
	/* mV the voltage may still be off */
	int mv(int ma) const
	{
		return (absi(fast - ma) * 25 + absi(slow - ma) * 40 + unknown * 40) / 1000;
	}
};

/*
 * How far a voltage estimate may be off (1 sigma, centi-percent): 8 mV of table and ADC error, 30 mOhm of doubt about
 * the resistance, the polarisation still to come (see above) and 10 mV more until the cell has rested for 10 minutes,
 * 12 mV for the charge/discharge hysteresis, through the local slope of the curve. On the plateau near 40 % that is
 * several percent; near 85 % about one.
 */
static inline int
ocvSigma(int ocvMv, int ma, int polarMv, unsigned restSec, int tempC10, bool charging)
{
	int64_t ir = (int64_t)absi(ma) * 30 / 1000;
	int64_t relax = polarMv + (restSec >= 600 ? 0 : 10);
	int mvSigma = (int)isqrt((uint64_t)(8 * 8 + 12 * 12 + ir * ir + relax * relax));
	int up = socFromOcv(ocvMv + mvSigma, tempC10, charging);
	int down = socFromOcv(ocvMv - mvSigma, tempC10, charging);
	int sigma = (up - down) / 2;
	if (up >= 10000) {
		/* the table ends 15..30 mV below a full cell's resting voltage: up there it only says "nearly full" */
		int below = socFromOcv(ocvMv, tempC10, charging) - down;
		sigma = below < 250 ? 250 : below;
	}
	return sigma < 60 ? 60 : sigma;
}

/* State of charge with its uncertainty; the coulomb count moves it, voltage corrects it when that helps. */
struct Gauge {
	int64_t uah;            /* charge now */
	int64_t capUah;         /* full charge */
	int sigma;              /* 1 sigma, centi-percent */
	int64_t noise;          /* sigma^2 growth not yet folded in, centi-percent^2 / 1000 */
	unsigned disagree;      /* consecutive voltage checks far outside the claimed uncertainty */

	int soc(void) const
	{
		return (int)((uah * 10000 + capUah / 2) / capUah);
	}
	void set(int socCenti, int sigmaCenti)
	{
		uah = capUah * clampi(socCenti, 0, 10000) / 10000;
		sigma = clampi(sigmaCenti, 20, 3000);
		noise = 0;
		disagree = 0;
	}
	/* mA for ms. The doubt grows by 6 % of the charge moved (the capacity may be off) and by 4 mA of current offset. */
	void count(int ma, uint64_t ms)
	{
		int64_t moved = (int64_t)ma * (int64_t)ms / 3600;
		uah += moved;
		if (uah < 0) {
			uah = 0;
		} else if (uah > capUah) {
			uah = capUah;
		}
		int64_t a = moved < 0 ? -moved : moved;
		int64_t doubt = a * 60 / 1000 + (int64_t)(ms * 4 / 3600);       /* uAh */
		noise += doubt * 10000 * 1000 / capUah;                         /* centi-percent / 1000 */
		if (noise >= 1000) {
			sigma = clampi(sigma + (int)(noise / 1000), 20, 3000);  /* errors of one sign: they add */
			noise %= 1000;
		}
	}
	/*
	 * A voltage estimate of `v` +- `vs`. Used only when it says more than the count already does, so a biased
	 * curve cannot drag a good count: one update, then not again until the count is the worse of the two.
	 * A count that stays more than 3 sigma away for 10 checks was wrong: its claimed accuracy is dropped.
	 * While the cell's voltage still has more than 25 mV to settle (`polarMv`), only a count that knows nothing
	 * (8 % or worse) is corrected: such an estimate is off to one side, which weighing it by its size does not cure.
	 * Returns true when the charge was changed.
	 */
	bool voltage(int v, int vs, int polarMv)
	{
		if (polarMv > 25 && sigma < 800) {
			return false;
		}
		int diff = v - soc();
		int both = (int)isqrt((uint64_t)((int64_t)sigma * sigma + (int64_t)vs * vs));
		if (absi(diff) > 3 * both) {
			if (++disagree >= 10) {
				sigma = clampi(absi(diff), sigma, 3000);
				disagree = 0;
			}
		} else {
			disagree = 0;
		}
		if (sigma <= vs) {
			return false;
		}
		int64_t p = (int64_t)sigma * sigma, r = (int64_t)vs * vs;
		int next = soc() + (int)((int64_t)diff * p / (p + r));
		int s = (int)isqrt((uint64_t)(p * r / (p + r)));
		set(next, s);
		return true;
	}
};

/*
 * The empty end, from the stock limits: qcom,vbatt-cutoff-mv 3300 (0 %), qcom,fvss-vbatt-mv 3420. On battery, below
 * 3420 mV the shown value is scaled to reach 0 at 3300 mV whatever the count says; above it a count of 0 shows 1 %,
 * so only a really empty cell can show 0. `critical` (SpringBoard powers off at once) needs 4 polls in a row (20 s)
 * at 0 below 3300 mV, no external power and a resting voltage below 3450 mV: a load dip on a healthy cell fails that.
 */
struct Empty {
	int entry;              /* shown value when the voltage fell below 3420 mV, -1 = above */
	unsigned lowPolls;
	bool critical;

	void reset(void)
	{
		entry = -1;
		lowPolls = 0;
		critical = false;
	}
	int apply(int shown, int mv, int ocvMv, bool external)
	{
		if (external || mv >= 3420) {
			reset();
			return shown < 1 ? 1 : shown;
		}
		if (entry < 0) {
			entry = shown < 1 ? 1 : shown;
		}
		int scaled = mv <= 3300 ? 0 : (entry * (mv - 3300) + 119) / 120;
		shown = scaled < shown ? scaled : shown;
		bool empty = shown <= 0 && mv < 3300 && ocvMv < 3450;
		if (!empty) {
			lowPolls = 0;
			critical = false;
			return shown < 1 ? 1 : shown;
		}
		if (++lowPolls >= 4) {
			critical = true;
		}
		return critical ? 0 : 1;
	}
};

/*
 * What survives a reset: 11 bytes, two copies written in turn. Little endian:
 * 0-1 charge in centi-percent | sequence << 14, 2 its uncertainty / 20, 3-5 RTC seconds / 4, 6 checksum of Android's
 * own state, 7-8 charge taken in since we count it, in percent of a full one (100 = one cycle), 9 measured capacity
 * (0 = none, else 2000 + 10 * (n - 1) mAh), 10 CRC-8. The first format (PWR-21) had 'S', the sequence, and no cycles.
 */
struct Record {
	unsigned soc, sigma, rtc, cycles, capMah;
	uint8_t seq, android;
};
static const unsigned kRecordLen = 11;

static inline uint8_t
crc8(const uint8_t *data, unsigned len, uint8_t crc)
{
	while (len--) {
		crc ^= *data++;
		for (unsigned b = 0; b < 8; ++b) {
			crc = (uint8_t)((crc & 0x80) ? (crc << 1) ^ 0x31 : crc << 1);
		}
	}
	return crc;
}

static inline void
recordPack(const Record *r, uint8_t *b)
{
	unsigned word = (r->soc > 10000 ? 10000 : r->soc) | (unsigned)(r->seq & 3) << 14, rtc = r->rtc >> 2;
	unsigned cycles = r->cycles > 0xffff ? 0xffff : r->cycles;
	b[0] = (uint8_t)word;
	b[1] = (uint8_t)(word >> 8);
	b[2] = (uint8_t)(r->sigma / 20 > 255 ? 255 : r->sigma / 20);
	b[3] = (uint8_t)rtc;
	b[4] = (uint8_t)(rtc >> 8);
	b[5] = (uint8_t)(rtc >> 16);
	b[6] = r->android;
	b[7] = (uint8_t)cycles;
	b[8] = (uint8_t)(cycles >> 8);
	b[9] = r->capMah < 2000 || r->capMah > 4540 ? 0 : (uint8_t)((r->capMah - 2000) / 10 + 1);
	b[10] = crc8(b, 10, 0x5a);
}

/* `now`: RTC seconds, for the bits of the time that are not stored. */
static inline bool
recordParse(const uint8_t *b, uint32_t now, Record *r)
{
	if (crc8(b, 10, 0x5a) == b[10]) {
		unsigned word = b[0] | (unsigned)b[1] << 8;
		r->soc = word & 0x3fff;
		r->seq = (uint8_t)(word >> 14);
		r->sigma = b[2] * 20u;
		uint32_t low = (b[3] | (uint32_t)b[4] << 8 | (uint32_t)b[5] << 16) << 2;
		r->rtc = low ? (now & 0xfc000000u) | low : 0;
		if (r->rtc > now && r->rtc >= 0x04000000u) {
			r->rtc -= 0x04000000u;
		}
		r->android = b[6];
		r->cycles = b[7] | (unsigned)b[8] << 8;
		r->capMah = b[9] ? 2000 + (b[9] - 1u) * 10 : 0;
		return r->soc <= 10000;
	}
	if (b[0] == 'S' && crc8(b, 10, 0xff) == b[10]) {
		r->seq = b[1] & 3;
		r->soc = b[2] | (unsigned)b[3] << 8;
		r->sigma = b[4] * 20u;
		r->rtc = b[5] | (uint32_t)b[6] << 8 | (uint32_t)b[7] << 16 | (uint32_t)b[8] << 24;
		r->android = b[9];
		r->cycles = r->capMah = 0;
		return r->soc <= 10000;
	}
	return false;
}

} /* namespace sweetbatt */
#endif /* SWEET_BATTERY_MODEL_H */
