// hakios-metal's Transport (the msm DRM requests of hakios's HakiosGPU) on top of our kernel's GPU user client: the
// NativeAdreno ABI v1 (phone/hmetal/redfin/NativeAdrenoABI.h) that SweetAccelerator's v2 client speaks (xnu/src
// bsd/dev/sweet_gpu.c + iokit/Kernel/arm/SweetAccelerator.cpp). It lets the vendored hakios-metal core
// (phone/hmetal/upstream) run on redfin's kernel without a HakiosGPU service.
//
// Conventions copied from phone/turnip/v2test.cpp and the darwin backend: the service is IOAcceleratorES, opened with
// type 0x4147; every method is tunnelled through selector 0 as {'NTNL', method, payload}; buffers are BoAlloc'd 4 KiB
// aligned (align_log2 12, not contiguous) and BoMap'd at an address this client chooses inside its own window
// (DeviceInfo va_start/va_size) with permissions read|write, writeback 0, shareability 2; the CPU sees a buffer
// through BoCpuMap's token and IOConnectMapMemory64(kIOMapAnywhere | kIOMapWriteCombineCache).
//
// Cache maintenance (A620 does not snoop the CPU): driver-made buffers are write-combined for the CPU and need none.
// Imported pages (IOSurfaces, caller userptr) keep the caller's cacheable mapping while the GPU maps them
// non-cacheable:
// - When kern.sweet_surf_coh >= 1 (default, HM_KCOH != 0), IOSurface imports negotiated via NativeAdrenoAbiBoMapReply2
//   (NativeAdrenoAbiMapKernelCoherent) delegate clean/invalidate to the kernel (NativeAdrenoAbiSubmitKernelCoherent),
//   and CPU readback runs an IOSurfaceLock/Unlock round trip.
// - Otherwise (userptr, unmatched imports, or HM_KCOH=0), the transport performs dc civac on the CPU: skipping
//   unchanged IOSurfaces via IOSurfaceGetSeed (unless HM_FLUSH_ALL=1), deferring post-GPU invalidation until CPU
//   access under HM_FLUSH_AFTER=lazy, and cleaning read-only userptr (kUserMemoryReadOnly) once at import.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "hakios-metal/gpu.hpp"

namespace hakios::metal {

// The GPU through our kernel (IOAcceleratorES, NativeAdreno ABI v1). nullptr with *why when there is no such service,
// it will not open, or it answers another ABI version.
std::unique_ptr<Transport> openNativeAdrenoGpu(std::string* why);

// The same over a connection already open (tests: an in-process fake service through the IOKit shim). The transport
// owns the connection and closes it.
std::unique_ptr<Transport> nativeAdrenoTransportOn(unsigned int connection, std::string* why);

namespace nativeadreno {
// The request upstream sends for a userptr buffer (hakios.gpu.cpp kHakiosUserMemory): the caller's own whole pages.
constexpr uint32_t kUserMemory = 0x7d;
constexpr uint32_t kUserMemoryReadOnly = 1u;   // GPU-25: read-only caller pages (e.g. mmap weights): dc cvac once at import, no per-submit dc civac
struct UserMemory { uint64_t address, size; uint32_t handle, flags; };
static_assert(sizeof(UserMemory) == 24, "hakios.gpu.cpp struct hakios_user_memory");

// Fixed SM7250 / Adreno 620 top OPP programmed by redfin's kernel HFI (275/400/500/625 MHz) for GET_PARAM MAX_FREQ.
// NativeAdreno ABI v1 exposes no max-frequency query, so this cap is compile-time fixed for Pixel 5.
constexpr uint64_t kMaxFrequencyHz = 625000000;

// Test hook: called with every range the transport cleans/invalidates (BEFORE: before a submission; else after a
// fence). On arm64 the dc civac is done as well; elsewhere only the hook runs.
extern void (*gCacheHook)(const void* address, size_t bytes, bool beforeSubmit);

// Test hook: overrides the system display canvas query (IOMobileFramebuffer / disp0 canvas-width/height).
extern bool (*gDisplaySizeHook)(uint32_t* w, uint32_t* h);
}  // namespace nativeadreno

}  // namespace hakios::metal
