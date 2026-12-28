"""Generate a per-user macOS app and LaunchAgent, without starting either."""
import argparse
import plistlib
import re
import shlex
import sys
from pathlib import Path
from xml.parsers.expat import ExpatError


DEFAULT_ID = "org.tokenboard.sync"
IDENTIFIER = re.compile(
    r"[A-Za-z](?:[A-Za-z0-9-]*[A-Za-z0-9])?"
    r"(?:\.[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?)+"
)


def check_owner(path, **expected):
    try:
        meta = plistlib.loads(path.read_bytes())
    except (OSError, plistlib.InvalidFileException, ValueError, ExpatError):
        meta = None
    if not isinstance(meta, dict) or any(meta.get(k) != v for k, v in expected.items()):
        raise ValueError(f"Cannot verify ownership of {path.name}. Use --force to replace it")


def install(home, identifier, python, arguments, log_dir=None, force=False):
    if not IDENTIFIER.fullmatch(identifier):
        raise ValueError("invalid identifier")
    if any(flag in arguments for flag in ("--once", "--dry-run")):
        raise ValueError("A KeepAlive agent cannot use --once or --dry-run")
    suffix = "" if identifier == DEFAULT_ID else "-" + identifier
    app = home / "Applications" / f"TokenBoardSync{suffix}.app"
    contents = app / "Contents"
    agent = home / "Library/LaunchAgents" / (identifier + ".plist")
    info_path = contents / "Info.plist"
    executable = contents / "MacOS/TokenBoardSync"
    program = [str(executable)]
    if not force:
        if app.exists() or app.is_symlink():
            check_owner(info_path, CFBundleIdentifier=identifier)
        if agent.exists() or agent.is_symlink():
            check_owner(agent, Label=identifier, ProgramArguments=program)

    executable.parent.mkdir(parents=True, exist_ok=True)
    info = dict(CFBundleIdentifier=identifier, CFBundleExecutable=executable.name,
                CFBundleName=executable.name, CFBundlePackageType="APPL", LSUIElement=True,
                NSBluetoothAlwaysUsageDescription="Sync a quota dashboard over Bluetooth.",
                NSBluetoothPeripheralUsageDescription="Sync a quota dashboard over Bluetooth.")
    info_path.write_bytes(plistlib.dumps(info))
    cmd = [python, str(Path(__file__).with_name("passport_quota_daemon.py").absolute()), *arguments]
    executable.write_text("#!/bin/sh\nexec " + shlex.join(cmd) + "\n")
    executable.chmod(0o755)
    agent.parent.mkdir(parents=True, exist_ok=True)
    config = dict(Label=identifier, ProgramArguments=program,
                  RunAtLoad=True, KeepAlive=True, ThrottleInterval=15,
                  LimitLoadToSessionType="Aqua", AssociatedBundleIdentifiers=[identifier])
    if log_dir is not None:
        logs = Path(log_dir).expanduser().resolve()
        logs.mkdir(parents=True, exist_ok=True)
        config.update(StandardOutPath=str(logs / "sync.out.log"),
                      StandardErrorPath=str(logs / "sync.err.log"))
    agent.write_bytes(plistlib.dumps(config))
    return agent


if __name__ == "__main__":
    parser = argparse.ArgumentParser(allow_abbrev=False)
    parser.add_argument("--identifier", default=DEFAULT_ID)
    parser.add_argument("--python", default=sys.executable)
    parser.add_argument("--log-dir", type=Path)
    parser.add_argument("--force", action="store_true")
    opts, args = parser.parse_known_args()
    try:
        print(install(Path.home(), opts.identifier, opts.python, args, opts.log_dir, opts.force))
    except ValueError as error:
        parser.error(str(error))
