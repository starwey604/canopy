# Canopy

A standalone GTKmm 4 and C++23 workbench for CAN and WispCAN FD. Both the
workbench and the tests can run without a USB adapter or motor.

## Try the virtual workbench

Both demo adapters are off by default. Enable them at configure time, then
rebuild and launch Canopy:

```sh
cmake -S . -B build -DCANOPY_ENABLE_VIRTUAL_ADAPTERS=ON
cmake --build build --target Canopy
./build/Canopy
```

1. On **总线**, the empty table lists detected adapters. Click **连接** next to
   **Virtual WispCAN FD (Demo)**, or open **连接适配器** in the header for bitrate
   settings. Canopy remembers the last adapter and bitrate. **总线** starts in
   **按 ID** view. Right-click a row to fill the send pane, create a periodic task
   or add the sender as a device. Favorites and recent sends only fill fields;
   saving a periodic task does not start it.
2. In **设备**, add a passively discovered **达妙** motor. Click **使能** before
   moving the target. **急停** in the **设备** toolbar turns crimson when a motor
   is enabled; while any motor is enabled the same button also appears in the
   header on the other pages. It disables every bound motor and stops all
   periodic slots. On **总线**, use **全部停止** to stop slots alone.
   Neither discovery nor reconnection issues motion commands.
3. Open **适配器** (or click the bus health in the footer). On the virtual Wisp,
   choose **生成测试镜像** and **开始更新**. This stops CAN and periodic TX.
   After the TEST boot, click **保留此固件** to keep it.
4. Disconnect and choose **Virtual Generic gs_usb** to try host scheduling
   without Wisp extensions.

The header menu switches between system, light and dark appearance, exports
the trace as CSV or candump `.log`, and lists keyboard shortcuts (F1).
Preferences live in `canopy/settings.ini` under the user config directory;
set `CANOPY_CONFIG_DIR` to use another directory.

On either motor card, edit the numbers below the slider to change the drag
range for that mode, even while disabled. Press **Enter** or leave the field
to apply, or **Esc** to cancel. This sends no command and does not set a
safety limit. Typing a target outside the window expands it to show the target.

## Try Damiao V1.3

In **设备 → 添加设备 → 达妙**, enter the ESC and Master IDs. The virtual
pairs are `0x01/0x11`, `0x02/0x12` and `0x03/0x13`. The GUI reads the mode,
mapping limits and firmware on connection. While enabled it repeats the
target every millisecond. Switching between **MIT**, **位置速度**, **速度**
and **力位混控** disables the motor; check the target before enabling again.
PMAX and VMAX constrain MIT targets. The other modes transmit floating-point
position or velocity targets; **力位混控** still limits speed to 0–100 rad/s
and current to 0–100% of full scale.

Open **详情** for the waveform and register editor. **写入修改** changes RAM;
use **保存到 Flash** separately to retain settings across a virtual power cycle.
The editor displays TIMEOUT in milliseconds (20 ticks/ms). For CAN FD, match
the adapter to the motor's `can_br` data rate. Headless bindings remain
event-driven unless you specify `control_period_us`; send
`DamiaoSyncEssentials{}` explicitly to read the motor settings.

## Try a RoboMaster control loop

The same virtual bus hosts a C610/M2006 (#1), C620/M3508 (#2) and GM6020 (#1).
Select a mode on the card, then click **使能**. **速度** uses rad/s and
**位置** uses radians at the output shaft. **设零** sets the current angle to
zero. Direct drive accepts A or N·m, or signed counts or volts on GM6020
voltage drives (25000 = 24 V at nominal bus voltage).

New bindings and **恢复默认参数** set the output limit to 10 A (C610),
20 A (C620), 3 A (GM6020 current) or 25000 counts (GM6020 voltage).
Use **详情** to lower the output limit before enabling. The position bounds
set the default slider range for **位置** and **MIT**; enable **启用软位置限位**
to enforce them on targets.

**MIT** runs a host-side spring and damper at 1 kHz. Set position with the
slider, then adjust stiffness, damping, velocity and feedforward torque below.
Open **详情** to inspect the waveform, set gear ratio and torque constant,
or tune the two PID loops and safety limits. GM6020 voltage MIT estimates
voltage from winding resistance and rotor speed; use current mode for
closed-loop current control.

Feedback IDs 0x205–0x208 have two possible bindings. Choose the actual model;
bulk bind leaves these for manual selection.

For GM6020, click **电流环** or **电压环** on the card or choose the drive
in **详情 → 电机与机械配置**. This changes Canopy's command ID, not the
motor's firmware setting. Switching disarms the motor and restores the new
mode's PID defaults and output limit. Check the limit before re-enabling.

Factory GM6020s use voltage mode (0x1FF/0x2FF). Current mode (0x1FE/0x2FE)
requires firmware 1.0.11.2 or later and the current-loop switch enabled in
RoboMaster Assistant. If feedback continues but the motor doesn't respond
to current commands, the warning offers **切换至电压环**. The simulator
defaults to current mode.

Virtual telemetry defaults to 25 Hz for browsing. For fast multi-turn control
select **详情 → 虚拟总线反馈切换至 1 kHz** or call
`VirtualWispUsbDevice::set_telemetry_hz(1000)` as in `test_dji_rm`. Unwrapping
requires less than half a rotor turn between consecutive measurements.

## Connect a serial CAN adapter

Choose the **SLCAN** entry for a Lawicel-compatible CANable, CANtact or USBtin
serial port. CANable 2.0 supports CAN FD with or without BRS; use 2 or 5 Mbit/s
for the stock firmware. The 1, 4 and 8 Mbit/s data presets require compatible
firmware. Listen-only mode is available; sample points are fixed by the adapter.
Transmitted frames in Bus View are host echoes, not bus acknowledgements.

## Switch a WispCAN FD between USB modes

Connect the physical adapter and open **适配器**. Under **固件 → USB 模式**, click
**切换到 WispNative** or **切换到 gs_usb**. Canopy stops CAN and periodic TX, uploads a test image
and allows 20 seconds for MCUboot and USB re-enumeration. After the adapter
returns with the expected identity and version, click **保留此固件** to keep it.

By default the button uses `zephyr.signed.bin` from the sibling firmware tree
under `build_app_native/app/zephyr` or `build_app/app/zephyr`. To use your own
builds, set `WISPCAN_NATIVE_BIN` and `WISPCAN_GS_USB_BIN` to their file paths,
or place `wispcan_native.signed.bin` and `wispcan_gs_usb.signed.bin` in
`WISPCAN_FIRMWARE_DIR`. If the file is missing, select it manually, inspect
the version and CRC-32, then click **开始更新**.

In WispNative mode the footer reads **WispNative · 512 B Bulk**. The **适配器**
page shows the transmitter delay compensation and time-sync error; use **重新同步**
to sample again. Save an alias or use **闪灯寻线** to identify the adapter without
transmitting a CAN frame.

## Prerequisites

Use CMake 3.25+, Ninja, C11 and C++23 compilers, libusb-1.0, nlohmann_json
and threads. GUI builds also need gtkmm-4.0 (4.16+), pkg-config and
`glib-compile-resources`.

CMake fetches the pinned OnePID controller. For offline builds pass
`-DFETCHCONTENT_SOURCE_DIR_ONEPID=/path/to/OnePID` with a checkout of the
revision in `CMakeLists.txt`.

Canopy builds the WispNative v1 C++ SDK from `../wispcan-sdk` (override
`CANOPY_WISPCAN_SDK_DIR`), or uses an installed `wispcan` CMake package.

Use **Astrial v0.2.0** with USB support. CMake looks in `../astrial`;
set `-DCANOPY_ASTRIAL_DIR=/path/to/astrial` to use another checkout.
If the directory does not exist, CMake looks for an installed `astrial`
package with the `usb` and `serial` components via `CMAKE_PREFIX_PATH`.

Use Wirelink and WLC **v1.0.0**. CMake looks for the Wirelink checkout at
`../wirelink` and the host `wlc` binary under `../wlc/target/release`,
`../wlc/target/debug`, then on PATH. Override these with
`-DCANOPY_WIRELINK_DIR=...` and `-DWIRELINK_WLC_EXECUTABLE=...`.

Without a checkout, point `CMAKE_PREFIX_PATH` at an installed Wirelink 1.0
package built with C++ bindings and USB control enabled. Only this build uses
the three ISC-licensed device protocol files in [third_party/wirelink](third_party/wirelink/LICENSE);
the SDK does not install them.

## Linux

On Debian/Ubuntu, the development packages are `build-essential cmake ninja-build
pkg-config libusb-1.0-0-dev nlohmann-json3-dev libgtkmm-4.0-dev libglib2.0-dev-bin`.
From the repository root:

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/Canopy
```

For Clang, configure a fresh directory with `CC=clang CXX=clang++ cmake -S . -B build-clang -G Ninja`.
The GTK tests skip with code 77 without a display. Run them on Wayland/X11
or use Broadway for a headless display. UI tests find widgets by name
(`set_name`), not by visible text, and keep preferences in a scratch directory
under the test working directory. To capture the light/dark bus, motor cards
and the adapter page mid-upload as PNG files:

```sh
gtk4-broadwayd -a 127.0.0.1 :7 &
server=$!
GDK_BACKEND=broadway BROADWAY_DISPLAY=:7 CANOPY_TEST_SCREENSHOT_DIR="$PWD/build/screens" \
    ctest --test-dir build -R '^(ui|test_ui_workbench)$' --output-on-failure
kill "$server"
```

## Windows / vcpkg

Use an x64 Visual Studio 2022 Developer PowerShell with C11 atomics support,
Ninja and `VCPKG_ROOT` set. Canopy selects the vcpkg toolchain unless a toolchain
was supplied explicitly. Put the host `wlc.exe` on PATH if it is not a sibling build.

```powershell
& "$env:VCPKG_ROOT\vcpkg.exe" install gtkmm libusb nlohmann-json pkgconf --triplet x64-windows
$prefix = "$env:VCPKG_ROOT\installed\x64-windows"
$env:PATH = "$prefix\tools\pkgconf;$prefix\tools\glib;$prefix\bin;$env:PATH"
$env:PKG_CONFIG_PATH = "$prefix\lib\pkgconfig;$prefix\share\pkgconfig"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build
ctest --test-dir build --output-on-failure
.\build\Canopy.exe
```

## Headless build

Omit GTK and its tools entirely:

```sh
cmake -S . -B build-headless -G Ninja -DCANOPY_BUILD_GUI=OFF
cmake --build build-headless
ctest --test-dir build-headless --output-on-failure
```

## Build options

- `-DCANOPY_ENABLE_VIRTUAL_ADAPTERS=ON` (default `OFF`) adds **Virtual WispCAN FD (Demo)**
  and **Virtual Generic gs_usb** to the workbench and other default sessions.
- `-DCANOPY_BUILD_GUI=OFF` (default `ON`) omits the workbench and GTK dependencies.
- `-DCANOPY_BUILD_TESTS=OFF` (default `ON`) omits all tests.
- `-DCANOPY_BUILD_UI_TESTS=OFF` (default `ON`) omits just the GTK tests.

Tests use the virtual backend through explicit injection without enabling the
demo adapters in the workbench. Turning off both tests and demo adapters
excludes the virtual backend from the build.

## Using the session API

Link `canopy_core` and include [canopy/session.h](include/canopy/session.h).
When the virtual backend is built, inject the virtual transport for a
hardware-free session:

```cpp
auto usb = std::make_shared<canopy::VirtualUsbTransport>();
canopy::CanopySession session(usb);
if (session.connect("virtual://wispcan-fd", {.fd = true})) {
    // Poll snapshot().discovered_devices as passive feedback arrives.
    auto id = session.bind_motor("M1", canopy::DeviceProfile::dm4310(), 0x01, 0x11);
    // Binding leaves the motor disabled.
}
```

The three simulated DM4310s use TX IDs 1–3 and feedback IDs 0x11–0x13.
Discovery sends no probes. Enabling, setting targets and starting slots are
explicit actions; reconnecting restores neither motor commands nor periodic TX.
`trigger_estop()` stops the scheduler and sends a disable to every bound motor.
Check its return value and `snapshot().banner` for delivery failures.

- **Monitoring:** `set_notify_callback()` runs on the worker at most every
  20 ms. Post a UI wakeup there and read `snapshot()` on the UI thread.
  `trace()` reads the separate 50,000-frame ring. To read incrementally, call
  `trace_since(previous.trace_sequence, current)` with snapshots from the same
  `capture_epoch`; reset the cursor to zero after a clear or a new connection. MCU transmissions have no
  USB echo: their aggregate rows use per-slot completion deltas and the
  active mask, never synthetic trace frames. Their timestamps mark the
  sampling time on the bus timeline. Bus load is an estimate.
- **Scheduling:** `configure_slot()` stores a configuration but stops that
  slot. Only `control_slots(WISP_SCHED_START, mask)` starts it. The
  `virtual://generic-gsusb` adapter exercises the host timer fallback.
- **Timing:** For gs_usb, the snapshot reports the calculated rates.
  At 48 MHz a 5 Mbit/s request gives 4.8 Mbit/s (10 clock cycles per bit).
  Use an exact common rate such as 4 Mbit/s when the peer requires it.
- **Linux:** The default session also lists physical USB and SocketCAN
  adapters. Configure SocketCAN bitrates and controller modes in Linux.
  When the kernel owns interface 0, select the SocketCAN entry; Canopy can
  use interface 1 directly by USB serial without detaching the driver.
- **OTA:** `start_ota(bytes, permanent, auto_stop_can)` checks the image
  before stopping CAN. Explicit auto-stop on SocketCAN requires permission
  to bring the link down. Follow `ota_phase` and `ota_written`; abort during
  upload with `abort_ota()`. After a verified TEST boot, call `confirm_ota()`
  to keep it. Synthetic images are for the simulator only.

See [the session test](tests/test_session_motors_and_ota.cpp) for a complete
example, including cancellation at a deterministic chunk boundary and shutdown.

## Architecture

- **canopy_core** owns monitoring, scheduling, motor control and OTA.
  `GsUsbClient` and `WispExtClient` share the same USB handle for physical
  and simulated composite devices. Interface 0 is gs_usb; interface 1 is
  Wirelink EP0. The core embeds the DM4310 JSON at configure time.
- **Physical USB** runs through `astrial::usb 0.2.0`. `AstrialUsbTransport`
  uses one `BulkDevice` for gs_usb and composite EP0 control transfers.
  Multi-URB RX queues eight 512-byte reads in Astrial-owned buffers
  (DMA where supported). The host queue holds 4,096 packets and reports
  overflow in `snapshot().host_rx_drops`. With SocketCAN, a standalone
  `ControlDevice` claims only interface 1 for Wirelink EP0. Neither path
  detaches the kernel driver or enables Astrial auto-reconnect.
- **canopy_wisp_protocol** generates both nodes from [wisp_ext.wl](protocols/wisp_ext.wl)
  (`CANOPY_WISP_EXT_SCHEMA`). Keep it byte-identical to WispCAN's
  `subsys/wisp_ext/wisp_ext.wl`. The C hooks share the codec archive so even a
  codec-only client can link it. After binding, attach one `WispDeviceHooks`
  per node and keep its handler alive through close. Serialize each node's
  owner operations; independent nodes can run concurrently.
- **canopy_wisp_ctrl_device** (virtual backend only) builds the device-side EP0 state machine as
  portable C11. [test_smoke](tests/test_smoke.cpp) pairs it with injected USB
  transfers for two simultaneous host/device sessions.
- **canopy_ui** embeds the stylesheet, symbolic icons and
  [DM4310 profile](assets/profiles/damiao_dm4310.json) under `/org/wispcan/canopy`.
  Feedback offsets count from the most significant bit of byte 0, following
  the [Damiao frame layout](https://files.seeedstudio.com/products/Damiao/DM-J4310-en.pdf#page=9).
  Soft limits are workbench defaults, separate from the codec ranges.

### Add a device family

Start with [the Damiao plugin](src/devices/damiao/) or the smaller
[two-slot test controller](tests/test_device_plugins.cpp). Plugins are built
into Canopy; there is no shared-library ABI or runtime loader.

1. Define your bind config, command and immutable snapshot types. Implement
   [IDeviceFamily and IDeviceDriver](include/canopy/device_driver.h). Register
   the family in `src/devices/registry.cpp` and add its sources to CMake.
   Manual binds supply the typed config in a `std::any`; discovery binds
   supply the candidate's `shared_ptr<const void>` in that same envelope.
   A family owns both sides of this type-erasure boundary.
2. Claim every TX byte range used by a binding. Drivers contributing to
   one classic frame stage only their own bytes on **every** active tick;
   unused bytes start at zero each cycle. Return the desired interval in
   microseconds (zero when idle). The fastest driver sets the bus cadence.
   Handle a failed staging call; never silently omit a safe output.
3. Decode matching RX frames into driver state and reuse the supplied
   summary string. Probe passively: append only newly identified candidates
   with stable family-qualified keys. Mark alternative interpretations
   ambiguous so bulk binding won't choose one on the user's behalf.
4. Register a GTK bind form and card in `src/devices/ui_registry.cpp`.
   The card reads immutable snapshots, never the live driver. For offline
   testing, add an [IVirtualBusNode](include/canopy/virtual_bus_node.h) with
   `session.virtual_device()->add_node(...)`. All nodes see the same TX frame.
