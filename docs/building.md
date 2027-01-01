# Building Canopy

This page covers source builds on Linux and Windows, the headless core-only
build and the CMake options.

## Dependencies

| Dependency | Version | Used by |
| --- | --- | --- |
| CMake, Ninja | CMake 3.25+ | all builds |
| C11 and C++23 compilers | GCC, Clang or MSVC 2022 with C11 atomics | all builds |
| libusb-1.0, nlohmann_json, threads | — | core |
| gtkmm-4.0, GTK 4, pkg-config, `glib-compile-resources` | gtkmm 4.10+, GTK 4.14+ | GUI only |
| [wispcan-sdk](https://github.com/starwey604/wispcan-sdk) | 0.1 | WispNative backend |
| [Astrial](https://github.com/starwey604/astrial) | 0.2.0, `usb` and `serial` components | physical USB and serial |
| [Wirelink](https://github.com/starwey604/wirelink) and [WLC](https://github.com/starwey604/wlc) | 1.0.0 | Wisp extension protocol |
| [OnePID](https://github.com/RoboMaster-DLMU-CONE/OnePID) | pinned commit, fetched by CMake | RoboMaster control loops |

### Sibling checkouts

By default CMake looks for the four first-party dependencies next to the
Canopy checkout:

```text
parent/
  canopy/
  wispcan-sdk/
  astrial/
  wirelink/
  wlc/target/release/wlc      # host compiler binary, or on PATH
```

Override any of them:

| Variable | Default |
| --- | --- |
| `CANOPY_WISPCAN_SDK_DIR` | `../wispcan-sdk` |
| `CANOPY_ASTRIAL_DIR` | `../astrial` |
| `CANOPY_WIRELINK_DIR` | `../wirelink` |
| `WIRELINK_WLC_EXECUTABLE` | `../wlc/target/{release,debug}/wlc`, then PATH |

If a directory does not exist, CMake falls back to an installed package found
through `CMAKE_PREFIX_PATH`: `wispcan`, `astrial` (with `usb` and `serial`),
and Wirelink 1.0 built with C++ bindings and USB control enabled.

For offline builds, pass `-DFETCHCONTENT_SOURCE_DIR_ONEPID=/path/to/OnePID`
with a checkout of the revision pinned in `CMakeLists.txt`.

## Linux

On Debian or Ubuntu:

```sh
sudo apt install build-essential cmake ninja-build pkg-config \
    libusb-1.0-0-dev nlohmann-json3-dev libgtkmm-4.0-dev libglib2.0-dev-bin
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/Canopy
```

For Clang, configure a fresh directory:
`CC=clang CXX=clang++ cmake -S . -B build-clang -G Ninja`.

USB permissions and SocketCAN setup are described in
[adapters.md](adapters.md).

## Windows

Use an x64 Visual Studio 2022 Developer PowerShell with Ninja and
`VCPKG_ROOT` set. Put the host `wlc.exe` on PATH if it is not a sibling build.

When no toolchain file is given, Canopy selects the vcpkg toolchain, the
overlay ports in `vcpkg/overlays` (GTK and libepoxy patches) and the LTCG
release triplet `x64-windows-canopy` from `vcpkg/triplets`. Install the
dependencies for that triplet first:

```powershell
& "$env:VCPKG_ROOT\vcpkg.exe" install gtkmm libusb nlohmann-json pkgconf `
    --triplet x64-windows-canopy --overlay-triplets=vcpkg/triplets --overlay-ports=vcpkg/overlays
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
.\build\Canopy.exe
```

To use the stock triplet instead, install with `--triplet x64-windows` and
configure with `-DVCPKG_TARGET_TRIPLET=x64-windows`.

Whole-program optimization needs a lot of compiler memory. If a full rebuild
fails with C1060 or C1002, build with fewer jobs (`-j 4`, or `-j 1` for the
final links).

On non-English MSVC installations, `cmake/MsvcShowIncludes.cmake` detects
the localized `/showIncludes` prefix so that Ninja tracks header
dependencies. If you change MSVC language packs, delete `CMakeCache.txt` and
configure again.

## Headless build

Omit GTK and its tools entirely. The result is `canopy_core` and the
non-GUI tests:

```sh
cmake -S . -B build-headless -G Ninja -DCANOPY_BUILD_GUI=OFF
cmake --build build-headless
ctest --test-dir build-headless --output-on-failure
```

## CMake options

| Option | Default | Effect |
| --- | --- | --- |
| `CANOPY_BUILD_GUI` | `ON` | Build the workbench and require GTK |
| `CANOPY_BUILD_TESTS` | `ON` | Build all tests |
| `CANOPY_BUILD_UI_TESTS` | `ON` | Build the GTK tests (needs GUI and tests) |
| `CANOPY_ENABLE_VIRTUAL_ADAPTERS` | `OFF` | Add **Virtual WispCAN FD (Demo)** and **Virtual Generic gs_usb** to the workbench |

Tests inject the virtual backend explicitly and do not need
`CANOPY_ENABLE_VIRTUAL_ADAPTERS`. With both tests and demo adapters off, the
virtual backend is not built.

Running the tests, including headless GTK tests and screenshot capture, is
covered in [CONTRIBUTING.md](../CONTRIBUTING.md#tests).
