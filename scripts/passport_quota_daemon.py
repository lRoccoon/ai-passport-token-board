#!/usr/bin/env python3
"""BLE and USB sender. Public snapshot transport."""

import argparse
import asyncio
import json
import os
import re
import selectors
import shlex
import signal
import stat
import subprocess
import sys
import threading
import time
from concurrent.futures import Future
from datetime import datetime
from pathlib import Path

from snapshot import validate, merge, encode

# Do not log arbitrary serial bytes or unrecognized fields.
ACK = re.compile(rb"ACK seq=([0-9]{1,10}) page=[0-4] bat=(?:-1|[0-9]{1,2}|100)%")
SOURCE_LIMIT = 1_048_576
SOURCE_TIMEOUT = 35
_INFLIGHT_LOCK = threading.Lock()
_INFLIGHT_READS = set()


def parse_ack(msg):
    match = ACK.fullmatch(msg)
    if match is None:
        return None
    seq = int(match[1])
    return seq if 1 <= seq <= 0xFFFFFFFF else None


def log(code):
    print(
        datetime.now().isoformat(timespec="seconds"), code, file=sys.stderr, flush=True
    )


def remaining(deadline):
    budget = deadline - time.monotonic()
    if budget <= 0:
        raise TimeoutError("Source deadline exceeded")
    return budget


def read_command(command, deadline):
    argv = shlex.split(command)
    remaining(deadline)
    with subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, start_new_session=True) as proc:
        try:
            data = bytearray()
            with selectors.DefaultSelector() as selector:
                selector.register(proc.stdout, selectors.EVENT_READ)
                while True:
                    if not selector.select(remaining(deadline)):
                        raise TimeoutError("Source command timed out")
                    chunk = os.read(proc.stdout.fileno(), min(65536, SOURCE_LIMIT + 1 - len(data)))
                    if not chunk:
                        break
                    data.extend(chunk)
                    if len(data) > SOURCE_LIMIT:
                        raise ValueError("Source output too large")
            if proc.wait(timeout=remaining(deadline)):
                raise ValueError("Source command failed")
            return data
        except BaseException:
            # Also stop children that inherited the adapter's stdout.
            if proc.returncode is None:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            raise


def read_snapshot(path):
    # O_NONBLOCK prevents a FIFO substituted between stat and open from hanging.
    if not stat.S_ISREG(os.stat(path).st_mode):
        raise ValueError("Expected a regular file")
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NONBLOCK), "rb") as src:
        info = os.fstat(src.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > SOURCE_LIMIT:
            raise ValueError("Invalid snapshot file")
        data = src.read(SOURCE_LIMIT + 1)
        if len(data) > SOURCE_LIMIT:
            raise ValueError("Snapshot grew beyond limit")
        return data


def read_file_until(path, deadline):
    # A stalled filesystem can block even stat(). Never join that read on exit.
    key = os.path.normcase(os.path.abspath(path))
    result = Future()

    def read_and_release():
        try:
            return read_snapshot(path)
        finally:
            with _INFLIGHT_LOCK:
                _INFLIGHT_READS.remove(key)

    def read():
        try:
            result.set_result(read_and_release())
        except Exception as error:
            result.set_exception(error)

    with _INFLIGHT_LOCK:
        if key in _INFLIGHT_READS:
            raise TimeoutError("Snapshot read already in progress")
        # Register before releasing the lock so even a fast reader cleans up safely.
        threading.Thread(target=read, daemon=True).start()
        _INFLIGHT_READS.add(key)
    return result.result(timeout=remaining(deadline))


def pull(args):
    sources = []
    deadline = time.monotonic() + SOURCE_TIMEOUT
    for kind, items in (("cmd", args.source_cmd), ("file", args.json_file)):
        for item in items:
            remaining(deadline)
            try:
                raw = read_command(item, deadline) if kind == "cmd" else read_file_until(item, deadline)
                remaining(deadline)
                data = json.loads(raw)
                validate(data)
                sources.append(data)
            except (TimeoutError, subprocess.TimeoutExpired) as error:
                raise TimeoutError("Source deadline exceeded") from error
            except Exception:
                log("SOURCE_ERROR")
    remaining(deadline)
    if not sources:
        raise ValueError("no snapshot")
    merged = merge(sources)
    remaining(deadline)
    line = encode(merged)
    remaining(deadline)
    return line


def choose(ports):
    devices = [p.device for p in ports if (p.vid, p.pid) == (0x303A, 0x1001)]
    return min(devices, key=lambda s: (not s.startswith("/dev/cu.usbmodem"), s))


def connect():
    import serial
    from serial.tools.list_ports import comports

    port = choose(comports())
    driver = serial.Serial
    if sys.platform == "darwin":
        import fcntl
        import struct
        import termios

        # pyserial 3.5 open() updates DTR and RTS separately. Override both
        # hooks to prevent a transient reset before open() returns.
        class MacSerial(serial.Serial):
            def _update_dtr_state(self):
                mask = termios.TIOCM_RTS | termios.TIOCM_DTR
                fcntl.ioctl(self.fd, termios.TIOCMBIC, struct.pack("I", mask))

            def _update_rts_state(self):
                pass  # already cleared in the same ioctl

        driver = MacSerial
    dev = driver(port=None, baudrate=115200, timeout=0.2)
    dev.dtr = False
    dev.rts = False
    dev.port = port
    dev.write_timeout = 2
    dev.open()
    try:
        dev.reset_input_buffer()
        safe_port = port if re.fullmatch(r"/dev/[A-Za-z0-9._/-]+", port) else "<device>"
        log(f"TOKEN_BOARD_READY port={safe_port}")
    except Exception:
        dev.close()
        raise
    return dev


def serve(dev, interval, once, stop, args=None):
    force = False
    last_seq = -1
    sync = False
    cached = None
    cached_at = 0
    due = 0
    pending = b""
    dropping = False
    deadline = None
    while not stop.is_set():
        if deadline is None and (force or sync or time.monotonic() >= due):
            try:
                reuse = not force and sync and cached and time.monotonic()-cached_at < 10
                force = False
                sync = False
                line = cached if reuse else pull(args)
                cached = line
            except Exception:  # noqa: BLE001 - isolate failures without exposing upstream text
                log("SOURCE_ERROR")
                if once:
                    return 1
                due = time.monotonic() + min(interval, 10)
            else:
                if stop.is_set():
                    break
                raw = line.encode("ascii") + b"\n"
                if dev.write(raw) != len(raw):
                    raise OSError()
                due = time.monotonic() + interval
                if not reuse:
                    cached_at = due - interval
                deadline = time.monotonic() + ACK_TIMEOUT
        part = dev.read_until(b"\n", size=256)
        if stop.is_set():
            break
        if deadline is not None and time.monotonic() >= deadline:
            log("ACK_TIMEOUT")
            if once:
                return 1
            raise TimeoutError()
        if not dropping:
            pending += part
            dropping = len(pending) > 512
        if dropping:
            pending = b""
            dropping = not part.endswith(b"\n")
        elif pending.endswith(b"\n"):
            msg = pending[:-1].removesuffix(b"\r")
            pending = b""
            seq = parse_ack(msg)
            if deadline is not None and seq is not None and seq > last_seq:
                last_seq = seq
                log("PUSH_OK " + msg.decode("ascii"))
                if once:
                    return 0
                deadline = None
            elif msg == b"SYNC FORCE":
                force = True
            elif msg == b"SYNC" and deadline is None and not once:
                sync = True
    return int(once)


SERVICE = "f0707b00-4b41-4e42-a401-546f6b656e42"
RX = "f0707b01-4b41-4e42-a401-546f6b656e42"
TX = "f0707b02-4b41-4e42-a401-546f6b656e42"
SCAN_TIMEOUT, CONNECT_TIMEOUT, IO_TIMEOUT, ACK_TIMEOUT = 10, 12, 5, 4


class Notifications:
    """Bleak delivers callbacks on the event loop. Keep at most one pending SYNC."""

    def __init__(self):
        self.wake = asyncio.Event()
        self.pending = bytearray()
        self.drop = self.offline = self.sync = self.waiting = False
        self.last_seq = -1
        self.ack = None
        self.ack_at = None
        self.force = False

    def disconnect(self, client):
        self.offline = True
        self.wake.set()

    def notify(self, sender, data):
        for ch in data:
            if ch != 10:
                if len(self.pending) < 192:
                    self.pending.append(ch)
                else:
                    self.drop = True
                continue
            line = bytes(self.pending).removesuffix(b"\r")
            self.pending.clear()
            if self.drop:
                self.drop = False
            elif line == b"SYNC FORCE":
                self.force = True
                self.wake.set()
            elif line == b"SYNC" and not self.waiting:
                self.sync = True
                self.wake.set()
            elif self.waiting and self.ack is None and not self.offline:
                seq = parse_ack(line)
                if seq is None or seq <= self.last_seq:
                    continue
                self.last_seq = seq
                self.ack = line
                self.ack_at = time.monotonic()
                self.wake.set()

    async def wait(self, deadline, stop):
        while not stop.is_set():
            # The final notification and a disconnect can arrive in one event-loop turn.
            if self.ack is not None:
                return
            if self.offline:
                raise ConnectionError()
            delay = deadline - time.monotonic()
            if (self.force and not self.waiting) or self.sync or delay <= 0:
                return
            self.wake.clear()
            try:
                await asyncio.wait_for(self.wake.wait(), min(0.25, delay))
            except TimeoutError:
                pass


class FrameCache:
    def __init__(self):
        self.line = None
        self.pulled_at = 0

    async def get(self, sync, args):
        if not sync or self.line is None or time.monotonic() - self.pulled_at >= 10:
            self.line = await asyncio.to_thread(pull, args)
            self.pulled_at = time.monotonic()
        return self.line


def rx_chunk_size(client):
    """Use the RX payload limit conservatively even for confirmed writes."""
    limits = []
    try:
        rx = client.services.get_characteristic(RX)
        size = rx.max_write_without_response_size
        if type(size) is int and size > 0:
            limits.append(size)
    except Exception:
        # Some backends cannot query this property after discovery.
        pass
    try:
        mtu = getattr(client, "mtu_size", None)
        if type(mtu) is int and mtu >= 23:
            limits.append(mtu - 3)
    except Exception:
        pass
    return min(180, *limits) if limits else 20  # Default ATT MTU 23 minus opcode and handle.


async def send_frames(client, events, args, stop):
    cache = FrameCache()
    due = 0
    chunk = rx_chunk_size(client)
    while not stop.is_set():
        await events.wait(due, stop)
        if stop.is_set():
            break
        sync, events.sync = events.sync, False
        try:
            if events.force:
                events.force = False
                sync = False
            line = await cache.get(sync, args)
        except Exception:
            log("SOURCE_ERROR")
            if args.once:
                return 1
            due = time.monotonic() + min(args.interval, 10)
            continue
        if events.offline:
            raise ConnectionError()
        if stop.is_set():
            break
        # SYNC received during pull is covered by this frame.
        events.sync = False
        raw = line.encode("ascii") + b"\n"
        for i in range(0, len(raw), chunk):
            if events.offline:
                raise ConnectionError()
            # ACK can arrive before the final write coroutine returns.
            if stop.is_set():
                return int(args.once)
            events.waiting = i + chunk >= len(raw)
            if events.waiting:
                deadline = time.monotonic() + ACK_TIMEOUT
            try:
                await asyncio.wait_for(
                    client.write_gatt_char(RX, raw[i:i + chunk], response=True), IO_TIMEOUT
                )
            except Exception:
                # A disconnect may fail the final write after the board acknowledged it.
                if not events.waiting or events.ack is None or events.ack_at >= deadline:
                    raise
        events.sync = False
        await events.wait(deadline, stop)
        if stop.is_set():
            break
        if events.ack is None or events.ack_at >= deadline:
            log("ACK_TIMEOUT")
            raise TimeoutError()
        log("PUSH_OK " + events.ack.decode("ascii"))
        if args.once:
            return 0
        events.waiting = False
        events.ack = None
        due = time.monotonic() + args.interval
    return int(args.once)


async def ble_session(args, stop):
    from bleak import BleakClient, BleakScanner

    def match(device, adv):
        return (
            SERVICE in {u.lower() for u in adv.service_uuids}
            and (args.ble_name is None or args.ble_name in (adv.local_name, device.name))
            and (not args.ble_address or device.address.lower() == args.ble_address.lower())
        )

    if not args.ble_address and not args.ble_name:
        # Observe the whole scan window before selecting an unbound board.
        found = await asyncio.wait_for(
            BleakScanner.discover(return_adv=True, service_uuids=[SERVICE], timeout=SCAN_TIMEOUT),
            SCAN_TIMEOUT + 1,
        )
        devices = [dev for dev, adv in found.values() if match(dev, adv)]
        if len(devices) > 1:
            log("BLE_AMBIGUOUS")
            return 1
        device = devices[0] if devices else None
    else:
        device = await asyncio.wait_for(
            BleakScanner.find_device_by_filter(match, service_uuids=[SERVICE], timeout=SCAN_TIMEOUT),
            SCAN_TIMEOUT + 1,
        )
    if device is None:
        raise TimeoutError()
    events = Notifications()
    client = BleakClient(device, disconnected_callback=events.disconnect, timeout=CONNECT_TIMEOUT)
    try:
        await asyncio.wait_for(client.connect(), CONNECT_TIMEOUT)
        await asyncio.wait_for(client.start_notify(TX, events.notify), IO_TIMEOUT)
        if events.offline:
            raise ConnectionError()
        log("TOKEN_BOARD_READY transport=ble")
        return await send_frames(client, events, args, stop)
    finally:
        # Bleak disconnect also removes all notification subscriptions.
        try:
            await asyncio.wait_for(client.disconnect(), IO_TIMEOUT)
        except Exception:
            log("BLE_CLOSE")


async def run_ble(args, stop):
    while not stop.is_set():
        try:
            return await ble_session(args, stop)
        except Exception:
            log("BLE_OFFLINE")
        if stop.is_set():
            break
        if args.transport == "auto":
            log("USB_FALLBACK")
            try:
                return await asyncio.to_thread(usb_session, args, stop)
            except Exception:
                log("USB_OFFLINE")
        if args.once:
            return 1
        await asyncio.to_thread(stop.wait, 2)
    return int(args.once)


def usb_session(args, stop):
    dev = connect()
    try:
        return serve(dev, args.interval, args.once, stop, args)
    finally:
        try:
            dev.close()
        except Exception:
            log("USB_CLOSE")


def run(args, stop):
    if args.dry_run:
        try:
            line = pull(args)
            print(f"DASH3 validated ({len(line)+1} bytes)", flush=True)
            return 0
        except Exception:  # noqa: BLE001 - isolate failures without exposing upstream text
            log("SOURCE_ERROR")
            return 1
    if args.transport != "usb":
        return asyncio.run(run_ble(args, stop))
    while not stop.is_set():
        try:
            return usb_session(args, stop)
        except Exception:
            log("USB_OFFLINE")
            if args.once:
                return 1
        stop.wait(2)
    return int(args.once)


def parse_args(argv=None):
    parser = argparse.ArgumentParser(allow_abbrev=False)
    parser.add_argument("--transport", choices=("ble", "usb", "auto"), default="ble")
    parser.add_argument("--ble-name", help="Optionally match the advertised or cached device name")
    parser.add_argument("--ble-address")
    parser.add_argument("--interval", type=int, default=60)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--once", action="store_true")
    mode.add_argument("--dry-run", action="store_true")
    parser.add_argument("--source-cmd", action="append", default=[], help="snapshot command (no shell)")
    parser.add_argument("--json-file", action="append", default=[])
    args = parser.parse_args(argv)
    if not args.source_cmd and not args.json_file:
        command = os.getenv("TOKEN_BOARD_SOURCE_CMD", "").strip()
        filename = os.getenv("TOKEN_BOARD_JSON_FILE", "").strip()
        if command:
            args.source_cmd.append(command)
        if filename:
            args.json_file.append(filename)
    if args.interval < 1:
        parser.error("interval must be positive")
    return args


if __name__ == "__main__":
    args = parse_args()
    stop = threading.Event()
    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, lambda *_: stop.set())
    sys.exit(run(args, stop))
