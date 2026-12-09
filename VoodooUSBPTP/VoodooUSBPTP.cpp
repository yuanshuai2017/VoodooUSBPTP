#include "VoodooUSBPTP.hpp"

#include <IOKit/IOLib.h>
#include <pexpert/pexpert.h>

// ============================================================================
// VoodooUSBPTPConsumerHID
// ============================================================================

#define consumer_super IOHIDDevice
OSDefineMetaClassAndStructors(VoodooUSBPTPConsumerHID, IOHIDDevice);

static const UInt8 kConsumerReportDesc[] = {
    0x05, 0x0C,       // Usage Page (Consumer)
    0x09, 0x01,       // Usage (Consumer Control)
    0xA1, 0x01,       // Collection (Application)
    0x19, 0x00,       //   Usage Minimum (0x0000)
    0x2A, 0x3C, 0x02, //   Usage Maximum (0x023C)
    0x15, 0x00,       //   Logical Minimum (0)
    0x26, 0x3C, 0x02, //   Logical Maximum (0x023C)
    0x95, 0x01,       //   Report Count (1)
    0x75, 0x10,       //   Report Size (16)
    0x81, 0x00,       //   Input (Data, Array, Abs)
    0xC0              // End Collection
};

bool VoodooUSBPTPConsumerHID::initWithDeviceIDs(UInt32 vid, UInt32 pid) {
    if (!consumer_super::init(nullptr))
        return false;
    vendorID = vid;
    productID = pid;
    stopped = false;
    return true;
}

bool VoodooUSBPTPConsumerHID::start(IOService *provider) {
    stopped = false;
    reportBuf = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, 0, 2);
    if (!reportBuf)
        return false;
    setProperty("Built-In", kOSBooleanTrue);
    if (!consumer_super::start(provider)) {
        OSSafeReleaseNULL(reportBuf);
        return false;
    }
    return true;
}

bool VoodooUSBPTPConsumerHID::willTerminate(IOService *provider, IOOptionBits options) {
    if (stopped)
        return true;
    return consumer_super::willTerminate(provider, options);
}

void VoodooUSBPTPConsumerHID::stop(IOService *provider) {
    if (stopped)
        return;
    stopped = true;
    consumer_super::stop(provider);
    OSSafeReleaseNULL(reportBuf);
}

IOReturn VoodooUSBPTPConsumerHID::newReportDescriptor(IOMemoryDescriptor **descriptor) const {
    if (!descriptor)
        return kIOReturnBadArgument;
    IOBufferMemoryDescriptor *desc = IOBufferMemoryDescriptor::withBytes(
        kConsumerReportDesc, sizeof(kConsumerReportDesc), kIODirectionNone);
    if (!desc)
        return kIOReturnNoMemory;
    *descriptor = desc;
    return kIOReturnSuccess;
}

OSNumber *VoodooUSBPTPConsumerHID::newVendorIDNumber() const {
    return OSNumber::withNumber(vendorID, 32);
}

OSNumber *VoodooUSBPTPConsumerHID::newProductIDNumber() const {
    return OSNumber::withNumber(productID, 32);
}

OSString *VoodooUSBPTPConsumerHID::newProductString() const {
    return OSString::withCString("VoodooUSBPTP Consumer Keys");
}

OSString *VoodooUSBPTPConsumerHID::newTransportString() const {
    return OSString::withCString("USB");
}

OSNumber *VoodooUSBPTPConsumerHID::newPrimaryUsagePageNumber() const {
    return OSNumber::withNumber(0x0CULL, 32);
}

OSNumber *VoodooUSBPTPConsumerHID::newPrimaryUsageNumber() const {
    return OSNumber::withNumber(0x01ULL, 32);
}

void VoodooUSBPTPConsumerHID::sendConsumerUsage(UInt16 usage) {
    if (!reportBuf)
        return;
    UInt8 *bytes = static_cast<UInt8 *>(reportBuf->getBytesNoCopy());
    if (!bytes)
        return;
    bytes[0] = static_cast<UInt8>(usage & 0xFF);
    bytes[1] = static_cast<UInt8>((usage >> 8) & 0xFF);
    handleReport(reportBuf, kIOHIDReportTypeInput);
}

// ============================================================================
// VoodooUSBPTPNub
// ============================================================================

#define nub_super IOService
OSDefineMetaClassAndStructors(VoodooUSBPTPNub, IOService);

bool VoodooUSBPTPNub::initWithDimensions(UInt32 logX, UInt32 logY, UInt32 physX, UInt32 physY) {
    if (!nub_super::init(nullptr))
        return false;
    logicalMaxX = logX;
    logicalMaxY = logY;
    physicalMaxX = physX;
    physicalMaxY = physY;
    voodooInput = nullptr;
    return true;
}

bool VoodooUSBPTPNub::start(IOService *provider) {
    if (!nub_super::start(provider))
        return false;

    setProperty("VoodooInputSupported", kOSBooleanTrue);
    setProperty(VOODOO_INPUT_TRANSFORM_KEY, 0ULL, 8);
    setProperty(VOODOO_INPUT_LOGICAL_MAX_X_KEY, logicalMaxX, 32);
    setProperty(VOODOO_INPUT_LOGICAL_MAX_Y_KEY, logicalMaxY, 32);
    setProperty(VOODOO_INPUT_PHYSICAL_MAX_X_KEY, physicalMaxX, 32);
    setProperty(VOODOO_INPUT_PHYSICAL_MAX_Y_KEY, physicalMaxY, 32);

    registerService();
    return true;
}

void VoodooUSBPTPNub::stop(IOService *provider) {
    voodooInput = nullptr;
    nub_super::stop(provider);
}

bool VoodooUSBPTPNub::handleOpen(IOService *forClient, IOOptionBits options, void *arg) {
    if (!forClient)
        return false;
    if (voodooInput != nullptr && voodooInput != forClient)
        return false;
    voodooInput = forClient;
    IOLog("VoodooUSBPTP: VoodooInput attached (%s)\n", forClient->getName());
    return true;
}

void VoodooUSBPTPNub::handleClose(IOService *forClient, IOOptionBits options) {
    if (voodooInput == forClient) {
        IOLog("VoodooUSBPTP: VoodooInput detached\n");
        voodooInput = nullptr;
    }
}

bool VoodooUSBPTPNub::handleIsOpen(const IOService *forClient) const {
    if (!forClient)
        return voodooInput != nullptr;
    return voodooInput == forClient;
}

void VoodooUSBPTPNub::sendVoodooEvent(VoodooInputEvent *event) {
    if (voodooInput && event) {
        messageClient(kIOMessageVoodooInputMessage, voodooInput, event);
    }
}

// ============================================================================
// VoodooUSBPTPDriver
// ============================================================================

#define super IOService
OSDefineMetaClassAndStructors(VoodooUSBPTPDriver, IOService);

static IOPMPowerState kDriverPowerStates[2] = {
    { kIOPMPowerStateVersion1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { kIOPMPowerStateVersion1, kIOPMPowerOn, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 }
};

IOService *VoodooUSBPTPDriver::probe(IOService *provider, SInt32 *score) {
    int disabled = 0;
    if (PE_parse_boot_argn("-vusbptpoff", &disabled, sizeof(disabled))) {
        IOLog("VoodooUSBPTP: Disabled via -vusbptpoff boot-arg\n");
        return nullptr;
    }
    if (!OSDynamicCast(IOHIDInterface, provider)) {
        return nullptr;
    }
    return super::probe(provider, score);
}

IOReturn VoodooUSBPTPDriver::sendFeatureReport(UInt32 reportID, UInt8 value) {
    if (!hidInterface || !interfaceOpen)
        return kIOReturnNotReady;

    UInt8 bytes[2] = { static_cast<UInt8>(reportID & 0xFF), value };
    IOBufferMemoryDescriptor *desc = IOBufferMemoryDescriptor::withBytes(bytes, sizeof(bytes), kIODirectionOut);
    if (!desc)
        return kIOReturnNoMemory;

    IOReturn kr = hidInterface->setReport(desc, kIOHIDReportTypeFeature, reportID, 0);
    desc->release();
    return kr;
}

IOReturn VoodooUSBPTPDriver::enablePTPMode() {
    if (!interfaceOpen || isInactive())
        return kIOReturnNotReady;

    IOReturn krMode = sendFeatureReport(kReportIdInputMode, 0x03);
    IOReturn krSw = (krMode == kIOReturnSuccess)
        ? sendFeatureReport(kReportIdSwitches, 0x03)
        : krMode;

    ptpEnabled = (krMode == kIOReturnSuccess && krSw == kIOReturnSuccess);
    IOLog("VoodooUSBPTP: enablePTPMode mode=0x%08x switches=0x%08x (retry=%u)\n",
          krMode, krSw, reinitRetryCount);
    return ptpEnabled ? kIOReturnSuccess : (krMode != kIOReturnSuccess ? krMode : krSw);
}

void VoodooUSBPTPDriver::schedulePTPReinit(UInt32 delayMs, bool resetRetries) {
    if (!reinitTimer || !interfaceOpen || isInactive())
        return;
    if (resetRetries) {
        reinitRetryCount = 0;
    }
    if (reinitScheduled)
        return;
    reinitScheduled = true;
    reinitTimer->setTimeoutMS(delayMs);
}

void VoodooUSBPTPDriver::onReinitTimer(IOTimerEventSource *sender) {
    reinitScheduled = false;
    if (!interfaceOpen || isInactive())
        return;

    IOReturn kr = enablePTPMode();
    if (kr == kIOReturnSuccess) {
        reinitRetryCount = 0;
        return;
    }

    // Stop retrying immediately if the device is physically gone or being terminated
    if (kr == kIOReturnNotResponding || kr == kIOReturnAborted || kr == kIOReturnNoDevice) {
        IOLog("VoodooUSBPTP: device offline (0x%08x), aborting PTP retries\n", kr);
        reinitRetryCount = 0;
        return;
    }

    if (reinitRetryCount + 1 < kMaxReinitRetries) {
        reinitRetryCount++;
        schedulePTPReinit(kReinitDelaysMs[reinitRetryCount], false);
    } else {
        IOLog("VoodooUSBPTP: gave up PTP re-enable after %u retries (last=0x%08x)\n",
              kMaxReinitRetries, kr);
    }
}

void VoodooUSBPTPDriver::interruptReportCallback(
    OSObject *target,
    AbsoluteTime timestamp,
    IOMemoryDescriptor *report,
    IOHIDReportType type,
    UInt32 reportID,
    void *refcon) {

    VoodooUSBPTPDriver *self = OSDynamicCast(VoodooUSBPTPDriver, target);
    if (self) {
        self->handleInterruptReport(timestamp, report, type, reportID);
    }
}

bool VoodooUSBPTPDriver::start(IOService *provider) {
    if (!super::start(provider))
        return false;

    hidInterface = OSDynamicCast(IOHIDInterface, provider);
    if (!hidInterface)
        return false;

    if (auto *num = OSDynamicCast(OSNumber, getProperty("LogicalMaxX"))) logicalMaxX = num->unsigned32BitValue();
    if (auto *num = OSDynamicCast(OSNumber, getProperty("LogicalMaxY"))) logicalMaxY = num->unsigned32BitValue();
    if (auto *num = OSDynamicCast(OSNumber, getProperty("PhysicalMaxX"))) physicalMaxX = num->unsigned32BitValue();
    if (auto *num = OSDynamicCast(OSNumber, getProperty("PhysicalMaxY"))) physicalMaxY = num->unsigned32BitValue();

    if (!hidInterface->open(this, 0, &VoodooUSBPTPDriver::interruptReportCallback, nullptr)) {
        IOLog("VoodooUSBPTP: failed to open IOHIDInterface\n");
        return false;
    }
    interfaceOpen = true;

    workLoop = IOWorkLoop::workLoop();
    if (workLoop) {
        reinitTimer = IOTimerEventSource::timerEventSource(
            this,
            OSMemberFunctionCast(IOTimerEventSource::Action, this, &VoodooUSBPTPDriver::onReinitTimer));
        if (reinitTimer) {
            workLoop->addEventSource(reinitTimer);
        }
    }

    PMinit();
    provider->joinPMtree(this);
    registerPowerDriver(this, kDriverPowerStates, 2);

    // Attach child nub for VoodooInput.kext
    ptpNub = OSTypeAlloc(VoodooUSBPTPNub);
    if (ptpNub) {
        if (!ptpNub->initWithDimensions(logicalMaxX, logicalMaxY, physicalMaxX, physicalMaxY) || !ptpNub->attach(this)) {
            OSSafeReleaseNULL(ptpNub);
        } else if (!ptpNub->start(this)) {
            ptpNub->detach(this);
            OSSafeReleaseNULL(ptpNub);
        }
    }

    // Attach child IOHIDDevice for top-row Consumer keys (volume/media/brightness)
    UInt32 vid = hidInterface->getVendorID();
    UInt32 pid = hidInterface->getProductID();
    consumerDev = OSTypeAlloc(VoodooUSBPTPConsumerHID);
    if (consumerDev) {
        if (!consumerDev->initWithDeviceIDs(vid, pid) || !consumerDev->attach(this)) {
            OSSafeReleaseNULL(consumerDev);
        } else if (!consumerDev->start(this)) {
            consumerDev->detach(this);
            OSSafeReleaseNULL(consumerDev);
        }
    }

    reinitRetryCount = 0;
    if (enablePTPMode() != kIOReturnSuccess) {
        schedulePTPReinit(kReinitDelaysMs[0], true);
    }

    registerService();
    IOLog("VoodooUSBPTP: started for VID=0x%04x PID=0x%04x (%ux%u, %ux%u 0.01mm)\n",
          vid, pid, logicalMaxX, logicalMaxY, physicalMaxX, physicalMaxY);
    return true;
}

IOReturn VoodooUSBPTPDriver::setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) {
    if (whatDevice != this)
        return kIOReturnInvalid;

    bool nowAwake = (powerStateOrdinal != 0);
    if (!nowAwake) {
        if (reinitTimer) {
            reinitTimer->cancelTimeout();
            reinitScheduled = false;
        }
    } else if (!isAwake) {
        IOLog("VoodooUSBPTP: Wake detected, scheduling PTP re-enable\n");
        schedulePTPReinit(kReinitDelaysMs[0], true);
    }
    isAwake = nowAwake;
    return kIOPMAckImplied;
}

bool VoodooUSBPTPDriver::willTerminate(IOService *provider, IOOptionBits options) {
    if (reinitTimer) {
        reinitTimer->cancelTimeout();
        reinitScheduled = false;
    }
    reinitRetryCount = 0;
    if (hidInterface && interfaceOpen) {
        hidInterface->close(this);
        interfaceOpen = false;
    }
    return super::willTerminate(provider, options);
}

void VoodooUSBPTPDriver::stop(IOService *provider) {
    PMstop();

    if (reinitTimer) {
        reinitTimer->cancelTimeout();
        if (workLoop) {
            workLoop->removeEventSource(reinitTimer);
        }
        OSSafeReleaseNULL(reinitTimer);
    }
    OSSafeReleaseNULL(workLoop);

    // Children attached via attach(this) are terminated/stopped/detached by IOKit's
    // terminateWorker during shutdown or USB unplug. Only manually stop if not inactive.
    if (consumerDev) {
        if (!isInactive() && !consumerDev->isInactive()) {
            consumerDev->stop(this);
            consumerDev->detach(this);
        }
        OSSafeReleaseNULL(consumerDev);
    }

    if (ptpNub) {
        if (!isInactive() && !ptpNub->isInactive()) {
            ptpNub->stop(this);
            ptpNub->detach(this);
        }
        OSSafeReleaseNULL(ptpNub);
    }

    if (hidInterface && interfaceOpen) {
        hidInterface->close(this);
        interfaceOpen = false;
    }

    hidInterface = nullptr;
    ptpEnabled = false;
    super::stop(provider);
}

void VoodooUSBPTPDriver::parsePTPReport(AbsoluteTime timestamp, const UInt8 *payload) {
    if (!ptpNub)
        return;

    UInt8 rawCount = payload[22];
    bool buttonDown = (payload[23] & 0x01) != 0;

    VoodooInputEvent event;
    memset(&event, 0, sizeof(event));
    event.timestamp = timestamp;

    UInt8 count = rawCount > 4 ? 4 : rawCount;
    UInt8 outIdx = 0;

    for (UInt8 i = 0; i < count; i++) {
        const UInt8 *f = payload + (i * 5);
        bool tip = (f[0] & 0x01) != 0;
        bool conf = ((f[0] >> 1) & 0x01) != 0;
        UInt32 contactId = (f[0] >> 4) & 0x0F;

        UInt32 x = static_cast<UInt32>(f[1] | (static_cast<UInt32>(f[2]) << 8));
        UInt32 y = static_cast<UInt32>(f[3] | (static_cast<UInt32>(f[4]) << 8));
        if (x > logicalMaxX) x = logicalMaxX;
        if (y > logicalMaxY) y = logicalMaxY;

        VoodooInputTransducer &t = event.transducers[outIdx++];
        t.timestamp = timestamp;
        t.type = VoodooInputTransducerType::FINGER;
        t.isValid = true;
        t.isTransducerActive = tip;
        t.isPhysicalButtonDown = buttonDown;
        t.supportsPressure = false;
        t.secondaryId = contactId;
        t.fingerType = conf
            ? static_cast<MT2FingerType>(kMT2FingerTypeIndexFinger + (contactId % 4))
            : kMT2FingerTypePalm;
        t.currentCoordinates.x = x;
        t.currentCoordinates.y = y;
        t.previousCoordinates = t.currentCoordinates;
    }

    if (outIdx == 0) {
        VoodooInputTransducer &t = event.transducers[0];
        t.timestamp = timestamp;
        t.type = VoodooInputTransducerType::FINGER;
        t.isValid = true;
        t.isTransducerActive = false;
        t.isPhysicalButtonDown = buttonDown;
        t.supportsPressure = false;
        t.secondaryId = 0;
        t.fingerType = kMT2FingerTypeIndexFinger;
        outIdx = 1;
    }

    event.contact_count = outIdx;
    ptpNub->sendVoodooEvent(&event);
}

void VoodooUSBPTPDriver::handleInterruptReport(
    AbsoluteTime timestamp,
    IOMemoryDescriptor *report,
    IOHIDReportType type,
    UInt32 reportID) {

    if (type != kIOHIDReportTypeInput || !report || !interfaceOpen)
        return;

    IOByteCount len = report->getLength();
    if (len == 0)
        return;

    UInt8 buf[32];
    IOByteCount toRead = len > sizeof(buf) ? sizeof(buf) : len;
    report->readBytes(0, buf, toRead);

    if (reportID == kReportIdPTP) {
        const UInt8 *payload = nullptr;
        if (toRead >= 25 && buf[0] == kReportIdPTP) {
            payload = buf + 1;
        } else if (toRead >= 24) {
            payload = buf;
        }
        if (payload) {
            parsePTPReport(timestamp, payload);
        }
        return;
    }

    if (reportID == kReportIdConsumer && consumerDev) {
        UInt16 usage = 0;
        if (toRead >= 3 && buf[0] == kReportIdConsumer) {
            usage = static_cast<UInt16>(buf[1] | (static_cast<UInt16>(buf[2]) << 8));
        } else if (toRead >= 2) {
            usage = static_cast<UInt16>(buf[0] | (static_cast<UInt16>(buf[1]) << 8));
        }
        consumerDev->sendConsumerUsage(usage);
        return;
    }

    if (reportID == kReportIdMouse) {
        schedulePTPReinit(50, true);
    }
}
