#!/usr/bin/env python3
"""Build VoodooInput.kext and unified VoodooUSBPTP.kext (USB PTP + Consumer + Kernel HID + IOHIDTerminateFix).

Usage:
    python3 build.py [--sdk DIR] [--lilu DIR] [--voodooinput DIR] [--output DIR] [--with-probe]

Dependencies (passed via CLI flags, env vars, or placed under ./external/):
    - MacKernelSDK : --sdk / $MACKERNELSDK / ./external/MacKernelSDK
    - Lilu         : --lilu / $LILU / ./external/Lilu (or Lilu.kext DEBUG Contents/Resources)
    - VoodooInput  : --voodooinput / $VOODOOINPUT / ./VoodooInput or ./external/VoodooInput
"""
import argparse
import os
import plistlib
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent


def find_sdk(cli_path):
    candidates = []
    if cli_path:
        candidates.append(Path(cli_path))
    if os.environ.get("MACKERNELSDK"):
        candidates.append(Path(os.environ["MACKERNELSDK"]))
    candidates.extend([
        ROOT / "external/MacKernelSDK",
        ROOT / "MacKernelSDK",
    ])
    for p in candidates:
        p = p.expanduser().resolve()
        if (p / "Headers").is_dir() and (p / "Library/x86_64/libkmod.a").is_file():
            return p
    sys.exit(
        "MacKernelSDK not found. Clone https://github.com/acidanthera/MacKernelSDK to "
        "./external/MacKernelSDK, or pass --sdk / set $MACKERNELSDK."
    )


def find_lilu(cli_path):
    bases = []
    if cli_path:
        bases.append(Path(cli_path))
    if os.environ.get("LILU"):
        bases.append(Path(os.environ["LILU"]))
    bases.extend([
        ROOT / "external/Lilu",
        ROOT / "external/Lilu.kext",
        ROOT / "Lilu",
    ])
    for base in bases:
        base = base.expanduser().resolve()
        for d in (base / "Contents/Resources", base, base / "Lilu"):
            if (d / "Headers/kern_api.hpp").is_file() and (d / "Library/plugin_start.cpp").is_file():
                return d
    sys.exit(
        "Lilu SDK not found. Clone https://github.com/acidanthera/Lilu to "
        "./external/Lilu (or provide a DEBUG Lilu.kext), or pass --lilu / set $LILU."
    )


def find_voodooinput(cli_path):
    bases = []
    if cli_path:
        bases.append(Path(cli_path))
    if os.environ.get("VOODOOINPUT"):
        bases.append(Path(os.environ["VOODOOINPUT"]))
    bases.extend([
        ROOT / "VoodooInput",
        ROOT / "external/VoodooInput",
    ])
    for base in bases:
        base = base.expanduser().resolve()
        for d in (base / "VoodooInput", base):
            if (d / "VoodooInput.cpp").is_file() and (d / "VoodooInputMultitouch/VoodooInputMessages.h").is_file():
                return d
    sys.exit(
        "VoodooInput source not found. Clone https://github.com/acidanthera/VoodooInput to "
        "./VoodooInput (or ./external/VoodooInput), or pass --voodooinput / set $VOODOOINPUT."
    )


def run(cmd):
    print("+", " ".join(str(x) for x in cmd))
    subprocess.run([str(x) for x in cmd], check=True)


def build_kext(out_dir, obj_dir, sdk, common_flags, name, ident, ver, cpp_srcs, extra_flags, info_plist, gen_kmod_info=True):
    kobj = obj_dir / name
    kobj.mkdir(parents=True, exist_ok=True)
    bundle = out_dir / f"{name}.kext"
    if bundle.exists():
        shutil.rmtree(bundle)
    contents = bundle / "Contents"
    macos = contents / "MacOS"
    macos.mkdir(parents=True, exist_ok=True)

    objs = []
    for src in cpp_srcs:
        obj = kobj / (Path(src).stem + ".o")
        run(["xcrun", "clang++", "-std=c++17", *common_flags, *extra_flags, "-c", src, "-o", obj])
        objs.append(obj)

    if gen_kmod_info:
        info_c = kobj / f"{name}_kmod_info.c"
        info_c.write_text(
            "#include <mach/kmod.h>\n"
            "extern kern_return_t _start(kmod_info_t *, void *);\n"
            "extern kern_return_t _stop(kmod_info_t *, void *);\n"
            f'__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL({ident}, "{ver}", _start, _stop)\n'
            "__private_extern__ kmod_start_func_t *_realmain = 0;\n"
            "__private_extern__ kmod_stop_func_t *_antimain = 0;\n"
            "__private_extern__ int _kext_apple_cc = __APPLE_CC__;\n"
        )
        kmod_obj = kobj / f"{name}_kmod_info.o"
        run(["xcrun", "clang", *common_flags, "-c", info_c, "-o", kmod_obj])
        objs.append(kmod_obj)

    exe = macos / name
    run([
        "xcrun", "ld", "-arch", "x86_64", "-kext",
        "-undefined", "dynamic_lookup", "-no_fixup_chains",
        "-macos_version_min", "10.15",
        "-o", exe, *objs, sdk / "Library/x86_64/libkmod.a",
    ])
    run(["xcrun", "strip", "-S", exe])

    syms = subprocess.check_output(["xcrun", "nm", "-u", str(exe)], text=True)
    assert not any(x in syms for x in ["chkstk_darwin", "___memcpy_chk"]), f"userspace ABI imported in {name}"

    with open(contents / "Info.plist", "wb") as f:
        plistlib.dump(info_plist, f)

    run(["codesign", "-f", "-s", "-", bundle])
    print(f"==> Built {bundle}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sdk", help="Path to MacKernelSDK")
    parser.add_argument("--lilu", help="Path to Lilu source or DEBUG Lilu.kext")
    parser.add_argument("--voodooinput", help="Path to VoodooInput source checkout")
    parser.add_argument("--output", default=str(ROOT / "build"), help="Output directory (default: ./build)")
    parser.add_argument("--with-probe", action="store_true", help="Also build userspace tools/ptp_probe")
    args = parser.parse_args()

    sdk = find_sdk(args.sdk)
    lilu = find_lilu(args.lilu)
    vi_dir = find_voodooinput(args.voodooinput)
    out_dir = Path(args.output).expanduser().resolve()
    obj_dir = out_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    common_flags = [
        "-arch", "x86_64",
        "-O2", "-g",
        "-fapple-kext",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-stack-protector",
        "-fno-builtin",
        "-fno-asynchronous-unwind-tables",
        "-mno-red-zone",
        "-nostdinc",
        "-DKERNEL",
        "-DKERNEL_PRIVATE",
        "-DDRIVER_PRIVATE",
        "-D__APPLE__",
        "-D__MACH__",
        "-DAPPLE",
        "-DNeXT",
        "-mmacosx-version-min=10.15",
        "-fno-common",
        "-Wall",
        "-Wextra",
        "-Wno-unused-parameter",
        "-Wno-deprecated-declarations",
        f"-I{sdk / 'Headers'}",
    ]

    # 1. Build VoodooInput.kext
    vi_srcs = [
        vi_dir / "VoodooInput.cpp",
        vi_dir / "VoodooInputSimulator/VoodooInputSimulatorDevice.cpp",
        vi_dir / "VoodooInputSimulator/VoodooInputActuatorDevice.cpp",
        vi_dir / "Trackpoint/TrackpointDevice.cpp",
    ]
    vi_plist = {
        "CFBundleDevelopmentRegion": "en",
        "CFBundleExecutable": "VoodooInput",
        "CFBundleIdentifier": "me.kishorprins.VoodooInput",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": "VoodooInput",
        "CFBundlePackageType": "KEXT",
        "CFBundleShortVersionString": "1.1.6",
        "CFBundleVersion": "1.1.6",
        "IOKitPersonalities": {
            "Voodoo Input": {
                "CFBundleIdentifier": "me.kishorprins.VoodooInput",
                "IOClass": "VoodooInput",
                "IOProbeScore": 200,
                "IOPropertyMatch": {"VoodooInputSupported": True},
                "IOProviderClass": "IOService",
            }
        },
        "OSBundleLibraries": {
            "com.apple.iokit.IOHIDFamily": "2.0",
            "com.apple.kpi.iokit": "14.0",
            "com.apple.kpi.libkern": "14.0",
            "com.apple.kpi.mach": "13.0",
        },
        "OSBundleRequired": "Root",
    }
    build_kext(
        out_dir, obj_dir, sdk, common_flags,
        "VoodooInput", "me.kishorprins.VoodooInput", "1.1.6",
        vi_srcs, [f"-I{vi_dir}", f"-I{vi_dir / 'VoodooInputMultitouch'}"],
        vi_plist, gen_kmod_info=True,
    )

    # 2. Build unified VoodooUSBPTP.kext (USB PTP + Consumer Keys + Kernel HID + Lilu IOHIDTerminateFix)
    vp_dir = ROOT / "VoodooUSBPTP"
    vp_ver = "2.0.0"
    vp_ident = "org.voodoo.VoodooUSBPTP"
    vp_srcs = [
        vp_dir / "VoodooUSBPTP.cpp",
        vp_dir / "VoodooUSBPTPHIDFix.cpp",
        lilu / "Library/plugin_start.cpp",
    ]
    vp_flags = [
        f"-I{vp_dir}",
        f"-I{vi_dir}",
        f"-isystem{lilu}",
        "-DPRODUCT_NAME=VoodooUSBPTP",
        f"-DMODULE_VERSION={vp_ver}",
    ]
    vp_plist = {
        "CFBundleDevelopmentRegion": "en",
        "CFBundleExecutable": "VoodooUSBPTP",
        "CFBundleIdentifier": vp_ident,
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": "VoodooUSBPTP",
        "CFBundlePackageType": "KEXT",
        "CFBundleShortVersionString": vp_ver,
        "CFBundleVersion": vp_ver,
        "IOKitPersonalities": {
            "VoodooUSBPTP": {
                "CFBundleIdentifier": vp_ident,
                "IOClass": "VoodooUSBPTP",
                "IOMatchCategory": "VoodooUSBPTP",
                "IOProviderClass": "IOResources",
                "IOResourceMatch": "IOKit",
            },
            "H3C MegaBook 14 USB PTP": {
                "CFBundleIdentifier": vp_ident,
                "IOClass": "VoodooUSBPTPDriver",
                "IOProviderClass": "IOUSBHostInterface",
                "IOProbeScore": 200000,
                "idVendor": 7247,
                "idProduct": 134,
                "bInterfaceNumber": 1,
                "bConfigurationValue": 1,
                "LogicalMaxX": 1433,
                "LogicalMaxY": 716,
                "PhysicalMaxX": 10420,
                "PhysicalMaxY": 5220,
            },
            "USBHIDKernel_0_0": {
                "CFBundleIdentifier": "com.apple.driver.usb.IOUSBHostHIDDevice",
                "HIDDefaultBehavior": "",
                "IOClass": "IOUSBHostHIDDevice",
                "IOProbeScore": 100000,
                "IOProviderClass": "IOUSBHostInterface",
                "bInterfaceClass": 3,
                "bInterfaceSubClass": 0,
                "bInterfaceProtocol": 0,
            },
            "USBHIDKernel_1_0": {
                "CFBundleIdentifier": "com.apple.driver.usb.IOUSBHostHIDDevice",
                "HIDDefaultBehavior": "",
                "IOClass": "IOUSBHostHIDDevice",
                "IOProbeScore": 100000,
                "IOProviderClass": "IOUSBHostInterface",
                "bInterfaceClass": 3,
                "bInterfaceSubClass": 1,
                "bInterfaceProtocol": 0,
            },
            "USBHIDKernel_1_1": {
                "CFBundleIdentifier": "com.apple.driver.usb.IOUSBHostHIDDevice",
                "HIDDefaultBehavior": "",
                "IOClass": "IOUSBHostHIDDevice",
                "IOProbeScore": 100000,
                "IOProviderClass": "IOUSBHostInterface",
                "bInterfaceClass": 3,
                "bInterfaceSubClass": 1,
                "bInterfaceProtocol": 1,
            },
            "USBHIDKernel_1_2": {
                "CFBundleIdentifier": "com.apple.driver.usb.IOUSBHostHIDDevice",
                "HIDDefaultBehavior": "",
                "IOClass": "IOUSBHostHIDDevice",
                "IOProbeScore": 100000,
                "IOProviderClass": "IOUSBHostInterface",
                "bInterfaceClass": 3,
                "bInterfaceSubClass": 1,
                "bInterfaceProtocol": 2,
            },
            "HIDEventKernelKeyboard": {
                "CFBundleIdentifier": "com.apple.iokit.IOHIDFamily",
                "HIDDefaultBehavior": "",
                "IOClass": "IOHIDEventDriver",
                "IOProbeScore": 100,
                "IOProviderClass": "IOHIDInterface",
                "DeviceUsagePairs": [
                    {"DeviceUsagePage": 1, "DeviceUsage": 6},
                    {"DeviceUsagePage": 1, "DeviceUsage": 7},
                    {"DeviceUsagePage": 1, "DeviceUsage": 128},
                ],
            },
            "HIDEventKernelPointer": {
                "CFBundleIdentifier": "com.apple.iokit.IOHIDFamily",
                "HIDDefaultBehavior": "",
                "IOClass": "IOHIDEventDriver",
                "IOProbeScore": 100,
                "IOProviderClass": "IOHIDInterface",
                "DeviceUsagePairs": [
                    {"DeviceUsagePage": 1, "DeviceUsage": 1},
                    {"DeviceUsagePage": 1, "DeviceUsage": 2},
                    {"DeviceUsagePage": 12, "DeviceUsage": 1},
                ],
            },
        },
        "OSBundleLibraries": {
            "as.vit9696.Lilu": "1.2.0",
            "com.apple.driver.usb.IOUSBHostHIDDevice": "1.2",
            "com.apple.iokit.IOHIDFamily": "2.0",
            "com.apple.iokit.IOUSBHostFamily": "1.2",
            "com.apple.kpi.bsd": "10.0.0",
            "com.apple.kpi.dsep": "10.0.0",
            "com.apple.kpi.iokit": "10.0.0",
            "com.apple.kpi.libkern": "10.0.0",
            "com.apple.kpi.mach": "10.0.0",
            "com.apple.kpi.unsupported": "10.0.0",
        },
        "OSBundleRequired": "Root",
    }
    build_kext(
        out_dir, obj_dir, sdk, common_flags,
        "VoodooUSBPTP", vp_ident, vp_ver,
        vp_srcs, vp_flags, vp_plist, gen_kmod_info=False,
    )

    if args.with_probe:
        probe_bin = out_dir / "ptp_probe"
        run([
            "xcrun", "clang", "-Wall", "-Wextra", "-O2",
            ROOT / "tools/ptp_probe.c",
            "-framework", "IOKit", "-framework", "CoreFoundation",
            "-o", probe_bin,
        ])
        print(f"==> Built {probe_bin}")


if __name__ == "__main__":
    main()
