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
 * kext RX into kernel_pmap and exposing FairPlayIOKitUserClient selectors for
 * fairplayd.H2 / adid, gated by a sysctl.  swfp L1.
 *
 * Option B here is a RUNTIME KEXT LOADER, not a C reimplementation of FairPlay's
 * white-box crypto.  We map the real 24C69 (72.19.0) com.apple.driver.FairPlayIOKit
 * kext -- PAC-stripped arm64e->arm64, kept out of git at
 * /private/var/local/fw/fairplay27.bin -- into kernel_pmap at its own linked
 * (zero-slide) VAs, fix up its chained-fixup imports against the SWEET kernel,
 * run its three __mod_init_func ctors, and let Apple's own obfuscated engine run
 * all 17 external selectors.  adid / fairplaydeviceidentityd then get a real
 * device identity (Anisette M/O / ADI) off the owner's PIK.
 *
 * Mapping (see sweet_fp_imports.h / sweet_fp_fixups.h, generated on the host):
 *   - the 5 segments are copied into wired kernel_map buffers at their 16K-page
 *     bases (the fileset packs kexts back-to-back, so each vmaddr has a non-zero
 *     page offset that is preserved by copying at buf+page_off);
 *   - the ~10,584 INTERNAL fixups (target inside FairPlayIOKit) were pre-applied
 *     into the kext image on the host, so only the ~516 EXTERNAL fixups (target =
 *     com.apple.kernel) are applied here, via the fp_imports[] resolver:
 *       FP_M  -> fp_bases[base_id][2 + slot]   (an inherited IOKit method)
 *       FP_H  -> &fp_bases[base_id][0]         (a base vtable header)
 *       FP_G  -> a named SWEET global/function (kernel_task, aes_*, gMetaClass...)
 *       FP_S  -> fp_unimp_N logging trampoline
 *   - APPLE_KEXT_VTABLE_PADDING is forced to 0 so fp_bases[] lines up slot-for-slot
 *     with the 24C69 vtables (no _RESERVED padding).
 *
 * Loaded on demand: write 1 to kern.sweet_fp_load once /private/var is mounted
 * (the kext and the PIK both live under /private/var/local), then watch klog.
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
#include <libkern/c++/OSSymbol.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/OSKextLib.h>
#include <libkern/copyio.h>
#include <sys/proc.h>
#include <machine/param.h>
#include <pexpert/pexpert.h>
#include <vm/pmap.h>
#include <arm/pmap_public.h>
#include <vm/vm_kern_xnu.h>
#include <mach/vm_param.h>
#include <arm/caches_internal.h>
#include <libkern/crypto/aes.h>
#include "sweet_fp_imports.h"
#include "sweet_fp_fixups.h"

extern "C" {
#include <sys/errno.h>
/* USR-13: kern.sweet_fp_debug (defined in bsd/dev/sweet_adsp.c): 1 = log every
 * performAES call, 0 (default) = quiet rate-limited logging. */
extern int sweet_fp_debug;
/* The owner's 16-byte PIK fixed shared key (getEncryptedSeedSegment /
 * PIKDecryptWithFixedSharedKey), staged on the phone at
 * /private/var/local/fairplay.key.  NOT hardcoded here (key bytes stay out of
 * git): supplied at boot as sweetfpkey=<32 hex> on the kernel command line. */
uint8_t sweet_fp_pik_key[16];

const uint8_t *redwood_adsp_fw_file(const char *name, uint64_t *size);
void redwood_adsp_fw_free(const uint8_t *data, uint64_t size);
pmap_paddr_t kvtophys(vm_offset_t va);
/* vm/pmap.h hides pmap_enter_options_addr + pmap_mapping_type_t behind
 * MACH_KERNEL_PRIVATE (not defined in iokit/); pmap_mapping_type_t is a
 * uint8_t-backed enum, so declare the KPI directly here. */
kern_return_t pmap_enter_options_addr(pmap_t pmap, vm_map_address_t v,
    pmap_paddr_t pa, vm_prot_t prot, vm_prot_t fault_type, unsigned int flags,
    boolean_t wired, unsigned int options, void *arg, uint8_t mapping_type);
}

/* Parse 32 hex chars into sweet_fp_pik_key; returns true on valid 16-byte key. */
static bool
sweet_fp_parse_hex_key(const char *hex)
{
	uint8_t tmp[16];
	for (int i = 0; i < 16; i++) {
		unsigned b = 0;
		for (int j = 0; j < 2; j++) {
			char c = hex[i * 2 + j];
			unsigned d = (c >= '0' && c <= '9') ? (unsigned)(c - '0') :
			             (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) :
			             (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10) : 0xFFu;
			if (d == 0xFFu) {
				return false;
			}
			b = (b << 4) | d;
		}
		tmp[i] = (uint8_t)b;
	}
	memcpy(sweet_fp_pik_key, tmp, sizeof(sweet_fp_pik_key));
	return true;
}

/* Load sweet_fp_pik_key from boot-arg sweetfpkey=<32 hex>, or fall back to
 * /private/var/local/fw/fairplay.key (raw 16 B or 32-char ASCII hex). */
static void
sweet_fp_parse_key(void)
{
	char hex[33];
	if (PE_parse_boot_arg_str("sweetfpkey", hex, sizeof(hex))) {
		hex[32] = '\0';
		if (sweet_fp_parse_hex_key(hex)) {
			return;
		}
		bzero(sweet_fp_pik_key, sizeof(sweet_fp_pik_key));
	}
	uint64_t ksize = 0;
	const uint8_t *kbuf = redwood_adsp_fw_file("fairplay.key", &ksize);
	if (kbuf == NULL) {
		return;
	}
	if (ksize == 16) {
		memcpy(sweet_fp_pik_key, kbuf, 16);
	} else if (ksize >= 32) {
		sweet_fp_parse_hex_key((const char *)kbuf);
	}
	redwood_adsp_fw_free(kbuf, ksize);
}

/* Synthesised GID/UID for the SEP-less Pixel.  Stable per build; the iOS 16
 * add-on derived these from the device (ECID/chip) or the owner key. */
static uint8_t gFPgid[16] = {
    0x5a, 0x3c, 0x1f, 0x88, 0xd4, 0xe0, 0x27, 0x6b,
    0x91, 0x4c, 0x03, 0xae, 0x77, 0x15, 0xb9, 0x40,
};
static uint8_t gFpaid[16] = {
    0x2d, 0x71, 0xe8, 0x05, 0x6c, 0x93, 0x40, 0xfb,
    0x88, 0x16, 0xad, 0x52, 0x3e, 0xc7, 0x60, 0x19,
};

/* ---- the 24C69 FairPlayIOKit segments (linked VAs, zero-slide) --------------
 * va/fileoff/filesize/vmsize from the stripped MH_FILESET; prot for the
 * kernel_pmap mapping.  16K pages: page_base = va & ~0x3fff, the sub-page
 * offset is preserved by copying the file bytes at buf+page_off. */
struct fp_seg {
	uint64_t va;
	uint64_t fileoff;
	uint64_t filesize;
	uint64_t vmsize;
	vm_prot_t prot;
};
static const struct fp_seg fp_segs[] = {
	{ 0xfffffff0077b4bc0ULL, 0x0,      0x48000,  0x48000,  VM_PROT_READ },                    /* __TEXT */
	{ 0xfffffff009530800ULL, 0x48000,  0x23c000, 0x23c000, VM_PROT_READ | VM_PROT_EXECUTE },  /* __TEXT_EXEC */
	{ 0xfffffff00afe7b50ULL, 0x284000, 0x4000,   0x10000,  VM_PROT_READ | VM_PROT_WRITE },    /* __DATA */
	{ 0xfffffff007f8c870ULL, 0x288000, 0x18000,  0x18000,  VM_PROT_READ | VM_PROT_WRITE },    /* __DATA_CONST */
	{ 0xfffffff00b090000ULL, 0x2a0000, 0x5b8,    0x4000,   VM_PROT_READ },                    /* __LINKEDIT */
};
#define FP_NSEGS ((uint32_t)(sizeof(fp_segs) / sizeof(fp_segs[0])))

static const struct fp_imp *
fp_find_import(uint64_t target)
{
	for (uint32_t i = 0; i < FP_NIMPORTS; i++) {
		if (fp_imports[i].kc_va == target) {
			return &fp_imports[i];
		}
	}
	return NULL;
}

static uint64_t
fp_resolve_import(const struct fp_imp *imp)
{
	switch (imp->kind) {
	case FP_M:
		return (uint64_t)fp_bases[imp->base_id][2 + imp->slot];
	case FP_H:
		return (uint64_t)&fp_bases[imp->base_id][0];
	case FP_G:
	case FP_S:
		return (uint64_t)imp->sym;
	}
	return 0;
}

static bool fp_loaded = false;
static uint32_t fp_aes_calls = 0;

/* USR-13: typed operator new/delete for FairPlayIOKit's __kalloc_type imports.
 * The 24C69 variants read [kt+0x2c] from the kext's uninitialized __kalloc_type
 * descriptors (struct drift vs SWEET's kalloc_type_view); route to SWEET's plain
 * OSObject allocators instead. */
extern "C" void *
fp_osobject_typed_new(void *kt, uint64_t size)
{
	(void)kt;
	return OSObject::operator new((size_t)size);
}

/* OSObject::operator delete is protected; reach it through a derived helper so
 * the typed delete pairs with OSObject::operator new on KHEAP_DEFAULT. */
struct FPOsObjDeleteHelper : public OSObject {
	static void doDelete(void *mem, size_t size) { OSObject::operator delete(mem, size); }
};

extern "C" void
fp_osobject_typed_delete(void *kt, void *mem, uint64_t size)
{
	(void)kt;
	FPOsObjDeleteHelper::doDelete(mem, (size_t)size);
}

/* USR-13: IOMallocType/IOFreeType wrappers for FairPlayIOKit's uninitialized
 * __kalloc_type views.  The 24C69 IOMallocTypeImpl tail-calls the real alloc
 * with the size from kt[11] (+0x2c) & 0xffffff; route to SWEET's plain zeroed
 * I/O Kit allocators so the missing kt_zv view never matters. */
extern "C" void *
fp_iomalloc_type(const uint32_t *kt)
{
	size_t sz = kt[11] & 0xffffffu;
	return sz ? IOMallocZeroData(sz) : NULL;
}

extern "C" void
fp_iofree_type(const uint32_t *kt, void *p)
{
	if (p) {
		IOFreeData(p, kt[11] & 0xffffffu);
	}
}

extern "C" void *
fp_iomalloc_type_var(void *kt, uint64_t sz)
{
	(void)kt;
	return sz ? IOMallocZeroData((size_t)sz) : NULL;
}

extern "C" void
fp_iofree_type_var(void *kt, void *p, uint64_t sz)
{
	(void)kt;
	if (p) {
		IOFreeData(p, (size_t)sz);
	}
}

/* USR-13: software IOAESAccelerator.  The Pixel 5 has no S8000 fused-AES
 * hardware, so FairPlayIOKit's waitForService("IOAESAccelerator") inside
 * generateSeed (sub_fffffff009535708) times out and returns 0xffffffd8 (-40),
 * tripping the FairPlayCryptoUtilities.cpp:484 assertion.  Publish a minimal
 * IOAESAccelerator whose slot-170 performAES (+0x550, the exact vtable offset
 * the 24C69 kext calls) runs corecrypto AES-CBC in software.  SWEET's IOService
 * ends at vtable slot 167 (+0x538, powerChangeDone); slots 168/169 are logging
 * padding so performAES lands at +0x550. */
class IOAESAccelerator : public IOService {
	OSDeclareDefaultStructors(IOAESAccelerator);
public:
	virtual bool start(IOService *provider) override;
	virtual IOReturn aes_pad168(void);
	virtual IOReturn aes_pad169(void);
	virtual IOReturn performAES(IOMemoryDescriptor *src, IOMemoryDescriptor *dst,
	    IOByteCount length, void *iv, uint32_t operation, void *keyStruct,
	    void *arg7, uint64_t a8, uint64_t a9, uint64_t a10);
	virtual IOReturn aes_pad171(void);
	virtual uint32_t getCapabilities(void);
};
OSDefineMetaClassAndStructors(IOAESAccelerator, IOService);

bool
IOAESAccelerator::start(IOService *provider)
{
	IOLog("[FP-AES] IOAESAccelerator::start provider=%p\n", provider);
	return true;
}

IOReturn
IOAESAccelerator::aes_pad168(void)
{
	IOLog("[FP-AES] aes_pad168 (vtable slot 168, +0x540) fired\n");
	return kIOReturnSuccess;
}

IOReturn
IOAESAccelerator::aes_pad169(void)
{
	IOLog("[FP-AES] aes_pad169 (vtable slot 169, +0x548) fired\n");
	return kIOReturnSuccess;
}

IOReturn
IOAESAccelerator::performAES(IOMemoryDescriptor *src, IOMemoryDescriptor *dst,
    IOByteCount length, void *iv, uint32_t operation, void *keyStruct,
    void *arg7, uint64_t a8, uint64_t a9, uint64_t a10)
{
	(void) arg7; (void) a8; (void) a9; (void) a10;
	uint8_t *ks = (uint8_t *) keyStruct;
	uint32_t keyBits  = ks ? *(const uint32_t *)(ks + 0x00) : 0;
	uint32_t keyFlags = ks ? *(const uint32_t *)(ks + 0x24) : 0;
	uint32_t field28  = ks ? *(const uint32_t *)(ks + 0x28) : 0;
	uint32_t field2c  = ks ? *(const uint32_t *)(ks + 0x2c) : 0;

	if (src == NULL || dst == NULL || ks == NULL ||
	    length == 0 || (length & 0xf) != 0 || length > 0x800000) {
		IOLog("[FP-AES] performAES bad-arg src=%p dst=%p iv=%p ks=%p len=%llu\n",
		    src, dst, iv, ks, (unsigned long long) length);
		return kIOReturnBadArgument;
	}

	/* Key selection (24C69 IOAESAccelerator 0xfffffff009958584 +
	 * AppleS8000AESAccelerator 0xfffffff0090ea77c + FairPlayIOKit 0xfffffff009535708):
	 * - keyFlags bit 31 (0x80000000, wrapped-key mode): derive a domain-separated
	 *   deterministic key of length keylen from (gFPgid, ks+0x04..+0x23, ks+0x2c..+0x4b).
	 * - keyFlags 0xbb8 (3000) with ks+0x28 >= 0x20: S8000 loads the 32-byte
	 *   scrambler at ks+0x2c..+0x4b (0x30000000 FIFO cmd) alongside ks+0x04;
	 *   derive a deterministic key of length keylen (folding ks+0x14..+0x23 when >16 B)
	 *   so distinct scramblers never collide and enc/dec round-trip identically.
	 * - Other non-zero caller keyBytes -> use ks+0x04 directly.
	 * - keyFlags 0x834..0xbb7 (incl. 0x898..0x89d = 2200..2205) with all-zero
	 *   keyBytes -> distinct deterministic key per key id derived from gFPgid
	 *   (keep 0x89c == gFPgid directly so adid's persisted adi.pb stays valid). */
	bool wrapped = (keyFlags & 0x80000000u) != 0;
	uint32_t kf = keyFlags & 0x7fffffffu;
	uint8_t keybuf[32];
	memset(keybuf, 0, sizeof(keybuf));
	const uint8_t *key = ks + 0x04;
	int keylen = (keyBits >= 128) ? (int) (keyBits / 8) : (int) keyBits;
	if (keylen <= 16) {
		keylen = 16;
	} else if (keylen <= 24) {
		keylen = 24;
	} else {
		keylen = 32;
	}
	IOReturn kr = kIOReturnSuccess;
	if (wrapped) {
		uint8_t msg[5 * 16];
		uint8_t tmp[5 * 16];
		uint8_t ziv[16] = { 0 };
		uint32_t wlen = (field28 >= 0x20u) ? 0x20u : field28;
		memset(msg, 0, sizeof(msg));
		memcpy(msg, "SWFPWRP0", 8);
		msg[8]  = (uint8_t) (kf & 0xffu);
		msg[9]  = (uint8_t) ((kf >> 8) & 0xffu);
		msg[10] = (uint8_t) ((kf >> 16) & 0xffu);
		msg[11] = (uint8_t) ((kf >> 24) & 0xffu);
		msg[12] = (uint8_t) (field28 & 0xffu);
		msg[13] = (uint8_t) ((field28 >> 8) & 0xffu);
		msg[14] = (uint8_t) ((field28 >> 16) & 0xffu);
		msg[15] = (uint8_t) ((field28 >> 24) & 0xffu);
		memcpy(msg + 16, ks + 0x04, 32);
		if (wlen > 0) {
			memcpy(msg + 48, ks + 0x2c, wlen);
		}
		aes_encrypt_ctx kctx[1];
		if (aes_encrypt_key(gFPgid, 16, kctx) != 0 ||
		    aes_encrypt_cbc(msg, ziv, 5, tmp, kctx) != 0) {
			kr = kIOReturnError;
		} else {
			memcpy(keybuf, tmp + 4 * 16, 16);
			if (keylen > 16) {
				msg[7] = '1';
				if (aes_encrypt_cbc(msg, ziv, 5, tmp, kctx) != 0) {
					kr = kIOReturnError;
				} else {
					memcpy(keybuf + 16, tmp + 4 * 16, 16);
				}
			}
		}
		bzero(kctx, sizeof(kctx));
		bzero(msg, sizeof(msg));
		bzero(tmp, sizeof(tmp));
		key = keybuf;
	} else if (kf == 0xbb8u && field28 >= 0x20u) {
		uint8_t mix[16];
		for (int i = 0; i < 16; i++) {
			mix[i] = ks[0x04 + i] ^ ks[0x2c + i] ^ ks[0x3c + i];
		}
		if (keylen > 16) {
			for (int i = 0; i < keylen - 16; i++) {
				mix[i] ^= ks[0x14 + i];
			}
		}
		uint8_t ziv[16] = { 0 };
		aes_encrypt_ctx kctx[1];
		if (aes_encrypt_key(gFPgid, 16, kctx) != 0 ||
		    aes_encrypt_cbc(mix, ziv, 1, keybuf, kctx) != 0) {
			kr = kIOReturnError;
		} else if (keylen > 16) {
			uint8_t mix2[16];
			for (int i = 0; i < 16; i++) {
				uint8_t hi = (i < keylen - 16) ? ks[0x14 + i] : ks[0x04 + i];
				mix2[i] = hi ^ ks[0x2c + i] ^ (uint8_t) (ks[0x3c + i] ^ 0x5au);
			}
			if (aes_encrypt_cbc(mix2, keybuf, 1, keybuf + 16, kctx) != 0) {
				kr = kIOReturnError;
			}
			bzero(mix2, sizeof(mix2));
		}
		bzero(kctx, sizeof(kctx));
		bzero(mix, sizeof(mix));
		key = keybuf;
	} else {
		bool nonzero = false;
		for (int i = 0; i < keylen; i++) {
			if (key[i]) {
				nonzero = true;
				break;
			}
		}
		if (!nonzero) {
			if (kf == 0 || kf == 0x89cu) {
				memcpy(keybuf, gFPgid, 16);
			} else {
				uint8_t blk[16] = {
					'S', 'W', 'F', 'P', 'K', 'E', 'Y', '1',
					(uint8_t) (kf & 0xffu), (uint8_t) ((kf >> 8) & 0xffu),
					(uint8_t) ((kf >> 16) & 0xffu), (uint8_t) ((kf >> 24) & 0xffu),
					(uint8_t) ((~kf) & 0xffu), (uint8_t) (((~kf) >> 8) & 0xffu),
					(uint8_t) (((~kf) >> 16) & 0xffu), (uint8_t) (((~kf) >> 24) & 0xffu),
				};
				uint8_t ziv[16] = { 0 };
				aes_encrypt_ctx kctx[1];
				if (aes_encrypt_key(gFPgid, 16, kctx) != 0 ||
				    aes_encrypt_cbc(blk, ziv, 1, keybuf, kctx) != 0) {
					kr = kIOReturnError;
				}
				bzero(kctx, sizeof(kctx));
				bzero(blk, sizeof(blk));
			}
			key = keybuf;
			keylen = 16;
		}
	}

	uint8_t *in = (kr == kIOReturnSuccess) ? (uint8_t *) IOMalloc(length) : NULL;
	uint8_t *out = (kr == kIOReturnSuccess) ? (uint8_t *) IOMalloc(length) : NULL;
	uint8_t ivc[16];
	memset(ivc, 0, sizeof(ivc));
	if (iv != NULL) {
		memcpy(ivc, iv, 16);
	}
	if (kr == kIOReturnSuccess && (in == NULL || out == NULL)) {
		kr = kIOReturnNoResources;
	}
	if (kr == kIOReturnSuccess) {
		/* FairPlayIOKit already prepared this descriptor and calls complete()
		 * itself after reading the result back (readBytes at offset 0x10), so
		 * only readBytes/writeBytes here (no unbalanced prepare/complete).
		 * S8000 op modes (0xfffffff0090ea77c): 0=CBC enc, 1=CBC dec,
		 * 2=ECB enc, 3=ECB dec, 4/5=CTR. */
		if (src->readBytes(0, in, length) != length) {
			kr = kIOReturnIOError;
		}
		unsigned int nblk = (unsigned int) (length / 16);
		if (kr == kIOReturnSuccess) {
			if (operation == 1) {
				aes_decrypt_ctx dctx[1];
				if (aes_decrypt_key(key, keylen, dctx) != 0 ||
				    aes_decrypt_cbc(in, ivc, nblk, out, dctx) != 0) {
					kr = kIOReturnError;
				}
				bzero(dctx, sizeof(dctx));
			} else if (operation == 2) {
				aes_encrypt_ctx ectx[1];
				if (aes_encrypt_key(key, keylen, ectx) != 0) {
					kr = kIOReturnError;
				} else {
					for (unsigned int b = 0; b < nblk; b++) {
						if (aes_encrypt(in + b * 16, out + b * 16, ectx) != 0) {
							kr = kIOReturnError;
							break;
						}
					}
				}
				bzero(ectx, sizeof(ectx));
			} else if (operation == 3) {
				aes_decrypt_ctx dctx[1];
				if (aes_decrypt_key(key, keylen, dctx) != 0) {
					kr = kIOReturnError;
				} else {
					for (unsigned int b = 0; b < nblk; b++) {
						if (aes_decrypt(in + b * 16, out + b * 16, dctx) != 0) {
							kr = kIOReturnError;
							break;
						}
					}
				}
				bzero(dctx, sizeof(dctx));
			} else if (operation == 4 || operation == 5) {
				aes_encrypt_ctx ectx[1];
				if (aes_encrypt_key(key, keylen, ectx) != 0) {
					kr = kIOReturnError;
				} else {
					uint8_t ksblk[16];
					for (unsigned int b = 0; b < nblk; b++) {
						if (aes_encrypt(ivc, ksblk, ectx) != 0) {
							kr = kIOReturnError;
							break;
						}
						for (int j = 0; j < 16; j++) {
							out[b * 16 + j] = in[b * 16 + j] ^ ksblk[j];
						}
						for (int j = 15; j >= 0; j--) {
							if (++ivc[j] != 0) {
								break;
							}
						}
					}
					bzero(ksblk, sizeof(ksblk));
				}
				bzero(ectx, sizeof(ectx));
			} else {
				aes_encrypt_ctx ectx[1];
				if (aes_encrypt_key(key, keylen, ectx) != 0 ||
				    aes_encrypt_cbc(in, ivc, nblk, out, ectx) != 0) {
					kr = kIOReturnError;
				}
				bzero(ectx, sizeof(ectx));
			}
		}
		if (kr == kIOReturnSuccess && dst->writeBytes(0, out, length) != length) {
			kr = kIOReturnIOError;
		}
		/* AppleS8000AES STORE_IV (0x60000000): write final 16-byte IV back on op < 6. */
		if (kr == kIOReturnSuccess && iv != NULL && operation < 6) {
			if (operation == 0) {
				memcpy(iv, out + length - 16, 16);
			} else if (operation == 1) {
				memcpy(iv, in + length - 16, 16);
			} else if (operation == 4 || operation == 5) {
				memcpy(iv, ivc, 16);
			}
		}
	}
	bzero(keybuf, sizeof(keybuf));
	if (in) {
		bzero(in, length);
		IOFree(in, length);
	}
	if (out) {
		bzero(out, length);
		IOFree(out, length);
	}
	/* Rate-limit: the first few calls and any error, so steady state is quiet;
	 * kern.sweet_fp_debug=1 lifts the cap and logs every call. */
	uint32_t callNo = __atomic_add_fetch(&fp_aes_calls, 1u, __ATOMIC_RELAXED);
	if (sweet_fp_debug || callNo <= 4 || kr != kIOReturnSuccess) {
		const uint8_t *ivp = iv ? (const uint8_t *) iv : ivc;
		IOLog("[FP-AES] performAES #%u len=%llu op=%u keyBits=%u keyFlags=%#x f28=%#x f2c=%#x "
		    "key=%02x%02x%02x%02x%02x%02x%02x%02x iv=%02x%02x%02x%02x -> %#x\n",
		    callNo, (unsigned long long) length, operation, keyBits, keyFlags, field28, field2c,
		    ks[4], ks[5], ks[6], ks[7], ks[8], ks[9], ks[10], ks[11],
		    ivp[0], ivp[1], ivp[2], ivp[3], kr);
	}
	return kr;
}

IOReturn
IOAESAccelerator::aes_pad171(void)
{
	IOLog("[FP-AES] aes_pad171 (vtable slot 171, +0x558) fired\n");
	return kIOReturnSuccess;
}

/* Slot 172 (+0x560): FairPlayIOKit calls getCapabilities once (call site
 * 0xfffffff0095365f4) before driving the accelerator.  The 24C69
 * AppleS8000AESAccelerator returns 0x1d here (capability bits 0/2/3/4; 0x3d
 * adds bit 5 on hw rev > 4).  fp13 left this slot 0x0, so the call jumped to
 * pc=0x0 (lr=0xfffffff0095365f8) and panicked. */
uint32_t
IOAESAccelerator::getCapabilities(void)
{
	IOLog("[FP-AES] getCapabilities -> 0x1d\n");
	return 0x1d;
}

extern "C" void
sweet_fp_load(void)
{
	if (fp_loaded) {
		IOLog("[FP-LOADER] already loaded\n");
		return;
	}
	uint64_t fsize = 0;
	const uint8_t *img = redwood_adsp_fw_file("fairplay27.bin", &fsize);
	if (img == NULL) {
		IOLog("[FP-LOADER] no /private/var/local/fw/fairplay27.bin\n");
		return;
	}
	if (IOService::getResourceService() == NULL) {
		redwood_adsp_fw_free(img, fsize);
		IOLog("[FP-LOADER] no IOService resource service yet\n");
		return;
	}
	fp_loaded = true;
	IOLog("[FP-LOADER] fairplay27.bin: %llu bytes at %p\n", fsize, img);
	if (fsize < 0x2a05b8) {
		IOLog("[FP-LOADER] image too small (%llu)\n", fsize);
		redwood_adsp_fw_free(img, fsize);
		return;
	}
	sweet_fp_parse_key();
	bool pik_set = false;
	for (size_t i = 0; i < sizeof(sweet_fp_pik_key); i++) {
		if (sweet_fp_pik_key[i] != 0) {
			pik_set = true;
			break;
		}
	}
	IOLog("[FP-LOADER] pik=%s gid=%02x%02x%02x%02x aid=%02x%02x%02x%02x\n",
	    pik_set ? "loaded" : "zero",
	    gFPgid[0], gFPgid[1], gFPgid[2], gFPgid[3], gFpaid[0], gFpaid[1], gFpaid[2], gFpaid[3]);

	for (uint32_t s = 0; s < FP_NSEGS; s++) {
		const struct fp_seg *seg = &fp_segs[s];
		uint64_t page_base = seg->va & ~0x3fffULL;
		uint64_t page_off = seg->va & 0x3fffULL;
		uint64_t map_size = (page_off + seg->vmsize + 0x3fffULL) & ~0x3fffULL;
		vm_offset_t buf = 0;
		kern_return_t kr = kmem_alloc(kernel_map, &buf, map_size,
		    (kma_flags_t)(KMA_ZERO | KMA_DATA | KMA_PERMANENT), VM_KERN_MEMORY_KEXT);
		if (kr != KERN_SUCCESS) {
			IOLog("[FP-LOADER] kmem_alloc(%#llx) = %#x\n", (unsigned long long)map_size, kr);
			redwood_adsp_fw_free(img, fsize);
			return;
		}
		memcpy((uint8_t *)buf + page_off, img + seg->fileoff, seg->filesize);
		for (uint64_t off = 0; off < map_size; off += 0x4000) {
			pmap_paddr_t pa = kvtophys(buf + off);
			kr = pmap_enter_options_addr(kernel_pmap, page_base + off, pa, seg->prot,
			    VM_PROT_NONE, 0, TRUE, 0, NULL, 0);
			if (kr != KERN_SUCCESS) {
				IOLog("[FP-LOADER] pmap_enter_options_addr(%#llx) = %#x\n",
				    (unsigned long long)(page_base + off), kr);
			}
		}
		IOLog("[FP-LOADER] seg %#llx: %#llx bytes at %#llx (file %#llx)\n",
		    (unsigned long long)seg->va, (unsigned long long)map_size,
		    (unsigned long long)page_base, (unsigned long long)seg->filesize);
	}
	redwood_adsp_fw_free(img, fsize);

	uint32_t nfix = 0;
	for (uint32_t i = 0; i < FP_NFIXUPS; i++) {
		const struct fp_fixup *f = &fp_fixups[i];
		const struct fp_imp *imp = fp_find_import(f->target);
		if (imp == NULL) {
			continue;
		}
		*(volatile uint64_t *)(uintptr_t)f->vpos = fp_resolve_import(imp);
		nfix++;
	}
	IOLog("[FP-LOADER] %u/%u external fixups applied\n", nfix, (uint32_t)FP_NFIXUPS);

	/* Make every written byte reachable and the kext code fetchable before the
	 * first instruction of any ctor runs.  Flush each segment's exact mapped
	 * 16K page range, not the raw vmaddr -- the fileset packs segments at
	 * non-page-aligned VAs, so a raw-vmaddr flush runs past the last mapped
	 * page and data-aborts. */
	for (uint32_t s = 0; s < FP_NSEGS; s++) {
		const struct fp_seg *seg = &fp_segs[s];
		uint64_t page_base = seg->va & ~0x3fffULL;
		uint64_t page_off = seg->va & 0x3fffULL;
		uint64_t map_size = (page_off + seg->vmsize + 0x3fffULL) & ~0x3fffULL;
		flush_dcache((vm_offset_t)page_base, (unsigned)map_size, 0);
		if (seg->prot & VM_PROT_EXECUTE) {
			invalidate_icache((vm_offset_t)page_base, (unsigned)map_size, 0);
		}
	}

	typedef void (*fp_ctor_t)(void);
	const uint64_t *mod_init = (const uint64_t *)0xfffffff007f8c870ULL;
	/* OSMetaClass::preModLoad sets up sStalled (NULL otherwise, so the class
	 * ctors below would not register and allocClassWithName would return NULL).
	 * Use the kernel identifier: postModLoad looks the bundle up by this name and
	 * rejects unknown IDs with kOSMetaClassNoKext. */
	void *metaHandle = OSMetaClass::preModLoad(kOSKextKernelIdentifier);
	IOLog("[FP-LOADER] preModLoad(__kernel__) = %p\n", metaHandle);
	for (uint32_t i = 0; i < 3; i++) {
		IOLog("[FP-LOADER] ctor[%u] = %#llx\n", i, (unsigned long long)mod_init[i]);
		((fp_ctor_t)(uintptr_t)mod_init[i])();
	}
	OSReturn fp_mr = OSMetaClass::postModLoad(metaHandle);
	IOLog("[FP-LOADER] postModLoad -> %d\n", (int)fp_mr);

	/* USR-13: publish the software IOAESAccelerator before FairPlayIOKit so
	 * generateSeed's waitForService("IOAESAccelerator") finds it (matched by
	 * OSMetaClass name via metaCast).  serviceMatching sets IOProviderClass. */
	{
		IOService *aesRes = IOService::getResourceService();
		IOAESAccelerator *aes = OSTypeAlloc(IOAESAccelerator);
		OSDictionary *ap = OSDictionary::withCapacity(2);
		if (aes == NULL) {
			IOLog("[FP-LOADER] OSTypeAlloc(IOAESAccelerator) failed\n");
		} else if (aesRes == NULL) {
			IOLog("[FP-LOADER] no resource service for IOAESAccelerator\n");
		} else {
			if (ap) {
				OSString *aesName = OSString::withCString("IOAESAccelerator");
				if (aesName) {
					ap->setObject("IOName", aesName);
					aesName->release();
				}
			}
			if (aes->init(ap) && aes->attach(aesRes) && aes->start(aesRes)) {
				aes->registerService();
				IOLog("[FP-LOADER] IOAESAccelerator registered\n");
			} else {
				IOLog("[FP-LOADER] IOAESAccelerator init/attach/start failed\n");
			}
		}
		if (ap) {
			ap->release();
		}
	}

	OSDictionary *props = OSDictionary::withCapacity(2);
	const OSSymbol *key = OSSymbol::withCString(kIOUserClientClassKey);
	OSString *uc = OSString::withCString("com_apple_driver_FairPlayIOKitUserClient");
	props->setObject(key, uc);
	uc->release();
	key->release();

	OSObject *obj = OSMetaClass::allocClassWithName("com_apple_driver_FairPlayIOKit");
	IOService *svc = OSDynamicCast(IOService, obj);
	IOService *res = IOService::getResourceService();
	if (svc == NULL) {
		IOLog("[FP-LOADER] allocClassWithName(com_apple_driver_FairPlayIOKit) failed\n");
	} else if (res == NULL) {
		IOLog("[FP-LOADER] no IOService resource service\n");
	} else if (!svc->init(props)) {
		IOLog("[FP-LOADER] svc->init failed\n");
	} else if (!svc->attach(res)) {
		IOLog("[FP-LOADER] svc->attach failed\n");
	} else {
		bool ok = svc->start(res);
		IOLog("[FP-LOADER] svc->start -> %d\n", ok);
	}
	props->release();
	IOLog("[FP-LOADER] done\n");
}

/* USR-13: polled by fp_autoload_thread (bsd/dev/sweet_adsp.c) from cold boot.
 * Returns 1 once FairPlayIOKit is up (or already was), 0 while /private/var or
 * IOResources is not ready yet so the poll keeps trying.  Silent on the
 * not-ready path so a 60 s poll does not spam the klog. */
extern "C" int
sweet_fp_try_load(void)
{
	if (fp_loaded) {
		return 1;
	}
	uint64_t fsize = 0;
	const uint8_t *img = redwood_adsp_fw_file("fairplay27.bin", &fsize);
	bool ready = (img != NULL) && (IOService::getResourceService() != NULL);
	if (img != NULL) {
		redwood_adsp_fw_free(img, fsize);
	}
	if (!ready) {
		return 0;
	}
	sweet_fp_load();
	return fp_loaded ? 1 : 0;
}

/* The kern.sweet_fp_load sysctl lives in bsd/dev/sweet_adsp.c (iokit/ lacks
 * BSD_KERNEL_PRIVATE, so SYSCTL_PROC/SYSCTL_HANDLER_ARGS are hidden here);
 * it calls sweet_fp_load() above. */

#endif /* SWEET */