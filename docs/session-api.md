# Session API

`canopy_core` exposes everything the workbench does — monitoring, periodic
TX, motor control and firmware updates — through `canopy::CanopySession`.
Use it to script a bench or to embed Canopy's device drivers in another
program. Link `canopy_core` and include
[canopy/session.h](../include/canopy/session.h).

## A hardware-free session

When the virtual backend is built (tests on, or
`CANOPY_ENABLE_VIRTUAL_ADAPTERS=ON`), inject the virtual transport:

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
`virtual://generic-gsusb` is a gs_usb adapter without Wisp extensions; use
it to exercise the host timer fallback.

[test_session_motors_and_ota.cpp](../tests/test_session_motors_and_ota.cpp)
is a complete example, including OTA cancellation at a deterministic chunk
boundary and shutdown.

## Safety contract

- Discovery is passive. It sends no probes.
- Enabling a motor, setting targets and starting periodic slots are explicit
  calls. Reconnecting restores neither motor commands nor periodic TX.
- `trigger_estop()` stops the scheduler and sends a disable to every bound
  motor. Check its return value and `snapshot().banner` for delivery
  failures.

## Monitoring

`set_notify_callback()` runs on the worker thread at most every 20 ms. Post a
wakeup to your UI loop there and read `snapshot()` on the UI thread.

`trace()` reads a separate 50,000-frame ring. To read incrementally, call
`trace_since(previous.trace_sequence, current)` with two snapshots from the
same `capture_epoch`. Reset the cursor to zero after a clear or a new
connection.

Frames transmitted by the adapter's own scheduler have no USB echo. Their
aggregate rows use per-slot completion deltas and the active mask, never
synthetic trace frames, and their timestamps mark the sampling time on the
bus timeline. Bus load is an estimate.

## Periodic TX

`configure_slot()` stores a configuration and stops that slot. Only
`control_slots(WISP_SCHED_START, mask)` starts it. On adapters without
hardware scheduling the session runs the same slots on a host timer.

## Bit timing

For gs_usb the snapshot reports the rates the adapter actually achieves. At
48 MHz a 5 Mbit/s request gives 4.8 Mbit/s (10 clock cycles per bit). Use an
exact common rate such as 4 Mbit/s when the peer requires it.

## Linux adapters

The default session also lists physical USB and SocketCAN adapters.
Configure SocketCAN bitrates and controller modes with the OS. When the
kernel owns interface 0, select the SocketCAN entry; Canopy can still reach
interface 1 directly by USB serial number without detaching the driver.

## Firmware updates

`start_ota(bytes, permanent, auto_stop_can)` checks the image before
stopping CAN. Explicit auto-stop on SocketCAN requires permission to bring
the link down. Follow `ota_phase` and `ota_written` in the snapshot and
abort during upload with `abort_ota()`. After a verified TEST boot, call
`confirm_ota()` to keep the image. Synthetic images are for the simulator
only.
