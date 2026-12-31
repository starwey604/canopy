# Canopy

[English](README.md)

Canopy 是一款基于 GTKmm 4 和 C++23 构建的跨平台 CAN / CAN FD 调试工作台，集成总线监控、帧发送与周期调度、机器人电机控制，以及 WispCAN FD 适配器管理。

![Canopy 总线监控](docs/images/bus_light.png)

## 主要功能

- **总线监控**：支持 **按 ID** 与 **时间流** 两种视图，提供实时过滤、协议解析、帧详情面板，以及 CSV / candump `.log` 导出。
- **帧发送与周期调度**：支持 CAN 2.0、CAN FD 与 CAN FD + BRS 单次发送，支持收藏与最近发送记录；周期发送在 WispCAN 上使用设备端硬件定时，在其它适配器上自动回落为主机定时。
- **电机工作台**：被动发现总线电机、卡片式控制、实时波形与寄存器编辑；任一电机使能时，**急停** 按钮同步显示在顶栏，一键失能全部已绑定电机并停止所有周期任务。
- **适配器管理**：查看设备信息与总线健康（TEC/REC、溢出计数、隔离电源状态），支持别名保存、闪灯寻线、USB 模式切换与带试运行回滚的签名固件 OTA。
- **虚拟工作台**：可选启用虚拟 WispCAN FD 与通用 gs_usb 适配器，无需硬件即可体验总线监控、电机控制与固件升级流程。

![Canopy 电机工作台](docs/images/devices_dark.png)

## 支持的适配器

| 适配器 | 平台 | CAN FD / BRS | 周期发送 | OTA 与诊断 |
| --- | --- | --- | --- | --- |
| WispCAN FD（gs_usb 固件） | Linux、Windows | 支持 | 设备端硬件定时 | 支持 |
| WispCAN FD（WispNative 固件） | Linux、Windows | 支持 | 设备端硬件定时 | 支持 |
| 通用 gs_usb（candleLight 等） | Linux、Windows | 视适配器而定 | 主机定时 | 不支持 |
| SLCAN（CANable、CANtact、USBtin） | Linux、Windows | CANable 2.0 FD | 主机定时 | 不支持 |
| Linux SocketCAN | Linux | 视控制器而定 | 主机定时（WispCAN IF1 可用硬件定时） | 仅 WispCAN IF1 |

驱动配置、权限设置与采样率限制见 [docs/adapters.md](docs/adapters.md)。

## 支持的电机

| 品牌 / 协议 | 型号 | 控制模式 | 文档 |
| --- | --- | --- | --- |
| 达妙 Damiao（V1.3） | DM4310 及兼容型号 | MIT、位置速度、速度、力位混控 | [damiao.md](docs/motors/damiao.md) |
| 大疆 DJI RoboMaster | C610/M2006、C620/M3508、GM6020 | 直接驱动、速度、位置、主机 1 kHz MIT | [dji-robomaster.md](docs/motors/dji-robomaster.md) |
| 翎控 LingKong（LK-Tech） | MS、MF、MHF、MG（V2.36 / V2.40） | 电流 / 开环电压、速度、多圈 / 单圈位置、增量 | [lingkong.md](docs/motors/lingkong.md) |
| 灵足 RobStride | EL05、RS00–RS06、RS10P | 运控 MIT、电流、速度、位置 CSP / PP | [robstride.md](docs/motors/robstride.md) |
| 小米 CyberGear | CyberGear 微电机 | 运控 MIT、电流、速度、位置 | [cybergear.md](docs/motors/cybergear.md) |
| CubeMars | AK / AKE / AKH 系列（V2 / V3 / V4 CAN FD） | 运控 MIT、位置速度、位置、速度、电流、占空比、刹车 | [cubemars.md](docs/motors/cubemars.md) |

在实机使能任何电机前，请先阅读 [docs/safety.md](docs/safety.md)。

## 快速开始

目前暂未发布预编译安装包，请按 [docs/building.md](docs/building.md) 从源码构建后启动 `Canopy`。

若希望在没有适配器和电机的情况下试用界面，配置时开启虚拟适配器选项即可：

```sh
cmake -S . -B build -G Ninja -DCANOPY_ENABLE_VIRTUAL_ADAPTERS=ON
cmake --build build --target Canopy
./build/Canopy
```

完整体验流程见 [docs/virtual-demo.md](docs/virtual-demo.md)。

## 文档导航

- [文档总目录](docs/README.md)
- [快速开始](docs/getting-started.md) · [虚拟工作台体验](docs/virtual-demo.md)
- [适配器与驱动配置](docs/adapters.md) · [电机安全规范](docs/safety.md)
- [从源码构建（英文）](docs/building.md) · [Session API（英文）](docs/session-api.md)
- [软件架构（英文）](docs/architecture.md) · [新增设备家族（英文）](docs/device-plugins.md)
- [wispcan-sdk](https://github.com/starwey604/wispcan-sdk) — 独立的 C++23 / C11 / Python 上位机 SDK

## 参与贡献与许可证

测试运行、无头截图与提交规范见 [CONTRIBUTING.md](CONTRIBUTING.md)，版本变更见 [CHANGELOG.md](CHANGELOG.md)。

Canopy 基于 [ISC License](LICENSE) 开源。
