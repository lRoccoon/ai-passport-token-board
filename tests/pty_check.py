"""Run against a Linux pseudo-terminal and real pyserial, without touching a USB port."""

import os
import pty
import select
import subprocess
import threading
import time
from pathlib import Path
from types import SimpleNamespace as NS
from unittest.mock import patch

import passport_quota_daemon as daemon
import serial

binary = "build/host/host_console"
frame = Path("tests/fixtures/device.txt").read_bytes()
commands = [
    b"PING\r",
    b"STATUS",
    b"PAGE 4",
    b"BRIGHT 3",
    b"PAGE 5",
    b"BRIGHT 4",
    b"HELP",
    b"x" * 1024 + b"PING",
    b"PING\x00",
    frame,
    frame,
    b"PING",
]


def simulate(commands):
    return subprocess.check_output(
        [binary], input=b"\n".join(commands) + b"\n"
    ).splitlines()


out = simulate(commands)
assert out[0] == b"SYNC" and out[1] == out[2] and b"synced=0" in out[1]
assert b"page=4" in out[3] and out[3].endswith(b"screen=1") and out[4].endswith(b"screen=0")
assert out[5] == out[6] == out[8] == out[9] == b"ERR frame"
assert b"BRIGHT" in out[7]
assert out[10] == b"ACK seq=1 page=4 bat=80%" and b"seq=2" in out[11]
assert out[12] == b"PONG fw=token_board_v3 proto=3 usb=0 usb_hold=1 page=4 bat=80% mv=3990 synced=1 age_s=0 ble=0 autodim=1 screen=0"
print("Production C console commands, invalid input and ACK sequence passed")
master, slave = pty.openpty()
port = NS(vid=0x303A, pid=0x1001, device=os.ttyname(slave))
result = []
stop = threading.Event()


def run():
    result.append(daemon.run(NS(transport="usb", once=True, dry_run=False, interval=60, source_cmd=[], json_file=["tests/fixtures/snapshot.json"]), stop))


with (
    subprocess.Popen(
        [binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE
    ) as firmware,
    patch("serial.tools.list_ports.comports", return_value=[port]),
):
    thread = threading.Thread(target=run, daemon=True)
    thread.start()
    buf = b""
    while not buf.endswith(b"\n"):
        assert select.select([master], [], [], 3)[0]
        buf += os.read(master, 512)
    assert buf == Path("tests/fixtures/device.txt").read_bytes() + b"\n"
    assert firmware.stdout.readline() == b"SYNC\n"
    firmware.stdin.write(buf)
    firmware.stdin.close()
    ack = firmware.stdout.readline()
    assert ack == b"ACK seq=1 page=0 bat=80%\n"
    os.write(master, ack[:8])
    time.sleep(0.25)
    assert thread.is_alive()
    os.write(master, ack[8:])
    thread.join(2)
    assert result == [0]
os.close(master)
os.close(slave)
print(
    f"pyserial {serial.VERSION} Linux PTY passed, {len(buf)} bytes with LF, fragmented ACK, --once exit 0"
)

# Exercise the actual pyserial open hooks, intercept only the modem ioctl.
import fcntl
import struct
import termios

master, slave = pty.openpty()
port.device = os.ttyname(slave)
calls = []
original = fcntl.ioctl


def modem_ioctl(fd, op, arg, *rest):
    if op in (termios.TIOCMBIC, termios.TIOCMBIS):
        calls.append((op, struct.unpack("I", arg)[0]))
        return 0
    return original(fd, op, arg, *rest)


with (
    patch("serial.tools.list_ports.comports", return_value=[port]),
    patch.object(daemon.sys, "platform", "darwin"),
    patch.object(fcntl, "ioctl", side_effect=modem_ioctl),
):
    daemon.connect().close()
assert calls == [(termios.TIOCMBIC, termios.TIOCM_RTS | termios.TIOCM_DTR)], calls
os.close(master)
os.close(slave)
print("Darwin path via PTY + ioctl mock: single TIOCMBIC for RTS | DTR passed")
