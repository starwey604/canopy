# 适配器与驱动配置

本页汇总 Canopy 支持的 CAN 适配器类型、能力对比、USB VID/PID、各操作系统驱动与权限配置，以及 **适配器** 页面各项指标说明。

## 支持的适配器矩阵

| 适配器 / 后端 | 平台 | CAN FD / BRS | 定时发送 | OTA | 只听模式 | 说明 |
| --- | --- | --- | --- | --- | --- | --- |
| WispCAN FD（gs_usb 固件） | Linux / Windows | 支持 | 设备端定时（8 槽位） | 支持 | 支持 | 接口 0 为 gs_usb，接口 1 为 Wirelink 控制通道；Linux 下亦可经 SocketCAN 使用 |
| WispCAN FD（WispNative 固件） | Linux / Windows | 支持 | 设备端定时（8 槽位） | 支持 | 支持 | 512 B Bulk 传输，支持主机与设备硬件时间同步及延迟补偿显示 |
| 通用 gs_usb（candleLight 等） | Linux / Windows | 视固件能力 | 主机定时（8 槽位） | 不支持 | 支持 | 通过 libusb 访问，不支持 Wisp 扩展诊断与隔离电源监控 |
| SLCAN（CANable / CANtact / USBtin） | Linux / Windows | CANable 2.0 支持 | 主机定时（8 槽位） | 不支持 | 支持 | Lawicel 串口协议，不支持内部回环；发送回显由主机生成，非总线 ACK |
| Linux SocketCAN | Linux | 视内核驱动与硬件 | 若底层为 WispCAN gs_usb 且有序列号则设备端定时，否则主机定时 | 仅底层为 WispCAN gs_usb 时支持 | 由系统配置 | 枚举 `can*` 与 `vcan*` 网卡；波特率需提前由系统配置 |

> [!NOTE]
> SLCAN 的 CANable 2.0 原厂固件支持 2 Mbit/s 与 5 Mbit/s 数据段波特率；1 / 4 / 8 Mbit/s 预设需对应固件支持。SLCAN 采样点由适配器固件固定，界面中的采样点选项会自动禁用。

## USB VID / PID 参考

本节是 Canopy 文档中唯一列出 USB VID/PID 的位置。后续 WispCAN gs_usb 固件计划迁移至通用 gs_usb ID，如有变更将在此表统一更新。

| 设备类型 | VID | PID | 备注 |
| --- | --- | --- | --- |
| WispCAN FD（gs_usb 固件） | `0x2FE3` | `0x0002` | 接口 0：gs_usb；接口 1：Wirelink 控制通道 |
| WispCAN FD（WispNative 固件） | `0x2FE3` | `0x0003` | WispNative Bulk 接口与控制通道 |
| 通用 gs_usb（candleLight / CANable 等） | `0x1D50` | `0x606F` | 标准 gs_usb 固件 |
| 通用 gs_usb（pid.codes） | `0x1209` | `0x2323` / `0xCA01` | 兼容 gs_usb 的开源适配器 |
| CANable 2.0（SLCAN） | `0x16D0` | `0x117E` | 自动识别为支持 CAN FD 的 SLCAN 设备 |
| CANable（SLCAN） | `0xAD50` | `0x60C4` | 经典 CAN SLCAN |
| CANable slcan（通用 ID） | `0x1D50` | `0x606F` | 串口枚举时按 SLCAN 识别 |
| USBtin（SLCAN） | `0x04D8` | `0x0A0B` | 经典 CAN SLCAN |

调试器串口（如 DAPLink `0x0D28:0x0204`、CMSIS-DAP、ST-Link、J-Link）会在 SLCAN 扫描时自动排除。

## 操作系统驱动与权限配置

### Linux

1. **USB 权限（udev 规则）**：普通用户直接通过 libusb 访问 USB 适配器时，需配置 udev 规则（例如 `/etc/udev/rules.d/99-canopy.rules`）：

```udev
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="2fe3", ATTR{idProduct}=="0002", TAG+="uaccess"
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="2fe3", ATTR{idProduct}=="0003", TAG+="uaccess"
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="1d50", ATTR{idProduct}=="606f", TAG+="uaccess"
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="1209", ATTR{idProduct}=="2323", TAG+="uaccess"
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="1209", ATTR{idProduct}=="ca01", TAG+="uaccess"
```

保存后执行 `sudo udevadm control --reload-rules && sudo udevadm trigger`，重新插拔设备。使用 SLCAN 串口时，请将当前用户加入 `dialout`（或发行版对应的串口用户组）。

2. **SocketCAN 与内核驱动**：Canopy 不会主动卸载内核 `gs_usb` 驱动。若 Linux 内核已接管接口 0 并生成 `can0`，请在 Canopy 中选择 `SocketCAN · can0`；对于带序列号的 WispCAN FD，Canopy 会自动打开接口 1 提供诊断、设备端定时与 OTA 功能。配置网卡示例：

```sh
sudo ip link set can0 down
sudo ip link set can0 type can bitrate 1000000 dbitrate 5000000 fd on
sudo ip link set can0 up
```

通过 SocketCAN 执行 OTA 自动停用总线时，需要有权限将对应网卡置为 `down`，或提前手动执行 `sudo ip link set can0 down`。

### Windows

- **WispCAN FD**：固件包含 MS OS 2.0 / WinUSB 描述符，接入 Windows 后自动加载 WinUSB 驱动，无需手动安装。
- **通用 gs_usb 适配器**：若设备未自动绑定 WinUSB 驱动，可使用 Zadig 将对应 USB 接口的驱动替换为 WinUSB。
- **SLCAN 适配器**：作为标准 USB CDC 串口（`COMx`）识别，无需额外驱动。

## 适配器页面概览

连接适配器后，切换到 **适配器** 页面（或点击底栏健康状态按钮）可查看以下信息与控制项：

- **概览卡片**：显示设备名称、**固件** 版本与确认状态、**序列号**（支持一键复制）、**连接方式**、**总线速率**、**运行时间** 与 **主机吞吐**。支持 Wisp 扩展的设备提供 **别名** 编辑（最多 32 字节，点击 **保存** 持久化到设备）与 **闪灯寻线**（使适配器指示灯闪烁 3 秒，不发送任何 CAN 帧）。
- **总线健康**：实时显示控制器 **状态**（正常 / 错误告警 / 错误被动 / Bus-Off / 已停止）、**错误计数**（TEC / REC）、**接收溢出**（适配器侧与电脑主机侧丢帧计数）、**发送丢弃**（若固件上报）、**隔离电源**（`ISO_EN` 供电状态）、**延迟补偿**（CAN FD TDCV 值及换算纳秒数）与 **周期发送** 硬件统计。WispNative 模式下还显示 **时间同步** RMS 误差与 **重新同步** 按钮。
- **固件**：仅支持 Wisp 扩展 OTA 的适配器显示，用于切换 USB 模式与执行固件更新，详见 [固件更新（OTA）](guides/firmware-update.md) 与 [USB 模式切换](guides/usb-mode-switch.md)。
