"""Verify every merged region and the minimal component selection."""

import hashlib
import json
import os
import re
import struct
import subprocess
import sys
from pathlib import Path
from uuid import UUID

if not __debug__:
    raise RuntimeError("Run with assertions enabled")


def check_strings(path):
    # Inspect printable runs without depending on host-specific strings options.
    email = re.compile(rb"[\w.+-]+@[\w.-]+\.[a-z]{2,}", re.I)
    absolute = re.compile(rb"(?:[a-z]:[\\/]|/)[\w.-]+[\\/][\w.-]+", re.I)
    for run in re.finditer(rb"[ -~]{4,}", path.read_bytes()):
        if email.search(run.group()) or absolute.search(run.group()):
            raise ValueError(f"{path.name} contains a path or email near byte {run.start()}")
    print(path.name, "strings: no build paths or emails")


def check_image(name, data):
    # esp_image_header_t is 24 bytes. Chip ID 5 denotes the ESP32-C3.
    assert len(data) >= 56 and data[0] == 0xE9, f"{name}: image magic"
    assert struct.unpack_from("<H", data, 12)[0] == 5, f"{name}: target"
    assert data[23] == 1, f"{name}: hash flag"
    assert hashlib.sha256(data[:-32]).digest() == data[-32:], f"{name}: embedded SHA-256"
    print(name, "ESP32-C3 header and embedded SHA-256 OK")


def check_descriptor(data):
    # esp_app_desc_t follows the image header and first segment header.
    magic, version, digest = struct.unpack_from("<I12x32s96x32s", data, 0x20)
    assert magic == 0xABCD5432, "descriptor magic"
    assert version.split(b"\0", 1)[0] == b"token_board_v3", "app version"
    assert digest == hashlib.sha256(Path("token_board.elf").read_bytes()).digest(), "ELF SHA-256"
    print("App descriptor, version and ELF SHA-256 OK")


full = Path(sys.argv[1] if len(sys.argv) > 1 else "tokenboard-full.bin").resolve()
os.chdir(full.parent)
image = full.read_bytes()
app = Path("tokenboard-app.bin")
project = json.loads(Path("project_description.json").read_text())
version = project["git_revision"]
assert re.match(r"^v?6\.1(?:\.|-|$)", version), version
assert project["target"] == "esp32c3"
assert project["project_version"] == "token_board_v3"
components = project["build_component_info"]
assert "dash_proto" in components and components["bt"]["sources"]
wifi = components["esp_wifi"]
assert wifi["type"] == "CONFIG_ONLY" and not wifi["sources"] and not wifi["file"]
config = set(Path("sdkconfig").read_text().splitlines())
for setting in ('IDF_TARGET="esp32c3"', "APP_REPRODUCIBLE_BUILD=y",
                "ESPTOOLPY_FLASHMODE_DIO=y", "ESPTOOLPY_FLASHFREQ_80M=y",
                "BT_ENABLED=y", "BT_NIMBLE_ENABLED=y", "BT_NIMBLE_MAX_CONNECTIONS=1",
                "BT_NIMBLE_ATT_PREFERRED_MTU=256", "ESP_CONSOLE_USB_SERIAL_JTAG=y",
                "ESPTOOLPY_FLASHSIZE_8MB=y", "ESP_DEFAULT_CPU_FREQ_MHZ=80"):
    assert "CONFIG_" + setting in config, setting
for disabled in ("VFS_SUPPORT_IO", "BT_NIMBLE_50_FEATURE_SUPPORT", "ESP_WIFI_ENABLED", "ESP_HOST_WIFI_ENABLED",
                 "ESP_SLEEP_GPIO_ENABLE_INTERNAL_RESISTORS"):
    assert "CONFIG_" + disabled + "=y" not in config, disabled
symbols = subprocess.check_output(["riscv32-esp-elf-nm", "token_board.elf"], text=True)
names = {line.split()[-1] for line in symbols.splitlines() if line.strip()}
assert {"nimble_port_init", "ble_gap_adv_start", "ble_gatts_notify_custom"} <= names
assert {"nvs_flash_init", "nvs_set_u8", "nvs_commit", "ble_hs_util_ensure_addr", "ble_hs_id_infer_auto"} <= names
assert {"usb_serial_jtag_driver_install", "usb_serial_jtag_read_bytes",
        "usb_serial_jtag_write_bytes", "usb_serial_jtag_is_connected"} <= names
print("Direct USB Serial/JTAG I/O linked, filesystem disabled")
print("NVS preferences and NimBLE address selection linked")
assert not {"esp_wifi_init", "esp_wifi_start", "ledc_set_duty_and_update"} & names
app_bytes = app.read_bytes()
assert len(app_bytes) <= 650_000, "Application exceeds size budget"
for number in range(3):
    uuid = UUID(f"f0707b0{number}-4b41-4e42-a401-546f6b656e42")
    assert uuid.bytes[::-1] in app_bytes, uuid
assert b"TokenBoard\x00" in app_bytes
print("TokenBoard and all three ATT UUIDs found in app binary")
print(f"ESP-IDF {version} ESP32-C3 80 MHz, NimBLE GATT + USB, MTU 256, max connections 1")
print("esp_wifi headers only, CONFIG_ESP_WIFI_ENABLED absent/disabled, no Wi-Fi init/start")
flash = json.loads(Path("flasher_args.json").read_text())
assert flash["flash_settings"]["flash_size"] == "8MB"
assert flash["flash_settings"]["flash_mode"] == "dio"
assert flash["flash_settings"]["flash_freq"] == "80m"
regions = sorted((int(addr, 0), path) for addr, path in flash["flash_files"].items())
assert regions == [(0, "bootloader/bootloader.bin"), (0x8000, "partition_table/partition-table.bin"),
                   (0x10000, "token_board.bin")]
end = 0
for offset, name in regions:
    data = Path(name).read_bytes()
    if offset in (0, 0x10000):
        check_image(name, data)
    if offset == 0x10000:
        check_descriptor(data)
    assert offset >= end and image[end:offset] == b"\xff" * (offset - end)
    end = offset + len(data)
    assert data and image[offset:end] == data
    print(f"0x{offset:05x} {name} {len(data)} bytes match")
assert end == len(image)
assert app_bytes == image[0x10000:], "App package differs from full image"
print("App package matches full image from 0x10000 to EOF")
table = Path(regions[1][1]).read_bytes()
parts = []
for pos in range(0, len(table), 32):
    magic, kind, subtype, addr, size, label = struct.unpack_from("<HBBII16s", table, pos)
    if magic == 0xEBEB:
        break
    assert magic == 0x50AA and addr + size <= 8 * 1024**2
    parts.append((label.rstrip(b"\x00").decode(), kind, subtype, addr, size))
assert parts == [("nvs", 1, 2, 0x9000, 0x6000), ("phy_init", 1, 1, 0xf000, 0x1000),
                 ("factory", 0, 0, 0x10000, 0x100000)]
free = parts[-1][3] + parts[-1][4] - end
assert free >= 0
print(f"Verified NVS, PHY, factory table, {free} bytes free in factory")
for line in Path("token_board.map").read_text().splitlines():
    if line.startswith(" .rtc_noinit.") and "main.c.obj" in line:
        print(line.strip())
        break
else:
    raise RuntimeError("RTC cache missing")

# Check the final RISC-V call targets, including the first draw after boot.
assembly = subprocess.check_output(
    ["riscv32-esp-elf-objdump", "-d", "--disassemble=screen_show", "token_board.elf"],
    text=True,
)
calls = [line.strip() for line in assembly.splitlines() if "<ledc_" in line]
print("screen_show:", *calls, sep="\n")
assert [line.split("<")[-1].rstrip(">") for line in calls] == [
    "ledc_set_duty",
    "ledc_update_duty",
], "Backlight must use the non-fade API"

for path in (full, app):
    check_strings(path)
