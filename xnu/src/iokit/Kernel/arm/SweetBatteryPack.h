/* PWR-23: Apple's battery-pack services, fed by SweetBattery. See SweetBatteryPack.cpp. */
#ifndef SWEET_BATTERY_PACK_H
#define SWEET_BATTERY_PACK_H
#include <IOKit/IOService.h>

struct SweetPackData {
	int percent, mv, ma, instantMa, tempC10;
	unsigned remainingMah, designMah;
	unsigned measuredMah;           /* capacity measured by us or else by Android, 0 = none */
	int cycles;                     /* -1 = not known */
	bool full;
	bool tempReal;
};

class AppleSmartBatteryBank : public IOService {
	OSDeclareDefaultStructors(AppleSmartBatteryBank);
public:
	IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
};

class AppleSmartBatteryPack : public IOService {
	OSDeclareDefaultStructors(AppleSmartBatteryPack);
public:
	static AppleSmartBatteryPack *create(IOService *source);        /* attached and started, not yet registered */
	void update(const SweetPackData &data);
	void publishServices(void);
	IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
	void free(void) APPLE_KEXT_OVERRIDE;
private:
	AppleSmartBatteryBank *fBank;
};

/* A client tried to write battery properties (charge limits and the like): logged and refused. */
IOReturn sweet_battery_refuse(const char *who, OSObject *properties);
#endif
