#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEGABOOK_VID 0x1c4f
#define MEGABOOK_PID 0x0086

#define REPORT_ID_CONSUMER 0x02
#define REPORT_ID_PTP_INPUT 0x03
#define REPORT_ID_CAPS 0x04
#define REPORT_ID_LATENCY 0x06
#define REPORT_ID_INPUT_MODE 0x07
#define REPORT_ID_SWITCHES 0x08
#define REPORT_ID_MOUSE 0x09
#define REPORT_ID_RADIO 0x0a

static volatile sig_atomic_t g_running = 1;
static IOHIDDeviceRef g_ptp_device = NULL;
static uint8_t g_report_buf[256];

static void handle_sigint(int sig) {
    (void)sig;
    g_running = 0;
    CFRunLoopStop(CFRunLoopGetMain());
}

static int get_int_prop(IOHIDDeviceRef dev, CFStringRef key) {
    CFTypeRef ref = IOHIDDeviceGetProperty(dev, key);
    if (!ref || CFGetTypeID(ref) != CFNumberGetTypeID()) return -1;
    int val = 0;
    CFNumberGetValue((CFNumberRef)ref, kCFNumberIntType, &val);
    return val;
}

static void set_input_mode(IOHIDDeviceRef dev, uint8_t mode) {
    uint8_t buf[2] = { REPORT_ID_INPUT_MODE, mode };
    IOReturn kr = IOHIDDeviceSetReport(dev, kIOHIDReportTypeFeature, REPORT_ID_INPUT_MODE, buf, sizeof(buf));
    printf("[PTP] Set Feature 0x07 (Input Mode = 0x%02x): 0x%08x (%s)\n",
           mode, kr, kr == kIOReturnSuccess ? "OK" : "FAIL");
}

static void set_switches(IOHIDDeviceRef dev, uint8_t val) {
    uint8_t buf[2] = { REPORT_ID_SWITCHES, val };
    IOReturn kr = IOHIDDeviceSetReport(dev, kIOHIDReportTypeFeature, REPORT_ID_SWITCHES, buf, sizeof(buf));
    printf("[PTP] Set Feature 0x08 (Surface/Button = 0x%02x): 0x%08x (%s)\n",
           val, kr, kr == kIOReturnSuccess ? "OK" : "FAIL");
}

static void read_caps(IOHIDDeviceRef dev) {
    uint8_t buf[16] = {0};
    CFIndex len = sizeof(buf);
    IOReturn kr = IOHIDDeviceGetReport(dev, kIOHIDReportTypeFeature, REPORT_ID_CAPS, buf, &len);
    if (kr == kIOReturnSuccess && len >= 2) {
        uint8_t max_contacts = buf[1] & 0x0f;
        uint8_t pad_type = (buf[1] >> 4) & 0x0f;
        printf("[PTP] Feature 0x04: max_contacts=%u, pad_type=%u (raw: %02x %02x, len=%ld)\n",
               max_contacts, pad_type, buf[0], buf[1], (long)len);
    } else {
        printf("[PTP] Get Feature 0x04 failed: 0x%08x (len=%ld)\n", kr, (long)len);
    }
}

static void on_input_report(void *ctx, IOReturn result, void *sender,
                            IOHIDReportType type, uint32_t report_id,
                            uint8_t *report, CFIndex len) {
    (void)ctx;
    (void)result;
    (void)sender;
    (void)type;

    if (len <= 0) return;

    if (report_id == REPORT_ID_PTP_INPUT && len >= 25) {
        uint16_t scan_time = (uint16_t)(report[21] | (report[22] << 8));
        uint8_t contact_count = report[23];
        uint8_t button = report[24] & 0x01;

        printf("[PTP 0x03] cnt=%u btn=%u t=%5u |", contact_count, button, scan_time);
        for (int i = 0; i < 4; i++) {
            const uint8_t *f = &report[1 + i * 5];
            uint8_t tip = f[0] & 0x01;
            uint8_t conf = (f[0] >> 1) & 0x01;
            uint8_t id = (f[0] >> 4) & 0x0f;
            uint16_t x = (uint16_t)(f[1] | (f[2] << 8));
            uint16_t y = (uint16_t)(f[3] | (f[4] << 8));
            if (tip || x || y || id) {
                printf(" F%d[id=%u tip=%u conf=%u (%4u,%3u)]", i, id, tip, conf, x, y);
            }
        }
        printf("\n");
        fflush(stdout);
    } else if (report_id == REPORT_ID_CONSUMER && len >= 3) {
        uint16_t usage = (uint16_t)(report[1] | (report[2] << 8));
        printf("[CONSUMER 0x02] usage=0x%04X (%s)\n", usage, usage == 0 ? "RELEASE" : "PRESS");
        fflush(stdout);
    } else if (report_id == REPORT_ID_RADIO && len >= 2) {
        printf("[RADIO 0x0A] val=0x%02X\n", report[1]);
        fflush(stdout);
    } else if (report_id == REPORT_ID_MOUSE) {
        int16_t dx = len >= 4 ? (int16_t)(report[2] | (report[3] << 8)) : 0;
        int16_t dy = len >= 6 ? (int16_t)(report[4] | (report[5] << 8)) : 0;
        int8_t wheel = len >= 7 ? (int8_t)report[6] : 0;
        printf("[MOUSE 0x09] btn=0x%02x dx=%d dy=%d wheel=%d (still in mouse mode!)\n",
               len >= 2 ? report[1] : 0, dx, dy, wheel);
        fflush(stdout);
    } else {
        printf("[RAW id=0x%02x len=%ld]", report_id, (long)len);
        for (CFIndex i = 0; i < len && i < 32; i++) printf(" %02x", report[i]);
        printf("\n");
        fflush(stdout);
    }
}

static void on_device_matched(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef dev) {
    (void)ctx;
    (void)result;
    (void)sender;

    int vid = get_int_prop(dev, CFSTR(kIOHIDVendorIDKey));
    int pid = get_int_prop(dev, CFSTR(kIOHIDProductIDKey));
    int usage_page = get_int_prop(dev, CFSTR(kIOHIDPrimaryUsagePageKey));
    int usage = get_int_prop(dev, CFSTR(kIOHIDPrimaryUsageKey));

    printf("[MATCH] VID=0x%04x PID=0x%04x PrimaryUsagePage=0x%02x PrimaryUsage=0x%02x\n",
           vid, pid, usage_page, usage);

    // Interface 0 is keyboard (usage_page=1, usage=6); Interface 1 has usage_page=1, usage=2
    if (usage_page == 1 && usage == 6) {
        printf("  -> Skipping Interface 0 (keyboard)\n");
        return;
    }

    if (g_ptp_device != NULL) return;

    IOReturn kr = IOHIDDeviceOpen(dev, kIOHIDOptionsTypeNone);
    if (kr != kIOReturnSuccess) {
        printf("  -> IOHIDDeviceOpen failed: 0x%08x (try sudo or grant Input Monitoring permission)\n", kr);
        return;
    }

    g_ptp_device = dev;
    read_caps(dev);
    set_input_mode(dev, 0x03); // Switch to Windows Precision Touchpad mode
    set_switches(dev, 0x03);   // Enable Surface + Button reporting

    IOHIDDeviceRegisterInputReportCallback(dev, g_report_buf, sizeof(g_report_buf),
                                           on_input_report, NULL);
    printf("[READY] Touch the trackpad (1-5 fingers / click) or press top-row Fn keys. Press Ctrl+C to exit & restore mouse mode.\n");
    fflush(stdout);
}

int main(void) {
    signal(SIGINT, handle_sigint);
    signal(SIGTERM, handle_sigint);

    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) {
        fprintf(stderr, "Failed to create IOHIDManager\n");
        return 1;
    }

    CFMutableDictionaryRef match = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    int vid = MEGABOOK_VID, pid = MEGABOOK_PID;
    CFNumberRef vid_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &vid);
    CFNumberRef pid_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &pid);
    CFDictionarySetValue(match, CFSTR(kIOHIDVendorIDKey), vid_num);
    CFDictionarySetValue(match, CFSTR(kIOHIDProductIDKey), pid_num);
    CFRelease(vid_num);
    CFRelease(pid_num);

    IOHIDManagerSetDeviceMatching(mgr, match);
    CFRelease(match);

    IOHIDManagerRegisterDeviceMatchingCallback(mgr, on_device_matched, NULL);
    IOHIDManagerScheduleWithRunLoop(mgr, CFRunLoopGetMain(), kCFRunLoopDefaultMode);

    IOReturn kr = IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone);
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "IOHIDManagerOpen failed: 0x%08x\n", kr);
        CFRelease(mgr);
        return 1;
    }

    printf("Listening for H3C MegaBook (0x%04x:0x%04x)...\n", MEGABOOK_VID, MEGABOOK_PID);
    fflush(stdout);

    CFRunLoopRun();

    if (g_ptp_device) {
        printf("\n[EXIT] Restoring Mouse mode (Input Mode = 0x00)...\n");
        set_input_mode(g_ptp_device, 0x00);
        IOHIDDeviceClose(g_ptp_device, kIOHIDOptionsTypeNone);
    }

    IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
    CFRelease(mgr);
    return 0;
}
