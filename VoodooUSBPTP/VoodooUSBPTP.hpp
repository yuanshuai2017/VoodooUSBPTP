#ifndef VOODOO_USB_PTP_HPP
#define VOODOO_USB_PTP_HPP

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>
#include <IOKit/usb/StandardUSB.h>
#include <libkern/OSAtomic.h>

#include "VoodooInputMultitouch/VoodooInputMessages.h"

class VoodooUSBPTPDriver;

// ============================================================================
// VoodooUSBPTPConsumerHID: Lightweight IOHIDDevice forwarding top-row Consumer
// keys (Volume, Mute, Media, Screen Brightness) so macOS handles them natively.
// ============================================================================
class VoodooUSBPTPConsumerHID : public IOHIDDevice {
    OSDeclareDefaultStructors(VoodooUSBPTPConsumerHID);

private:
    IOBufferMemoryDescriptor *reportBuf {nullptr};
    UInt32 vendorID {0};
    UInt32 productID {0};
    bool stopped {false};

public:
    bool initWithDeviceIDs(UInt32 vid, UInt32 pid);
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool willTerminate(IOService *provider, IOOptionBits options) override;

    IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override;
    OSNumber *newVendorIDNumber() const override;
    OSNumber *newProductIDNumber() const override;
    OSString *newProductString() const override;
    OSString *newTransportString() const override;
    OSNumber *newPrimaryUsagePageNumber() const override;
    OSNumber *newPrimaryUsageNumber() const override;

    void sendConsumerUsage(UInt16 usage);
};

// ============================================================================
// VoodooUSBPTPNub: Child IOService that VoodooInput.kext attaches to.
// ============================================================================
class VoodooUSBPTPNub : public IOService {
    OSDeclareDefaultStructors(VoodooUSBPTPNub);

private:
    IOService *voodooInput {nullptr};
    UInt32 logicalMaxX {1433};
    UInt32 logicalMaxY {716};
    UInt32 physicalMaxX {10420};
    UInt32 physicalMaxY {5220};

public:
    bool initWithDimensions(UInt32 logX, UInt32 logY, UInt32 physX, UInt32 physY);
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool handleOpen(IOService *forClient, IOOptionBits options, void *arg) override;
    void handleClose(IOService *forClient, IOOptionBits options) override;
    bool handleIsOpen(const IOService *forClient) const override;

    void sendVoodooEvent(VoodooInputEvent *event);
};

// ============================================================================
// VoodooUSBPTPDriver: Direct IOUSBHostInterface driver for USB Precision
// Touchpads. Bypasses IOUSBHostHIDDevice's brittle EP0 report-descriptor fetch
// so Pogo Pin bounce / hotplug never leaves Interface 1 orphaned.
// ============================================================================
class VoodooUSBPTPDriver : public IOService {
    OSDeclareDefaultStructors(VoodooUSBPTPDriver);

private:
    // Defaults for H3C MegaBook 14 (0x1c4f:0x0086); overridable via Info.plist
    static constexpr UInt32 kDefaultLogicalMaxX = 1433;
    static constexpr UInt32 kDefaultLogicalMaxY = 716;
    static constexpr UInt32 kDefaultPhysicalMaxX = 10420; // 104.20 mm (0.01 mm units)
    static constexpr UInt32 kDefaultPhysicalMaxY = 5220;  //  52.20 mm (0.01 mm units)

    static constexpr UInt8 kReportIdConsumer = 0x02;
    static constexpr UInt8 kReportIdPTP = 0x03;
    static constexpr UInt8 kReportIdInputMode = 0x07;
    static constexpr UInt8 kReportIdSwitches = 0x08;
    static constexpr UInt8 kReportIdMouse = 0x09;

    static constexpr UInt8 kMaxReinitRetries = 5;
    static constexpr UInt32 kReinitDelaysMs[kMaxReinitRetries] = { 150, 300, 500, 800, 1200 };

    IOUSBHostInterface *usbInterface {nullptr};
    IOUSBHostPipe *interruptPipe {nullptr};
    IOBufferMemoryDescriptor *readBuffer {nullptr};
    VoodooUSBPTPNub *ptpNub {nullptr};
    VoodooUSBPTPConsumerHID *consumerDev {nullptr};
    IOWorkLoop *workLoop {nullptr};
    IOTimerEventSource *reinitTimer {nullptr};
    IOTimerEventSource *readRecoverTimer {nullptr};

    UInt32 logicalMaxX {kDefaultLogicalMaxX};
    UInt32 logicalMaxY {kDefaultLogicalMaxY};
    UInt32 physicalMaxX {kDefaultPhysicalMaxX};
    UInt32 physicalMaxY {kDefaultPhysicalMaxY};
    UInt32 readBufSize {64};
    UInt8 interfaceNumber {1};

    UInt8 reinitRetryCount {0};
    UInt8 consecutiveReadErrors {0};
    SInt32 readInFlight {0};
    bool interfaceOpen {false};
    bool ptpEnabled {false};
    bool reinitScheduled {false};
    bool readRecoverScheduled {false};
    bool needClearStall {false};
    bool isAwake {true};

    static void interruptReadComplete(
        void *owner,
        void *parameter,
        IOReturn status,
        uint32_t bytesTransferred);

    IOReturn sendHIDFeatureReport(UInt8 reportID, UInt8 value);
    IOReturn submitInterruptRead();
    void onReinitTimer(IOTimerEventSource *sender);
    void onReadRecoverTimer(IOTimerEventSource *sender);
    void handleRawPacket(AbsoluteTime timestamp, const UInt8 *buf, uint32_t len);
    void parsePTPReport(AbsoluteTime timestamp, const UInt8 *payload);

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool willTerminate(IOService *provider, IOOptionBits options) override;
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override;

    void schedulePTPReinit(UInt32 delayMs, bool resetRetries = false);
    void scheduleReadRecovery(UInt32 delayMs, bool clearStall);
    IOReturn enablePTPMode();
};

#endif // VOODOO_USB_PTP_HPP
