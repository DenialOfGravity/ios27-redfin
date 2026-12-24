/*
 * PWR-23: AppleSmartBatteryPack and AppleSmartBatteryBank, the registry services in which iOS 27's battery clients
 * (powerd, powerlogd, PowerUIAgent, MobileGestalt) look for the pack behind an IOPMPowerSource:
 *
 *   SweetBattery (IOPMPowerSource, BatteryPackCount 1) > AppleSmartBatteryPack (ID 0) > AppleSmartBatteryBank (BankID 0)
 *
 * Each has a BatteryData dictionary with raw values. They are plain IOServices: only the source is a power source, so
 * iOS keeps seeing one battery. All values come from SweetBattery, and only what is measured is published:
 *   NominalChargeCapacity   SweetBattery's own capacity measurement, until then what Android's gauge learned of this
 *                           cell; left out if there is neither (health = this / DesignCapacity)
 *   Qmax                    never; powerd reads a missing Qmax as "unknown"
 *   Serial                  a plain name: powerd keeps no health record for a pack without one
 *   manufacturer data, date of first use, lifetime data and the authentication services (AppleBatteryAuth,
 *   AppleAuthCPRelay)       never: this cell is not Apple's. kern.sweet_batt_noauth (sweet_abp.c) tells powerd and
 *                           Settings that this phone cannot authenticate a battery, which is true.
 * sweetbattpack=0 leaves the services out.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <device/device_types.h> /* io_buf_ptr_t for private OSKext headers */
#include <IOKit/IOLib.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <kern/clock.h>
#include "SweetBatteryPack.h"

OSDefineMetaClassAndStructors(AppleSmartBatteryPack, IOService);
OSDefineMetaClassAndStructors(AppleSmartBatteryBank, IOService);

static void
put(OSDictionary *dict, const char *key, int value)
{
	OSNumber *number = OSNumber::withNumber((unsigned long long)(long long)value, 32);
	if (number) {
		dict->setObject(key, number);
		number->release();
	}
}

/*
 * thermalmonitord's charge limit for heat: AppleChargeRateLimitIndex = 0 (no limit) .. 7 (its ChargeLimitTable, by
 * thermal level), written while IsCharging. It keeps the value it could set and writes again every 5 s until one is
 * accepted; it starts from -1, so 0 always comes first. 0 asks for nothing, so it is accepted and no charger register
 * is touched. What current 1..7 stand for is not known: refused, and sweet_charger.c goes on with its own
 * temperature limits.
 */
static bool
sweet_battery_rate_limit(OSDictionary *dict, IOReturn *result)
{
	static unsigned long long last = ~0ull;
	OSNumber *index = dict->getCount() == 1 ?
	    OSDynamicCast(OSNumber, dict->getObject("AppleChargeRateLimitIndex")) : NULL;
	if (!index) {
		return false;
	}
	unsigned long long value = index->unsigned64BitValue();
	*result = value ? kIOReturnUnsupported : kIOReturnSuccess;
	if (value != last) {
		last = value;
		IOLog("SWEET BATTERY: iOS charge rate limit index %llu %s\n", value,
		    value ? "refused (the charger keeps its own temperature limits)" : "(none) accepted, nothing to change");
	}
	return true;
}

IOReturn
sweet_battery_refuse(const char *who, OSObject *properties)
{
	static unsigned lines;
	OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
	IOReturn result;
	if (dict && sweet_battery_rate_limit(dict, &result)) {
		return result;
	}
	OSCollectionIterator *it = dict ? OSCollectionIterator::withCollection(dict) : NULL;
	if (it) {
		OSObject *key;
		while ((key = it->getNextObject()) && lines < 100) {
			OSSymbol *name = OSDynamicCast(OSSymbol, key);
			OSObject *object = name ? dict->getObject(name) : NULL;
			OSNumber *number = OSDynamicCast(OSNumber, object);
			++lines;
			IOLog("SWEET BATTERY: %s refuses property %s (%s %lld)\n", who, name ? name->getCStringNoCopy() : "?",
			    object ? object->getMetaClass()->getClassName() : "?",
			    number ? (long long)number->unsigned64BitValue() :
			    object == kOSBooleanTrue ? 1ll : 0ll);
		}
		it->release();
	}
	return kIOReturnUnsupported;
}

IOReturn
AppleSmartBatteryBank::setProperties(OSObject *properties)
{
	return sweet_battery_refuse("bank", properties);
}

IOReturn
AppleSmartBatteryPack::setProperties(OSObject *properties)
{
	return sweet_battery_refuse("pack", properties);
}

AppleSmartBatteryPack *
AppleSmartBatteryPack::create(IOService *source)
{
	AppleSmartBatteryPack *pack = OSTypeAlloc(AppleSmartBatteryPack);
	if (!pack) {
		return NULL;
	}
	if (!pack->init()) {
		pack->release();
		return NULL;
	}
	pack->setProperty("ID", 0ull, 32);
	pack->setProperty("BankCount", 1ull, 32);
	if (!pack->attach(source)) {
		pack->release();
		return NULL;
	}
	if (!pack->start(source)) {
		pack->detach(source);
		pack->release();
		return NULL;
	}
	AppleSmartBatteryBank *bank = OSTypeAlloc(AppleSmartBatteryBank);
	if (bank && bank->init()) {
		bank->setProperty("ID", 0ull, 32);
		bank->setProperty("BankID", 0ull, 32);
		if (bank->attach(pack)) {
			if (bank->start(pack)) {
				pack->fBank = bank;     /* keeps the reference */
				bank = NULL;
			} else {
				bank->detach(pack);
			}
		}
	}
	OSSafeReleaseNULL(bank);
	return pack;
}

void
AppleSmartBatteryPack::publishServices(void)
{
	if (fBank) {
		fBank->registerService();
	}
	registerService();
}

void
AppleSmartBatteryPack::update(const SweetPackData &d)
{
	clock_sec_t secs = 0;
	clock_usec_t usecs = 0;
	clock_get_calendar_microtime(&secs, &usecs);

	OSDictionary *data = OSDictionary::withCapacity(16);
	if (data) {
		if (OSString *serial = OSString::withCString("Pixel-5-battery")) {
			data->setObject("Serial", serial);
			serial->release();
		}
		put(data, "StateOfCharge", d.percent);
		put(data, "CurrentCapacity", d.percent);
		put(data, "MaxCapacity", 100);
		put(data, "RemainingCapacity", (int)d.remainingMah);
		put(data, "DesignCapacity", (int)d.designMah);
		if (d.measuredMah) {
			put(data, "NominalChargeCapacity", (int)d.measuredMah);
		}
		if (d.cycles >= 0) {
			put(data, "CycleCount", d.cycles);
		}
		put(data, "Voltage", d.mv);
		put(data, "AverageCurrent", d.ma);
		put(data, "InstantAmperage", d.instantMa);
		if (d.tempReal) {
			put(data, "Temperature", d.tempC10);    /* centi-degrees C */
		}
		put(data, "FullyCharged", d.full);
		put(data, "UpdateTime", (int)secs);
		setProperty("BatteryData", data);
		data->release();
	}
	OSDictionary *cell = fBank ? OSDictionary::withCapacity(2) : NULL;
	if (cell) {
		put(cell, "Voltage", d.mv);
		put(cell, "UpdateTime", (int)secs);
		fBank->setProperty("BatteryData", cell);
		cell->release();
	}
}

void
AppleSmartBatteryPack::free(void)
{
	OSSafeReleaseNULL(fBank);
	IOService::free();
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
