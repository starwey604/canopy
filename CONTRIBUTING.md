# Contributing to Canopy

Bug reports, adapter and motor compatibility reports, and pull requests are
welcome.

## Reporting a problem

Include:

- Canopy version (shown in the footer and in **关于**) and OS.
- Adapter model and firmware version (the **适配器** page shows both for
  WispCAN).
- Motor model and firmware, if a device card is involved.
- Steps to reproduce. A candump `.log` export (Ctrl+S) is often the fastest
  way to show what was on the bus.

## Building

See [docs/building.md](docs/building.md). For a hardware-free workbench,
configure with `-DCANOPY_ENABLE_VIRTUAL_ADAPTERS=ON`.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

| Test | Covers |
| --- | --- |
| `smoke` | Wirelink EP0 host/device pairs over injected transfers |
| `test_gs_usb_and_virtual`, `test_slcan`, `test_wisp_ext_rpc`, `test_astrial_adapter` | Backends and transports |
| `test_session_motors_and_ota`, `test_telemetry` | Session, scheduling, OTA |
| `test_damiao_v13`, `test_dji_rm`, `test_lingkong`, `test_robstride`, `test_device_plugins` | Device codecs and drivers |
| `ui`, `test_ui_*` | GTK workbench, dialogs, device cards |

The GTK tests exit with code 77 (skipped) when no display is available. They
find widgets by name (`set_name`), not by visible text, so give every new
interactive widget a stable name. Preferences are written to a scratch
directory under the test working directory, never to your real settings.

### Headless GTK tests and screenshots

On Linux, run the GTK tests on a Broadway display. Setting
`CANOPY_TEST_SCREENSHOT_DIR` also captures the light and dark bus view,
motor cards and the adapter page as PNG files; the images in `docs/images/`
come from this run.

```sh
gtk4-broadwayd -a 127.0.0.1 :7 &
server=$!
GDK_BACKEND=broadway BROADWAY_DISPLAY=:7 CANOPY_TEST_SCREENSHOT_DIR="$PWD/build/screens" \
    ctest --test-dir build -R '^(ui|test_ui_.*)$' --output-on-failure
kill "$server"
```

## Pull requests

- Keep changes focused; one feature or fix per pull request.
- Add or update tests. UI changes should keep the GTK tests passing.
- User-visible changes go in [CHANGELOG.md](CHANGELOG.md) under
  *Unreleased*, and in the matching page under `docs/`.
- Commit messages follow
  [Conventional Commits](https://www.conventionalcommits.org), e.g.
  `fix(slcan): handle partial frames`.
- New device families: see [docs/device-plugins.md](docs/device-plugins.md).

## UI text

The interface is in Chinese. Keep labels short and literal, without
parenthetical explanations; put details in tooltips or the docs.

## License

By contributing, you agree that your contributions are licensed under the
[ISC License](LICENSE).
