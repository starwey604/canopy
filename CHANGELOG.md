# Changelog

All notable changes to Canopy are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project
uses [Semantic Versioning](https://semver.org).

## [Unreleased]

## [0.1.0] - Unreleased

First public release.

### Workbench

- Bus monitor with per-ID and chronological views, filtering, decoding,
  details pane and CSV / candump `.log` export.
- Single-frame sending for CAN 2.0, CAN FD and CAN FD with BRS, with
  favorites and recent frames.
- Periodic TX tasks. Hardware-timed on WispCAN, host-timed elsewhere.
- **适配器** page: adapter identity and alias, bus health, error counters,
  overflow counters and firmware update with test boot and rollback.
- System, light and dark appearance; keyboard shortcuts; remembered
  connection and window size.

### Adapters

- WispCAN FD with gs_usb or WispNative firmware, including one-click USB
  mode switching.
- Generic gs_usb adapters such as candleLight.
- SLCAN serial adapters such as CANable, CANtact and USBtin, including
  CANable 2.0 CAN FD.
- Linux SocketCAN.

### Devices

- Damiao V1.3 (DM4310 and compatible): MIT, position-velocity, velocity and
  hybrid modes, register editor.
- DJI RoboMaster C610/M2006, C620/M3508 and GM6020, with host-side PID and
  MIT control at 1 kHz.
- LingKong (LK-Tech) protocol V2.36 / V2.40 motors.
- RobStride EL05, RS series and CyberGear.
- Passive discovery, bulk binding, waveform view and an emergency stop that
  disables every bound motor and stops all periodic tasks.

[Unreleased]: https://github.com/starwey604/canopy/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/starwey604/canopy/releases/tag/v0.1.0
