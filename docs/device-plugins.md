# Adding a device family

Device families are built into Canopy. There is no shared-library ABI or
runtime loader. Start from [the Damiao plugin](../src/devices/damiao/) or the
smaller [two-slot test controller](../tests/test_device_plugins.cpp).

## 1. Driver and family

Define your bind config, command and immutable snapshot types. Implement
[IDeviceFamily and IDeviceDriver](../include/canopy/device_driver.h),
register the family in `src/devices/registry.cpp` and add the sources to
CMake.

Manual binds pass the typed config in a `std::any`. Discovery binds pass the
candidate's `shared_ptr<const void>` in the same envelope. The family owns
both sides of this type-erasure boundary.

## 2. Transmit

Claim every TX byte range a binding uses. Drivers that share one classic
frame stage only their own bytes, on **every** active tick; unused bytes
start at zero each cycle.

Return the desired interval in microseconds, or zero when idle. The fastest
driver sets the bus cadence. Handle a failed staging call; never silently
omit a safe output.

## 3. Receive and discovery

Decode matching RX frames into driver state and reuse the supplied summary
string.

Probe passively. Append only newly identified candidates, with stable
family-qualified keys. Mark alternative interpretations of the same ID as
ambiguous so that bulk binding does not choose one on the user's behalf.

## 4. UI and simulation

Register a GTK bind form and card in `src/devices/ui_registry.cpp`. The card
reads immutable snapshots, never the live driver. Give interactive widgets a
name with `set_name()` so the UI tests can find them.

For offline testing, add an
[IVirtualBusNode](../include/canopy/virtual_bus_node.h) with
`session.virtual_device()->add_node(...)`. All nodes see every TX frame.

## Checklist for a pull request

- Unit tests for the codec and driver against a virtual node.
- A GTK test that binds the device, enables it and triggers 急停.
- A user page under `docs/motors/` with supported models, IDs, modes,
  units and limits.
