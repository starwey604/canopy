# Canopy

A standalone GTKmm 4 and C++23 workbench for CAN and WispCAN FD. The 0.1.0
C0 skeleton opens offline with Bus and Devices views. The counters and disabled
E-Stop are placeholders. Tests run in process, without a USB adapter or motor.

## Prerequisites

Use CMake 3.22+, Ninja, C11 and C++23 compilers, libusb-1.0, nlohmann_json
and threads. GUI builds also need gtkmm-4.0, pkg-config and
`glib-compile-resources`.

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
The GTK test skips with code 77 if no display is available. To exercise it in CI,
run `xvfb-run -a ctest --test-dir build --output-on-failure`.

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

All three build options default to ON. Set `CANOPY_BUILD_UI_TESTS=OFF` to keep
the GUI but omit its smoke test, or `CANOPY_BUILD_TESTS=OFF` to omit all tests.

## Architecture

- **canopy_core** exposes the version, USB identifiers, Wirelink C++ host and
  generated protocol. Interface 0 is gs_usb; interface 1 is Wirelink EP0.
- **canopy_wisp_protocol** generates both nodes from [wisp_ext.wl](protocols/wisp_ext.wl)
  (`CANOPY_WISP_EXT_SCHEMA`). Keep it byte-identical to WispCAN's
  `subsys/wisp_ext/wisp_ext.wl`. The C hooks share the codec archive so even a
  codec-only client can link it. After binding, attach one `WispDeviceHooks`
  per node and keep its handler alive through close. Serialize each node's
  owner operations; independent nodes can run concurrently.
- **canopy_wisp_ctrl_device** builds the real device-side EP0 state machine as
  portable C11. [test_smoke](tests/test_smoke.cpp) pairs it with injected USB
  transfers for two simultaneous host/device sessions.
- **canopy_ui** embeds the stylesheet, symbolic icons and
  [DM4310 profile](assets/profiles/damiao_dm4310.json) under `/org/wispcan/canopy`.
  Feedback offsets count from the most significant bit of byte 0, following
  the [Damiao frame layout](https://files.seeedstudio.com/products/Damiao/DM-J4310-en.pdf#page=9).
  Soft limits are workbench defaults, separate from the codec ranges.
