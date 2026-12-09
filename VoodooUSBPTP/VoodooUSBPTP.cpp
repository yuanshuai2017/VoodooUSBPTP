#include "VoodooUSBPTP.hpp"

#include <IOKit/IOLib.h>
#include <kern/clock.h>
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
    if (!reportBuf || stopped)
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
// VoodooUSBPTPDriver (Direct IOUSBHostInterface)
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
    if (!OSDynamicCast(IOUSBHostInterface, provider)) {
        return nullptr;
    }
    return super::probe(provider, score);
}

IOReturn VoodooUSBPTPDriver::sendHIDFeatureReport(UInt8 reportID, UInt8 value) {
    if (!usbInterface || !interfaceOpen || isInactive())
        return kIOReturnNotReady;

    // USB HID Class SET_REPORT (Feature) over EP0
    StandardUSB::DeviceRequest req;
    req.bmRequestType = 0x21; // Host-to-Device | Class | Interface
    req.bRequest = 0x09;      // HID SET_REPORT
    req.wValue = static_cast<uint16_t>((0x03U << 8) | reportID); // 0x03 = Feature
    req.wIndex = interfaceNumber;
    req.wLength = 2;

    UInt8 bytes[2] = { reportID, value };
    uint32_t transferred = 0;
    return usbInterface->deviceRequest(req, bytes, transferred, 1000);
}

IOReturn VoodooUSBPTPDriver::enablePTPMode() {
    if (!interfaceOpen || isInactive())
        return kIOReturnNotReady;

    IOReturn krMode = sendHIDFeatureReport(kReportIdInputMode, 0x03);
    IOReturn krSw = (krMode == kIOReturnSuccess)
        ? sendHIDFeatureReport(kReportIdSwitches, 0x03)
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

void VoodooUSBPTPDriver::scheduleReadRecovery(UInt32 delayMs, bool clearStall) {
    if (!readRecoverTimer || !interfaceOpen || isInactive())
        return;
    if (clearStall)
        needClearStall = true;
    if (readRecoverScheduled)
        return;
    readRecoverScheduled = true;
    readRecoverTimer->setTimeoutMS(delayMs);
}

void VoodooUSBPTPDriver::onReadRecoverTimer(IOTimerEventSource *sender) {
    readRecoverScheduled = false;
    if (!interfaceOpen || isInactive() || !interruptPipe)
        return;

    if (needClearStall) {
        needClearStall = false;
        IOReturn kr = interruptPipe->clearStall(true);
        IOLog("VoodooUSBPTP: clearStall -> 0x%08x\n", kr);
    }
    submitInterruptRead();
}

IOReturn VoodooUSBPTPDriver::submitInterruptRead() {
    if (!interruptPipe || !readBuffer || !interfaceOpen || isInactive())
        return kIOReturnNotReady;

    if (!OSCompareAndSwap(0, 1, &readInFlight)) {
        return kIOReturnSuccess;
    }

    IOUSBHostCompletion completion;
    completion.owner = this;
    completion.action = &VoodooUSBPTPDriver::interruptReadComplete;
    completion.parameter = nullptr;

    IOReturn kr = interruptPipe->io(readBuffer, readBufSize, &completion, 0);
    if (kr != kIOReturnSuccess) {
        OSCompareAndSwap(1, 0, &readInFlight);
        if (!isInactive() && interfaceOpen) {
            IOLog("VoodooUSBPTP: interruptPipe->io failed: 0x%08x\n", kr);
            if (kr != kIOReturnAborted && kr != kIOReturnNoDevice && kr != kIOReturnNotOpen) {
                scheduleReadRecovery(100, kr == static_cast<IOReturn>(kUSBHostReturnPipeStalled));
            }
        }
    }
    return kr;
}

void VoodooUSBPTPDriver::interruptReadComplete(
    void *owner,
    void *parameter,
    IOReturn status,
    uint32_t bytesTransferred) {

    VoodooUSBPTPDriver *self = static_cast<VoodooUSBPTPDriver *>(owner);
    if (!self)
        return;

    OSCompareAndSwap(1, 0, &self->readInFlight);

    if (!self->interfaceOpen || self->isInactive())
        return;

    if (status == kIOReturnSuccess && bytesTransferred > 0 && self->readBuffer) {
        self->consecutiveReadErrors = 0;
        AbsoluteTime now;
        clock_get_uptime(&now);

        UInt8 localBuf[64];
        uint32_t copyLen = bytesTransferred > sizeof(localBuf) ? sizeof(localBuf) : bytesTransferred;
        const UInt8 *src = static_cast<const UInt8 *>(self->readBuffer->getBytesNoCopy());
        if (src) {
            bcopy(src, localBuf, copyLen);
            // Re-arm interrupt pipe before dispatching so we never drop 125 Hz packets
            self->submitInterruptRead();
            self->handleRawPacket(now, localBuf, copyLen);
            return;
        }
        self->submitInterruptRead();
        return;
    }

    // Fatal / disconnect statuses: stop reading cleanly
    if (status == kIOReturnAborted || status == kIOReturnNoDevice ||
        status == kIOReturnNotOpen || status == kIOReturnNotResponding) {
        return;
    }

    // Transient error (e.g. stall or CRC glitch during Pogo Pin bounce): recover asynchronously
    self->consecutiveReadErrors++;
    if (self->consecutiveReadErrors <= 10) {
        self->scheduleReadRecovery(50 * self->consecutiveReadErrors,
                                   status == static_cast<IOReturn>(kUSBHostReturnPipeStalled));
    } else {
        IOLog("VoodooUSBPTP: too many interrupt read errors (last=0x%08x)\n", status);
    }
}

bool VoodooUSBPTPDriver::start(IOService *provider) {
    if (!super::start(provider))
        return false;

    usbInterface = OSDynamicCast(IOUSBHostInterface, provider);
    if (!usbInterface)
        return false;

    if (auto *num = OSDynamicCast(OSNumber, getProperty("LogicalMaxX"))) logicalMaxX = num->unsigned32BitValue();
    if (auto *num = OSDynamicCast(OSNumber, getProperty("LogicalMaxY"))) logicalMaxY = num->unsigned32BitValue();
    if (auto *num = OSDynamicCast(OSNumber, getProperty("PhysicalMaxX"))) physicalMaxX = num->unsigned32BitValue();
    if (auto *num = OSDynamicCast(OSNumber, getProperty("PhysicalMaxY"))) physicalMaxY = num->unsigned32BitValue();

    const StandardUSB::ConfigurationDescriptor *cfgDesc = usbInterface->getConfigurationDescriptor();
    const StandardUSB::InterfaceDescriptor *intfDesc = usbInterface->getInterfaceDescriptor();
    if (!cfgDesc || !intfDesc) {
        IOLog("VoodooUSBPTP: missing USB descriptors\n");
        return false;
    }
    interfaceNumber = intfDesc->bInterfaceNumber;

    // Locate Interrupt IN endpoint on this interface
    UInt8 epAddr = 0;
    UInt32 epMaxPkt = 64;
    const StandardUSB::EndpointDescriptor *ep = nullptr;
    while ((ep = StandardUSB::getNextEndpointDescriptor(cfgDesc, intfDesc, ep)) != nullptr) {
        bool isIn = (ep->bEndpointAddress & 0x80) != 0;
        bool isInterrupt = (ep->bmAttributes & 0x03) == 0x03;
        if (isIn && isInterrupt) {
            epAddr = ep->bEndpointAddress;
            UInt32 mps = static_cast<UInt32>(ep->wMaxPacketSize & 0x07FF);
            if (mps >= 25 && mps <= 64) {
                epMaxPkt = mps;
            }
            break;
        }
    }
    if (epAddr == 0) {
        IOLog("VoodooUSBPTP: no Interrupt IN endpoint found on interface %u\n", interfaceNumber);
        return false;
    }

    if (!usbInterface->open(this)) {
        IOLog("VoodooUSBPTP: failed to open IOUSBHostInterface\n");
        return false;
    }
    interfaceOpen = true;

    // Disable idle suspend on this interface so Pogo Pin firmware never drops out
    usbInterface->setIdlePolicy(0);

    interruptPipe = usbInterface->copyPipe(epAddr);
    if (!interruptPipe) {
        IOLog("VoodooUSBPTP: copyPipe(0x%02x) failed\n", epAddr);
        usbInterface->close(this);
        interfaceOpen = false;
        return false;
    }

    readBufSize = epMaxPkt;
    readBuffer = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionIn, readBufSize);
    if (!readBuffer) {
        OSSafeReleaseNULL(interruptPipe);
        usbInterface->close(this);
        interfaceOpen = false;
        return false;
    }

    workLoop = IOWorkLoop::workLoop();
    if (workLoop) {
        reinitTimer = IOTimerEventSource::timerEventSource(
            this,
            OSMemberFunctionCast(IOTimerEventSource::Action, this, &VoodooUSBPTPDriver::onReinitTimer));
        if (reinitTimer) {
            workLoop->addEventSource(reinitTimer);
        }
        readRecoverTimer = IOTimerEventSource::timerEventSource(
            this,
            OSMemberFunctionCast(IOTimerEventSource::Action, this, &VoodooUSBPTPDriver::onReadRecoverTimer));
        if (readRecoverTimer) {
            workLoop->addEventSource(readRecoverTimer);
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
    UInt32 vid = 0x1c4f, pid = 0x0086;
    if (auto *v = OSDynamicCast(OSNumber, usbInterface->getProperty("idVendor"))) vid = v->unsigned32BitValue();
    if (auto *p = OSDynamicCast(OSNumber, usbInterface->getProperty("idProduct"))) pid = p->unsigned32BitValue();

    consumerDev = OSTypeAlloc(VoodooUSBPTPConsumerHID);
    if (consumerDev) {
        if (!consumerDev->initWithDeviceIDs(vid, pid) || !consumerDev->attach(this)) {
            OSSafeReleaseNULL(consumerDev);
        } else if (!consumerDev->start(this)) {
            consumerDev->detach(this);
            OSSafeReleaseNULL(consumerDev);
        }
    }

    // Start interrupt IN reading immediately, then switch firmware into PTP mode
    consecutiveReadErrors = 0;
    submitInterruptRead();

    reinitRetryCount = 0;
    if (enablePTPMode() != kIOReturnSuccess) {
        schedulePTPReinit(kReinitDelaysMs[0], true);
    }

    registerService();
    IOLog("VoodooUSBPTP: direct-USB v2.0 started for VID=0x%04x PID=0x%04x if=%u ep=0x%02x mps=%u\n",
          vid, pid, interfaceNumber, epAddr, readBufSize);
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
        if (readRecoverTimer) {
            readRecoverTimer->cancelTimeout();
            readRecoverScheduled = false;
        }
    } else if (!isAwake) {
        IOLog("VoodooUSBPTP: Wake detected, scheduling PTP re-enable\n");
        schedulePTPReinit(kReinitDelaysMs[0], true);
        scheduleReadRecovery(100, false);
    }
    isAwake = nowAwake;
    return kIOPMAckImplied;
}

bool VoodooUSBPTPDriver::willTerminate(IOService *provider, IOOptionBits options) {
    if (reinitTimer) {
        reinitTimer->cancelTimeout();
        reinitScheduled = false;
    }
    if (readRecoverTimer) {
        readRecoverTimer->cancelTimeout();
        readRecoverScheduled = false;
    }
    reinitRetryCount = 0;
    interfaceOpen = false;

    if (interruptPipe) {
        interruptPipe->abort(IOUSBHostIOSource::kAbortSynchronous, kIOReturnAborted, this);
    }
    if (usbInterface && usbInterface->isOpen(this)) {
        usbInterface->close(this);
    }
    return super::willTerminate(provider, options);
}

void VoodooUSBPTPDriver::stop(IOService *provider) {
    PMstop();
    interfaceOpen = false;

    if (reinitTimer) {
        reinitTimer->cancelTimeout();
        if (workLoop) {
            workLoop->removeEventSource(reinitTimer);
        }
        OSSafeReleaseNULL(reinitTimer);
    }
    if (readRecoverTimer) {
        readRecoverTimer->cancelTimeout();
        if (workLoop) {
            workLoop->removeEventSource(readRecoverTimer);
        }
        OSSafeReleaseNULL(readRecoverTimer);
    }
    OSSafeReleaseNULL(workLoop);

    if (interruptPipe) {
        interruptPipe->abort(IOUSBHostIOSource::kAbortSynchronous, kIOReturnAborted, this);
        OSSafeReleaseNULL(interruptPipe);
    }
    if (usbInterface && usbInterface->isOpen(this)) {
        usbInterface->close(this);
    }
    OSSafeReleaseNULL(readBuffer);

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

    usbInterface = nullptr;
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

void VoodooUSBPTPDriver::handleRawPacket(AbsoluteTime timestamp, const UInt8 *buf, uint32_t len) {
    if (!buf || len == 0)
        return;

    UInt8 reportID = buf[0];
    if (reportID == kReportIdPTP && len >= 25) {
        parsePTPReport(timestamp, buf + 1);
        return;
    }

    if (reportID == kReportIdConsumer && len >= 3 && consumerDev) {
        UInt16 usage = static_cast<UInt16>(buf[1] | (static_cast<UInt16>(buf[2]) << 8));
        consumerDev->sendConsumerUsage(usage);
        return;
    }

    if (reportID == kReportIdMouse) {
        schedulePTPReinit(50, true);
    }
}
