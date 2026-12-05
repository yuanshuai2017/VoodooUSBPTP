#include <Headers/kern_api.hpp>
#include <Headers/kern_patcher.hpp>
#include <Headers/plugin_start.hpp>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>

static const char *kIOHIDFamilyPath[] = {
    "/System/Library/Extensions/IOHIDFamily.kext/Contents/MacOS/IOHIDFamily"
};

static KernelPatcher::KextInfo kIOHIDFamilyInfo {
    "com.apple.iokit.IOHIDFamily",
    kIOHIDFamilyPath,
    arrsize(kIOHIDFamilyPath),
    {true}, // Loaded = true (prelinked in BootKernelExtensions.kc)
    {},
    KernelPatcher::KextInfo::Unloaded
};

// Verified via disassembly of macOS 26.7.3 (25G342) IOHIDFamily:
//   IOHIDDevice::willTerminate (+0x12/+0x19) and IOHIDDevice::didTerminate (+0x17/+0x1e)
//   load rax = *(void **)(this + 0xc8)  (_reserved)
//   load rdi = *(void **)(rax  + 0x48)  (_reserved->deviceLock) -> NULL+0x48 page fault.
static constexpr uintptr_t kIOHIDDeviceReservedOffset = 0xc8;
static constexpr uintptr_t kIOHIDDeviceLockOffset = 0x48;
static constexpr uintptr_t kMinKernelAddr = 0xffffff8000000000ULL;

static mach_vm_address_t origWillTerminate {0};
static mach_vm_address_t origDidTerminate {0};

static int gRouted = 0;      // 0 = pending, 1 = both routed, -1 = failed, 2 = disabled via -hidfixoff
static int gLastErr = 0;     // KernelPatcher::Error on failure
static int gBlockedWill = 0; // prevented crashes in willTerminate
static int gBlockedDid = 0;  // prevented crashes in didTerminate

SYSCTL_NODE(_debug, OID_AUTO, vusbptp, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "VoodooUSBPTP IOHIDTerminateFix diagnostics");
SYSCTL_INT(_debug_vusbptp, OID_AUTO, routed, CTLFLAG_RD | CTLFLAG_LOCKED, &gRouted, 0, "1 if hooks are active");
SYSCTL_INT(_debug_vusbptp, OID_AUTO, err, CTLFLAG_RD | CTLFLAG_LOCKED, &gLastErr, 0, "Last KernelPatcher error");
SYSCTL_INT(_debug_vusbptp, OID_AUTO, blocked_will, CTLFLAG_RD | CTLFLAG_LOCKED, &gBlockedWill, 0, "Prevented panics in willTerminate");
SYSCTL_INT(_debug_vusbptp, OID_AUTO, blocked_did, CTLFLAG_RD | CTLFLAG_LOCKED, &gBlockedDid, 0, "Prevented panics in didTerminate");

static inline bool hasValidReservedLock(IOService *self) {
    if (reinterpret_cast<uintptr_t>(self) < kMinKernelAddr)
        return false;
    void *reserved = *reinterpret_cast<void *const *>(
        reinterpret_cast<uintptr_t>(self) + kIOHIDDeviceReservedOffset);
    if (reinterpret_cast<uintptr_t>(reserved) < kMinKernelAddr)
        return false;
    void *lock = *reinterpret_cast<void *const *>(
        reinterpret_cast<uintptr_t>(reserved) + kIOHIDDeviceLockOffset);
    return reinterpret_cast<uintptr_t>(lock) >= kMinKernelAddr;
}

static bool hookedWillTerminate(IOService *self, IOService *provider, IOOptionBits options) {
    if (!hasValidReservedLock(self)) {
        __atomic_fetch_add(&gBlockedWill, 1, __ATOMIC_RELAXED);
        IOLog("VoodooUSBPTP: prevented NULL _reserved panic in IOHIDDevice::willTerminate (%s)\n",
              self ? self->getName() : "null");
        return self ? self->IOService::willTerminate(provider, options) : true;
    }
    return FunctionCast(hookedWillTerminate, origWillTerminate)(self, provider, options);
}

static bool hookedDidTerminate(IOService *self, IOService *provider, IOOptionBits options, bool *defer) {
    if (!hasValidReservedLock(self)) {
        __atomic_fetch_add(&gBlockedDid, 1, __ATOMIC_RELAXED);
        IOLog("VoodooUSBPTP: prevented NULL _reserved panic in IOHIDDevice::didTerminate (%s)\n",
              self ? self->getName() : "null");
        return self ? self->IOService::didTerminate(provider, options, defer) : true;
    }
    return FunctionCast(hookedDidTerminate, origDidTerminate)(self, provider, options, defer);
}

static void onIOHIDFamilyLoad(void *user, KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
    if (index != kIOHIDFamilyInfo.loadIndex)
        return;

    KernelPatcher::RouteRequest requests[] = {
        {"__ZN11IOHIDDevice13willTerminateEP9IOServicej", hookedWillTerminate, origWillTerminate},
        {"__ZN11IOHIDDevice12didTerminateEP9IOServicejPb", hookedDidTerminate, origDidTerminate},
    };

    if (patcher.routeMultiple(index, requests, arrsize(requests), address, size)) {
        gRouted = 1;
        gLastErr = 0;
        IOLog("VoodooUSBPTP: routed IOHIDDevice::willTerminate & didTerminate OK\n");
    } else {
        gRouted = -1;
        gLastErr = static_cast<int>(patcher.getError());
        patcher.clearError();
        IOLog("VoodooUSBPTP: routeMultiple failed (err=%d)\n", gLastErr);
    }
}

static void pluginStart() {
    sysctl_register_oid(&sysctl__debug_vusbptp);
    sysctl_register_oid(&sysctl__debug_vusbptp_routed);
    sysctl_register_oid(&sysctl__debug_vusbptp_err);
    sysctl_register_oid(&sysctl__debug_vusbptp_blocked_will);
    sysctl_register_oid(&sysctl__debug_vusbptp_blocked_did);

    int off = 0;
    if (PE_parse_boot_argn("-hidfixoff", &off, sizeof(off))) {
        gRouted = 2;
        IOLog("VoodooUSBPTP: IOHIDTerminateFix disabled via -hidfixoff\n");
        return;
    }

    lilu.onKextLoadForce(&kIOHIDFamilyInfo, 1, onIOHIDFamilyLoad, nullptr);
}

static const char *bootargOff[] {"-hidfixoff"};
static const char *bootargDebug[] {"-hidfixdbg"};
static const char *bootargBeta[] {"-hidfixbeta"};

PluginConfiguration ADDPR(config) {
    xStringify(PRODUCT_NAME),
    parseModuleVersion(xStringify(MODULE_VERSION)),
    LiluAPI::AllowNormal | LiluAPI::AllowInstallerRecovery | LiluAPI::AllowSafeMode,
    bootargOff,
    arrsize(bootargOff),
    bootargDebug,
    arrsize(bootargDebug),
    bootargBeta,
    arrsize(bootargBeta),
    KernelVersion::BigSur,
    KernelVersion::Tahoe,
    pluginStart
};

// Kext entry point: libkmod forwards start/stop to Lilu's plugin_start.cpp
extern "C" {
extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);
extern kern_return_t VoodooUSBPTP_kern_start(kmod_info_t *, void *);
extern kern_return_t VoodooUSBPTP_kern_stop(kmod_info_t *, void *);
__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL(org.voodoo.VoodooUSBPTP, xStringify(MODULE_VERSION), _start, _stop)
__attribute__((visibility("hidden"))) kmod_start_func_t *_realmain = VoodooUSBPTP_kern_start;
__attribute__((visibility("hidden"))) kmod_stop_func_t *_antimain = VoodooUSBPTP_kern_stop;
__attribute__((visibility("hidden"))) int _kext_apple_cc = __APPLE_CC__;
}
