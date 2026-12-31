# Canopy

[中文说明](README.zh-CN.md)

Canopy is a cross-platform CAN and CAN FD workbench built with GTKmm 4 and
C++23. It monitors bus traffic, sends single and periodic frames, controls
robotics actuators, and manages WispCAN FD adapters from one desktop window.

![Canopy bus monitor](docs/images/bus_light.png)

## Features

- **Bus monitor:** per-ID and chronological views, live filter, payload
  decoding, frame details pane, and CSV / candump `.log` export.
- **Transmit and scheduling:** single-frame editor for CAN 2.0, CAN FD, and
  CAN FD with BRS; favorites and recent history; periodic TX using adapter
  hardware timing on WispCAN or host software timing on other adapters.
- **Motor workbench:** passive discovery, bind and control cards, waveform
  plots, register editors, and a single emergency stop (**急停**) that
  disables every bound motor and stops all periodic tasks.
- **Adapter management:** identity, alias, LED locate, bus health (TEC/REC,
  overflow counters, isolated power status), USB mode switching, and signed
  firmware OTA with test-boot rollback on WispCAN FD.
- **Hardware-free demo:** optional virtual WispCAN FD and generic gs_usb
  adapters with simulated motors for trying the workbench and running tests.

![Canopy motor workbench](docs/images/devices_dark.png)

## Supported adapters

| Adapter | Platforms | CAN FD / BRS | Periodic TX | OTA & Diagnostics |
| --- | --- | --- | --- | --- |
| WispCAN FD (gs_usb) | Linux, Windows | Yes | Hardware-timed | Yes |
| WispCAN FD (WispNative) | Linux, Windows | Yes | Hardware-timed | Yes |
| Generic gs_usb (candleLight, etc.) | Linux, Windows | Adapter-dependent | Host-timed | No |
| SLCAN (CANable, CANtact, USBtin) | Linux, Windows | CANable 2.0 FD | Host-timed | No |
| Linux SocketCAN | Linux | Controller-dependent | Host-timed (or WispCAN IF1) | WispCAN IF1 only |

See [docs/adapters.md](docs/adapters.md) for driver setup, permissions, and
timing limits.

## Supported motors

| Family | Models | Modes | Docs |
| --- | --- | --- | --- |
| Damiao (V1.3) | DM4310 and compatible | MIT, position-velocity, velocity, hybrid | [damiao.md](docs/motors/damiao.md) |
| DJI RoboMaster | C610/M2006, C620/M3508, GM6020 | Direct, velocity, position, host 1 kHz MIT | [dji-robomaster.md](docs/motors/dji-robomaster.md) |
| LingKong (LK-Tech) | MS, MF, MHF, MG (V2.36 / V2.40) | Current / voltage, velocity, multi/single-turn position, incremental | [lingkong.md](docs/motors/lingkong.md) |
| RobStride | EL05, RS00–RS06, RS10P | MIT motion control, current, velocity, position CSP / PP | [robstride.md](docs/motors/robstride.md) |
| Xiaomi CyberGear | CyberGear micro actuator | MIT motion control, current, velocity, position | [cybergear.md](docs/motors/cybergear.md) |
| CubeMars | AK / AKE / AKH series (V2 / V3 / V4 CAN FD) | MIT, pos-speed, position, velocity, current, duty, brake | [cubemars.md](docs/motors/cubemars.md) |

Read [docs/safety.md](docs/safety.md) before enabling any physical motor.

## Quick start

Prebuilt binaries are not published yet. Build from source on Linux or
Windows by following [docs/building.md](docs/building.md), then launch
`Canopy`.

To explore the workbench without an adapter or motor, enable the virtual
adapters at configure time:

```sh
cmake -S . -B build -G Ninja -DCANOPY_ENABLE_VIRTUAL_ADAPTERS=ON
cmake --build build --target Canopy
./build/Canopy
```

Follow [docs/virtual-demo.md](docs/virtual-demo.md) for a walkthrough of the
virtual bus, motors, and simulated OTA.

## Documentation

User documentation is written in Chinese to match the application UI;
developer documentation is in English.

- [Documentation index](docs/README.md)
- [Getting started (中文)](docs/getting-started.md) · [Virtual demo (中文)](docs/virtual-demo.md)
- [Adapters and drivers (中文)](docs/adapters.md) · [Motor safety (中文)](docs/safety.md)
- [Building from source](docs/building.md) · [Session API](docs/session-api.md)
- [Architecture](docs/architecture.md) · [Adding a device family](docs/device-plugins.md)
- [wispcan-sdk](https://github.com/starwey604/wispcan-sdk) — standalone C++23, C11, and Python host SDK

## Contributing and license

See [CONTRIBUTING.md](CONTRIBUTING.md) for tests, headless screenshot capture,
and pull request guidelines, and [CHANGELOG.md](CHANGELOG.md) for release
history.

Canopy is licensed under the [ISC License](LICENSE).
