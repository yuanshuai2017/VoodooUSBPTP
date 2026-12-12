# VoodooUSBPTP

[English](README.md) | **简体中文**

基于 `VoodooInput` 和 `Lilu` 构建的 macOS 原生 **USB 精确式触控板（USB-PTP）** 与 HID 内核驱动。

最初面向 **H3C MegaBook 14**（Intel Core Ultra 200V / Lunar Lake，磁吸分体键盘 `0x1c4f:0x0086`，**macOS 26.7.3 Tahoe**）开发并完成实机验证，同时支持通过修改 `Info.plist` 快速适配其他 USB-PTP 触控板。

## 核心特性

- **原生 macOS 多指触控板（`VoodooUSBPTPDriver` + `VoodooInput`）**
  - **直连 `IOUSBHostInterface` 架构（v2.0.0+）**：直接挂载到 USB 接口 1（`IOUSBHostInterface` + `IOUSBHostPipe`），彻底绕过 `IOUSBHostHIDDevice` 在读取 364 字节 EP0 HID 报告描述符时容易超时（`1550 ms`）从而导致磁吸抖动重连后接口 1 孤立无驱动的问题。
  - 在触控板接口上禁用 USB 空闲挂起（`setIdlePolicy(0)`），通过 USB HID Class `SET_REPORT` 将固件从兼容鼠标模式（`Report ID 0x09`）切换至 Windows 精确式触控板模式（`Feature Report 0x07 = 0x03`、`0x08 = 0x03`），并在 Interrupt IN 管道上提供异步 STALL/断流恢复机制。
  - 以 125 Hz 频率实时向 `VoodooInput.kext` 转发 4 指并发多点触控（`Report ID 0x03`）、物理 ClickPad 按压状态及硬件掌托防误触（`Confidence == 0` → `kMT2FingerTypePalm`）。
  - 纯 `IOService` 实现（不继承私有类 `IOHIDEventDriver`），避免随 macOS 升级触发 ABI 不兼容崩溃。
  - 系统睡眠唤醒或固件意外退回鼠标模式时自动重切 PTP 模式，并内置 5 级退避重试（`150/300/500/800/1200 ms`）抵御磁吸 Pogo Pin 瞬断抖动，物理拔出时立即安全中止重试。
- **顶排 Consumer 功能键透传（`VoodooUSBPTPConsumerHID`）**
  - 通过轻量级 `IOHIDDevice` 原生转发 `Report ID 0x02`（静音 `0x00E2`、音量减/加 `0x00EA`/`0x00E9`、上一曲/播放暂停/下一曲 `0x00B6`/`0x00CD`/`0x00B5`、屏幕亮度减/加 `0x0070`/`0x006F`），直接触发 macOS 系统原生响应与 HUD。
- **纯内核 USB HID 路由（`Info.plist`）**
  - 将普通 USB HID 接口（`bInterfaceClass = 3`）统一路由至苹果内置内核驱动 `IOUSBHostHIDDevice` + `IOHIDEventDriver`，规避 DriverKit（`AppleUserHIDDrivers`）在关机或重启时卡死的问题。
- **macOS 26 `IOHIDDevice` 关机/拔插 Panic 根治（`VoodooUSBPTPHIDFix`，内置 Lilu 插件）**
  - 通过 Lilu 动态钩住 `IOHIDDevice::willTerminate` 与 `IOHIDDevice::didTerminate`，拦截 macOS 26 中因 `this->_reserved == NULL`（`CR2 = 0x48`）导致的关机或 USB 热拔插内核崩溃。
  - 提供实时状态诊断节点 `sysctl debug.vusbptp`。

## 已支持设备

| 设备 | VID:PID | 接口 | 分辨率 / 物理尺寸 |
| :--- | :--- | :--- | :--- |
| H3C MegaBook 14 磁吸键盘（SiGma Micro） | `0x1c4f:0x0086` | `MI_01`（`bInterfaceNumber=1, bConfigurationValue=1`） | `1433 × 716`（`104.20 mm × 52.20 mm`，125 Hz，4 指） |

## 目录结构

```text
.
├── VoodooUSBPTP/
│   ├── VoodooUSBPTP.hpp        # 驱动、Nub 与 Consumer HID 类声明
│   ├── VoodooUSBPTP.cpp        # 纯 IOService 直连 USB-PTP 解析器 + VoodooInput 桥接
│   └── VoodooUSBPTPHIDFix.cpp  # 修复 macOS 26 IOHIDDevice 销毁空指针 Panic 的 Lilu 补丁
├── patches/
│   └── voodooinput-terminate.patch  # VoodooInput::stop() 关机/热拔插安全补丁
├── tools/
│   └── ptp_probe.c             # 用户态 IOHIDManager 报文抓取诊断工具
├── scripts/
│   └── install_auxkc.sh        # 可选的 /Library/Extensions + AuxKC 安装脚本
├── build.py                    # 独立 clang++ 构建脚本（无需安装完整 Xcode.app）
├── README.md                   # 英文说明文档
├── README_CN.md                # 中文说明文档
└── LICENSE
```

## 编译环境与构建方法

仅需 Xcode Command Line Tools（`clang++`、`ld`、`codesign`）与 Python 3，无需安装完整的 `Xcode.app`。

先将外部 SDK/源码克隆到 `./external/`（也可通过 `--sdk` / `--lilu` / `--voodooinput` 参数或环境变量 `MACKERNELSDK` / `LILU` / `VOODOOINPUT` 指定路径）：

```bash
mkdir -p external
git clone --depth 1 https://github.com/acidanthera/MacKernelSDK.git external/MacKernelSDK
git clone --depth 1 https://github.com/acidanthera/Lilu.git external/Lilu
git clone --depth 1 https://github.com/acidanthera/VoodooInput.git external/VoodooInput

# 为 VoodooInput 应用关机/热拔插安全补丁
git -C external/VoodooInput apply ../../patches/voodooinput-terminate.patch
```

编译两个内核驱动（以及可选的用户态 `ptp_probe` 诊断工具）：

```bash
python3 build.py --with-probe
```

编译产物位于 `build/` 目录：
- `build/VoodooInput.kext`
- `build/VoodooUSBPTP.kext`
- `build/ptp_probe`（传入 `--with-probe` 时生成）

## OpenCore 安装步骤

1. 将 `build/VoodooInput.kext` 和 `build/VoodooUSBPTP.kext` 复制到 `EFI/OC/Kexts/`。
2. 在 `EFI/OC/config.plist` 的 `Kernel → Add` 中启用这两个条目，且**顺序排在 `Lilu.kext` 之后**（推荐 `VoodooInput.kext` 在 `VoodooUSBPTP.kext` 之前）：
   - `VoodooInput.kext`（`Contents/MacOS/VoodooInput`）
   - `VoodooUSBPTP.kext`（`Contents/MacOS/VoodooUSBPTP`）
3. 如使用 `UTBMap.kext` / USB 定制，磁吸键盘所在内部端口（H3C MegaBook 14 为 `HS03`）请保持 `UsbConnector = 255`（Internal），避免系统启用 USB 空闲挂起导致固件反复断连。
4. 重启生效。

*（可选：也可使用 `./scripts/install_auxkc.sh` 通过 AuxKC 安装，并通过 `./scripts/install_auxkc.sh --uninstall` 卸载。）*

## 启动参数（Boot-Args）与状态验证

| 启动参数 | 作用 |
| :--- | :--- |
| `-vusbptpoff` | 禁用 `VoodooUSBPTPDriver` 触控板接管（退回普通鼠标模式） |
| `-hidfixoff` | 单独禁用内置 Lilu 的 `IOHIDDevice::willTerminate/didTerminate` 防护补丁 |
| `-hidfixdbg` | 开启 Lilu 钩子的调试日志输出 |

重启后可通过以下命令检查驱动是否正常运行：

```bash
# 确认 kext 已加载，且 VoodooUSBPTPDriver 直接挂载并附带子节点
kmutil showloaded | grep -iE "VoodooUSBPTP|VoodooInput"
ioreg -r -c VoodooUSBPTPDriver -d 3 | grep "+-o "

# 确认 Lilu IOHIDDevice 防护补丁已激活（routed: 1，err: 0）
sysctl debug.vusbptp
```

## 推荐的 macOS 触控板与键盘设置

- **触控板手势**：在「系统设置 → 触控板 → 光标与点按」开启 **轻点来点按**，并在「系统设置 → 辅助功能 → 指针控制 → 触控板选项」开启 **三指拖移**。对于无 Force Touch 压感、顶部铰链底部机械微动的 ClickPad，开启轻点点按与三指拖移可获得最接近原生 MacBook 的手感。
- **键盘修饰键**：在「系统设置 → 键盘 → 键盘快捷键 → 修饰键」选择 `USB KeyBoard`，可按个人习惯互换 Option/Command（或 Control/Command）。

## 适配其他 USB 精确式触控板

1. 使用目标设备的 VID/PID 编译并运行 `tools/ptp_probe.c`，确认 Feature Report ID（`Input Mode`、`Surface/Button Switch`）及触控报文格式。
2. 在 `build.py` 的 `IOKitPersonalities` 中新增匹配项，配置 `IOProviderClass = IOUSBHostInterface`、`IOProbeScore = 200000`、`idVendor`、`idProduct`、`bInterfaceNumber`、`bConfigurationValue`、`LogicalMaxX`、`LogicalMaxY`、`PhysicalMaxX` 与 `PhysicalMaxY`。

## 致谢与第三方开源协议

- [Acidanthera VoodooInput](https://github.com/acidanthera/VoodooInput)（BSD-3-Clause）
- [Acidanthera Lilu](https://github.com/acidanthera/Lilu)（BSD-3-Clause，`plugin_start.cpp` 已静态编译进 `VoodooUSBPTP.kext`）
- [Acidanthera MacKernelSDK](https://github.com/acidanthera/MacKernelSDK)（APSL-2.0）
