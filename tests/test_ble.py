import asyncio
import subprocess
import sys
import threading
import unittest
from pathlib import Path
from types import SimpleNamespace as NS
from unittest.mock import Mock, patch

import passport_quota_daemon as mac

FRAME = Path("tests/fixtures/device.txt").read_text()
ACK = b"ACK seq=57 page=4 bat=100%\n"


def chunk_sizes(size):
    n, tail = divmod(len(FRAME.encode()) + 1, size)
    return [size] * n + ([tail] if tail else [])


class BleakMock:
    def __init__(self):
        self.device = NS(name="TokenBoard", address="private-address")
        self.adv = NS(local_name="TokenBoard", service_uuids=[mac.SERVICE.upper()])
        self.mtu_size = 256
        self.chunks = []
        self.closes = 0
        self.hang = None
        self.on_frame = self.reply

    async def stall(self, where):
        if self.hang == where:
            await asyncio.Future()

    async def discover(self, *, timeout, return_adv, service_uuids):
        assert return_adv and service_uuids == [mac.SERVICE] and timeout > 0
        await self.stall("scan")
        return {self.device.address: (self.device, self.adv)}

    async def find_device_by_filter(self, match, service_uuids, timeout):
        assert service_uuids == [mac.SERVICE] and timeout > 0
        await self.stall("scan")
        return self.device if match(self.device, self.adv) else None

    def client(self, device, disconnected_callback, timeout):
        assert device is self.device and timeout > 0
        self.seq = 56
        self.offline = disconnected_callback
        return self

    async def connect(self):
        await self.stall("connect")

    async def start_notify(self, uuid, callback):
        assert uuid == mac.TX
        await self.stall("subscribe")
        self.notify = callback

    def reply(self):
        self.notify(None, b"SYNC\nACK seq=1 page=9 bat=91%\n")
        self.notify(None, b"ACK seq=2 page=1 bat=101%\nACK seq=2 page=1 bat=98% private\n")
        self.seq += 1
        ack = f"ACK seq={self.seq} page=4 bat=100%\n".encode()
        self.notify(None, ack[:5])
        self.notify(None, ack[5:])

    async def write_gatt_char(self, uuid, data, response):
        assert uuid == mac.RX and response is True
        await self.stall("write")
        self.chunks.append(data)
        if data.endswith(b"\n"):
            self.on_frame()

    async def disconnect(self):
        self.closes += 1
        self.offline(self)


class SenderBLE(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.b = BleakMock()
        module = NS(BleakClient=self.b.client, BleakScanner=self.b)
        self.enterContext(patch.dict(sys.modules, {"bleak": module}))
        self.pull = self.enterContext(patch.object(mac, "pull", return_value=FRAME))
        self.log = self.enterContext(patch.object(mac, "log"))
        self.args = mac.parse_args(["--once"])
        self.stop = threading.Event()

    async def attempt(self):
        return await asyncio.wait_for(mac.run_ble(self.args, self.stop), 2)

    async def test_default_confirmed_chunks_strict_ack(self):
        self.assertEqual((self.args.transport, self.args.interval), ("ble", 60))
        self.args.ble_address = "PRIVATE-ADDRESS"
        self.assertEqual(await self.attempt(), 0)
        self.assertEqual(list(map(len, self.b.chunks)), chunk_sizes(180))
        self.assertEqual(b"".join(self.b.chunks), FRAME.encode() + b"\n")
        self.assertEqual(self.b.closes, 1)
        self.assertEqual([c.args[0] for c in self.log.call_args_list], [
            "TOKEN_BOARD_READY transport=ble", "PUSH_OK ACK seq=57 page=4 bat=100%"
        ])
        self.pull.assert_called_once()

    async def test_min_mtu_round_trip_c_console(self):
        self.b.mtu_size = 23

        def reply():
            result = subprocess.check_output(
                ["build/host/host_console", "ble"],
                input=b"".join(self.b.chunks), timeout=1,
            )
            self.assertEqual(result, b"SYNC\nACK seq=1 page=0 bat=80%\n")
            for ch in result:
                self.b.notify(None, bytes([ch]))

        self.b.on_frame = reply
        self.assertEqual(await self.attempt(), 0)
        self.assertEqual(list(map(len, self.b.chunks)), chunk_sizes(20))
        self.log.assert_called_with("PUSH_OK ACK seq=1 page=0 bat=80%")

    async def test_default_uuid_only_and_explicit_name(self):
        self.b.device.name = "Old firmware"
        self.b.adv.local_name = None
        self.assertIsNone(self.args.ble_name)
        self.assertEqual(await self.attempt(), 0)
        self.args.ble_name = "TokenBoard"
        self.assertEqual(await self.attempt(), 1)
        self.b.adv.local_name = "TokenBoard"
        self.assertEqual(await self.attempt(), 0)
        self.b.adv.local_name, self.b.device.name = "cached", "TokenBoard"
        self.assertEqual(await self.attempt(), 0)
        self.b.adv.service_uuids = []
        self.assertEqual(await self.attempt(), 1)

    async def test_rx_size_precedence_and_fallback(self):
        get_rx = Mock()
        self.b.services = NS(get_characteristic=get_rx)
        self.b.mtu_size = 80
        for limit, size in [(64, 64), (256, 77), (0, 77), (None, 77), (-1, 77)]:
            with self.subTest(limit=limit):
                self.b.chunks.clear()
                get_rx.return_value = NS(max_write_without_response_size=limit)
                self.assertEqual(await self.attempt(), 0)
                get_rx.assert_called_with(mac.RX)
                self.assertEqual(len(self.b.chunks[0]), size)
                self.assertEqual(b"".join(self.b.chunks), FRAME.encode() + b"\n")
        get_rx.side_effect = RuntimeError("private")
        del self.b.mtu_size
        self.b.chunks.clear()
        self.assertEqual(await self.attempt(), 0)
        self.assertEqual(list(map(len, self.b.chunks)), chunk_sizes(20))
        self.assertNotIn("private", str(self.log.call_args_list))

    def test_mtu_unavailable_or_invalid(self):
        class NoMTU:
            @property
            def mtu_size(self):
                raise RuntimeError("unsupported")

        self.assertEqual(mac.rx_chunk_size(NoMTU()), 20)
        for value in (None, "23", 0, -1, 22):
            self.assertEqual(mac.rx_chunk_size(NS(mtu_size=value)), 20)

    async def test_stale_name_no_mtu_nvs_recovery_and_dim_cycle(self):
        self.b.device.name = "Old firmware"
        self.b.adv.local_name = None
        del self.b.mtu_size
        get_rx = Mock(return_value=NS(max_write_without_response_size=37))
        self.b.services = NS(get_characteristic=get_rx)

        def reply():
            # Host firmware uses production startup, console, key and TX functions.
            result = subprocess.check_output(
                ["build/host/test_ble_board", "cycle"],
                input=b"".join(self.b.chunks), timeout=1,
            )
            self.assertEqual(result, b"ACK seq=1 page=0 bat=80%\nSYNC\n")
            for pos in range(0, len(result), 7):
                self.b.notify(None, result[pos:pos + 7])

        self.b.on_frame = reply
        self.assertEqual(await self.attempt(), 0)
        self.assertEqual(list(map(len, self.b.chunks)), chunk_sizes(37))
        self.log.assert_called_with("PUSH_OK ACK seq=1 page=0 bat=80%")
        self.pull.assert_called_once()

    async def test_filters(self):
        self.b.adv.service_uuids = []
        self.assertEqual(await self.attempt(), 1)
        self.b.adv.service_uuids = [mac.SERVICE]
        self.args.ble_name = "another"
        self.assertEqual(await self.attempt(), 1)
        self.args.ble_name = "TokenBoard"
        self.args.ble_address = "another"
        self.assertEqual(await self.attempt(), 1)
        self.pull.assert_not_called()

    async def test_cache_boundary_and_sync_during_ack(self):
        self.args.once = False
        self.b.mtu_size = 23
        clock = NS(now=0)
        frames = []
        self.pull.side_effect = ["DASH first", "DASH second"]

        def logged(line):
            if not line.startswith("PUSH_OK"):
                return
            frames.append(b"".join(self.b.chunks))
            self.b.chunks.clear()
            if len(frames) == 3:
                self.stop.set()
                return
            self.assertEqual(self.pull.call_count, 1)
            clock.now = 9.999 if len(frames) == 1 else 10
            asyncio.get_running_loop().call_soon(self.b.notify, None, b"SY")
            asyncio.get_running_loop().call_soon(self.b.notify, None, b"NC\nSYNC\n")

        self.log.side_effect = logged
        with patch.object(mac, "time", NS(monotonic=lambda: clock.now)):
            self.assertEqual(await self.attempt(), 0)
        self.assertEqual(frames, [b"DASH first\n", b"DASH first\n", b"DASH second\n"])
        self.assertEqual(self.pull.call_count, 2)

    async def test_multiple_devices_require_selection(self):
        self.b.discover = unittest.mock.AsyncMock(return_value={
            "a": (self.b.device, self.b.adv), "b": (NS(address="b"), self.b.adv)
        })
        self.args.transport = "auto"
        with patch.object(mac, "usb_session", return_value=0) as usb:
            self.assertEqual(await self.attempt(), 1)
            usb.assert_not_called()
        self.log.assert_any_call("BLE_AMBIGUOUS")
        self.pull.assert_not_called()
        self.args.ble_address = self.b.device.address
        self.assertEqual(await self.attempt(), 0)

    async def test_stop_or_disconnect_before_ack(self):
        self.b.on_frame = lambda: self.b.offline(self.b)
        self.assertEqual(await self.attempt(), 1)
        self.b.on_frame = self.stop.set
        self.assertEqual(await self.attempt(), 1)
        self.assertEqual(await self.attempt(), 1)
        self.assertEqual(await mac.send_frames(self.b, mac.Notifications(), self.args, self.stop), 1)

    async def test_replayed_ack_ignored_within_session(self):
        self.args.once = False
        accepted = []

        def reply():
            if not accepted:
                self.b.notify(None, b"SYNC FORCE\n" + ACK)
            else:
                self.b.notify(None, ACK + ACK.replace(b"57", b"56") + ACK.replace(b"57", b"58"))

        def logged(line):
            if line.startswith("PUSH_OK"):
                accepted.append(line)
                if len(accepted) == 2:
                    self.stop.set()

        self.b.on_frame = reply
        self.log.side_effect = logged
        self.assertEqual(await self.attempt(), 0)
        self.assertEqual(accepted, ["PUSH_OK ACK seq=57 page=4 bat=100%",
                                    "PUSH_OK ACK seq=58 page=4 bat=100%"])

    async def test_late_ble_ack(self):
        clock = NS(now=0)
        def reply():
            clock.now += mac.ACK_TIMEOUT
            self.b.notify(None, ACK)
        self.b.on_frame = reply
        with patch.object(mac, "time", NS(monotonic=lambda: clock.now)):
            self.assertEqual(await self.attempt(), 1)
        self.log.assert_any_call("ACK_TIMEOUT")

    async def test_force_burst(self):
        def reply():
            if self.pull.call_count == 1:
                self.b.notify(None, b"SYNC FORCE\n"*50)
            self.b.reply()
        self.b.on_frame = reply
        self.assertEqual(await self.attempt(), 0)
        self.pull.assert_called_once()
        self.pull.reset_mock()
        self.args.once = False
        def logged(line):
            if self.pull.call_count >= 2 and line.startswith("PUSH_OK"):
                asyncio.get_running_loop().call_later(0.02, self.stop.set)
        self.log.side_effect = logged
        self.assertEqual(await self.attempt(), 0)
        self.assertEqual(self.pull.call_count, 2)

    async def test_disconnect_reconnect(self):
        self.args.once = False
        self.stop.wait = Mock()

        def on_frame():
            if not self.b.closes:
                self.b.offline(self.b)
            else:
                self.b.reply()

        self.b.on_frame = on_frame
        self.log.side_effect = lambda line: self.stop.set() if line.startswith("PUSH_OK") else None
        self.assertEqual(await self.attempt(), 0)
        self.log.assert_any_call("BLE_OFFLINE")
        self.stop.wait.assert_called_once_with(2)
        self.assertEqual(self.b.closes, 2)
        self.assertEqual(self.pull.call_count, 2)

    async def test_timeouts_and_bad_ack(self):
        with patch.multiple(mac, SCAN_TIMEOUT=0.01, CONNECT_TIMEOUT=0.05,
                            IO_TIMEOUT=0.05, ACK_TIMEOUT=0.05):
            for stage in ("scan", "connect", "subscribe", "write", "ack"):
                with self.subTest(stage=stage):
                    self.b.hang = stage
                    self.b.on_frame = lambda: self.b.notify(None, b"x"*256 + ACK + b" " + ACK)
                    self.assertEqual(await self.attempt(), 1)
                    self.log.assert_called_with("BLE_OFFLINE")
            self.log.assert_any_call("ACK_TIMEOUT")
            self.assertEqual(self.b.closes, 4)

    async def test_auto_fallback(self):
        self.args.transport = "auto"
        self.b.adv.service_uuids = []
        with patch.object(mac, "usb_session", return_value=0) as usb:
            self.assertEqual(await self.attempt(), 0)
            usb.assert_called_once_with(self.args, self.stop)
        self.log.assert_any_call("USB_FALLBACK")

    async def test_auto_once_first_write_failure(self):
        self.args.transport = "auto"
        for error in (OSError, RuntimeError):
            with self.subTest(error=error), \
                 patch.object(self.b, "write_gatt_char", side_effect=error) as write, \
                 patch.object(mac, "usb_session", return_value=0) as usb:
                self.assertEqual(await self.attempt(), 0)
                write.assert_awaited_once()
                usb.assert_called_once_with(self.args, self.stop)

    async def test_auto_cancel_during_write_skips_usb(self):
        self.args.transport = "auto"

        async def cancel(*args, **kwargs):
            self.stop.set()
            raise OSError()

        with patch.object(self.b, "write_gatt_char", cancel), \
             patch.object(mac, "usb_session", return_value=0) as usb:
            self.assertEqual(await self.attempt(), 1)
            usb.assert_not_called()

    async def test_ble_ack_sequence_range(self):
        def reply():
            for seq in (0, 4294967296, 9999999999, 4294967295):
                self.b.notify(None, f"ACK seq={seq} page=0 bat=50%\n".encode())

        self.b.on_frame = reply
        self.assertEqual(await self.attempt(), 0)
        self.log.assert_called_with("PUSH_OK ACK seq=4294967295 page=0 bat=50%")

    async def test_ack_disconnect_order(self):
        def acknowledged():
            self.b.notify(None, ACK)
            self.b.offline(self.b)

        def disconnected():
            self.b.offline(self.b)
            self.b.notify(None, ACK)

        self.b.on_frame = acknowledged
        self.assertEqual(await self.attempt(), 0)
        self.b.on_frame = disconnected
        self.assertEqual(await self.attempt(), 1)

    async def test_final_write_error_after_ack(self):
        def reply():
            self.b.notify(None, ACK)
            self.b.offline(self.b)
            raise ConnectionError()

        self.b.on_frame = reply
        for transport in ("ble", "auto"):
            with self.subTest(transport=transport), patch.object(mac, "usb_session", return_value=1) as usb:
                self.args.transport = transport
                self.assertEqual(await self.attempt(), 0)
                self.log.assert_called_with("PUSH_OK ACK seq=57 page=4 bat=100%")
                usb.assert_not_called()

    async def test_final_write_error_without_timely_ack(self):
        self.args.transport = "auto"
        clock = NS(now=0)

        def reply():
            if late:
                clock.now += mac.ACK_TIMEOUT
                self.b.notify(None, ACK)
            self.b.offline(self.b)
            raise ConnectionError()

        self.b.on_frame = reply
        for late in (False, True):
            with self.subTest(late=late), patch.object(mac, "time", NS(monotonic=lambda: clock.now)), \
                 patch.object(mac, "usb_session", return_value=0) as usb:
                self.assertEqual(await self.attempt(), 0)
                usb.assert_called_once_with(self.args, self.stop)
