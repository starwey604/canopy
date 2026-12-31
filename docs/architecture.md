# Architecture

Canopy is split into a GTK-free core and a GTK workbench. Device families
are compiled-in plugins.

```mermaid
flowchart TD
    UI["canopy_ui (GTKmm 4)"] --> Core["canopy_core"]
    Core --> Gs["GsUsbClient"]
    Core --> Ext["WispExtClient (Wirelink EP0)"]
    Core --> Native["wispcan-sdk (WispNative)"]
    Core --> Slcan["SLCAN backend"]
    Core --> Sock["SocketCAN backend (Linux)"]
    Core --> Dev["Device plugins: Damiao, DJI RoboMaster, LingKong, RobStride"]
    Gs --> Astrial["astrial::usb"]
    Ext --> Astrial
```

## canopy_core

Owns monitoring, scheduling, motor control and OTA, and publishes immutable
snapshots to the UI (see [session-api.md](session-api.md)).

`GsUsbClient` and `WispExtClient` share one USB handle for both physical and
simulated composite devices. Interface 0 is gs_usb; interface 1 is the
Wirelink control channel over EP0. The core embeds the DM4310 profile at
configure time.

## Physical USB

Physical USB runs through `astrial::usb` 0.2.0. `AstrialUsbTransport` uses
one `BulkDevice` for gs_usb and the composite EP0 control transfers.
Multi-URB RX keeps eight 512-byte reads in flight in Astrial-owned buffers
(DMA where supported). The host queue holds 4,096 packets and reports
overflow in `snapshot().host_rx_drops`.

With SocketCAN, a standalone `ControlDevice` claims only interface 1 for
Wirelink. Neither path detaches the kernel driver or enables Astrial
auto-reconnect.

## canopy_wisp_protocol

Generates both protocol nodes from [wisp_ext.wl](../protocols/wisp_ext.wl)
(`CANOPY_WISP_EXT_SCHEMA`). Keep the file identical to
`protocols/wisp_ext.wl` in wispcan-sdk. The C hooks share the codec archive,
so a codec-only client can link it.

After binding, attach one `WispDeviceHooks` per node and keep its handler
alive until close. Serialize each node's owner operations; independent nodes
can run concurrently.

## canopy_wisp_ctrl_device

Built only with the virtual backend. It implements the device side of the
EP0 state machine in portable C11. [test_smoke](../tests/test_smoke.cpp)
pairs it with injected USB transfers to run two host/device sessions at once.

## canopy_ui

Embeds the stylesheet, symbolic icons, the application icon and the
[DM4310 profile](../assets/profiles/damiao_dm4310.json) as GResources under
`/org/wispcan/canopy`. Settings are stored with `Glib::KeyFile` in
`canopy/settings.ini` under the user config directory.

Feedback offsets in device profiles count from the most significant bit of
byte 0, following the
[Damiao frame layout](https://files.seeedstudio.com/products/Damiao/DM-J4310-en.pdf#page=9).
Soft limits are workbench defaults, separate from the codec ranges.

## Device plugins

Each family implements `IDeviceFamily` and `IDeviceDriver` and registers a
GTK bind form and card. See [device-plugins.md](device-plugins.md).
