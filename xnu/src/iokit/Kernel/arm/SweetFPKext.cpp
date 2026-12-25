/*
 * SweetFairPlay / com_apple_driver_FairPlayIOKit for SWEET (USR-13).
 *
 * iOS 27.3 Apple sign-in dies three layers down: akd's DeviceIdentity
 * SecKeyCreateRandomKey(sepk) -> CryptoTokenKit -3 (kid=0, AKSError
 * -536870201 = kIOReturnUnsupported, SweetKeyStore sel 43 unimplemented) ->
 * null device cert -> AuthKit "incomplete Anisette {M:(null) O:(null)}" ->
 * GSA start-provisioning HTTP 503 -> AKAnisetteError -8007/-8001 ->
 * AKAuthenticationError -7018 ("Verification Failed").  userland L64/L65.
 *
 * The iOS 16 redfin recipe (ios-redfin phone/store/README.md sec 4 Option B)
 * crossed this with a private kernel overlay that publishes
 * com_apple_driver_FairPlayIOKit by mapping the user-supplied FairPlayIOKit
 * kext (a SWFP v2 container, /private/var/local/fw/fairplay.bin) RX into
 * kernel_pmap and exposing FairPlayIOKitUserClient selectors 21/22/23/26 for
 * fairplayd.H2 / adid, gated by kern.sweet_fairplay.  iOS 16's SweetKeyStore
 * ALSO left sel 43 (kAKSOperation) as kIOReturnUnsupported and sign-in still
 * worked: the FairPlay overlay (adid/ADI path) is the device-identity source,
 * and akd tolerates the sel-43 SEP keygen failure when Anisette M/O come from
 * FairPlay.  swfp L1.
 *
 * adid (com.apple.adid) matches IOServiceMatching("com_apple_driver_FairPlayIOKit")
 * once at startup and, absent the service, skips its IOConnectCallStructMethod
 * calls entirely (userland L57).  The 27.3 service is com.apple.driver.FairPlayIOKit
 * 72.19.0 (kernelcache ordinal 172): service com_apple_driver_FairPlayIOKit:IOService,
 * user client com_apple_driver_FairPlayIOKitUserClient:IOUserClient.  adid's
 * IOConnectCallStructMethod(selector) routes through getTargetAndMethodForIndex
 * (vtable slot 182): v1 = index-1, valid iff v1 <= 0x27 and bit v1 of mask
 * 0x87e27e8021 is set -> 17 selectors {1,6,16,18,19,20,21,22,23,26,30,31,32,33,34,35,40}.
 * Each impl is a thin IOKit shim: struct-input is a DESCRIPTOR of (user-ptr,len)
 * pairs; the driver copies/deserializes each blob into FairPlay objects, runs a
 * device-FairPlay-key op, writes ADI status to struct-out +0x1c (0 ok;
 * 0xffffffd9/-39 or kIOReturnBadArgument 0xe00002c2 on fail).  userland L61,
 * re/fairplay-iokit/ANALYSIS.md.
 *
 * Device identity: ProvInfoIOKit::generateSeed opens IOAESAccelerator and runs
 * performAES with the SEP-fused GID/GID1/UID1 keys (AppleS8000AES) to derive the
 * FairPlay seed; getEncryptedSeedSegment decrypts the PIK with the "fixed shared
 * key" = the owner's /private/var/local/fairplay.key (16 B); SendFPMessage emits
 * the ADI blob.  On the SEP-less Pixel the GID/UID are synthesised (swfp L1); the
 * owner's fairplay.key is the PIK fixed key.  fairplay.key is read at boot from
 * the initrd-staged copy embedded by the build (see sweet_fp_key below) and can
 * be overridden with boot-arg sweetfpkey=<32 hex>.
 *
 * This first iteration publishes the service + user client, logs every adid /
 * fairplayd / akd call (caller, selector, descriptor pairs, blob lengths, first
 * bytes), and returns a shape-faithful response (status 0 at out[7], a 172-byte
 * generateSeed blob, a zeroed ADI blob) so provisioning proceeds far enough to
 * capture the real per-selector ABI.  Genuine GID/UID-backed seed + SendFPMessage
 * ADI crypto is the next step.
 */
#include <pexpert/arm64/board_config.h>

#if defined(SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSData.h>
#include <libkern/copyio.h>
#include <sys/proc.h>
#include <machine/param.h>
#include <pexpert/pexpert.h>

extern "C" {
#include <sys/errno.h>
/* The owner's 16-byte PIK fixed shared key (getEncryptedSeedSegment /
 * PIKDecryptWithFixedSharedKey), staged on the phone at
 * /private/var/local/fairplay.key.  NOT hardcoded here (key bytes stay out of
 * git): supplied at boot as sweetfpkey=<32 hex> on the kernel command line, or
 * left zero for the observation stub. */
uint8_t sweet_fp_pik_key[16];
int sweet_fp_enabled(void);
}

/* Parse sweetfpkey=<32 hex> from the boot-args into sweet_fp_pik_key. */
static void
sweet_fp_parse_key(void)
{
	char hex[33];
	if (!PE_parse_boot_arg_str("sweetfpkey", hex, sizeof(hex))) {
		return;
	}
	hex[32] = '\0';
	for (int i = 0; i < 16; i++) {
		unsigned b = 0;
		for (int j = 0; j < 2; j++) {
			char c = hex[i * 2 + j];
			unsigned d = (c >= '0' && c <= '9') ? (unsigned)(c - '0') :
			             (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) :
			             (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10) : 0xFFu;
			if (d == 0xFFu) {
				bzero(sweet_fp_pik_key, sizeof(sweet_fp_pik_key));
				return;
			}
			b = (b << 4) | d;
		}
		sweet_fp_pik_key[i] = (uint8_t)b;
	}
}

/* ---- selector mask from the 27.3 getTargetAndMethodForIndex ---- */
#define FP_SEL_MASK 0x87e27e8021ULL
static inline bool
fp_selector_valid(uint32_t index)
{
	uint64_t v1 = (uint64_t)index - 1;
	if (v1 > 0x27) {
		return false;
	}
	return ((FP_SEL_MASK >> (v1 & 0x3f)) & 1) != 0;
}

/* Synthesised GID/UID for the SEP-less Pixel.  Stable per build; the iOS 16
 * add-on derived these from the device (ECID/chip) or the owner key.  Until the
 * real derivation is pinned, a fixed identity keeps the seed stable across boots
 * so GSA sees one device. */
static uint8_t gFPgid[16] = {
    0x5a, 0x3c, 0x1f, 0x88, 0xd4, 0xe0, 0x27, 0x6b,
    0x91, 0x4c, 0x03, 0xae, 0x77, 0x15, 0xb9, 0x40,
};
static uint8_t gFpaid[16] = {
    0x2d, 0x71, 0xe8, 0x05, 0x6c, 0x93, 0x40, 0xfb,
    0x88, 0x16, 0xad, 0x52, 0x3e, 0xc7, 0x60, 0x19,
};

class com_apple_driver_FairPlayIOKit : public IOService {
	OSDeclareDefaultStructors(com_apple_driver_FairPlayIOKit);

public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(com_apple_driver_FairPlayIOKit, IOService);

bool
com_apple_driver_FairPlayIOKit::start(IOService *provider)
{
	IOLog("SWEET FP: FairPlayIOKit::start(provider=%p) begin\n", provider);
	if (!IOService::start(provider)) {
		IOLog("SWEET FP: IOService::start failed\n");
		return false;
	}
	sweet_fp_parse_key();
	setProperty(kIOUserClientClassKey, "com_apple_driver_FairPlayIOKitUserClient");
	IOLog("SWEET FP: userclient class set, registering\n");
	registerService();
	IOLog("SWEET FP: com_apple_driver_FairPlayIOKit registered (pik=%02x%02x%02x%02x gid=%02x%02x%02x%02x)\n",
	    sweet_fp_pik_key[0], sweet_fp_pik_key[1], sweet_fp_pik_key[2], sweet_fp_pik_key[3],
	    gFPgid[0], gFPgid[1], gFPgid[2], gFPgid[3]);
	return true;
}

class com_apple_driver_FairPlayIOKitUserClient : public IOUserClient {
	OSDeclareDefaultStructors(com_apple_driver_FairPlayIOKitUserClient);

public:
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *dispatch, OSObject *target,
	    void *reference) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(com_apple_driver_FairPlayIOKitUserClient, IOUserClient);

IOReturn
com_apple_driver_FairPlayIOKitUserClient::clientClose(void)
{
	IOLog("SWEET FP: UC clientClose\n");
	terminate();
	return kIOReturnSuccess;
}

/* Copy a (user-ptr,len) descriptor blob pointed to by the struct input into a
 * kernel buffer, logging it.  Returns the copied length (0 on fault). */
static uint32_t
fp_copyin_blob(const void *user_ptr, uint32_t len, void *kbuf, uint32_t kbuflen,
    const char *what, uint32_t selector)
{
	if (user_ptr == NULL || len == 0) {
		return 0;
	}
	if (len > kbuflen) {
		len = kbuflen;
	}
	if (copyin((user_addr_t)user_ptr, kbuf, len) != 0) {
		IOLog("SWEET FP: sel %u %s copyin(user=%p,len=%u) failed\n",
		    selector, what, user_ptr, len);
		return 0;
	}
	const uint8_t *b = (const uint8_t *)kbuf;
	/* Full hex dump of the blob so the per-selector payload can be decoded. */
	static const char HE[] = "0123456789abcdef";
	char hx[528];
	uint32_t n = len < 256 ? len : 256;
	for (uint32_t i = 0; i < n; i++) {
		hx[i * 2]     = HE[b[i] >> 4];
		hx[i * 2 + 1] = HE[b[i] & 15];
	}
	hx[n * 2] = '\0';
	IOLog("SWEET FP: sel %u %s user=%p len=%u blob=%s\n",
	    selector, what, user_ptr, len, hx);
	return len;
}

IOReturn
com_apple_driver_FairPlayIOKitUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, __unused IOExternalMethodDispatch *dispatch,
    __unused OSObject *target, __unused void *reference)
{
	uint32_t in_scalars = args->scalarInputCount;
	uint32_t in_struct = args->structureInputDescriptor != NULL ?
	    (uint32_t)args->structureInputDescriptor->getLength() : args->structureInputSize;
	uint32_t out_scalars = args->scalarOutputCount;
	uint32_t out_struct = args->structureOutputDescriptor != NULL ?
	    (uint32_t)args->structureOutputDescriptor->getLength() : args->structureOutputSize;
	uint64_t arg0 = in_scalars > 0 ? args->scalarInput[0] : 0;
	char name[32];
	proc_selfname(name, sizeof(name));

	bool valid = fp_selector_valid(selector);

	/* Log the descriptor struct input: pairs of (user-ptr,len). */
	uint8_t seedbuf[256];
	uint32_t seedlen = 0;
	if (args->structureInput != NULL && in_struct >= 8) {
		const uint8_t *si = (const uint8_t *)args->structureInput;
		/* up to 4 (ptr,len) pairs; ptr is 8B user VA, len follows.
		 * Layout observed: pairs at +0x0/+0x8 and +0x10/+0x18 (userland L61). */
		for (uint32_t off = 0; off + 16 <= in_struct && off < 64; off += 16) {
			uint64_t uptr = 0;
			uint32_t ulen = 0;
			memcpy(&uptr, si + off, 8);
			memcpy(&ulen, si + off + 8, 4);
			if (uptr == 0 || ulen == 0 || ulen > sizeof(seedbuf)) {
				continue;
			}
			/* First non-empty blob is treated as the seed/op input. */
			if (seedlen == 0) {
				seedlen = fp_copyin_blob((const void *)uptr, ulen, seedbuf,
				    sizeof(seedbuf), "blob0", selector);
			} else {
				fp_copyin_blob((const void *)uptr, ulen, seedbuf + seedlen,
				    sizeof(seedbuf) - seedlen, "blobN", selector);
			}
		}
	}

	static uint32_t logged[64];
	if (selector < 64 && logged[selector]++ < 8) {
		IOLog("SWEET FP: %s sel %u%s arg0 %llu in %u/%u out %u/%u\n",
		    name, selector, valid ? "" : " (INVALID)", arg0,
		    in_scalars, in_struct, out_scalars, out_struct);
	}

	if (!valid) {
		args->scalarOutputCount = 0;
		return kIOReturnUnsupported;
	}

	/* Shape-faithful response.  out[7] (struct-out +0x1c) = ADI status.
	 * generateSeed-ish selectors get a 172-byte seed blob; everything else
	 * gets status 0 so provisioning proceeds. */
	args->scalarOutputCount = 0;

	/* A 172-byte (0xac) seed structure, matching ProvInfoIOKit::generateSeed's
	 * output size (0x5d56768: w2=0xac).  +0x40 = 0x80 per the kext.  Real
	 * GID/UID-backed AES seed is the next step; zeros keep adid moving. */
	uint8_t resp[256];
	bzero(resp, sizeof(resp));
	uint32_t resplen = 0;

	if (selector == 1 || selector == 6 || selector == 16) {
		/* generateSeed / generateInFieldSeed / getEncryptedSeedSegment candidates */
		*(uint32_t *)(resp + 0x40) = 0x80;
		/* stamp the synthesised GID/UID + pik so the blob is non-trivial */
		memcpy(resp + 0x44, gFPgid, 16);
		memcpy(resp + 0x54, gFpaid, 16);
		memcpy(resp + 0x64, sweet_fp_pik_key, 16);
		resplen = 0xac;
	}

	if (selector == 26) {
		/* FairPlayIOKitUserClient sel 26 (0xfffffff0095315ec) forwards the caller's
		 * blob to the FairPlay engine's vtable+0x6e0 method, then on success echoes
		 * the 16-byte input descriptor {blobPtr(u64), blobLen(u32)} into struct-out.
		 * The engine writes the ADI/seed response back into the caller's blob, so do
		 * the same: stamp GID/aid/pik into it and echo the descriptor. */
		uint64_t blobPtr = 0;
		uint32_t blobLen = 0;
		if (args->structureInput != NULL && in_struct >= 12) {
			const uint8_t *sib = (const uint8_t *)args->structureInput;
			memcpy(&blobPtr, sib, 8);
			memcpy(&blobLen, sib + 8, 4);
		}
		/* struct-out = echoed descriptor (what the real wrapper copies back). */
		if (args->structureInput != NULL && in_struct >= 16) {
			memcpy(resp, args->structureInput, 16);
		}
		resplen = 16;
		/* Write a GID/aid/pik-backed seed response into the caller's blob. */
		if (blobPtr != 0 && blobLen >= 48) {
			uint8_t fresp[96];
			bzero(fresp, sizeof(fresp));
			*(uint32_t *)(fresp + 0x00) = 0;        /* ADI status = ok */
			*(uint32_t *)(fresp + 0x04) = 0x80;     /* seed version / len flag */
			memcpy(fresp + 0x08, gFPgid, 16);       /* GID */
			memcpy(fresp + 0x18, gFpaid, 16);       /* aid */
			memcpy(fresp + 0x28, sweet_fp_pik_key, 16); /* pik */
			uint32_t w = blobLen < sizeof(fresp) ? blobLen : (uint32_t)sizeof(fresp);
			copyout(fresp, (user_addr_t)blobPtr, w);
			IOLog("SWEET FP: sel 26 wrote %u B seed resp to blob %p gid=%02x%02x%02x%02x\n",
			    w, (void *)blobPtr, gFPgid[0], gFPgid[1], gFPgid[2], gFPgid[3]);
		}
	}

	/* Write struct output if the caller expects it. */
	if (args->structureOutputDescriptor != NULL) {
		IOMemoryDescriptor *mod = args->structureOutputDescriptor;
		if (mod && mod->getLength() >= resplen) {
			mod->writeBytes(0, resp, resplen);
		}
	} else if (args->structureOutput != NULL && out_struct >= resplen) {
		memcpy(args->structureOutput, resp, resplen);
	}

	/* ADI status at struct-out +0x1c when a scalar out is expected. */
	if (out_scalars >= 8) {
		args->scalarOutput[7] = 0;
		args->scalarOutputCount = 8;
	}

	return kIOReturnSuccess;
}
#endif /* SWEET */