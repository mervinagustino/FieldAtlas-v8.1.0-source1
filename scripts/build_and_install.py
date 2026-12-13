#!/usr/bin/env python3
"""Build Field Atlas Android APK and optionally install it on a connected device."""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APP_DIR = ROOT / "field_atlas_flutter"
APK_PATH = APP_DIR / "build" / "app" / "outputs" / "flutter-apk" / "app-release.apk"
APPLICATION_ID = "com.fieldatlas.field_atlas_companion"


class SetupError(RuntimeError):
    pass


def find_tool(name: str) -> str | None:
    found = shutil.which(name)
    if found:
        return found

    # Android SDK tools are often installed but not added to PATH on Windows.
    if name == "adb":
        sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
        if sdk:
            suffix = ".exe" if os.name == "nt" else ""
            candidate = Path(sdk) / "platform-tools" / f"adb{suffix}"
            if candidate.is_file():
                return str(candidate)
    if name == "flutter":
        flutter_root = os.environ.get("FLUTTER_ROOT")
        if flutter_root:
            suffix = ".bat" if os.name == "nt" else ""
            candidate = Path(flutter_root) / "bin" / f"flutter{suffix}"
            if candidate.is_file():
                return str(candidate)
    return None


def command(executable: str, *args: str) -> list[str]:
    # Windows batch files must be dispatched through cmd.exe when called by Python.
    if os.name == "nt" and Path(executable).suffix.lower() in {".bat", ".cmd"}:
        quoted_args = subprocess.list2cmdline(list(args))
        command_line = f'call "{executable}" {quoted_args}'.rstrip()
        return ["cmd.exe", "/d", "/c", command_line]
    return [executable, *args]


def run_step(label: str, executable: str, *args: str, cwd: Path) -> None:
    print(f"\n=== {label} ===", flush=True)
    result = subprocess.run(command(executable, *args), cwd=cwd, check=False)
    if result.returncode:
        raise SetupError(f"{label} failed with exit code {result.returncode}.")


def connected_devices(adb: str) -> tuple[list[str], list[str]]:
    result = subprocess.run(
        command(adb, "devices"), cwd=ROOT, text=True, capture_output=True, check=False
    )
    if result.returncode:
        raise SetupError(f"adb devices failed:\n{result.stderr.strip()}")
    ready: list[str] = []
    unavailable: list[str] = []
    for line in result.stdout.splitlines()[1:]:
        fields = line.split()
        if len(fields) >= 2:
            (ready if fields[1] == "device" else unavailable).append(
                f"{fields[0]}\t{fields[1]}"
            )
    return ready, unavailable


def choose_device(adb: str, requested_serial: str | None) -> str:
    ready, unavailable = connected_devices(adb)
    if requested_serial:
        if not any(row.split("\t", 1)[0] == requested_serial for row in ready):
            details = "\n".join(unavailable) or "(none)"
            raise SetupError(
                f"ADB serial {requested_serial!r} is not authorized/connected.\n"
                f"Ready devices: {', '.join(row.split()[0] for row in ready) or '(none)'}\n"
                f"Other device states:\n{details}"
            )
        return requested_serial

    if not ready:
        details = "\n".join(unavailable) or "(none)"
        raise SetupError(
            "No authorized Android device found. Connect the phone by USB, enable USB debugging, "
            "accept the authorization prompt on the phone, then retry.\n"
            f"Other device states:\n{details}"
        )
    if len(ready) == 1:
        return ready[0].split("\t", 1)[0]

    print("Several authorized Android devices are connected:")
    for index, row in enumerate(ready, start=1):
        print(f"  {index}. {row}")
    while True:
        choice = input("Choose device number: ").strip()
        if choice.isdigit() and 1 <= int(choice) <= len(ready):
            return ready[int(choice) - 1].split("\t", 1)[0]
        print("Enter one of the listed numbers.")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Run Flutter checks, build the release APK, and install it using ADB."
    )
    parser.add_argument(
        "--build-only",
        action="store_true",
        help="Build and verify the APK without requiring a phone or running ADB install.",
    )
    parser.add_argument(
        "--serial",
        help="ADB serial to use when more than one Android device is connected.",
    )
    parser.add_argument(
        "--no-launch",
        action="store_true",
        help="Install the APK but do not open the app afterward.",
    )
    parser.add_argument(
        "--apk",
        type=Path,
        help="Install a previously built APK (for example, one downloaded from GitHub Actions).",
    )
    args = parser.parse_args()

    if not APP_DIR.is_dir():
        raise SetupError(f"Flutter app folder not found: {APP_DIR}")
    apk = args.apk.expanduser().resolve() if args.apk else APK_PATH
    if args.apk:
        if not apk.is_file() or apk.stat().st_size == 0:
            raise SetupError(f"APK does not exist or is empty: {apk}")
        print("Using a prebuilt APK; Flutter checks/build are skipped for that file.")
    else:
        flutter = find_tool("flutter")
        if not flutter:
            raise SetupError(
                "Flutter SDK was not found. Install Flutter, add flutter\\bin to PATH, "
                "and reopen this window. See docs/ANDROID_AUTO_INSTALL.md."
            )
    adb = None if args.build_only else find_tool("adb")
    if not args.build_only and not adb:
        raise SetupError(
            "ADB was not found. Install Android SDK Platform-Tools and add its platform-tools "
            "folder to PATH, or set ANDROID_HOME. See docs/ANDROID_AUTO_INSTALL.md."
        )

    print(f"Project: {ROOT}")
    print("App version: 8.1.0+810")
    if not args.apk:
        assert flutter is not None
        run_step("Resolve Flutter packages", flutter, "pub", "get", cwd=APP_DIR)
        run_step("Flutter static analysis", flutter, "analyze", cwd=APP_DIR)
        run_step("Flutter tests", flutter, "test", cwd=APP_DIR)
        run_step("Build release APK", flutter, "build", "apk", "--release", cwd=APP_DIR)

    if not apk.is_file() or apk.stat().st_size == 0:
        raise SetupError(f"Build reported success but APK is missing/empty: {apk}")
    digest = hashlib.sha256(apk.read_bytes()).hexdigest()
    checksum_file = Path(f"{apk}.sha256")
    if args.apk and checksum_file.is_file():
        checksum_fields = checksum_file.read_text(encoding="utf-8").split()
        if not checksum_fields:
            raise SetupError(f"SHA-256 file is empty: {checksum_file}")
        expected = checksum_fields[0].lower()
        if expected != digest.lower():
            raise SetupError(f"SHA-256 does not match {checksum_file}; refusing to install.")
        print(f"SHA-256 verified from {checksum_file.name}")
    print(f"\nAPK: {apk}")
    print(f"Size: {apk.stat().st_size:,} bytes")
    print(f"SHA-256: {digest}")

    if args.build_only:
        print("Build-only mode: no phone was modified.")
        return 0

    assert adb is not None
    serial = choose_device(adb, args.serial)
    print(f"\nInstalling on ADB device {serial}…")
    run_step("Install/replace app without uninstalling existing data", adb, "-s", serial, "install", "-r", str(apk), cwd=ROOT)
    print("Install succeeded. Existing app data was not explicitly cleared.")
    if not args.no_launch:
        run_step(
            "Launch Field Atlas",
            adb,
            "-s",
            serial,
            "shell",
            "monkey",
            "-p",
            APPLICATION_ID,
            "-c",
            "android.intent.category.LAUNCHER",
            "1",
            cwd=ROOT,
        )
    print("\nDone. Review and grant Bluetooth/Nearby devices permission on the phone when prompted.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SetupError as error:
        print(f"\nSETUP/BUILD ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
    except KeyboardInterrupt:
        print("\nCancelled.", file=sys.stderr)
        raise SystemExit(130)
