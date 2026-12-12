# VoodooUSBPTP

**English** | [简体中文](README_CN.md)

Native macOS **USB Precision Touchpad (USB-PTP)** & HID kernel driver built on `VoodooInput` and `Lilu`.

Initially developed and verified on **H3C MegaBook 14** (Intel Core Ultra 200V / Lunar Lake, detachable magnetic keyboard `0x1c4f:0x0086`, **macOS 26.7.3 Tahoe**), and structured for easy extension to other USB-PTP trackpads via `Info.plist`.

## Features

- **Native macOS Multitouch Trackpad (`VoodooUSBPTPDriver` + `VoodooInput`)**
  - **Direct `IOUSBHostInterface` architecture (v2.0.0+)**: attaches directly to USB Interface 1 (`IOUSBHostInterface` + `IOUSBHostPipe`), completely bypassing `IOUSBHostHIDDevice`'s brittle 364-byte EP0 HID Report Descriptor fetch that timed out (`1550 ms`) and left Interface 1 orphaned during detachable Pogo Pin power bounce.
  - Disables USB idle suspend on the trackpad interface (`setIdlePolicy(0)`), switches firmware from fallback mouse mode (`Report ID 0x09`) into Windows Precision Touchpad mode via USB HID Class `SET_REPORT` (`Feature Report 0x07 = 0x03`, `0x08 = 0x03`), and runs asynchronous stall/error recovery on the Interrupt IN pipe.
  - Streams 125 Hz, 4-finger multitouch (`Report ID 0x03`), physical ClickPad button state, and hardware palm-rejection (`Confidence == 0` → `kMT2FingerTypePalm`) into `VoodooInput.kext`.
  - Pure `IOService` implementation (zero inheritance from private `IOHIDEventDriver`), avoiding macOS ABI breaks.
  - Automatically re-enables PTP mode on system wake or if firmware reverts to mouse compatibility mode, using 5-step exponential backoff (`150/300/500/800/1200 ms`) to survive detachable Pogo Pin power bounce and aborting cleanly on physical unplug.
- **Top-Row Consumer Function Keys (`VoodooUSBPTPConsumerHID`)**
  - Forwards `Report ID 0x02` (Mute `0x00E2`, Volume Down/Up `0x00EA`/`0x00E9`, Prev/Play/Next `0x00B6`/`0x00CD`/`0x00B5`, Screen Brightness Down/Up `0x0070`/`0x006F`) via a lightweight `IOHIDDevice` so macOS handles them natively.
- **Pure Kernel USB HID Routing (`Info.plist`)**
  - Routes USB HID interfaces (`bInterfaceClass = 3`) to Apple's in-kernel `IOUSBHostHIDDevice` + `IOHIDEventDriver`, preventing DriverKit (`AppleUserHIDDrivers`) shutdown stalls.
- **macOS 26 `IOHIDDevice` Terminate Panic Fix (`VoodooUSBPTPHIDFix`, Lilu plugin)**
  - Dynamically hooks `IOHIDDevice::willTerminate` and `IOHIDDevice::didTerminate` via Lilu to guard against `this->_reserved == NULL` (`CR2 = 0x48`) kernel panics during shutdown or USB unplug.
  - Exposes live diagnostics via `sysctl debug.vusbptp`.

## Supported Devices

| Device | VID:PID | Interface | Resolution / Physical Size |
| :--- | :--- | :--- | :--- |
| H3C MegaBook 14 Magnetic Keyboard (SiGma Micro) | `0x1c4f:0x0086` | `MI_01` (`bInterfaceNumber=1, bConfigurationValue=1`) | `1433 × 716` (`104.20 mm × 52.20 mm`, 125 Hz, 4-finger) |

## Repository Layout

```text
.
├── VoodooUSBPTP/
│   ├── VoodooUSBPTP.hpp        # Driver, Nub, and Consumer HID declarations
│   ├── VoodooUSBPTP.cpp        # Pure-IOService USB PTP parser + VoodooInput bridge
│   └── VoodooUSBPTPHIDFix.cpp  # Lilu hook for macOS 26 IOHIDDevice terminate panic
├── patches/
│   └── voodooinput-terminate.patch  # Safe shutdown/unplug guard for VoodooInput::stop()
├── tools/
│   └── ptp_probe.c             # Userspace IOHIDManager diagnostic tool
├── scripts/
│   └── install_auxkc.sh        # Optional /Library/Extensions + AuxKC installer
├── build.py                    # Standalone clang++ builder (no Xcode.app required)
└── LICENSE
```

## Build Prerequisites

Only Xcode Command Line Tools (`clang++`, `ld`, `codesign`) and Python 3 are needed—no full `Xcode.app` required.

Clone the external SDKs/sources into `./external/` (or pass `--sdk` / `--lilu` / `--voodooinput` or env vars `MACKERNELSDK` / `LILU` / `VOODOOINPUT`):

```bash
mkdir -p external
git clone --depth 1 https://github.com/acidanthera/MacKernelSDK.git external/MacKernelSDK
git clone --depth 1 https://github.com/acidanthera/Lilu.git external/Lilu
git clone --depth 1 https://github.com/acidanthera/VoodooInput.git external/VoodooInput

# Apply shutdown/hot-unplug safety patch to VoodooInput
git -C external/VoodooInput apply ../../patches/voodooinput-terminate.patch
```

Build both kexts (and optionally the userspace `ptp_probe` diagnostic tool):

```bash
python3 build.py --with-probe
```

Outputs are generated under `build/`:
- `build/VoodooInput.kext`
- `build/VoodooUSBPTP.kext`
- `build/ptp_probe` (when `--with-probe` is passed)

## OpenCore Installation

1. Copy `build/VoodooInput.kext` and `build/VoodooUSBPTP.kext` into `EFI/OC/Kexts/`.
2. Add both to `Kernel → Add` in `config.plist` **after `Lilu.kext`**:
   - `VoodooInput.kext` (`Contents/MacOS/VoodooInput`)
   - `VoodooUSBPTP.kext` (`Contents/MacOS/VoodooUSBPTP`)
3. Reboot.

*(Optional: you can also install via AuxKC with `./scripts/install_auxkc.sh` and remove with `./scripts/install_auxkc.sh --uninstall`.)*

## Boot Arguments & Diagnostics

| Boot Argument | Effect |
| :--- | :--- |
| `-vusbptpoff` | Disable `VoodooUSBPTPDriver` trackpad matching (fallback to mouse mode) |
| `-hidfixoff` | Disable the Lilu `IOHIDDevice::willTerminate/didTerminate` panic guard |
| `-hidfixdbg` | Enable Lilu debug logging for the HID terminate hook |

Verify after reboot:

```bash
# Confirm kexts are loaded & direct IOUSBHostInterface driver attached
kmutil showloaded | grep -iE "VoodooUSBPTP|VoodooInput"
ioreg -r -c VoodooUSBPTPDriver -d 3 | grep "+-o "

# Confirm Lilu IOHIDDevice terminate hooks are active (routed: 1)
sysctl debug.vusbptp
```

## Recommended macOS Trackpad & Keyboard Settings

- **Trackpad**: Enable **Tap to click** (`System Settings → Trackpad → Point & Click`) and **Three-finger drag** (`System Settings → Accessibility → Pointer Control → Trackpad Options`). For bottom-hinged mechanical ClickPads without Force Touch, tap-to-click + three-finger drag yields the closest native MacBook feel.
- **Keyboard Modifier Keys**: Go to `System Settings → Keyboard → Keyboard Shortcuts → Modifier Keys`, select `USB KeyBoard`, and swap Option/Command (or Control/Command) to taste.

## Adding Other USB Precision Touchpads

1. Build and run `tools/ptp_probe.c` with your device's VID/PID to verify Feature Report IDs (`Input Mode`, `Surface/Button Switch`) and input report layout.
2. Add a new personality under `IOKitPersonalities` in `build.py` with `IOProviderClass = IOUSBHostInterface`, `IOProbeScore = 200000`, `idVendor`, `idProduct`, `bInterfaceNumber`, `bConfigurationValue`, `LogicalMaxX`, `LogicalMaxY`, `PhysicalMaxX`, and `PhysicalMaxY`.

## Credits & Third-Party Licenses

- [Acidanthera VoodooInput](https://github.com/acidanthera/VoodooInput) (BSD-3-Clause)
- [Acidanthera Lilu](https://github.com/acidanthera/Lilu) (BSD-3-Clause, `plugin_start.cpp` compiled into `VoodooUSBPTP.kext`)
- [Acidanthera MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) (APSL-2.0)
