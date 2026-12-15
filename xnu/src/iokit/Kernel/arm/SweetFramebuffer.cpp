/*
 * Minimal early fbcon-mode AppleCLCD (SweetFramebuffer) for KRN-02 bring-up.
 *
 * On Pixel 5 (SM7250 / S6E3HC2 command-mode panel), ABL + shim leave MDP
 * autorefresh scanning out cont_splash_region (0xa0000000), while sweet_early
 * and pexpert/arm/pe_serial.c (sweet-fbcon) render the kernel console directly
 * into that framebuffer.
 *
 * This KRN-02 driver registers the AppleCLCD IOKit service on the "sweet,display"
 * DT nub and publishes basic display geometry so early userspace / IORegistry
 * inspection sees the framebuffer. Full IOMobileFramebuffer SwapEnd (0x6e0),
 * DS0/DS1, UBWC, HDR10, and SweetSurface integration are deferred to DSP-01.
 */
#include <pexpert/arm64/board_config.h>

#if defined(SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <pexpert/pexpert.h>

extern "C" vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);

class AppleCLCD : public IOService {
	OSDeclareDefaultStructors(AppleCLCD);
	volatile uint32_t *fFbBase = NULL;
	uint64_t fFbPhys = 0;
	uint64_t fFbSize = 0;
	uint32_t fWidth = SWEET_EARLY_FB_WIDTH;
	uint32_t fHeight = SWEET_EARLY_FB_HEIGHT;
	uint32_t fStride = SWEET_EARLY_FB_STRIDE;

public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(AppleCLCD, IOService);

bool
AppleCLCD::start(IOService *provider)
{
	if (!IOService::start(provider)) {
		return false;
	}

	OSData *reg = OSDynamicCast(OSData, provider->getProperty("reg"));
	if (reg != NULL && reg->getLength() >= 2 * sizeof(uint64_t)) {
		const uint64_t *r = (const uint64_t *)reg->getBytesNoCopy();
		fFbPhys = r[0];
		fFbSize = r[1];
	} else {
		fFbPhys = SWEET_EARLY_FB_PA;
		fFbSize = (uint64_t)fStride * fHeight;
	}

	OSData *w = OSDynamicCast(OSData, provider->getProperty("width"));
	OSData *h = OSDynamicCast(OSData, provider->getProperty("height"));
	OSData *s = OSDynamicCast(OSData, provider->getProperty("stride"));
	if (w != NULL && w->getLength() == sizeof(uint32_t)) {
		fWidth = *(const uint32_t *)w->getBytesNoCopy();
	}
	if (h != NULL && h->getLength() == sizeof(uint32_t)) {
		fHeight = *(const uint32_t *)h->getBytesNoCopy();
	}
	if (s != NULL && s->getLength() == sizeof(uint32_t)) {
		fStride = *(const uint32_t *)s->getBytesNoCopy();
	}

	if (fFbPhys != 0 && fFbSize != 0) {
		fFbBase = (volatile uint32_t *)ml_io_map_wcomb((vm_offset_t)fFbPhys, (vm_size_t)fFbSize);
	}

	setProperty("CanvasWidth", fWidth, 32);
	setProperty("CanvasHeight", fHeight, 32);
	setProperty("DisplayWidth", fWidth, 32);
	setProperty("DisplayHeight", fHeight, 32);
	setProperty("SweetEarlyFBCon", kOSBooleanTrue);
	registerService();

	IOLog("SWEET FB: AppleCLCD early fbcon mode (%ux%u stride %u @ 0x%llx, va=%p; full SwapEnd in DSP-01)\n",
	    fWidth, fHeight, fStride, fFbPhys, (const void *)fFbBase);
	return true;
}
#endif /* SWEET */
