/*
 * The battery iOS sees (IOPMPowerSource) on redfin. sweetbattery=1: live PM7250B values; otherwise a static 100 %.
 *
 * PWR-21. Every 5 s, and at once when a cable comes or goes:
 *   charge     counted by the QG hardware (0.3 s samples: running sum 0x4888..0x488f, and a ring of 8 x 76.8 s
 *              averages at 0x48a0 that keeps filling while the APs sleep), times continuous time, minus the QG's
 *              zero error, which is measured while the charger is terminated and the cell carries nothing.
 *   correction from the resting voltage (stock v1/v2 OCV tables) when that is the better of the two; 100 % only when
 *              the charger is seen to finish at its last voltage step; the empty end from 3420 to 3300 mV.
 *              The arithmetic is in SweetBatteryModel.h, tested by tools/tests/battery_model_test.cpp.
 *   reboots    a record in 22 QG SDAM bytes Android does not use (0xb1a5..0xb1ba), else Android's own SDAM value if it
 *              is recent, else voltage.
 *   temperature  the battery thermistor (sweet_battery_temperature()).
 *   cycles     what Android's gauge last stored, and from there on the charge we see going in.
 *   capacity   the percentage uses what Android's gauge learned. Our own measurement (charge moved between two rested
 *              voltages or a full charge, 40 % apart) replaces it for battery health once there is one.
 * The battery-pack service iOS's battery clients look for (PWR-23) gets its values from here: SweetBatteryPack.cpp.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <device/device_types.h> /* io_buf_ptr_t for private OSKext headers */
#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <pexpert/pexpert.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include "SweetBatteryModel.h"
#include "SweetBatteryPack.h"
/* redfin: QG fuel gauge (0x4800) and charger (0x1000) are on PM7250B, SID 2
 * (pm7250b.dtsi qcom,qgauge@4800); sunfish had them on PM6150 SID 0. */
#define BATT_SID 2

/* redfin (0966): 4000 mAh cell, poll every 5 s */
static const unsigned kCapacityMah = 4000;
static const unsigned kPollMs = 5000;

/* bsd/dev/sweet_spmi.c & sweet_charger.c */
extern "C" int sweet_spmi_init(void);
extern "C" int sweet_spmi_read(unsigned sid, unsigned addr, uint8_t *out);
extern "C" int sweet_spmi_write_gauge(unsigned addr, uint8_t val);
extern "C" int sweet_charger_get_adapter(unsigned *ma, unsigned *vbus_mv, uint32_t *family, const char **desc);
extern "C" int sweet_battery_temperature(int *c10);
extern "C" void sweet_charger_set_soc(int centi_percent);
extern "C" uint32_t sweet_charger_full_count(void);
extern "C" int sweet_rtc_seconds(uint32_t *secs);       /* SweetPlatformExpert.cpp: PM8150 RTC, runs while off */
extern "C" void sweet_battery_kick(void);
extern "C" void sweet_power_external_start(void);

class SweetBattery : public IOPMPowerSource {
	OSDeclareDefaultStructors(SweetBattery);
public:
	bool init(OSDictionary *dictionary = NULL) APPLE_KEXT_OVERRIDE;
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
	void free(void) APPLE_KEXT_OVERRIDE;
	/* charge limits, Kiosk/Carrier mode, dates: nothing here acts on them, and nothing may pretend to */
	IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE
	{
		return sweet_battery_refuse("source", properties);
	}
private:
	IOWorkLoop *fLoop;
	IOTimerEventSource *fTimer;
	AppleSmartBatteryPack *fPack;
	bool fTimerAdded, fRunning, fReal;
	int fLastMode;
	unsigned fPolls;
	int fShown;             /* % shown to iOS, -1 until the first reading */
	int fSoc;               /* % counted, before the empty end */
	sweetbatt::Gauge fGauge;
	sweetbatt::Empty fEmpty;
	sweetbatt::Polar fPolar;
	bool fSeeded;
	uint64_t fLastTime;     /* continuous time of the last poll */
	unsigned fLastFifo, fLastN;     /* QG ring position and samples in the running sum at the last poll */
	int64_t fLastSumI, fLastSumV;
	int fMa;                /* mean current since the last poll, offset removed, + = charging */
	int fZeroUa;            /* QG zero error, uA, + = reads as charging */
	bool fZeroKnown;
	unsigned fRestSec;      /* seconds the cell has carried less than 100 mA */
	bool fWasCharging;      /* direction of the last real current: picks the OCV table */
	uint32_t fFullCount;
	int fTempC10;
	bool fTempReal;
	unsigned fNominalCapMah;        /* Android's learned capacity, or the design capacity */
	unsigned fCycleCount;
	bool fHealthKnown;
	uint8_t fAndroidSig;    /* checksum of Android's SDAM state: changes when Android has run */
	uint8_t fSaveSeq;
	unsigned fAndroidCycles, fOurCycles;    /* charge taken in, percent of a full one */
	int64_t fCycleUah;      /* part of the next percent */
	int fSavedSoc;
	uint64_t fSavedTime;
	/* capacity check: charge moved since the last good resting voltage */
	int fAnchorSoc;
	int64_t fAnchorUah;
	unsigned fMeasuredCapMah;
	unsigned fLearnedCapMah;        /* what Android's gauge learned, 0 = nothing in the SDAM (not the design value) */
	unsigned healthMah(void) const { return fMeasuredCapMah ? fMeasuredCapMah : fLearnedCapMah; }

	void putNumber(const char *key, UInt32 value);
	void putBool(const char *key, bool value);
	void publish(int percent, unsigned mv, int ma, int instantMa, bool external, bool capable, bool charging, bool full,
	    bool measured);
	void poll(void);
	void readSdamHealth(void);
	void seed(int ocvMv, int ma, bool charging);
	void save(bool force);
	bool readGauge(unsigned *fifo, unsigned *n, int64_t *sumI, int64_t *sumV);
	int ringMean(unsigned fifo, unsigned entries, int *ua);
	int rawToUa(int64_t raw) const;
	void sampleQg(uint64_t ms, int *meanMa, int *meanMv);
	static void timerFired(OSObject *owner, IOTimerEventSource *sender);
	static IOReturn stopPolling(OSObject *owner, void *, void *, void *, void *);
	static IOReturn kicked(OSObject *owner, void *, void *, void *, void *);
	static bool readWord(unsigned address, uint16_t *value);
public:
	void kick(void);
};
OSDefineMetaClassAndStructors(SweetBattery, IOPMPowerSource);

static SweetBattery *sSweetBattery;     /* set once, never freed: the service is built in */

bool
SweetBattery::init(OSDictionary *dictionary)
{
	/* IOCatalogue calls init(dictionary). This XNU's IOPMPowerSource only
	 * overrides init(void): explicitly run it to allocate its PS dictionary
	 * and symbols, then copy the matching personality into the registry. */
	if (!IOPMPowerSource::init()) {
		return false;
	}
	fLoop = NULL;
	fTimer = NULL;
	fPack = NULL;
	fTimerAdded = fRunning = fReal = false;
	if (dictionary) {
		OSCollectionIterator *it = OSCollectionIterator::withCollection(dictionary);
		if (!it) {
			return false;
		}
		OSObject *object;
		bool ok = true;
		while ((object = it->getNextObject())) {
			const OSSymbol *key = OSDynamicCast(OSSymbol, object);
			if (!key || !setProperty(key, dictionary->getObject(key))) {
				ok = false;
				break;
			}
		}
		it->release();
		if (!ok) {
			return false;
		}
	}
	fLastMode = -1;
	fShown = -1;
	fEmpty.reset();
	fPolar.reset();
	fZeroUa = 15000;        /* measured on this phone in the terminated state, 13..24 mA; refined there */
	fTempC10 = 2500;
	fNominalCapMah = kCapacityMah;
	fSavedSoc = fAnchorSoc = -1;
	return true;
}

void
SweetBattery::putNumber(const char *key, UInt32 value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	OSNumber *number = OSNumber::withNumber(value, 32);
	if (symbol && number) {
		setPSProperty(symbol, number);
	}
	OSSafeReleaseNULL(number);
	OSSafeReleaseNULL(symbol);
}

void
SweetBattery::putBool(const char *key, bool value)
{
	const OSSymbol *symbol = OSSymbol::withCString(key);
	if (symbol) {
		setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
		symbol->release();
	}
}

void
SweetBattery::publish(int percent, unsigned mv, int ma, int instantMa, bool external, bool capable, bool charging,
    bool full, bool measured)
{
	/* Apple's own gauges publish CurrentCapacity in percent of MaxCapacity = 100, and mAh in AppleRaw*. */
	const unsigned rawMah = fSeeded ? (unsigned)(fGauge.uah / 1000) : fNominalCapMah * (unsigned)percent / 100u;
	setBatteryInstalled(true);
	setCurrentCapacity((unsigned)percent);
	setMaxCapacity(100);
	setExternalConnected(external);
	setExternalChargeCapable(capable);
	setIsCharging(charging);
	setAtWarnLevel(measured && !external && percent <= 10);
	setAtCriticalLevel(measured && fEmpty.critical);
	setVoltage(mv);
	setAmperage(ma);
	setTimeRemaining(-1); /* Unknown; never publish zero minutes on error. */
	setCycleCount(fCycleCount);
	putBool("FullyCharged", full);
	putBool("AppleRawExternalConnected", external);
	putNumber("AppleRawCurrentCapacity", rawMah);
	putNumber("AppleRawMaxCapacity", fNominalCapMah);
	if (healthMah()) {
		putNumber("NominalChargeCapacity", healthMah());
	}
	putNumber("DesignCapacity", kCapacityMah);
	putNumber("InstantAmperage", (UInt32)instantMa);
	putNumber("Temperature", (UInt32)fTempC10);     /* centi-degrees C */
	putBool("SweetBatteryHardwareSampleValid", measured);
	/* no full charge, resting voltage or valid record behind the number yet */
	putBool("SweetBatterySOCEstimated", !measured || fGauge.sigma > 500);
	putNumber("SweetBatterySOCErrorCentiPercent", measured ? (UInt32)fGauge.sigma : 10000);
	putBool("SweetBatteryCurrentOffsetMeasured", fZeroKnown);
	putBool("SweetBatteryTemperatureEstimated", !fTempReal);
	putBool("SweetBatteryHealthFromAndroid", fHealthKnown);
	putBool("SweetBatteryFallback", !measured);
	if (fMeasuredCapMah) {
		putNumber("SweetBatteryMeasuredCapacity", fMeasuredCapMah);
	}

	const OSSymbol *adKey = OSSymbol::withCString("AdapterDetails");
	if (adKey) {
		unsigned adMa = 0, adMv = 0;
		uint32_t family = 0;
		const char *desc = "usb";
		OSDictionary *ad = OSDictionary::withCapacity(6);
		if (ad) {
			if (external && measured && sweet_charger_get_adapter(&adMa, &adMv, &family, &desc) == 1) {
				const struct { const char *key; UInt32 value; } num[] = {
					{ "Watts", (adMv * adMa + 500000u) / 1000000u },
					{ "Current", adMa }, { "Voltage", adMv }, { "FamilyCode", family },
				};
				for (unsigned i = 0; i < sizeof(num) / sizeof(num[0]); ++i) {
					OSNumber *number = OSNumber::withNumber(num[i].value, 32);
					if (number) {
						ad->setObject(num[i].key, number);
						number->release();
					}
				}
				OSString *text = OSString::withCString(desc);
				if (text) {
					ad->setObject("Description", text);
					text->release();
				}
				ad->setObject("IsWireless", kOSBooleanFalse);
			}
			setPSProperty(adKey, ad);
			ad->release();
		}
		adKey->release();
	}

	/* IOPMCopyBatteryInfo's per-source compatibility dictionary, mAh. */
	OSDictionary *legacy = OSDictionary::withCapacity(7);
	if (legacy) {
		const char *keys[] = {kIOBatteryCurrentChargeKey, kIOBatteryCapacityKey,
		    kIOBatteryVoltageKey, kIOBatteryAmperageKey, kIOBatteryCycleCountKey,
		    kIOBatteryFlagsKey};
		UInt32 values[] = {rawMah, fNominalCapMah, mv, (UInt32)ma, fCycleCount,
		    (UInt32)(kIOBatteryInstalled | (external ? kIOBatteryChargerConnect : 0) |
		    (charging ? kIOBatteryCharge : 0))};
		for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
			OSNumber *number = OSNumber::withNumber(values[i], 32);
			if (number) {
				legacy->setObject(keys[i], number);
				number->release();
			}
		}
		setLegacyIOBatteryInfo(legacy);
		legacy->release();
	}
	if (fPack && measured) {
		const SweetPackData data = { percent, (int)mv, ma, instantMa, fTempC10, rawMah, kCapacityMah, healthMah(),
			fHealthKnown ? (int)fCycleCount : -1, full, fTempReal };
		fPack->update(data);
	}
	updateStatus(); /* Flush PS properties and send 0xe0024100 on change. */
	int mode = measured ? 1 : 0;
	if (mode != fLastMode) {
		IOLog("SWEET BATTERY: %s, %d%% %umV external=%d charging=%d\n",
		    measured ? "PM7250B / counted SOC" : "static fallback",
		    percent, mv, external, charging);
		fLastMode = mode;
	}
}

/* Keep the proven single-byte observer command. Read two matching whole
 * words to reject most torn ADC samples without writing the QG HOLD bit.
 * This is a bounded consistency check, not a hardware snapshot guarantee. */
bool
SweetBattery::readWord(unsigned address, uint16_t *value)
{
	uint16_t previous = 0;
	for (unsigned attempt = 0; attempt < 4; ++attempt) {
		uint8_t lo, hi;
		if (sweet_spmi_read(BATT_SID, address, &lo) ||
		    sweet_spmi_read(BATT_SID, address + 1, &hi)) {
			return false;
		}
		uint16_t next = (uint16_t)((unsigned)lo | ((unsigned)hi << 8));
		if (attempt && next == previous) {
			*value = next;
			return true;
		}
		previous = next;
	}
	return false;
}

/* Raw QG current (negative = charging) -> uA, positive = charging, zero error not removed. LSB by QG subtype. */
int
SweetBattery::rawToUa(int64_t raw) const
{
	return (int)(-(raw * 305176) / 1000);
}

/*
 * The running sums: 24-bit signed current, 24-bit voltage, and how many 0.3 s samples they hold (0..255), with the
 * position of the ring. Read twice until position and count agree around the sums.
 */
bool
SweetBattery::readGauge(unsigned *fifo, unsigned *n, int64_t *sumI, int64_t *sumV)
{
	for (unsigned attempt = 0; attempt < 4; ++attempt) {
		uint8_t f0, f1, b[8], n0;
		bool ok = !sweet_spmi_read(BATT_SID, 0x480a, &f0) && !sweet_spmi_read(BATT_SID, 0x488e, &n0);
		for (unsigned i = 0; ok && i < 8; ++i) {
			ok = !sweet_spmi_read(BATT_SID, 0x4888 + i, &b[i]);
		}
		if (!ok || sweet_spmi_read(BATT_SID, 0x480a, &f1)) {
			return false;
		}
		if (f0 != f1 || n0 != b[6]) {
			continue;
		}
		*fifo = f0 & 0x0f;
		*n = b[6] | ((unsigned)b[7] << 8);
		*sumV = b[0] | ((int64_t)b[1] << 8) | ((int64_t)b[2] << 16);
		int64_t i = b[3] | ((int64_t)b[4] << 8) | ((int64_t)b[5] << 16);
		*sumI = i & 0x800000 ? i - 0x1000000 : i;
		return true;
	}
	return false;
}

/* Mean of the last `entries` 76.8 s averages of the ring, uA; returns how many were usable. */
int
SweetBattery::ringMean(unsigned fifo, unsigned entries, int *ua)
{
	int64_t sum = 0;
	int used = 0;
	for (unsigned i = 0; i < entries && i < 8; ++i) {
		uint16_t raw;
		unsigned slot = (fifo + 15u - i) % 8u;
		if (readWord(0x48a0 + slot * 2, &raw) && raw != 0x8000) {
			sum += (int16_t)raw;
			used++;
		}
	}
	if (used) {
		*ua = rawToUa(sum) / used;
	}
	return used;
}

/* Mean current and voltage since the last poll, `ms` ago. Zero error removed from the current. */
void
SweetBattery::sampleQg(uint64_t ms, int *meanMa, int *meanMv)
{
	unsigned fifo, n;
	int64_t sumI, sumV;
	if (!readGauge(&fifo, &n, &sumI, &sumV)) {
		fLastN = ~0u;
		return;
	}
	int ua = 0;
	bool have = false;
	if (fLastTime && ms > 60000) {
		/* a long gap: the ring holds it up to 10 minutes, and stands for the rest beyond that */
		unsigned entries = (unsigned)((ms + 76800 - 1) / 76800);
		have = ringMean(fifo, entries > 8 ? 8 : entries, &ua) > 0;
	} else {
		bool same = fLastN != ~0u && fifo == fLastFifo && n > fLastN;
		unsigned dn = same ? n - fLastN : n;
		if (dn >= 4) {
			ua = rawToUa(same ? sumI - fLastSumI : sumI) / (int)dn;
			int mv = (int)((same ? sumV - fLastSumV : sumV) * 194637 / 1000000 / (int)dn);
			if (mv >= 2500 && mv <= 4700) {
				*meanMv = mv;
				have = true;
			}
		}
	}
	fLastFifo = fifo;
	fLastN = n;
	fLastSumI = sumI;
	fLastSumV = sumV;
	if (have && ua > -12000000 && ua < 8000000) {
		*meanMa = (ua - fZeroUa) / 1000;
	}
}

/* What Android's gauge left in the QG SDAM: learned capacity, cycle buckets, and a checksum of its live state. */
void
SweetBattery::readSdamHealth(void)
{
	uint8_t valid = 0, b[18], live[18];
	for (unsigned i = 0; i < sizeof(live); ++i) {
		live[i] = 0;
		(void)sweet_spmi_read(BATT_SID, 0xb146 + i, &live[i]);
	}
	fAndroidSig = sweetbatt::crc8(live, sizeof(live), 0xff);
	valid = live[0];
	for (unsigned i = 0; i < sizeof(b); ++i) {
		if (sweet_spmi_read(BATT_SID, 0xb158 + i, &b[i])) {
			return;
		}
	}
	if (valid != 1) {
		return;
	}
	/* 0xb168: learned capacity, mAh */
	unsigned learned = b[16] | ((unsigned)b[17] << 8);
	if (learned >= 2000 && learned <= 4500) {
		fNominalCapMah = fLearnedCapMah = learned;
	}
	/*
	 * 0xb158..0xb167: 8 buckets, one per 12.5 % of charge. google_bms.c counts each rise of 1 % in its bucket, and
	 * the cycle count is the sum / 100: 0xffff = never written.
	 */
	unsigned sum = 0;
	for (unsigned i = 0; i < 8; ++i) {
		unsigned v = b[2 * i] | ((unsigned)b[2 * i + 1] << 8);
		if (v == 0xffff) {
			return;
		}
		sum += v;
	}
	fAndroidCycles = sum;
	fHealthKnown = true;
}

/* Our record, two copies written in turn, so a reset in the middle of a write leaves the other one. */
static const unsigned kSaveBase = 0xb1a5, kSaveLen = sweetbatt::kRecordLen;

void
SweetBattery::save(bool force)
{
	int soc = fGauge.soc();
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_continuous_time() - fSavedTime, &ns);
	int moved = soc - fSavedSoc;
	if (!force && moved < 10 && moved > -10 && ns < 60ull * NSEC_PER_SEC) {
		return;
	}
	uint32_t rtc = 0;
	(void)sweet_rtc_seconds(&rtc);
	fSaveSeq = (fSaveSeq + 1) & 3;
	const sweetbatt::Record record = { (unsigned)soc, (unsigned)fGauge.sigma, rtc, fOurCycles, fMeasuredCapMah,
		fSaveSeq, fAndroidSig };
	uint8_t rec[kSaveLen];
	sweetbatt::recordPack(&record, rec);
	unsigned base = kSaveBase + (fSaveSeq & 1) * kSaveLen;
	for (unsigned i = 0; i < kSaveLen; ++i) {
		if (sweet_spmi_write_gauge(base + i, rec[i])) {
			break;
		}
	}
	fSavedSoc = soc;
	fSavedTime = mach_continuous_time();
}

/* The first charge value after boot. */
void
SweetBattery::seed(int ocvMv, int ma, bool charging)
{
	readSdamHealth();
	fGauge.capUah = (int64_t)fNominalCapMah * 1000;
	int volt = sweetbatt::socFromOcv(ocvMv, fTempC10, charging);
	int voltSigma = sweetbatt::ocvSigma(ocvMv, ma, fPolar.mv(ma), 0, fTempC10, charging);
	uint32_t now = 0;
	bool clock = sweet_rtc_seconds(&now) == 0;

	int soc = -1, sigma = 0;
	uint32_t age = 0;
	const char *from = "voltage";
	sweetbatt::Record best = {}, r = {};
	bool have = false;
	for (unsigned slot = 0; slot < 2; ++slot) {
		uint8_t b[kSaveLen];
		bool ok = true;
		for (unsigned i = 0; i < kSaveLen; ++i) {
			ok = ok && !sweet_spmi_read(BATT_SID, kSaveBase + slot * kSaveLen + i, &b[i]);
		}
		/* the newer one: the sequence runs modulo 4 and the copies are one apart */
		if (ok && sweetbatt::recordParse(b, now, &r) && (!have || ((r.seq - best.seq) & 3) == 1)) {
			best = r;
			have = true;
		}
	}
	if (have) {
		/* cycles and capacity stay true when Android has run in between: it counts its own */
		fSaveSeq = best.seq;
		fOurCycles = best.cycles;
		fMeasuredCapMah = best.capMah;
	}
	if (have && best.android == fAndroidSig) {
		soc = (int)best.soc;
		sigma = (int)best.sigma;
		age = clock && best.rtc && now >= best.rtc ? now - best.rtc : 3600;
		from = "our record";
	}
	fCycleCount = (fAndroidCycles + fOurCycles) / 100;
	if (soc < 0) {
		/* Android ran last: its value counts if it is fresh (0xb154..7: the same RTC) */
		uint8_t a[2] = { 0, 0 }, t[4] = { 0, 0, 0, 0 };
		bool ok = !sweet_spmi_read(BATT_SID, 0xb146, &a[0]) && !sweet_spmi_read(BATT_SID, 0xb147, &a[1]);
		for (unsigned i = 0; i < 4; ++i) {
			ok = ok && !sweet_spmi_read(BATT_SID, 0xb154 + i, &t[i]);
		}
		uint32_t then = t[0] | ((uint32_t)t[1] << 8) | ((uint32_t)t[2] << 16) | ((uint32_t)t[3] << 24);
		if (ok && a[0] == 1 && a[1] <= 100 && clock && then && now >= then && now - then < 1800) {
			soc = a[1] * 100;
			sigma = 200;
			age = now - then;
			from = "Android's record";
		}
	}
	if (soc >= 0) {
		/* What happened in between is not known: it may have charged while off. 2 % per minute after the first 3. */
		sigma += age <= 180 ? 50 : age >= 1800 ? 3000 : (int)(age - 180) * 200 / 60;
		fGauge.set(soc, sigma);
		(void)fGauge.voltage(volt, voltSigma, fPolar.mv(ma));
	} else {
		fGauge.set(volt, voltSigma);
	}
	fSeeded = true;
	fFullCount = sweet_charger_full_count();
	IOLog("SWEET BATTERY: starts at %d.%02d%% +-%d.%02d%% from %s (record %d, %u s old; voltage says %d.%02d%% +-%d.%02d%% "
	    "at %d mV %+d mA %d.%d C; %u mAh, %u cycles)\n", fGauge.soc() / 100, fGauge.soc() % 100, fGauge.sigma / 100,
	    fGauge.sigma % 100, from, soc, age, volt / 100, volt % 100, voltSigma / 100, voltSigma % 100, ocvMv, ma,
	    fTempC10 / 100, sweetbatt::absi(fTempC10) % 100 / 10, fNominalCapMah, fCycleCount);
}

void
SweetBattery::poll(void)
{
	uint8_t type, sub, present, usb, path, charger, error, zone, icl;
	uint16_t rawVoltage, rawCurrent;
	bool valid = fReal &&
	    !sweet_spmi_read(BATT_SID, 0x4804, &type) && type == 0x0d &&
	    !sweet_spmi_read(BATT_SID, 0x4805, &sub) && sub == 4 &&
	    !sweet_spmi_read(BATT_SID, 0x4808, &present) && (present & 1u) &&
	    readWord(0x48c0, &rawVoltage) && rawVoltage != 0x8000 &&
	    readWord(0x48c2, &rawCurrent) && rawCurrent != 0x8000 &&
	    !sweet_spmi_read(BATT_SID, 0x1310, &usb) &&
	    !sweet_spmi_read(BATT_SID, 0x110b, &path) &&
	    !sweet_spmi_read(BATT_SID, 0x1006, &charger) &&
	    !sweet_spmi_read(BATT_SID, 0x1007, &error) &&
	    !sweet_spmi_read(BATT_SID, 0x1340, &icl) &&
	    !sweet_spmi_read(BATT_SID, 0x100d, &zone);
	int mv = valid ? (int)(((uint64_t)rawVoltage * 194637u) / 1000000u) : 0;
	/* Zero, reset, floating, or implausible data cannot become 0% battery. */
	valid = valid && mv >= 2800 && mv <= 4600;
	if (!valid) {
		if (fShown < 0) {
			publish(100, 4200, 0, 0, true, true, false, true, false);
		}
		return;         /* one bad read: keep the last values; the next poll counts the time it missed */
	}
	bool external = (usb & 0x10u) != 0;
	bool suspended = (icl & 1u) != 0;
	bool capable = external && !suspended && (path & 0x10u) && (path & 1u) && !(path & 0x40u);
	bool terminated = external && !suspended && (charger & 7u) == 5 && !(error & 2u);
	int c10;
	if (sweet_battery_temperature(&c10) == 0) {
		fTempC10 = c10;
		fTempReal = true;
	} else if (!fTempReal) {
		/* never measured: the charger's JEITA zone (smb5-reg.h BAT_TEMP_STATUS: hard 3:2, soft 5:4) */
		fTempC10 = (zone & 0x08u) ? 5500 : (zone & 0x04u) ? 0 : (zone & 0x20u) ? 5000 : (zone & 0x10u) ? 500 : 2500;
	}

	uint64_t now = mach_continuous_time(), ns = 0;
	absolutetime_to_nanoseconds(now - fLastTime, &ns);
	uint64_t ms = fLastTime ? ns / 1000000 : 0;
	int instant = (rawToUa((int16_t)rawCurrent) - fZeroUa) / 1000;
	int ma = instant, vMean = mv;
	sampleQg(ms, &ma, &vMean);

	/* Terminated: the cell is disconnected, so what the QG reads is its own zero error. */
	bool idle = terminated && sweetbatt::absi(ma) < 40;
	if (idle) {
		int reading = ma * 1000 + fZeroUa;
		fZeroUa = sweetbatt::clampi((fZeroUa * 15 + reading) / 16, -40000, 40000);
		fZeroKnown = fRestSec > 120;
		ma = 0;
	}
	if (ma > 100 || ma < -100) {
		fWasCharging = ma > 0;
	}
	fRestSec = ma > 100 || ma < -100 ? 0 : fRestSec + (unsigned)(ms / 1000);
	fMa = ma;
	fPolar.update(ma, ms);
	int ocv = vMean - ma * sweetbatt::rbatMohm(fTempC10) / 1000;

	if (!fSeeded) {
		seed(ocv, ma, fWasCharging);
	} else {
		fGauge.count(ma, ms);
		/* Cycles as google_bms.c counts them, from the charge that went in: 100 % of it is one. */
		if (ma > 0 && !idle) {
			fCycleUah += (int64_t)ma * (int64_t)ms / 3600;
			fOurCycles += (unsigned)(fCycleUah / (fGauge.capUah / 100));
			fCycleUah %= fGauge.capUah / 100;
			fCycleCount = (fAndroidCycles + fOurCycles) / 100;
		}
	}
	int volt = sweetbatt::socFromOcv(ocv, fTempC10, fWasCharging);
	int voltSigma = sweetbatt::ocvSigma(ocv, ma, fPolar.mv(ma), fRestSec, fTempC10, fWasCharging);
	int before = fGauge.soc();
	if (fGauge.voltage(volt, voltSigma, fPolar.mv(ma)) && sweetbatt::absi(fGauge.soc() - before) >= 50) {
		IOLog("SWEET BATTERY: corrected %d.%02d%% -> %d.%02d%% by voltage (%d mV %+d mA, rest %u s, says %d.%02d%% "
		    "+-%d.%02d%%)\n", before / 100, before % 100, fGauge.soc() / 100, fGauge.soc() % 100, ocv, ma, fRestSec,
		    volt / 100, volt % 100, voltSigma / 100, voltSigma % 100);
	}

	/* Capacity check, never used for the percentage. A cell that is still settling is no measure. */
	bool good = fRestSec >= 1800 && voltSigma <= 160 && fPolar.mv(ma) <= 8;
	uint32_t fulls = sweet_charger_full_count();
	bool fullNow = fulls != fFullCount;
	if (fAnchorSoc >= 0) {
		fAnchorUah += (int64_t)ma * (int64_t)ms / 3600;
	}
	if (good || fullNow) {
		int here = fullNow ? 10000 : volt, delta = fAnchorSoc >= 0 ? here - fAnchorSoc : 0;
		if (delta >= 4000 || delta <= -4000) {
			unsigned cap = (unsigned)(fAnchorUah * 10 / delta);
			bool ok = cap >= 2000 && cap <= 4540;
			IOLog("SWEET BATTERY: %lld mAh between %d%% and %d%%: capacity %u mAh%s\n", fAnchorUah / 1000,
			    fAnchorSoc / 100, here / 100, cap, ok ? "" : " (not believed)");
			if (ok) {
				/* +-4 % each: the mean of several is better than the last */
				fMeasuredCapMah = fMeasuredCapMah ? (fMeasuredCapMah * 3 + cap) / 4 : cap;
				fSavedSoc = -10000;     /* save it now */
			}
			fAnchorSoc = -1;
		}
		if (fAnchorSoc < 0 || fullNow) {
			fAnchorSoc = here;
			fAnchorUah = 0;
		}
	}
	if (fullNow) {
		IOLog("SWEET BATTERY: full charge: counted %d.%02d%% -> 100%%\n", fGauge.soc() / 100, fGauge.soc() % 100);
		fFullCount = fulls;
		fGauge.set(10000, 50);
	}
	fLastTime = now;
	sweet_charger_set_soc(fGauge.soc());

	/* Shown: 1 % per poll, except after a gap (sleep), and never against the current. */
	fSoc = (fGauge.soc() + 50) / 100;
	if (fShown < 0 || ms > 60000) {
		fShown = fSoc;
	} else if (fSoc > fShown && (ma > -50 || external)) {
		fShown++;
	} else if (fSoc < fShown && ma < 50) {
		fShown--;
	}
	fShown = fEmpty.apply(fShown, vMean, ocv, external && !suspended);
	/* The bolt when the cell really gains charge: a weak port can drain it with the charger on. */
	bool charging = capable && ma > 30;
	bool full = terminated && fGauge.soc() >= 9700;
	if ((fPolls++ % 12u) == 0) {
		IOLog("SWEET BATTERY: %dmV %+dmA ocv %d (%d.%02d%% +-%d.%02d) count %d.%02d%% +-%d.%02d (%lld mAh) shown %d%% ext=%d "
		    "chg=%d hw=%u temp %d.%dC zero %d uA%s rest %us gap %llums\n", vMean, ma, ocv, volt / 100, volt % 100,
		    voltSigma / 100, voltSigma % 100, fGauge.soc() / 100, fGauge.soc() % 100, fGauge.sigma / 100,
		    fGauge.sigma % 100, fGauge.uah / 1000, fShown, external, charging, charger & 7u, fTempC10 / 100,
		    sweetbatt::absi(fTempC10) % 100 / 10, fZeroUa, fZeroKnown ? "" : " (assumed)", fRestSec, ms);
	}
	save(fullNow);
	publish(fShown, (unsigned)mv, ma, instant, external, capable, charging, full, true);
}

/* A cable came or went: publish it now instead of at the next poll. Thread context. */
IOReturn
SweetBattery::kicked(OSObject *owner, void *, void *, void *, void *)
{
	SweetBattery *self = OSDynamicCast(SweetBattery, owner);
	if (self && self->fRunning) {
		self->poll();
		self->fTimer->setTimeoutMS(kPollMs);
	}
	return kIOReturnSuccess;
}

void
SweetBattery::kick(void)
{
	if (fLoop && fTimerAdded) {
		(void)fLoop->runAction(&SweetBattery::kicked, this);
	}
}

extern "C" void
sweet_battery_kick(void)
{
	if (sSweetBattery) {
		sSweetBattery->kick();
	}
}

void
SweetBattery::timerFired(OSObject *owner, IOTimerEventSource *sender)
{
	SweetBattery *self = OSDynamicCast(SweetBattery, owner);
	if (self && self->fRunning) {
		self->poll();
		sender->setTimeoutMS(kPollMs);
	}
}

bool
SweetBattery::start(IOService *provider)
{
	if (!IOPMPowerSource::start(provider)) {
		return false;
	}
	int real = 0;
	(void)PE_parse_boot_argn("sweetbattery", &real, sizeof(real));
	fReal = real == 1 && sweet_spmi_init() == 0;
	int pack = 1;
	(void)PE_parse_boot_argn("sweetbattpack", &pack, sizeof(pack));
	if (fReal && pack) {
		fPack = AppleSmartBatteryPack::create(this);
		if (fPack) {
			putNumber("BatteryPackCount", 1);       /* powerlogd merges the pack's data only with this */
		}
	}
	/* Publish a complete source and pack BEFORE registerService wakes powerd. */
	poll();
	if (fReal) {
		fLoop = IOWorkLoop::workLoop();
		fTimer = IOTimerEventSource::timerEventSource(this, &SweetBattery::timerFired);
		if (fLoop && fTimer && fLoop->addEventSource(fTimer) == kIOReturnSuccess) {
			fTimerAdded = true;
			fRunning = true;
			fTimer->setTimeoutMS(kPollMs);
		} else {
			fReal = false;
			poll();
			IOLog("SWEET BATTERY: timer unavailable; static fallback\n");
		}
	}
	sSweetBattery = this;
	sweet_power_external_start();
	if (fPack) {
		fPack->publishServices();
	}
	registerService();
	return true;
}

void
SweetBattery::stop(IOService *provider)
{
	if (fLoop && fTimerAdded) {
		/* Serialize against a running timer callback, including rearming. */
		(void)fLoop->runAction(&SweetBattery::stopPolling, this);
		fLoop->removeEventSource(fTimer);
		fTimerAdded = false;
	}
	IOPMPowerSource::stop(provider);
}

IOReturn
SweetBattery::stopPolling(OSObject *owner, void *, void *, void *, void *)
{
	SweetBattery *self = OSDynamicCast(SweetBattery, owner);
	if (!self) {
		return kIOReturnBadArgument;
	}
	self->fRunning = false;
	self->fTimer->cancelTimeout();
	self->fTimer->disable();
	return kIOReturnSuccess;
}

void
SweetBattery::free(void)
{
	OSSafeReleaseNULL(fTimer);
	OSSafeReleaseNULL(fLoop);
	OSSafeReleaseNULL(fPack);
	IOPMPowerSource::free();
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
