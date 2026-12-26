/* Auto-generated USR-13 FairPlayIOKit runtime-loader import table.
 * kind: M=vtable method (fp_bases[b][2+slot]), H=vtable header (&fp_bases[b][0]),
 * G=named global/function (fp_sym_*), S=logging stub (fp_unimp_*).
 * SWEET addresses are linker-resolved via __asm-aliased nm symbols; no hardcoded VAs. */
#ifndef SWEET_FP_IMPORTS_H
#define SWEET_FP_IMPORTS_H
#include <stdint.h>
#include <IOKit/IOLib.h>

/* base-class vtables, bound to exact nm symbols (avoid C++ name clash) */
extern "C" {
extern void *const fp_ztv_OSObject[]           __asm("__ZTV8OSObject");
extern void *const fp_ztv_OSMetaClass[]        __asm("__ZTV11OSMetaClass");
extern void *const fp_ztv_IORegistryEntry[]    __asm("__ZTV15IORegistryEntry");
extern void *const fp_ztv_IOService[]          __asm("__ZTV9IOService");
extern void *const fp_ztv_IOUserClient[]       __asm("__ZTV12IOUserClient");
extern void *const fp_ztv_IOMemoryDescriptor[] __asm("__ZTV18IOMemoryDescriptor");
/* named globals / functions, bound to exact nm symbols */
extern char fp_sym_kOSBooleanTrue[]            __asm("_kOSBooleanTrue");
extern char fp_sym_kernel_task[]               __asm("_kernel_task");
extern char fp_sym_page_shift[]                __asm("_page_shift");
extern char fp_sym_stack_chk_guard[]           __asm("___stack_chk_guard");
extern char fp_sym_IOUserClient_gMetaClass[]   __asm("__ZN12IOUserClient10gMetaClassE");
extern char fp_sym_OSObject_gMetaClass[]       __asm("__ZN8OSObject10gMetaClassE");
extern char fp_sym_IOService_gMetaClass[]      __asm("__ZN9IOService10gMetaClassE");
extern char fp_sym_OSString_metaClass[]        __asm("__ZN8OSString9metaClassE");
extern char fp_sym_OSData_metaClass[]          __asm("__ZN6OSData9metaClassE");
extern char fp_sym_gIOServicePlane[]           __asm("_gIOServicePlane");
extern char fp_sym_aes_encrypt_key[]           __asm("_aes_encrypt_key");
extern char fp_sym_aes_encrypt_cbc[]           __asm("_aes_encrypt_cbc");
extern char fp_sym_aes_decrypt_key[]           __asm("_aes_decrypt_key");
extern char fp_sym_aes_decrypt_cbc[]           __asm("_aes_decrypt_cbc");
extern char fp_sym_IBMD_inTaskWithOptions[]    __asm("__ZN24IOBufferMemoryDescriptor17inTaskWithOptionsEP4taskjmm");
/* USR-13: IOKit ctor/dtor imports resolved to real SWEET symbols (were FP_S
 * logging stubs; fp_unimp_48 returning 0 made ctor[0]'s "str x16,[x0]" fault
 * on far=0 because the C++ ctor returns `this` in x0). */
extern char fp_sym_osmetaclass_ctor[]     __asm("__ZN11OSMetaClassC2EPKcPKS_j");
extern char fp_sym_osmetaclass_dtor[]     __asm("__ZN11OSMetaClassD2Ev");
extern char fp_sym_instance_constructed[] __asm("__ZNK11OSMetaClass19instanceConstructedEv");
extern char fp_sym_osobject_dtor[]        __asm("__ZN8OSObjectD2Ev");
extern char fp_sym_osobject_ctor[]        __asm("__ZN8OSObjectC2EPK11OSMetaClass");
extern char fp_sym_ioservice_ctor[]       __asm("__ZN9IOServiceC2EPK11OSMetaClass");
extern char fp_sym_ioservice_dtor[]       __asm("__ZN9IOServiceD2Ev");
extern char fp_sym_iouserclient_ctor[]    __asm("__ZN12IOUserClientC2EPK11OSMetaClass");
extern char fp_sym_iouserclient_dtor[]    __asm("__ZN12IOUserClientD2Ev");
/* USR-13: IOLib/IOLocks KPIs FairPlayIOKit imports (were FP_S logging stubs;
 * fp_unimp_60 = IOMallocTypeImpl returned NULL so svc->start() failed). */
extern char fp_sym_IOMalloc_external[]        __asm("_IOMalloc_external");
extern char fp_sym_IOMallocAligned_external[] __asm("_IOMallocAligned_external");
extern char fp_sym_IOFreeAligned[]            __asm("_IOFreeAligned");
extern char fp_sym_IOMallocData_external[]    __asm("_IOMallocData_external");
extern char fp_sym_IOFreeData[]               __asm("_IOFreeData");
extern char fp_sym_IOLog[]                    __asm("_IOLog");
extern char fp_sym_IOLogv[]                   __asm("_IOLogv");
extern char fp_sym_IOLockAlloc[]              __asm("_IOLockAlloc");
extern char fp_sym_IOLockFree[]               __asm("_IOLockFree");
extern char fp_sym_IOLockSleep[]              __asm("_IOLockSleep");
extern char fp_sym_IOLockWakeup[]             __asm("_IOLockWakeup");
extern char fp_sym_IORWLockAlloc[]            __asm("_IORWLockAlloc");
extern char fp_sym_IORWLockFree[]             __asm("_IORWLockFree");
/* USR-13: UserClient entitlement check + libc/lock/sysctl KPIs (were FP_S
 * stubs; fp_unimp_83 copyClientEntitlement returning NULL made initWithTask
 * reject adid/fairplaydeviceidentityd with "entitlement not found"). */
extern char fp_sym_copyClientEntitlement[]       __asm("__ZN12IOUserClient21copyClientEntitlementEP4taskPKc");
extern char fp_sym_read_random[]                 __asm("_read_random");
extern char fp_sym_memset[]                      __asm("_memset");
extern char fp_sym_memmove[]                     __asm("_memmove");
extern char fp_sym_strlen[]                      __asm("_strlen");
extern char fp_sym_stack_chk_fail[]              __asm("___stack_chk_fail");
/* USR-13: NDR_record — the kernel's 8-byte NDR_record_t (osfmk/mach/arm/ndr.h:
 * {mig_vers,if_vers,reserved1,mig_encoding,int_rep,char_rep,float_rep,reserved2}
 * = {0,0,0,0,1,0,0,0}).  FairPlayIOKit's MIG RPC headers read it as a __DATA
 * global at 0xfffffff00ad1e7b8; as an FP_S stub it silently read fp_unimp_88's
 * code bytes instead of the record.  _NDR_record confirmed in the SWEET kernel
 * nm (D _NDR_record, osfmk/mach/arm/ndr_def.h). */
extern char fp_sym_NDR_record[]               __asm("_NDR_record");
extern char fp_sym_lck_rw_lock_exclusive[]       __asm("_lck_rw_lock_exclusive");
extern char fp_sym_lck_rw_lock_shared[]          __asm("_lck_rw_lock_shared");
extern char fp_sym_lck_rw_done[]                 __asm("_lck_rw_done");
extern char fp_sym_ml_set_interrupts_enabled[]   __asm("_ml_set_interrupts_enabled");
extern char fp_sym_sysctlbyname[]                __asm("_sysctlbyname");
/* USR-13: OSMetaClassBase::safeMetaCast — FairPlayIOKitUserClient::start
 * OSDynamicCasts its provider to com_apple_driver_FairPlayIOKit through this
 * (vtable[7]=getMetaClass, walk [x+0x10]=superClassLink). */
extern char fp_sym_safeMetaCast[]                __asm("__ZN15OSMetaClassBase12safeMetaCastEPKS_PK11OSMetaClass");
/* USR-13: IOMemoryDescriptor::withAddressRange — ucSendFPMessage/SendFPMessage
 * map adid's user FP-message buffer (userVA, len, kIODirectionInOut, task)
 * through this; returning NULL made SendFPMessage bail with -42028. */
extern char fp_sym_withAddressRange[]            __asm("__ZN18IOMemoryDescriptor16withAddressRangeEyyjP4task");
/* USR-13: PRNG + mutex + IOService matching/wait KPIs hit once SendFPMessage
 * runs the real white-box engine; waitForService("IOAESAccelerator") is the
 * hardware fused-AES hook FairPlay calls to obtain its GID/UID keys. */
extern char fp_sym_random[]                      __asm("_random");
extern char fp_sym_lck_mtx_lock[]                __asm("_lck_mtx_lock");
extern char fp_sym_lck_mtx_unlock[]              __asm("_lck_mtx_unlock");
extern char fp_sym_serviceMatching[]             __asm("__ZN9IOService15serviceMatchingEPKcP12OSDictionary");
extern char fp_sym_waitForService[]              __asm("__ZN9IOService14waitForServiceEP12OSDictionaryP13mach_timespec");
}

/* USR-13: typed operator new/delete wrappers (defined in SweetFPKext.cpp).  The
 * 24C69 typed alloc reads [kt+0x2c] from FairPlayIOKit's uninitialized
 * __kalloc_type descriptors, which drifts from SWEET's kalloc_type_view. */
extern "C" void *fp_osobject_typed_new(void *kt, uint64_t size);
extern "C" void fp_osobject_typed_delete(void *kt, void *mem, uint64_t size);
/* USR-13: IOMallocType/IOFreeType wrappers (defined in SweetFPKext.cpp) for
 * FairPlayIOKit's uninitialized __kalloc_type views (size at kt[11]/+0x2c). */
extern "C" void *fp_iomalloc_type(const uint32_t *kt);
extern "C" void fp_iofree_type(const uint32_t *kt, void *p);
extern "C" void *fp_iomalloc_type_var(void *kt, uint64_t sz);
extern "C" void fp_iofree_type_var(void *kt, void *p, uint64_t sz);

extern "C" uint64_t fp_unimp_0(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_1(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_2(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_3(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_4(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_5(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_6(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_7(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_8(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_9(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_10(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_11(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_12(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_13(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_14(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_15(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_16(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_17(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_18(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_19(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_20(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_21(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_22(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_23(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_24(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_25(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_26(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_27(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_28(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_29(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_30(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_31(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_32(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_33(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_34(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_35(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_36(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_37(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_38(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_39(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_40(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_41(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_42(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_43(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_44(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_45(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_46(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_47(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_48(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_49(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_50(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_51(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_52(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_53(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_54(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_55(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_56(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_57(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_58(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_59(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_60(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_61(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_62(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_63(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_64(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_65(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_66(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_67(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_68(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_69(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_70(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_71(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_72(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_73(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_74(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_75(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_76(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_77(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_78(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_79(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_80(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_81(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_82(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_83(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_84(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_85(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_86(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_87(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);
extern "C" uint64_t fp_unimp_88(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3);

enum fp_imp_kind { FP_M = 0, FP_H = 1, FP_G = 2, FP_S = 3 };
struct fp_imp { uint64_t kc_va; uint8_t kind; uint8_t base_id; uint16_t slot; const void *sym; };

static void *const *const fp_bases[6] = {
    fp_ztv_OSObject, fp_ztv_OSMetaClass, fp_ztv_IORegistryEntry,
    fp_ztv_IOService, fp_ztv_IOUserClient, fp_ztv_IOMemoryDescriptor,
};

/* logging trampolines for unresolved 24C69 imports */
extern "C" uint64_t fp_unimp_0(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_0 t24=0xfffffff007bef290 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_1(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_1 t24=0xfffffff00a1e9540 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_2(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_2 t24=0xfffffff00a20d510 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_3(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_3 t24=0xfffffff00a220cb4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_4(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_4 t24=0xfffffff00a222928 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_5(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_5 t24=0xfffffff00a22f330 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_6(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_6 t24=0xfffffff00a22f530 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_7(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_7 t24=0xfffffff00a233044 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_8(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_8 t24=0xfffffff00a2330c8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_9(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_9 t24=0xfffffff00a233148 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_10(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_10 t24=0xfffffff00a233150 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_11(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_11 t24=0xfffffff00a233154 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_12(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_12 t24=0xfffffff00a241dec LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_13(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_13 t24=0xfffffff00a242930 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_14(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_14 t24=0xfffffff00a243594 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_15(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_15 t24=0xfffffff00a243d34 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_16(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_16 t24=0xfffffff00a244900 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_17(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_17 t24=0xfffffff00a28c9b0 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_18(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_18 t24=0xfffffff00a28e9ac LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_19(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_19 t24=0xfffffff00a2961b4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_20(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_20 t24=0xfffffff00a296234 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_21(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_21 t24=0xfffffff00a29683c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_22(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_22 t24=0xfffffff00a296cc0 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_23(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_23 t24=0xfffffff00a2fa81c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_24(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_24 t24=0xfffffff00a2fbc50 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_25(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_25 t24=0xfffffff00a2ff088 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_26(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_26 t24=0xfffffff00a308bac LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_27(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_27 t24=0xfffffff00a308bb8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_28(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_28 t24=0xfffffff00a30a24c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_29(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_29 t24=0xfffffff00a30a268 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_30(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_30 t24=0xfffffff00a362d20 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_31(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_31 t24=0xfffffff00a3739e8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_32(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_32 t24=0xfffffff00a38c29c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_33(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_33 t24=0xfffffff00a3ce9d4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_34(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_34 t24=0xfffffff00a3fbdc8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_35(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_35 t24=0xfffffff00a3ff960 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_36(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_36 t24=0xfffffff00a404c10 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_37(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_37 t24=0xfffffff00a404d4c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_38(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_38 t24=0xfffffff00a42bb10 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_39(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_39 t24=0xfffffff00a430e14 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_40(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_40 t24=0xfffffff00a432848 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_41(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_41 t24=0xfffffff00a432cd8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_42(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_42 t24=0xfffffff00a432e98 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_43(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_43 t24=0xfffffff00a432f48 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_44(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_44 t24=0xfffffff00a434358 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_45(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_45 t24=0xfffffff00a764d6c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_46(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_46 t24=0xfffffff00a77fb74 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_47(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_47 t24=0xfffffff00a78bc64 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_48(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_48 t24=0xfffffff00a8b617c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_49(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_49 t24=0xfffffff00a8b6334 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_50(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_50 t24=0xfffffff00a8b6d00 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_51(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_51 t24=0xfffffff00a8b769c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_52(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_52 t24=0xfffffff00a8b972c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_53(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_53 t24=0xfffffff00a8b9810 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_54(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_54 t24=0xfffffff00a8b9874 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_55(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_55 t24=0xfffffff00a8b9924 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_56(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_56 t24=0xfffffff00a8bf8fc LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_57(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_57 t24=0xfffffff00a923b1c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_58(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_58 t24=0xfffffff00a923ff4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_59(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_59 t24=0xfffffff00a92400c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_60(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_60 t24=0xfffffff00a9246e4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_61(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_61 t24=0xfffffff00a9248f4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_62(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_62 t24=0xfffffff00a924c20 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_63(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_63 t24=0xfffffff00a924d50 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_64(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_64 t24=0xfffffff00a924de8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_65(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_65 t24=0xfffffff00a924dfc LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_66(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_66 t24=0xfffffff00a925040 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_67(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_67 t24=0xfffffff00a925158 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_68(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_68 t24=0xfffffff00a9256a4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_69(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_69 t24=0xfffffff00a9256b0 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_70(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_70 t24=0xfffffff00a9256fc LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_71(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_71 t24=0xfffffff00a92571c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_72(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_72 t24=0xfffffff00a925a5c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_73(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_73 t24=0xfffffff00a925af0 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_74(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_74 t24=0xfffffff00a92c890 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_75(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_75 t24=0xfffffff00a94f4fc LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_76(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_76 t24=0xfffffff00a94f54c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_77(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_77 t24=0xfffffff00a954324 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_78(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_78 t24=0xfffffff00a955b48 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_79(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_79 t24=0xfffffff00a989da0 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_80(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_80 t24=0xfffffff00a99e13c LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_81(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_81 t24=0xfffffff00a9caca4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_82(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_82 t24=0xfffffff00a9cacf4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_83(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_83 t24=0xfffffff00a9cb6c0 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_84(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_84 t24=0xfffffff00aa54d84 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_85(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_85 t24=0xfffffff00aa70ee4 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_86(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_86 t24=0xfffffff00aa89a30 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_87(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_87 t24=0xfffffff00aa89c90 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}
extern "C" uint64_t fp_unimp_88(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
	IOLog("[FP-UNIMP] fp_unimp_88 t24=0xfffffff00ad1e7b8 LR=%p x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n",
	    __builtin_return_address(0), (unsigned long long)x0, (unsigned long long)x1,
	    (unsigned long long)x2, (unsigned long long)x3);
	return 0;
}

/* 24C69 0xfffffff007bef290 is an unnamed 64-byte zero-filled __DATA_CONST global
 * (immediately before _clock_subsystem); provide 64 zeros instead of fp_unimp_0 code bytes. */
static const uint8_t fp_sym_zero64[64] = { 0 };

static const struct fp_imp fp_imports[] = {
	{ 0xfffffff007bef290ULL, FP_G, 0, 0, (const void *)fp_sym_zero64 },
	{ 0xfffffff007bf57c8ULL, FP_G, 0, 0, (const void *)fp_sym_page_shift },
	{ 0xfffffff007c627a0ULL, FP_H, 4, 0, nullptr },
	{ 0xfffffff007c8fb70ULL, FP_G, 0, 0, (const void *)fp_sym_gIOServicePlane },
	{ 0xfffffff007c902f0ULL, FP_G, 0, 0, (const void *)fp_sym_kernel_task },
	{ 0xfffffff007c91398ULL, FP_H, 3, 0, nullptr },
	{ 0xfffffff007c918f0ULL, FP_G, 0, 0, (const void *)fp_sym_kOSBooleanTrue },
	{ 0xfffffff007c91920ULL, FP_G, 0, 0, (const void *)fp_sym_OSString_metaClass },
	{ 0xfffffff007c91930ULL, FP_G, 0, 0, (const void *)fp_sym_OSData_metaClass },
	{ 0xfffffff007c91c78ULL, FP_H, 0, 0, nullptr },
	{ 0xfffffff00a1e9540ULL, FP_G, 0, 0, (const void *)fp_sym_strlen },
	{ 0xfffffff00a20d510ULL, FP_S, 0, 0, (const void *)fp_unimp_2 },
	{ 0xfffffff00a220cb4ULL, FP_G, 0, 0, (const void *)fp_sym_ml_set_interrupts_enabled },
	{ 0xfffffff00a222928ULL, FP_S, 0, 0, (const void *)fp_unimp_4 },
	{ 0xfffffff00a22f330ULL, FP_S, 0, 0, (const void *)fp_unimp_5 },
	{ 0xfffffff00a22f530ULL, FP_S, 0, 0, (const void *)fp_unimp_6 },
	{ 0xfffffff00a233044ULL, FP_S, 0, 0, (const void *)fp_unimp_7 },
	{ 0xfffffff00a2330c8ULL, FP_S, 0, 0, (const void *)fp_unimp_8 },
	{ 0xfffffff00a233148ULL, FP_S, 0, 0, (const void *)fp_unimp_9 },
	{ 0xfffffff00a233150ULL, FP_S, 0, 0, (const void *)fp_unimp_10 },
	{ 0xfffffff00a233154ULL, FP_S, 0, 0, (const void *)fp_unimp_11 },
	{ 0xfffffff00a241decULL, FP_G, 0, 0, (const void *)fp_sym_lck_mtx_lock },
	{ 0xfffffff00a242930ULL, FP_G, 0, 0, (const void *)fp_sym_lck_mtx_unlock },
	{ 0xfffffff00a243594ULL, FP_G, 0, 0, (const void *)fp_sym_lck_rw_lock_exclusive },
	{ 0xfffffff00a243d34ULL, FP_G, 0, 0, (const void *)fp_sym_lck_rw_lock_shared },
	{ 0xfffffff00a244900ULL, FP_G, 0, 0, (const void *)fp_sym_lck_rw_done },
	{ 0xfffffff00a28c9b0ULL, FP_S, 0, 0, (const void *)fp_unimp_17 },
	{ 0xfffffff00a28e9acULL, FP_S, 0, 0, (const void *)fp_unimp_18 },
	{ 0xfffffff00a2961b4ULL, FP_S, 0, 0, (const void *)fp_unimp_19 },
	{ 0xfffffff00a296234ULL, FP_S, 0, 0, (const void *)fp_unimp_20 },
	{ 0xfffffff00a29683cULL, FP_S, 0, 0, (const void *)fp_unimp_21 },
	{ 0xfffffff00a296cc0ULL, FP_S, 0, 0, (const void *)fp_unimp_22 },
	{ 0xfffffff00a2fa81cULL, FP_S, 0, 0, (const void *)fp_unimp_23 },
	{ 0xfffffff00a2fbc50ULL, FP_S, 0, 0, (const void *)fp_unimp_24 },
	{ 0xfffffff00a2ff088ULL, FP_S, 0, 0, (const void *)fp_unimp_25 },
	{ 0xfffffff00a308bacULL, FP_S, 0, 0, (const void *)fp_unimp_26 },
	{ 0xfffffff00a308bb8ULL, FP_S, 0, 0, (const void *)fp_unimp_27 },
	{ 0xfffffff00a30a24cULL, FP_S, 0, 0, (const void *)fp_unimp_28 },
	{ 0xfffffff00a30a268ULL, FP_S, 0, 0, (const void *)fp_unimp_29 },
	{ 0xfffffff00a362d20ULL, FP_S, 0, 0, (const void *)fp_unimp_30 },
	{ 0xfffffff00a3739e8ULL, FP_S, 0, 0, (const void *)fp_unimp_31 },
	{ 0xfffffff00a38c29cULL, FP_G, 0, 0, (const void *)fp_sym_read_random },
	{ 0xfffffff00a3ce9d4ULL, FP_G, 0, 0, (const void *)fp_sym_random },
	{ 0xfffffff00a3fbdc8ULL, FP_S, 0, 0, (const void *)fp_unimp_34 },
	{ 0xfffffff00a3ff960ULL, FP_S, 0, 0, (const void *)fp_unimp_35 },
	{ 0xfffffff00a404c10ULL, FP_S, 0, 0, (const void *)fp_unimp_36 },
	{ 0xfffffff00a404d4cULL, FP_S, 0, 0, (const void *)fp_unimp_37 },
	{ 0xfffffff00a42bb10ULL, FP_S, 0, 0, (const void *)fp_unimp_38 },
	{ 0xfffffff00a430e14ULL, FP_S, 0, 0, (const void *)fp_unimp_39 },
	{ 0xfffffff00a432848ULL, FP_S, 0, 0, (const void *)fp_unimp_40 },
	{ 0xfffffff00a432cd8ULL, FP_S, 0, 0, (const void *)fp_unimp_41 },
	{ 0xfffffff00a432e98ULL, FP_S, 0, 0, (const void *)fp_unimp_42 },
	{ 0xfffffff00a432f48ULL, FP_S, 0, 0, (const void *)fp_unimp_43 },
	{ 0xfffffff00a434358ULL, FP_S, 0, 0, (const void *)fp_unimp_44 },
	{ 0xfffffff00a764d6cULL, FP_G, 0, 0, (const void *)fp_sym_sysctlbyname },
	{ 0xfffffff00a77fb74ULL, FP_S, 0, 0, (const void *)fp_unimp_46 },
	{ 0xfffffff00a78bc64ULL, FP_S, 0, 0, (const void *)fp_unimp_47 },
	{ 0xfffffff00a8b5ec0ULL, FP_M, 5, 8, nullptr },
	{ 0xfffffff00a8b5ed4ULL, FP_M, 1, 11, nullptr },
	{ 0xfffffff00a8b5ed8ULL, FP_M, 1, 10, nullptr },
	{ 0xfffffff00a8b5edcULL, FP_M, 1, 9, nullptr },
	{ 0xfffffff00a8b5ee0ULL, FP_M, 1, 7, nullptr },
	{ 0xfffffff00a8b5eecULL, FP_M, 1, 5, nullptr },
	{ 0xfffffff00a8b5ef0ULL, FP_M, 1, 4, nullptr },
	{ 0xfffffff00a8b5ef4ULL, FP_M, 1, 3, nullptr },
	{ 0xfffffff00a8b5efcULL, FP_M, 1, 2, nullptr },
	{ 0xfffffff00a8b617cULL, FP_G, 0, 0, (const void *)fp_sym_osmetaclass_ctor },
	{ 0xfffffff00a8b6334ULL, FP_G, 0, 0, (const void *)fp_sym_safeMetaCast },
	{ 0xfffffff00a8b6d00ULL, FP_G, 0, 0, (const void *)fp_sym_osmetaclass_dtor },
	{ 0xfffffff00a8b769cULL, FP_G, 0, 0, (const void *)fp_sym_instance_constructed },
	{ 0xfffffff00a8b8dccULL, FP_M, 5, 13, nullptr },
	{ 0xfffffff00a8b8dd4ULL, FP_M, 5, 11, nullptr },
	{ 0xfffffff00a8b8f2cULL, FP_M, 5, 10, nullptr },
	{ 0xfffffff00a8b8f4cULL, FP_M, 5, 9, nullptr },
	{ 0xfffffff00a8b8fd8ULL, FP_M, 5, 6, nullptr },
	{ 0xfffffff00a8b9188ULL, FP_M, 5, 5, nullptr },
	{ 0xfffffff00a8b91a8ULL, FP_M, 5, 4, nullptr },
	{ 0xfffffff00a8b91c8ULL, FP_M, 5, 3, nullptr },
	{ 0xfffffff00a8b91d0ULL, FP_M, 5, 2, nullptr },
	{ 0xfffffff00a8b972cULL, FP_G, 0, 0, (const void *)fp_sym_osobject_dtor },
	{ 0xfffffff00a8b9810ULL, FP_G, 0, 0, (const void *)fp_osobject_typed_new },
	{ 0xfffffff00a8b9874ULL, FP_G, 0, 0, (const void *)fp_osobject_typed_delete },
	{ 0xfffffff00a8b9924ULL, FP_G, 0, 0, (const void *)fp_sym_osobject_ctor },
	{ 0xfffffff00a8bf8fcULL, FP_S, 0, 0, (const void *)fp_unimp_56 },
	{ 0xfffffff00a90ef2cULL, FP_G, 0, 0, (const void *)fp_sym_aes_encrypt_key },
	{ 0xfffffff00a90efc8ULL, FP_G, 0, 0, (const void *)fp_sym_aes_encrypt_cbc },
	{ 0xfffffff00a90f0ccULL, FP_G, 0, 0, (const void *)fp_sym_aes_decrypt_key },
	{ 0xfffffff00a90f168ULL, FP_G, 0, 0, (const void *)fp_sym_aes_decrypt_cbc },
	{ 0xfffffff00a910410ULL, FP_M, 2, 12, nullptr },
	{ 0xfffffff00a91166cULL, FP_M, 3, 12, nullptr },
	{ 0xfffffff00a9185c8ULL, FP_M, 4, 12, nullptr },
	{ 0xfffffff00a923b1cULL, FP_G, 0, 0, (const void *)fp_sym_IOMalloc_external },
	{ 0xfffffff00a923ff4ULL, FP_G, 0, 0, (const void *)fp_sym_IOMallocAligned_external },
	{ 0xfffffff00a92400cULL, FP_G, 0, 0, (const void *)fp_sym_IOFreeAligned },
	{ 0xfffffff00a9246e4ULL, FP_G, 0, 0, (const void *)fp_iomalloc_type },
	{ 0xfffffff00a9248f4ULL, FP_G, 0, 0, (const void *)fp_iofree_type },
	{ 0xfffffff00a924c20ULL, FP_G, 0, 0, (const void *)fp_sym_IOMallocData_external },
	{ 0xfffffff00a924d50ULL, FP_G, 0, 0, (const void *)fp_sym_IOFreeData },
	{ 0xfffffff00a924de8ULL, FP_G, 0, 0, (const void *)fp_iomalloc_type_var },
	{ 0xfffffff00a924dfcULL, FP_G, 0, 0, (const void *)fp_iofree_type_var },
	{ 0xfffffff00a925040ULL, FP_G, 0, 0, (const void *)fp_sym_IOLog },
	{ 0xfffffff00a925158ULL, FP_G, 0, 0, (const void *)fp_sym_IOLogv },
	{ 0xfffffff00a9256a4ULL, FP_G, 0, 0, (const void *)fp_sym_IOLockAlloc },
	{ 0xfffffff00a9256b0ULL, FP_G, 0, 0, (const void *)fp_sym_IOLockFree },
	{ 0xfffffff00a9256fcULL, FP_G, 0, 0, (const void *)fp_sym_IOLockSleep },
	{ 0xfffffff00a92571cULL, FP_G, 0, 0, (const void *)fp_sym_IOLockWakeup },
	{ 0xfffffff00a925a5cULL, FP_G, 0, 0, (const void *)fp_sym_IORWLockAlloc },
	{ 0xfffffff00a925af0ULL, FP_G, 0, 0, (const void *)fp_sym_IORWLockFree },
	{ 0xfffffff00a92c874ULL, FP_M, 4, 73, nullptr },
	{ 0xfffffff00a92c890ULL, FP_S, 0, 0, (const void *)fp_unimp_74 },
	{ 0xfffffff00a92d040ULL, FP_M, 4, 72, nullptr },
	{ 0xfffffff00a92d194ULL, FP_M, 4, 71, nullptr },
	{ 0xfffffff00a92daccULL, FP_M, 4, 70, nullptr },
	{ 0xfffffff00a92db74ULL, FP_M, 4, 69, nullptr },
	{ 0xfffffff00a92dc1cULL, FP_M, 4, 68, nullptr },
	{ 0xfffffff00a92dcf0ULL, FP_M, 4, 67, nullptr },
	{ 0xfffffff00a92dd7cULL, FP_M, 4, 66, nullptr },
	{ 0xfffffff00a92de24ULL, FP_M, 4, 65, nullptr },
	{ 0xfffffff00a92df28ULL, FP_M, 4, 64, nullptr },
	{ 0xfffffff00a92e008ULL, FP_M, 4, 63, nullptr },
	{ 0xfffffff00a92e204ULL, FP_M, 4, 62, nullptr },
	{ 0xfffffff00a92e324ULL, FP_M, 4, 61, nullptr },
	{ 0xfffffff00a92e448ULL, FP_M, 4, 60, nullptr },
	{ 0xfffffff00a92efa0ULL, FP_M, 4, 59, nullptr },
	{ 0xfffffff00a92f0acULL, FP_M, 4, 58, nullptr },
	{ 0xfffffff00a92f27cULL, FP_M, 4, 57, nullptr },
	{ 0xfffffff00a92f428ULL, FP_M, 4, 56, nullptr },
	{ 0xfffffff00a92f5f8ULL, FP_M, 4, 55, nullptr },
	{ 0xfffffff00a92fa4cULL, FP_M, 4, 54, nullptr },
	{ 0xfffffff00a92fc30ULL, FP_M, 4, 53, nullptr },
	{ 0xfffffff00a92fe3cULL, FP_M, 4, 52, nullptr },
	{ 0xfffffff00a930014ULL, FP_M, 4, 51, nullptr },
	{ 0xfffffff00a9301ecULL, FP_M, 4, 50, nullptr },
	{ 0xfffffff00a93024cULL, FP_M, 4, 49, nullptr },
	{ 0xfffffff00a930410ULL, FP_M, 4, 48, nullptr },
	{ 0xfffffff00a930628ULL, FP_M, 4, 47, nullptr },
	{ 0xfffffff00a930688ULL, FP_M, 4, 46, nullptr },
	{ 0xfffffff00a93084cULL, FP_M, 4, 45, nullptr },
	{ 0xfffffff00a930a64ULL, FP_M, 4, 44, nullptr },
	{ 0xfffffff00a930bbcULL, FP_M, 4, 42, nullptr },
	{ 0xfffffff00a930d3cULL, FP_M, 4, 41, nullptr },
	{ 0xfffffff00a930e64ULL, FP_M, 4, 40, nullptr },
	{ 0xfffffff00a930f8cULL, FP_M, 4, 39, nullptr },
	{ 0xfffffff00a9310b4ULL, FP_M, 4, 38, nullptr },
	{ 0xfffffff00a931294ULL, FP_M, 4, 37, nullptr },
	{ 0xfffffff00a931474ULL, FP_M, 4, 36, nullptr },
	{ 0xfffffff00a931654ULL, FP_M, 4, 35, nullptr },
	{ 0xfffffff00a9316d4ULL, FP_M, 4, 34, nullptr },
	{ 0xfffffff00a931754ULL, FP_M, 4, 33, nullptr },
	{ 0xfffffff00a931854ULL, FP_M, 4, 32, nullptr },
	{ 0xfffffff00a9318d0ULL, FP_M, 4, 31, nullptr },
	{ 0xfffffff00a93194cULL, FP_M, 4, 30, nullptr },
	{ 0xfffffff00a931a58ULL, FP_M, 4, 29, nullptr },
	{ 0xfffffff00a931b74ULL, FP_M, 4, 28, nullptr },
	{ 0xfffffff00a931c90ULL, FP_M, 4, 27, nullptr },
	{ 0xfffffff00a931d50ULL, FP_M, 4, 26, nullptr },
	{ 0xfffffff00a931e08ULL, FP_M, 4, 25, nullptr },
	{ 0xfffffff00a931e90ULL, FP_M, 4, 24, nullptr },
	{ 0xfffffff00a931f18ULL, FP_M, 4, 23, nullptr },
	{ 0xfffffff00a932144ULL, FP_M, 4, 22, nullptr },
	{ 0xfffffff00a9325c4ULL, FP_M, 4, 20, nullptr },
	{ 0xfffffff00a9326e0ULL, FP_M, 4, 19, nullptr },
	{ 0xfffffff00a9327a4ULL, FP_M, 4, 18, nullptr },
	{ 0xfffffff00a932868ULL, FP_M, 4, 17, nullptr },
	{ 0xfffffff00a932a48ULL, FP_M, 4, 16, nullptr },
	{ 0xfffffff00a932c28ULL, FP_M, 4, 15, nullptr },
	{ 0xfffffff00a935a74ULL, FP_M, 4, 143, nullptr },
	{ 0xfffffff00a935c1cULL, FP_M, 4, 142, nullptr },
	{ 0xfffffff00a935c98ULL, FP_M, 4, 141, nullptr },
	{ 0xfffffff00a935ca4ULL, FP_M, 4, 140, nullptr },
	{ 0xfffffff00a93605cULL, FP_M, 4, 139, nullptr },
	{ 0xfffffff00a936068ULL, FP_M, 4, 138, nullptr },
	{ 0xfffffff00a936464ULL, FP_M, 4, 137, nullptr },
	{ 0xfffffff00a936490ULL, FP_M, 4, 136, nullptr },
	{ 0xfffffff00a9364bcULL, FP_M, 4, 135, nullptr },
	{ 0xfffffff00a936eecULL, FP_M, 4, 134, nullptr },
	{ 0xfffffff00a936fc8ULL, FP_M, 4, 133, nullptr },
	{ 0xfffffff00a9373f0ULL, FP_M, 4, 132, nullptr },
	{ 0xfffffff00a9373fcULL, FP_M, 4, 131, nullptr },
	{ 0xfffffff00a937408ULL, FP_M, 4, 130, nullptr },
	{ 0xfffffff00a9377d0ULL, FP_M, 4, 129, nullptr },
	{ 0xfffffff00a93787cULL, FP_M, 4, 128, nullptr },
	{ 0xfffffff00a937928ULL, FP_M, 4, 127, nullptr },
	{ 0xfffffff00a937a08ULL, FP_M, 4, 126, nullptr },
	{ 0xfffffff00a937ac8ULL, FP_M, 4, 125, nullptr },
	{ 0xfffffff00a937bc4ULL, FP_M, 4, 124, nullptr },
	{ 0xfffffff00a937becULL, FP_M, 4, 123, nullptr },
	{ 0xfffffff00a937c78ULL, FP_M, 4, 122, nullptr },
	{ 0xfffffff00a937cf8ULL, FP_M, 4, 121, nullptr },
	{ 0xfffffff00a937dd4ULL, FP_M, 4, 120, nullptr },
	{ 0xfffffff00a937e94ULL, FP_M, 4, 119, nullptr },
	{ 0xfffffff00a937e9cULL, FP_M, 4, 118, nullptr },
	{ 0xfffffff00a937f6cULL, FP_M, 4, 117, nullptr },
	{ 0xfffffff00a9383d4ULL, FP_M, 4, 116, nullptr },
	{ 0xfffffff00a938838ULL, FP_M, 4, 115, nullptr },
	{ 0xfffffff00a938864ULL, FP_M, 4, 114, nullptr },
	{ 0xfffffff00a938890ULL, FP_M, 4, 113, nullptr },
	{ 0xfffffff00a9389e8ULL, FP_M, 4, 112, nullptr },
	{ 0xfffffff00a938a14ULL, FP_M, 4, 111, nullptr },
	{ 0xfffffff00a938a88ULL, FP_M, 4, 110, nullptr },
	{ 0xfffffff00a938b0cULL, FP_M, 4, 109, nullptr },
	{ 0xfffffff00a93e2c0ULL, FP_M, 4, 108, nullptr },
	{ 0xfffffff00a93e778ULL, FP_M, 4, 107, nullptr },
	{ 0xfffffff00a93e8f8ULL, FP_M, 4, 106, nullptr },
	{ 0xfffffff00a93e9e4ULL, FP_M, 4, 105, nullptr },
	{ 0xfffffff00a93ead0ULL, FP_M, 4, 104, nullptr },
	{ 0xfffffff00a93ed50ULL, FP_M, 4, 103, nullptr },
	{ 0xfffffff00a93edd8ULL, FP_M, 4, 102, nullptr },
	{ 0xfffffff00a93ede0ULL, FP_M, 4, 101, nullptr },
	{ 0xfffffff00a93ee04ULL, FP_M, 4, 100, nullptr },
	{ 0xfffffff00a93eea8ULL, FP_M, 4, 99, nullptr },
	{ 0xfffffff00a93eeb4ULL, FP_M, 4, 98, nullptr },
	{ 0xfffffff00a93ef5cULL, FP_M, 4, 97, nullptr },
	{ 0xfffffff00a93f198ULL, FP_M, 4, 96, nullptr },
	{ 0xfffffff00a93f67cULL, FP_M, 4, 95, nullptr },
	{ 0xfffffff00a93fbf8ULL, FP_M, 4, 94, nullptr },
	{ 0xfffffff00a940c84ULL, FP_M, 4, 93, nullptr },
	{ 0xfffffff00a940ca4ULL, FP_M, 4, 92, nullptr },
	{ 0xfffffff00a940cbcULL, FP_M, 4, 91, nullptr },
	{ 0xfffffff00a940d48ULL, FP_M, 4, 90, nullptr },
	{ 0xfffffff00a940e04ULL, FP_M, 4, 89, nullptr },
	{ 0xfffffff00a94104cULL, FP_M, 4, 88, nullptr },
	{ 0xfffffff00a9412f4ULL, FP_M, 4, 85, nullptr },
	{ 0xfffffff00a9412f8ULL, FP_M, 4, 84, nullptr },
	{ 0xfffffff00a9482ccULL, FP_M, 4, 83, nullptr },
	{ 0xfffffff00a9482d4ULL, FP_M, 4, 82, nullptr },
	{ 0xfffffff00a9485a4ULL, FP_M, 4, 81, nullptr },
	{ 0xfffffff00a948870ULL, FP_M, 4, 80, nullptr },
	{ 0xfffffff00a9489f8ULL, FP_M, 4, 77, nullptr },
	{ 0xfffffff00a948b68ULL, FP_M, 4, 76, nullptr },
	{ 0xfffffff00a948bf8ULL, FP_M, 4, 75, nullptr },
	{ 0xfffffff00a948c9cULL, FP_M, 4, 74, nullptr },
	{ 0xfffffff00a948d4cULL, FP_M, 4, 43, nullptr },
	{ 0xfffffff00a94f4fcULL, FP_G, 0, 0, (const void *)fp_sym_ioservice_ctor },
	{ 0xfffffff00a94f54cULL, FP_G, 0, 0, (const void *)fp_sym_ioservice_dtor },
	{ 0xfffffff00a954324ULL, FP_G, 0, 0, (const void *)fp_sym_waitForService },
	{ 0xfffffff00a955b48ULL, FP_G, 0, 0, (const void *)fp_sym_serviceMatching },
	{ 0xfffffff00a95aea8ULL, FP_M, 4, 144, nullptr },
	{ 0xfffffff00a96de5cULL, FP_M, 4, 146, nullptr },
	{ 0xfffffff00a96de90ULL, FP_M, 4, 145, nullptr },
	{ 0xfffffff00a96e238ULL, FP_M, 4, 152, nullptr },
	{ 0xfffffff00a96edc4ULL, FP_M, 4, 153, nullptr },
	{ 0xfffffff00a96f004ULL, FP_M, 4, 147, nullptr },
	{ 0xfffffff00a96fc84ULL, FP_M, 4, 148, nullptr },
	{ 0xfffffff00a970b5cULL, FP_M, 4, 149, nullptr },
	{ 0xfffffff00a970bd4ULL, FP_M, 4, 154, nullptr },
	{ 0xfffffff00a970da4ULL, FP_M, 4, 78, nullptr },
	{ 0xfffffff00a970e04ULL, FP_M, 4, 150, nullptr },
	{ 0xfffffff00a970e0cULL, FP_M, 4, 151, nullptr },
	{ 0xfffffff00a970e80ULL, FP_M, 4, 161, nullptr },
	{ 0xfffffff00a970e8cULL, FP_M, 4, 162, nullptr },
	{ 0xfffffff00a970e98ULL, FP_M, 4, 163, nullptr },
	{ 0xfffffff00a9715d4ULL, FP_M, 4, 164, nullptr },
	{ 0xfffffff00a9715e0ULL, FP_M, 4, 165, nullptr },
	{ 0xfffffff00a971670ULL, FP_M, 4, 166, nullptr },
	{ 0xfffffff00a9722a8ULL, FP_M, 4, 155, nullptr },
	{ 0xfffffff00a9722b0ULL, FP_M, 4, 156, nullptr },
	{ 0xfffffff00a972320ULL, FP_M, 4, 157, nullptr },
	{ 0xfffffff00a97239cULL, FP_M, 4, 158, nullptr },
	{ 0xfffffff00a97240cULL, FP_M, 4, 159, nullptr },
	{ 0xfffffff00a972414ULL, FP_M, 4, 160, nullptr },
	{ 0xfffffff00a97241cULL, FP_M, 4, 167, nullptr },
	{ 0xfffffff00a972420ULL, FP_M, 4, 79, nullptr },
	{ 0xfffffff00a9898a0ULL, FP_G, 0, 0, (const void *)fp_sym_IBMD_inTaskWithOptions },
	{ 0xfffffff00a989da0ULL, FP_S, 0, 0, (const void *)fp_unimp_79 },
	{ 0xfffffff00a99e13cULL, FP_G, 0, 0, (const void *)fp_sym_withAddressRange },
	{ 0xfffffff00a9c5cc4ULL, FP_M, 4, 185, nullptr },
	{ 0xfffffff00a9c5d18ULL, FP_M, 4, 184, nullptr },
	{ 0xfffffff00a9c5d20ULL, FP_M, 4, 183, nullptr },
	{ 0xfffffff00a9c5dc8ULL, FP_M, 4, 181, nullptr },
	{ 0xfffffff00a9c5dd0ULL, FP_M, 4, 180, nullptr },
	{ 0xfffffff00a9c5dd8ULL, FP_M, 4, 179, nullptr },
	{ 0xfffffff00a9c5e3cULL, FP_M, 4, 178, nullptr },
	{ 0xfffffff00a9c5e48ULL, FP_M, 4, 177, nullptr },
	{ 0xfffffff00a9c5e54ULL, FP_M, 4, 176, nullptr },
	{ 0xfffffff00a9c5e60ULL, FP_M, 4, 175, nullptr },
	{ 0xfffffff00a9c5e6cULL, FP_M, 4, 174, nullptr },
	{ 0xfffffff00a9c5ff8ULL, FP_M, 4, 170, nullptr },
	{ 0xfffffff00a9c6078ULL, FP_M, 4, 169, nullptr },
	{ 0xfffffff00a9c609cULL, FP_M, 4, 168, nullptr },
	{ 0xfffffff00a9c8828ULL, FP_M, 4, 21, nullptr },
	{ 0xfffffff00a9c8954ULL, FP_M, 4, 14, nullptr },
	{ 0xfffffff00a9c8a44ULL, FP_M, 4, 13, nullptr },
	{ 0xfffffff00a9caca4ULL, FP_G, 0, 0, (const void *)fp_sym_iouserclient_ctor },
	{ 0xfffffff00a9cacf4ULL, FP_G, 0, 0, (const void *)fp_sym_iouserclient_dtor },
	{ 0xfffffff00a9cb6c0ULL, FP_G, 0, 0, (const void *)fp_sym_copyClientEntitlement },
	{ 0xfffffff00a9e42b0ULL, FP_M, 1, 12, nullptr },
	{ 0xfffffff00aa54d84ULL, FP_S, 0, 0, (const void *)fp_unimp_84 },
	{ 0xfffffff00aa70ee4ULL, FP_G, 0, 0, (const void *)fp_sym_stack_chk_fail },
	{ 0xfffffff00aa8590cULL, FP_M, 1, 6, nullptr },
	{ 0xfffffff00aa89a30ULL, FP_G, 0, 0, (const void *)fp_sym_memmove },
	{ 0xfffffff00aa89c90ULL, FP_G, 0, 0, (const void *)fp_sym_memset },
	{ 0xfffffff00ad1e7b8ULL, FP_G, 0, 0, (const void *)fp_sym_NDR_record },
	{ 0xfffffff00ad40000ULL, FP_G, 0, 0, (const void *)fp_sym_stack_chk_guard },
	{ 0xfffffff00ada81a8ULL, FP_G, 0, 0, (const void *)fp_sym_IOUserClient_gMetaClass },
	{ 0xfffffff00ada8708ULL, FP_G, 0, 0, (const void *)fp_sym_OSObject_gMetaClass },
	{ 0xfffffff00ada87a8ULL, FP_G, 0, 0, (const void *)fp_sym_IOService_gMetaClass },
};
#define FP_NIMPORTS ((sizeof(fp_imports)) / (sizeof(fp_imports[0])))

#endif /* SWEET_FP_IMPORTS_H */
