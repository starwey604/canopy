# Canopy 文档

Canopy 是基于 GTKmm 4 与 C++23 的跨平台 CAN 总线调试与电机控制工作台，支持 WispCAN FD、通用 gs_usb、SLCAN 串口及 Linux SocketCAN 适配器。

## 快速开始

| 文档 | 内容 |
| --- | --- |
| [快速上手](getting-started.md) | 构建安装、连接适配器、查看总线帧与发送第一帧 |
| [虚拟工作台演示](virtual-demo.md) | 无需硬件，在本地体验总线监测、虚拟电机与固件升级流程 |
| [适配器与驱动配置](adapters.md) | 支持的适配器能力矩阵、USB VID/PID、Linux/Windows 驱动与权限配置、**适配器** 页面说明 |
| [安全规范与急停](safety.md) | 默认失能原则、被动发现机制、**急停** 与 **全部停止** 行为、断连与升级保护 |

## 功能指南

| 文档 | 内容 |
| --- | --- |
| [总线监控](guides/bus-monitor.md) | **按 ID** 与 **时间流** 视图、过滤、暂停、**帧详情** 面板与右键操作 |
| [发送与周期任务](guides/sending.md) | 单次发送、常用收藏、最近记录与 8 槽位周期发送 |
| [导出记录](guides/export-trace.md) | 导出 CSV 表格与 candump `.log` 日志及字段格式说明 |
| [固件更新（OTA）](guides/firmware-update.md) | WispCAN 签名固件校验、上传、试运行确认与回滚 |
| [USB 模式切换](guides/usb-mode-switch.md) | WispCAN FD 在 gs_usb 与 WispNative 模式间切换及差异 |
| [外观、快捷键与配置文件](guides/settings.md) | 主题切换、语言项、键盘快捷键与 `settings.ini` 位置 |

## 电机控制

| 文档 | 内容 |
| --- | --- |
| [电机家族总览](motors/README.md) | 支持的电机家族、协议与安全提示 |
| [达妙 Damiao](motors/damiao.md) | V1.3 协议四模式控制、寄存器读写与 Flash 保存 |
| [DJI RoboMaster](motors/dji-robomaster.md) | C610/M2006、C620/M3508、GM6020 电流环/电压环与 OnePID / MIT 控制 |
| [翎控 LingKong](motors/lingkong.md) | MS / MF / MHF / MG 系列、V2.36 与 V2.40 协议自动探测与维护 |
| [灵足 RobStride](motors/robstride.md) | EL05 / RS 系列五种模式、参数表与主动上报 |
| [小米 CyberGear](motors/cybergear.md) | CyberGear 微电机四种模式、18 项参数表与维护 |
| [CubeMars](motors/cubemars.md) | AK / AKE / AKH 系列 V2 / V3 / V4 (CAN FD) 协议、7 种控制模式与 CAN 参数表 |

## 开发者文档

面向从源码构建、集成无界面会话或新增设备插件的开发者（英文）：

| 文档 | 内容 |
| --- | --- |
| [Building Canopy](building.md) | Linux 与 Windows 源码构建、依赖项、无 GUI 构建与 CMake 选项 |
| [Session API](session-api.md) | `canopy_core` 无界面会话 `CanopySession` 的监测、调度、电机控制与 OTA 接口 |
| [Architecture](architecture.md) | 核心与 UI 分层架构、传输后端与协议模块说明 |
| [Adding a Device Family](device-plugins.md) | 如何实现并注册新的内置设备驱动与 UI 插件 |
