import contextlib
import copy
import io
import json
import os
import plistlib
import shlex
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import install_mac
import passport_quota_daemon as sync
import snapshot

FIXTURE = Path("tests/fixtures/snapshot.json")


class PublicSync(unittest.TestCase):
    def setUp(self):
        self.data = json.loads(FIXTURE.read_text())
        self.temp = self.enterContext(tempfile.TemporaryDirectory())
        self.home = Path(self.temp)

    def test_schema_and_projection(self):
        self.assertEqual(json.loads(Path("schema/snapshot.v1.json").read_text()), snapshot.SCHEMA)
        line = snapshot.encode(snapshot.merge([self.data]))
        self.assertEqual(line, FIXTURE.with_name("device.txt").read_text())
        self.assertNotIn("sampled_at", line)
        self.assertNotIn("id", line)
        self.assertLessEqual(len(line)+1, 1024)

    def test_independent_window_and_card_merge(self):
        other = copy.deepcopy(self.data)
        old, new = self.data["cards"][0], other["cards"][0]
        new["title"] = "NEXT"
        new["sampled_at"] += 1
        new["windows"][0].update(pct_x10=555, sampled_at=1)
        new["windows"][1].update(pct_x10=998, sampled_at=2000000000)
        other.update(t=other["t"]+1, tz=-210)
        for sources in ([self.data, other], [other, self.data]):
            data = snapshot.merge(sources)
            self.assertEqual(data["tz"], -210)
            self.assertEqual(data["cards"][0]["title"], "NEXT")
            windows = {w["role"]:w for w in data["cards"][0]["windows"]}
            self.assertEqual(windows["short"], old["windows"][0])
            self.assertEqual(windows["long"]["pct_x10"], 998)
        for card in other["cards"]:
            card["ok"] = False
        self.assertEqual(snapshot.merge([self.data, other])["t"], self.data["t"])

    def test_command_and_file_no_shell_no_log(self):
        cmd = self.home / "sample adapter.py"
        cmd.write_text('import sys\nprint("RAW_SECRET",file=sys.stderr)\n'
                       'print(open(sys.argv[1]).read())\n')
        marker = self.home / "unexpected"
        command = shlex.join([sys.executable, str(cmd), str(FIXTURE)]) + " ; touch " + str(marker)
        opts = sync.parse_args(["--source-cmd",command,"--source-cmd","missing-RAW_SECRET",
                                "--json-file",str(FIXTURE),"--dry-run"])
        with contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(sync.run(opts,threading.Event()), 0)
        self.assertFalse(marker.exists())
        self.assertIn("validated", out.getvalue())
        self.assertNotIn("RAW_SECRET", out.getvalue()+err.getvalue())
        self.assertNotIn("ORBIT", out.getvalue()+err.getvalue())

    def test_invalid_and_oversize(self):
        for key,value in [("title","X"*11),("sub","x\n"),("icon","extra"),("ok",1),
                          ("windows",[]),("credential","forbidden")]:
            data=copy.deepcopy(self.data)
            data["cards"][0][key]=value
            with self.assertRaises(ValueError):
                snapshot.encode(data)
        self.data["cards"]=[dict(self.data["cards"][0],id=str(i),title='"'*10,sub='"'*20,
                                money=self.data["cards"][3]["money"]) for i in range(4)]
        with self.assertRaisesRegex(ValueError,"too long"):
            snapshot.encode(self.data)

    def test_wire_c_roundtrip_and_rejection(self):
        self.data["tz"]=345
        self.data["cards"][0].update(title='A"B\\C',icon="generic")
        line=snapshot.encode(self.data)
        bad=[line.replace("generic","unknown"),line.replace("345","1440",1),
             line.replace("275,","1001,",1),line.replace("short","bad"),
             line.replace("Model pool","x"*21),line+"!",line.replace("DASH3","DASH")]
        out=subprocess.check_output(["build/host/host_console"],
                                    input=("\n".join([line,*bad])+"\n").encode()).splitlines()
        self.assertTrue(out[1].startswith(b"ACK"))
        self.assertEqual(out[2:],[b"ERR frame"]*len(bad))

    def test_app_parameters(self):
        agent=install_mac.install(self.home,"org.example.board","/opt/my python",
                                  ["--json-file","x ; touch nothing"])
        meta=plistlib.loads(agent.read_bytes())
        exe=Path(meta["ProgramArguments"][0])
        self.assertEqual(meta["Label"],"org.example.board")
        self.assertEqual(meta["AssociatedBundleIdentifiers"], ["org.example.board"])
        self.assertEqual(meta["LimitLoadToSessionType"], "Aqua")
        self.assertNotIn("StandardOutPath", meta)
        self.assertNotIn("StandardErrorPath", meta)
        self.assertEqual(shlex.split(exe.read_text().splitlines()[1])[-1],"x ; touch nothing")
        self.assertTrue(plistlib.loads((exe.parents[1]/"Info.plist").read_bytes())["LSUIElement"])

    def test_excluded_and_stale_sources_cannot_advance_timestamp(self):
        other = copy.deepcopy(self.data)
        other.update(t=2000000000,tz=-330)
        other["cards"]=other["cards"][:1]
        for key in ("excluded", "0"):
            c=other["cards"][0]
            c.update(id=key,sampled_at=1)
            for w in c["windows"]:
                w["sampled_at"]=1
            merged=snapshot.merge([self.data,other])
            self.assertEqual((merged["t"],merged["tz"]),(self.data["t"],self.data["tz"]))

    def test_environment_defaults(self):
        cmd = shlex.join([sys.executable, "-c", "print(open('tests/fixtures/snapshot.json').read())"])
        for command, filename in [(cmd, ""), ("", str(FIXTURE)), (cmd, str(FIXTURE)), (" ", "")]:
            with self.subTest(command=command, filename=filename), patch.dict(
                os.environ, TOKEN_BOARD_SOURCE_CMD=command, TOKEN_BOARD_JSON_FILE=filename
            ):
                opts = sync.parse_args([])
                self.assertEqual(opts.source_cmd, [cmd] if command.strip() else [])
                self.assertEqual(opts.json_file, [filename] if filename else [])
                if command.strip() or filename:
                    self.assertEqual(sync.pull(opts), FIXTURE.with_name("device.txt").read_text())

    def test_explicit_source_disables_both_defaults(self):
        with patch.dict(os.environ, TOKEN_BOARD_SOURCE_CMD="unexpected", TOKEN_BOARD_JSON_FILE="unused"):
            opts = sync.parse_args(["--source-cmd", "first", "--source-cmd", "second"])
            self.assertEqual((opts.source_cmd, opts.json_file), (["first", "second"], []))
            opts = sync.parse_args(["--json-file", "sample"])
            self.assertEqual((opts.source_cmd, opts.json_file), ([], ["sample"]))

    def test_launch_agent_cli(self):
        logs = self.home / "Sync Logs"
        with patch.dict(os.environ, HOME=str(self.home)):
            path = subprocess.check_output(
                [sys.executable, "scripts/install_mac.py", "--log-dir", str(logs),
                 "--json-file", str(FIXTURE.absolute())], text=True
            ).strip()
        self.assertTrue(logs.is_dir())
        meta = plistlib.loads(Path(path).read_bytes())
        self.assertEqual(meta["Label"], "org.tokenboard.sync")
        self.assertEqual(meta["LimitLoadToSessionType"], "Aqua")
        self.assertEqual(meta["AssociatedBundleIdentifiers"], [meta["Label"]])
        self.assertEqual(Path(meta["StandardOutPath"]), logs / "sync.out.log")
        self.assertEqual(Path(meta["StandardErrorPath"]), logs / "sync.err.log")

    def test_failed_windows_are_isolated_even_with_duplicate_ids(self):
        good = self.data["cards"][0]
        good["windows"] = good["windows"][:1]
        failed = copy.deepcopy(good)
        failed.update(ok=False, sampled_at=1)
        failed["windows"][0].update(pct_x10=999, sampled_at=self.data["t"]+20)
        failed["windows"].append(dict(failed["windows"][0], role="long", label="7D"))
        stale = dict(good, sampled_at=2, windows=[dict(good["windows"][0], sampled_at=2)])
        for cards in ([failed], [failed, stale], [stale, failed]):
            other = dict(self.data, t=self.data["t"]+100, tz=-30, cards=cards)
            for pair in ([self.data, other], [other, self.data]):
                self.assertEqual(snapshot.merge(pair), self.data)
        failed["sampled_at"] = self.data["t"]+1
        self.assertFalse(snapshot.merge([self.data, other])["cards"][0]["ok"])

    def test_schema_edges(self):
        try:
            from jsonschema import Draft202012Validator
        except ImportError:
            validator = None
        else:
            Draft202012Validator.check_schema(snapshot.SCHEMA)
            validator = Draft202012Validator(snapshot.SCHEMA)
        spec = snapshot.SCHEMA["properties"]["cards"]["items"]
        self.assertEqual(spec["if"]["properties"]["ok"], {"const": True})
        self.assertEqual(len(spec["then"]["anyOf"]), 3)
        self.assertEqual(spec["properties"]["title"]["not"]["pattern"], "[^ -~]")
        for changes, accepted in [({"windows": []}, False), ({"title": "NEW\n"}, False),
                                  ({"windows": [], "ok": False}, True),
                                  ({"windows": [], "route": {"label": "A", "cents": 1}}, True),
                                  ({"windows": [], "money": self.data["cards"][3]["money"]}, True),
                                  ({"sampled_at": 1.5}, False), ({"sampled_at": 1.0}, False)]:
            data = copy.deepcopy(self.data)
            data["cards"][0].update(changes)
            with self.subTest(changes=changes):
                if accepted:
                    snapshot.validate(data)
                else:
                    with self.assertRaises(ValueError):
                        snapshot.validate(data)
                # Standard JSON Schema regards 1.0 as integral. Sync checks its representation too.
                if validator:
                    self.assertEqual(validator.is_valid(data), accepted or changes == {"sampled_at": 1.0})

    def test_pull_budget(self):
        args = sync.parse_args(["--source-cmd", "unused"])
        with patch.object(sync.time, "monotonic", side_effect=[0, 35]), \
             patch.object(subprocess, "Popen") as launch:
            with self.assertRaises(TimeoutError):
                sync.pull(args)
            launch.assert_not_called()

    def test_bounded_sources(self):
        path = self.home / "source"
        opts = sync.parse_args(["--json-file", str(path)])
        with patch.object(sync, "log"):
            for size in (1_048_576, 1_048_577):
                path.write_bytes(FIXTURE.read_bytes().ljust(size))
                cmd = sync.parse_args(["--source-cmd", shlex.join(["cat", str(path)])])
                for args in (opts, cmd):
                    if size == 1_048_576:
                        self.assertEqual(sync.pull(args), snapshot.encode(self.data))
                    else:
                        with self.assertRaises(ValueError):
                            sync.pull(args)
            with self.assertRaises(ValueError):
                sync.pull(sync.parse_args(["--json-file", os.devnull]))

    def test_agent_restrictions_and_ownership(self):
        def install(identifier, args=(), **kwargs):
            return install_mac.install(self.home, identifier, sys.executable, args, **kwargs)

        for bad in ("org..app", "org.", "app", "org.-", "org.a-", "org.-foo", "org-.app"):
            with self.assertRaises(ValueError):
                install(bad)
        for option in ("--once", "--dry-run"):
            with self.assertRaises(ValueError):
                install("org.example.sync", [option])
        default = install("org.tokenboard.sync")
        custom = install("org.example.sync")
        def contents(agent):
            return Path(plistlib.loads(agent.read_bytes())["ProgramArguments"][0]).parents[1]
        self.assertEqual(contents(default).parent.name, "TokenBoardSync.app")
        self.assertEqual(contents(custom).parent.name, "TokenBoardSync-org.example.sync.app")
        info = contents(custom) / "Info.plist"
        exe = contents(custom) / "MacOS/TokenBoardSync"
        for target, key in ((info, "CFBundleIdentifier"), (custom, "Label")):
            target.write_bytes(plistlib.dumps({key: "org.another.app"}))
            before = [p.read_bytes() for p in (info, custom, exe)]
            with self.assertRaises(ValueError):
                install("org.example.sync", ["--interval", "5"])
            self.assertEqual([p.read_bytes() for p in (info, custom, exe)], before)
            install("org.example.sync", force=True)
            self.assertEqual(plistlib.loads(target.read_bytes())[key], "org.example.sync")

    def test_usb_burst_and_replayed_ack(self):
        for once in (True, False):
            dev, stop = Mock(), threading.Event()
            dev.write.side_effect = len
            ack = b"ACK seq=1 page=0 bat=50%\n"
            frames = iter([b"SYNC FO", b"RCE\n"] + [b"SYNC FORCE\n"]*49 +
                          [ack, ack, ack.replace(b"seq=1", b"seq=2")])
            def read(*args, **kwargs):
                line = next(frames, None)
                if line is None:
                    stop.set()
                    return b""
                return line
            dev.read_until.side_effect = read
            with patch.object(sync, "pull", return_value=snapshot.encode(self.data)) as pull, \
                 patch.object(sync, "log") as log:
                self.assertEqual(sync.serve(dev, 60, once, stop), 0)
                count = 1 if once else 2
                self.assertEqual((pull.call_count, dev.write.call_count), (count, count))
                self.assertEqual([x.args[0] for x in log.call_args_list],
                                 [f"PUSH_OK ACK seq={i+1} page=0 bat=50%" for i in range(count)])

    def test_usb_stop_and_late_ack(self):
        stop = threading.Event()
        dev = Mock()
        dev.write.side_effect = len
        now = [0]
        def late(*args, **kwargs):
            now[0] = sync.ACK_TIMEOUT
            return b"ACK seq=1 page=0 bat=50%\n"
        dev.read_until.side_effect = late
        with patch.object(sync, "pull", return_value=snapshot.encode(self.data)), \
             patch.object(sync.time, "monotonic", side_effect=lambda: now[0]):
            self.assertEqual(sync.serve(dev, 60, True, stop), 1)
            dev.read_until.side_effect = OSError
            with self.assertRaises(OSError):
                sync.serve(dev, 60, True, stop)
            with patch.object(sync, "connect", return_value=dev):
                self.assertEqual(sync.run(sync.parse_args(["--once", "--transport", "usb"]), stop), 1)
                dev.close.assert_called_once()
            stop.set()
            self.assertEqual(sync.serve(dev, 60, True, stop), 1)
            self.assertEqual(sync.run(sync.parse_args(["--once", "--transport", "usb"]), stop), 1)

    def test_usb_ack_sequence_range(self):
        dev = Mock()
        dev.write.side_effect = len
        dev.read_until.side_effect = [
            f"ACK seq={seq} page=0 bat=50%\n".encode()
            for seq in (0, 4294967296, 9999999999, 4294967295)
        ]
        with patch.object(sync, "pull", return_value=snapshot.encode(self.data)), \
             patch.object(sync, "log") as log:
            self.assertEqual(sync.serve(dev, 60, True, threading.Event()), 0)
            log.assert_called_once_with("PUSH_OK ACK seq=4294967295 page=0 bat=50%")

    def test_agent_same_label_other_program(self):
        identifier = "a.b-c.1"
        agent = install_mac.install(self.home, identifier, sys.executable, [])
        meta = plistlib.loads(agent.read_bytes())
        exe = Path(meta["ProgramArguments"][0])
        info = exe.parents[1] / "Info.plist"
        for arguments in (["/opt/another"], [str(exe), "extra"], None):
            with self.subTest(arguments=arguments):
                conflicting = {"Label": identifier}
                if arguments is not None:
                    conflicting["ProgramArguments"] = arguments
                agent.write_bytes(plistlib.dumps(conflicting))
                before = [p.read_bytes() for p in (agent, info, exe)]
                with self.assertRaises(ValueError):
                    install_mac.install(self.home, identifier, sys.executable, ["--interval", "5"])
                self.assertEqual([p.read_bytes() for p in (agent, info, exe)], before)
        install_mac.install(self.home, identifier, sys.executable, [], force=True)
        self.assertEqual(plistlib.loads(agent.read_bytes())["ProgramArguments"], [str(exe)])
        install_mac.install(self.home, identifier, sys.executable, ["--interval", "5"])

    def test_unowned_app_without_info(self):
        app = self.home / "Applications/TokenBoardSync.app"
        app.mkdir(parents=True)
        exe = app / "Contents/MacOS/TokenBoardSync"
        for has_exe in (False, True):
            if has_exe:
                exe.parent.mkdir(parents=True)
                exe.write_text("original")
            with self.assertRaises(ValueError):
                install_mac.install(self.home, install_mac.DEFAULT_ID, sys.executable, [])
            self.assertFalse((app / "Contents/Info.plist").exists())
            self.assertFalse((self.home / "Library").exists())
            if has_exe:
                self.assertEqual(exe.read_text(), "original")
        install_mac.install(self.home, install_mac.DEFAULT_ID, sys.executable, [], force=True)
        self.assertTrue((app / "Contents/Info.plist").is_file())

    def test_slow_file_cannot_block_pull(self):
        release = threading.Event()
        started = threading.Event()
        finished = threading.Event()
        workers = []

        def slow_read(path):
            workers.append(threading.current_thread())
            started.set()
            release.wait(2)
            finished.set()
            return b"{}"

        args = sync.parse_args(["--json-file", "slow"])
        try:
            with patch.object(sync, "SOURCE_TIMEOUT", 0.05), \
                 patch.object(sync, "read_snapshot", side_effect=slow_read):
                with self.assertRaises(TimeoutError):
                    sync.pull(args)
                self.assertTrue(started.wait(1))
                self.assertTrue(workers[0].daemon)
                self.assertFalse(finished.is_set())
        finally:
            release.set()
            for worker in workers:
                worker.join(1)

    def test_deadline_after_read_merge_and_encode(self):
        args = sync.parse_args(["--json-file", str(FIXTURE)])
        for stage in ("read_snapshot", "merge", "encode"):
            now = [0]
            original = getattr(sync, stage)

            def expire(*args):
                result = original(*args)
                now[0] = 35
                return result

            with self.subTest(stage=stage), patch.object(sync, stage, side_effect=expire), \
                 patch.object(sync.time, "monotonic", side_effect=lambda: now[0]), \
                 patch.object(sync, "validate", wraps=sync.validate) as validate:
                with self.assertRaises(TimeoutError):
                    sync.pull(args)
                if stage == "read_snapshot":
                    validate.assert_not_called()

    def test_timed_out_file_has_one_reader_until_it_finishes(self):
        path = self.home / "source.json"
        path.write_bytes(FIXTURE.read_bytes())
        started, release = threading.Event(), threading.Event()
        workers = []
        original = sync.read_snapshot

        def blocked_read(filename):
            workers.append(threading.current_thread())
            started.set()
            release.wait(3)
            return original(filename)

        try:
            with patch.object(sync, "SOURCE_TIMEOUT", 0.05), \
                 patch.object(sync, "read_snapshot", side_effect=blocked_read):
                with self.assertRaises(TimeoutError):
                    sync.pull(sync.parse_args(["--json-file", str(path)]))
                self.assertTrue(started.wait(1))
                alias = self.home / "subdir" / ".." / path.name
                for candidate in (path, alias, path):
                    with self.assertRaises(TimeoutError):
                        sync.pull(sync.parse_args(["--json-file", str(candidate)]))
                    self.assertEqual(len(workers), 1)
        finally:
            release.set()
            for worker in workers:
                worker.join(1)
        self.assertFalse(workers[0].is_alive())
        self.assertEqual(sync.pull(sync.parse_args(["--json-file", str(path)])), snapshot.encode(self.data))
