# AI Passport Token Board v3

Turn a **FoloToy AI Passport STANDARD** into a desk display for usage, resets and remaining budget. A Python process on your computer reads snapshots and sends them over Bluetooth Low Energy or USB. The board has one overview and four detail pages. It runs without Wi-Fi.

This is unofficial community firmware for the **ESP32-C3, 8 MB flash, 240 × 320 ST7789P3** board with three buttons. Check the [board wiring and display setup](firmware/token_board/main/board.c) before flashing another revision. FoloToy and the brands represented by the icons do not endorse this project.

| Used · dark | Remaining · light | Window detail | Budget detail |
| --- | --- | --- | --- |
| ![Dark overview](docs/previews/dark-used-both.png) | ![Light overview](docs/previews/light-left-both.png) | ![Four usage windows](docs/previews/dark-used-page1.png) | ![Monthly budget](docs/previews/light-used-page4.png) |

The screenshots come from the firmware renderer and a [fictional snapshot](tests/fixtures/snapshot.json). The white or dark tick marks the ideal pace through each window. FAST and SLOW show the difference in percentage points. Switching to LEFT changes the bar direction while the risk color still tracks usage.

## Try it without a board

Run these commands from the checkout root with Python 3.11 or newer. The dry run uses the standard library and prints only the validation result and frame size.

```sh
python3 scripts/passport_quota_daemon.py --json-file tests/fixtures/snapshot.json --dry-run
python3 scripts/passport_quota_daemon.py --source-cmd "cat tests/fixtures/snapshot.json" --dry-run
TOKEN_BOARD_SOURCE_CMD="cat tests/fixtures/snapshot.json" python3 scripts/passport_quota_daemon.py --dry-run
TOKEN_BOARD_JSON_FILE="$PWD/tests/fixtures/snapshot.json" python3 scripts/passport_quota_daemon.py --dry-run
```

## Sync a board

On Linux or macOS, install the two transport dependencies in a virtual environment. Start with one transfer, then omit `--once` to keep syncing every 60 seconds. Replace the sample with your own snapshot for live updates. The demo uses **27 January 2026, 10:30 UTC+8**. A board with newer saved data acknowledges the sample without replacing that data, even after deep sleep.

```sh
python3 -m venv .venv
.venv/bin/python -m pip install "bleak>=0.19" pyserial
.venv/bin/python scripts/passport_quota_daemon.py --transport ble --once --json-file tests/fixtures/snapshot.json
.venv/bin/python scripts/passport_quota_daemon.py --transport usb --once --json-file tests/fixtures/snapshot.json
```

- BLE is the default. Sync discovers the service UUID and accepts optional `--ble-name TokenBoard` and `--ble-address` filters. Allow Bluetooth access when prompted. The board accepts one BLE connection.
- USB uses Serial/JTAG at 115200 baud and selects a matching device automatically. Connect only the intended board and close other serial monitors. Use `--transport auto` to try BLE first and fall back to USB.
- An adapter prints one JSON object to stdout. Sync splits `--source-cmd` into arguments and runs it without a shell. Put pipelines in your own executable script. Each command output or regular JSON file is limited to 1 MiB. All sources share a 35-second deadline.
- Repeat either source flag to merge sources. If **neither** flag is present, Sync reads both nonempty environment variables above. A launch service or signed app must pass those variables to the process. Use absolute paths in services and set `--interval` in seconds.

With `--once`, success requires a valid ACK within four seconds. Interruption, disconnection or timeout before acknowledgment fails the transfer. In a continuous session, repeated force requests during a transfer queue a single refresh. Use `--dry-run` separately for offline validation.

### Security & BLE scope

BLE v3 does not require pairing or enforce link encryption. Send only non-sensitive display data. Never include credentials in snapshots or adapter arguments. Nearby clients can write to GATT RX, including commands for brightness (`BRIGHT 0..2`), screen off (`BRIGHT 3`) and page selection (`PAGE 0..4`).

In shared spaces, set `--ble-address` to the intended board's address or platform identifier. A name can be shared by several boards. With no name or address filter, Sync scans for 10 seconds and refuses multiple matches with `BLE_AMBIGUOUS`. Address selection helps avoid mistakes but does not authenticate the device.

### macOS login agent

After creating the virtual environment, generate a per-user app wrapper and LaunchAgent. Use a stable checkout location and replace the fixture path with a live JSON file. The wrapper references the checkout and interpreter directly.

```sh
.venv/bin/python scripts/install_mac.py --log-dir "$HOME/Library/Logs/TokenBoard" \
  --transport ble --json-file "$PWD/tests/fixtures/snapshot.json"
launchctl bootstrap "gui/$(id -u)" "$HOME/Library/LaunchAgents/org.tokenboard.sync.plist"
```

The installer only writes files. It creates `~/Applications/TokenBoardSync.app` and an Aqua login agent with the same bundle identifier, defaulting to `org.tokenboard.sync`. It does not sign the wrapper. A custom reverse-domain identifier such as `--identifier org.example.board` creates `~/Applications/TokenBoardSync-org.example.board.app` and a separate login agent. Substitute that identifier in both launch commands. The installer checks the existing bundle and agent identifiers before writing. Use `--force` only if you intend to replace a conflicting installation.

Omit `--log-dir` to skip file logging. The agent uses KeepAlive, so the installer rejects `--once` and `--dry-run`. To stop it before changing settings, run

```sh
launchctl bootout "gui/$(id -u)/org.tokenboard.sync"
```

## Three buttons

| Button | Tap while browsing | Hold for 1 second |
| --- | --- | --- |
| UP | Previous page | Toggle always-on or override USB hold for this connection |
| DOWN | Next page | Request fresh data |
| OK | Cycle three brightness levels | Open settings |

In settings, tap UP or DOWN to move, tap OK to change a value or run an action, and hold OK to exit. Preferences and brightness persist in NVS. During the final five-second countdown a press cancels the timeout. With the screen off, press any key to wake and request a sync.

| Settings | USB policy | Sleep confirmation |
| --- | --- | --- |
| ![Settings menu](docs/previews/dark-used-settings.png) | ![USB HOLD disabled](docs/previews/light-used-usb-off.png) | ![Deep sleep prompt](docs/previews/light-used-sleep.png) |

| # | Setting | Action |
| --- | --- | --- |
| 1 | SYNC NOW | Ask the sender to refresh immediately |
| 2 | SHOW | USED or LEFT |
| 3 | WINDOW | BOTH, 7D (long) or 5H (short). A single available primary window stays visible |
| 4 | SYNC TIME | AGE, CLOCK or OFF in the footer |
| 5 | THEME | DARK or LIGHT |
| 6 | AUTO OFF | 30 seconds, 1 minute (default), 5 minutes or HOLD |
| 7 | USB HOLD | Keep the display on with a detected USB host (default ON) |
| 8 | SCREEN OFF | Turn off the display while keeping sync active |
| 9 | DEEP SLEEP | Within 10 seconds, hold OK for 2 seconds and release. UP or DOWN cancels. Press UP to wake from deep sleep |

**USB HOLD depends on a data host.** After 250 ms of stable USB host detection the board can wake the screen and show HOLD+, even during BLE sync. Unplugging restores the saved idle policy. A wall charger or charge-only cable can power the board without host traffic. Select AUTO OFF → HOLD for that setup. SCREEN OFF still works while connected.

## Snapshot and wire protocol

Use the [JSON schema](schema/snapshot.v1.json) and [encoder](scripts/snapshot.py) as the contract. This minimal snapshot describes a single weekly usage window.

```json
{
  "schema": "tokenboard.snapshot/v1",
  "t": 1769481000,
  "tz": 480,
  "cards": [{
    "id": "demo", "sampled_at": 1769481000, "ok": true,
    "title": "NOVA", "sub": "Weekly plan", "icon": "generic",
    "windows": [{
      "role": "long", "label": "7D", "pct_x10": 775,
      "reset": 1769740200, "span_s": 604800, "sampled_at": 1769481000
    }]
  }]
}
```

- Write numeric fields as **strict JSON integers**. Sync rejects decimal and exponent forms such as `1.0` and `1e0`, even though JSON Schema treats integral values as integers.
- Use Unix seconds for timestamps and minutes east of UTC for `tz`. Supply a fresh `t` when data changes. Sync keeps up to four card IDs and merges each card and its windows independently by `sampled_at`. A successful card takes windows only from successful instances of the same ID.
- Each card has up to four windows with roles `short`, `long` or `extra`. Extra windows are keyed by label. Use printable ASCII for display strings. A successful card needs a window, a money summary or a route.
- `pct_x10` is tenths of a percent (775 means 77.5% used). Amounts use cents, `days` counts days and `mtok_x10` counts tenths of a million tokens.
- Sync sends `DASH3 ` followed by compact JSON and LF, at most 1024 bytes including LF. The [sample wire frame](tests/fixtures/device.txt) omits the final LF. The board replies with `ACK seq=… page=… bat=…%` for a valid frame, including a cached one. Only a newer timestamp with a successful card replaces the display. Invalid input yields `ERR frame`.
- Over BLE, subscribe to TX before writing RX in chunks. See [service identifiers and chunk sizing](scripts/passport_quota_daemon.py). Over USB, try `PING`, `STATUS` or `HELP`. The board can request `SYNC` or `SYNC FORCE`.

## Build and flash

Use an activated **ESP-IDF v6.1.1** environment with ESP32-C3 tools, Bash and GNU coreutils. The [build script](scripts/build.sh) uses `IDF_PATH` or finds `idf.py` on PATH. Set `PYTHON` to select the interpreter. From the project root run

```sh
./scripts/build.sh build
python3 scripts/verify_build.py build/tokenboard-full.bin
(cd build && sha256sum -c SHA256SUMS)
```

The build runs the verifier automatically. It checks the firmware configuration, linked drivers, backlight calls, partition table, image headers, embedded SHA-256 digests and the app descriptor against the ELF file. The [CI workflow](.github/workflows/ci.yml) uses the official ESP-IDF container. The [release workflow](.github/workflows/release.yml) requires CI, checks that the remote tag still points to the tested commit and publishes both images, SHA256SUMS, LICENSE and THIRD_PARTY.md for tags matching `v*`.

**Choose only one image.** Back up any original firmware and data first. Stop Sync, connect via a data cable, and substitute your board's serial port for `PORT`. Run the appropriate command from the directory containing the verified binaries with esptool v5.

| Use | Command | Effect |
| --- | --- | --- |
| First install | `esptool --chip esp32c3 --port PORT write-flash 0x0 tokenboard-full.bin` | Writes bootloader, partition table and app. Overwrites NVS |
| Upgrade with the same partition layout | `esptool --chip esp32c3 --port PORT write-flash 0x10000 tokenboard-app.bin` | Replaces the factory app and preserves NVS |

The upgrade assumes a compatible bootloader and a 1 MiB factory partition starting at `0x10000`. Do not erase flash before an upgrade. After reboot, check that `PING` reports `fw=token_board_v3 proto=3` and send the sample once.

## Host tests

On Linux with a C11 compiler and the virtual environment above, run

```sh
PYTHON="$PWD/.venv/bin/python" ./scripts/test.sh
SANITIZE=1 PYTHON="$PWD/.venv/bin/python" ./scripts/test.sh
```

The suite checks rendering bounds and overlaps, button timing, power policy, NVS, BLE mocks, serial framing and a real pseudo-terminal. It regenerates the seven PNGs in [docs/previews](docs/previews/) from the C framebuffer. Use GitHub noreply addresses for commits.

## 中文速览

本项目是 FoloToy AI Passport STANDARD 的非官方社区固件。电脑负责读取快照并通过蓝牙或 USB 发送，示例数据全部虚构。可先运行上面的 `--dry-run` 离线验证。

上下键翻页，短按 OK 切换亮度，长按 OK 一秒进入或退出设置。长按下键刷新，长按上键切换常亮。纯充电头无法提供 USB 主机信号，需常亮时选 AUTO OFF → HOLD。深睡确认时长按 OK 两秒再松开，按上键唤醒。

首次安装把整包写到 `0x0`，会覆盖 NVS。同分区布局升级只把应用包写到 `0x10000`，不要全片擦除。刷写前核对机型、备份并校验 SHA256SUMS。

## License

[MIT](LICENSE). See [third-party notices](THIRD_PARTY.md) for the icons, display initialization, redrawn font and upstream licenses.
