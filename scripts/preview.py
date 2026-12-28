"""Losslessly package the firmware's big-endian RGB565 framebuffer as PNG."""

import struct
import zlib
from pathlib import Path


def chunk(tag, data):
    return (
        struct.pack(">I", len(data))
        + tag
        + data
        + struct.pack(">I", zlib.crc32(tag + data))
    )


root = Path(__file__).resolve().parents[1]
out = root / "docs/previews"
out.mkdir(parents=True, exist_ok=True)
for scene in ("dark-used-both", "light-left-both", "dark-used-settings",
              "light-used-usb-off", "dark-used-page1", "light-used-page4",
              "light-used-sleep"):
    path = root / "build/host" / (scene + ".raw")
    raw = path.read_bytes()
    assert len(raw) == 240 * 320 * 2
    rgb = bytearray()
    for n, (v,) in enumerate(struct.iter_unpack(">H", raw)):
        if n % 240 == 0:
            rgb.append(0)
        rgb.extend(
            ((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
        )
    png = b"\x89PNG\r\n\x1a\n" + chunk(
        b"IHDR", struct.pack(">IIBBBBB", 240, 320, 8, 2, 0, 0, 0)
    )
    png += chunk(b"IDAT", zlib.compress(rgb, 9)) + chunk(b"IEND", b"")
    (out / (path.stem + ".png")).write_bytes(png)
