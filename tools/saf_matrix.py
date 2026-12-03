"""SAF failure-matrix driver for AngelSound on a real Android device.

Runs the AngelSound SAF recordings folder through every fault the test
provider (tools/saf-fault-provider) can inject, and checks the app reports
failure honestly: no fake success, no lost take, no crash.

Why keyboard-driven: the app draws with SDL, so uiautomator sees an empty
window and tapping computed coordinates is fragile across devices (window
insets, display override, letterbox vs stretch all shift the buttons).  The
app has keyboard shortcuts, so this driver uses those: R record, S stop,
Space play/pause, Del delete.

The only unavoidable UI step is picking the SAF folder.  `setup` opens the
picker and waits for settings.txt to gain the provider URI, so a human taps
"allow access" once if the ROM refuses synthetic taps.

Prerequisites:
    adb install -r <app-debug.apk>
    adb install -r tools/saf-fault-provider/build/saf-fault-provider-debug.apk

Usage:
    py tools/saf_matrix.py devices          # list connected devices
    py tools/saf_matrix.py install APK      # install an APK (MIUI-safe)
    py tools/saf_matrix.py setup  [-s SER]  # pick the fault provider as the folder
    py tools/saf_matrix.py run    [-s SER]  # run the whole fault matrix
    py tools/saf_matrix.py fault NAME [-s SER]

`-s SER` picks the device when more than one is connected (default: the only
device, or the first USB one).
"""

import argparse
import os
import re
import subprocess
import sys
import time

APP = "moe.aimo.angelsound"
PROVIDER = "moe.aimo.saffault"
ACT = f"{APP}/.AngelSoundActivity"
# MSYS rewrites /sdcard/... into a Windows path unless this is set.
ENV = dict(os.environ, MSYS_NO_PATHCONV="1")

FAULTS = ["none", "create_null", "write_short", "write_throw",
          "delete_throw", "list_throw", "read_throw"]

# What the app must do for each fault.  save=ok means the take must land;
# save=fail means it must be refused with the provider folder unchanged.
EXPECT = {
    "none":         {"save": "ok"},
    "create_null":  {"save": "fail"},
    "write_short":  {"save": "fail"},
    "write_throw":  {"save": "fail"},
    "delete_throw": {"save": "ok"},
    "list_throw":   {"save": "ok"},
    "read_throw":   {"save": "ok"},
}

SERIAL = None  # resolved in main()


def _run(cmd, timeout=90):
    p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                       errors="replace", timeout=timeout, env=ENV)
    return p.returncode, ((p.stdout or "") + (p.stderr or "")).strip()


def adb(*args, timeout=90, check=False):
    cmd = ["adb"]
    if SERIAL:
        cmd += ["-s", SERIAL]
    cmd += list(args)
    rc, out = _run(cmd, timeout)
    if check and rc != 0:
        raise RuntimeError(f"adb {' '.join(args)} -> rc={rc}\n{out}")
    return out


def list_devices():
    out = _run(["adb", "devices", "-l"])[1]
    found = []
    for line in out.splitlines()[1:]:
        # adb separates the serial from the state with tabs on some hosts and
        # spaces on others, so split on any whitespace.
        parts = line.split()
        if len(parts) < 2 or parts[1] != "device":
            continue
        serial = parts[0]
        model = next((p.split(":", 1)[1] for p in parts if p.startswith("model:")),
                     "?")
        found.append((serial, model))
    return found


def resolve_serial(explicit):
    if explicit:
        return explicit
    found = list_devices()
    if not found:
        raise SystemExit("no device connected")
    if len(found) == 1:
        return found[0][0]
    # Prefer a USB device (no ':' in the serial) over a TCP one.
    for serial, _ in found:
        if ":" not in serial:
            return serial
    return found[0][0]


def key(code):
    adb("shell", "input", "keyevent", f"KEYCODE_{code}")


def set_fault(fault):
    adb("shell", "am", "start", "-a", "moe.aimo.saffault.SET",
        "-e", "fault", fault)
    time.sleep(1)


def provider_files():
    """The provider's own sandbox listing (its folder backs the SAF root)."""
    out = adb("shell", "run-as", PROVIDER, "ls", "-1", "files/folder")
    if "No such file" in out or "does not exist" in out:
        return []
    return [ln.strip() for ln in out.splitlines() if ln.strip()]


def app_settings():
    return adb("shell", "run-as", APP, "cat", "files/settings.txt")


def pid():
    return adb("shell", "pidof", APP).strip()


def crashed():
    return APP in adb("logcat", "-b", "crash", "-d")


def restart_app():
    adb("shell", "am", "force-stop", APP)
    time.sleep(1)
    adb("shell", "am", "start", "-n", ACT)
    time.sleep(6)


def grant_mic_if_asked():
    """The first Record raises the permission dialog; tap Allow once."""
    adb("shell", "uiautomator", "dump", "/sdcard/perm.xml")
    xml = adb("exec-out", "cat", "/sdcard/perm.xml")
    if "允许" not in xml and "Allow" not in xml:
        return
    for m in re.finditer(r'text="(允许|Allow)"[^>]*bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"',
                         xml):
        _, a, b, c, d = m.groups()
        adb("shell", "input", "tap", str((int(a) + int(c)) // 2),
            str((int(b) + int(d)) // 2))
        time.sleep(3)
        return


def record_and_stop():
    """R -> wait -> S, via keyboard so no coordinates are involved."""
    before = provider_files()
    key("R")
    time.sleep(2)
    grant_mic_if_asked()
    time.sleep(3)
    key("S")
    time.sleep(5)
    after = provider_files()
    return before, after


def cmd_devices():
    for serial, model in list_devices():
        kind = "tcp" if ":" in serial else "usb"
        print(f"{serial:24} {kind} {model}")
    return 0


def cmd_install(apk):
    """Install an APK, falling back to the system installer.

    Some MIUI/HyperOS builds refuse `adb install` with
    INSTALL_FAILED_USER_RESTRICTED because the "install over USB" switch needs
    a signed-in Mi account and a SIM.  Pushing the APK and opening it with the
    package installer works, at the cost of one confirm tap.
    """
    if not os.path.isfile(apk):
        print(f"no such file: {apk}")
        return 1
    rc, out = _run(["adb"] + (["-s", SERIAL] if SERIAL else []) +
                   ["install", "-r", apk], timeout=180)
    if rc == 0 and "Success" in out:
        print("installed via adb")
        return 0
    if "INSTALL_FAILED_USER_RESTRICTED" not in out:
        print(out)
        return 1
    print("adb install refused (MIUI USB-install switch); using the system installer")
    remote = "/sdcard/Download/as-install.apk"
    adb("push", apk, remote, check=True)
    adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
        "-d", f"file://{remote}",
        "-t", "application/vnd.android.package-archive")
    print("confirm the install on the device")
    return 0


def cmd_fault(name):
    set_fault(name)
    print(f"fault={name}")
    return 0


def cmd_setup():
    for pkg in (APP, PROVIDER):
        if pkg not in adb("shell", "pm", "list", "packages", pkg):
            print(f"{pkg} not installed - install it first")
            return 1
    if "saffault" in app_settings():
        print("folder already points at the fault provider")
        return 0
    set_fault("none")
    restart_app()
    print()
    print("== one manual tap may be needed ==")
    print("1. In AngelSound tap Folder (bottom-right area)")
    print("2. In the picker open the roots drawer (top-left) and pick 'SAF Faults'")
    print("3. Tap the bottom bar to allow access")
    print("Waiting up to 180s for settings.txt to contain the provider URI ...")
    for _ in range(60):
        if "saffault" in app_settings():
            print("folder picked")
            return 0
        time.sleep(3)
    print("timed out - settings.txt never got the provider URI")
    return 1


def cmd_run():
    if "saffault" not in app_settings():
        print("run `setup` first: the folder must point at the fault provider")
        return 1
    results = []
    for fault in FAULTS:
        set_fault(fault)
        restart_app()
        before, after = record_and_stop()
        grew = len(after) > len(before)
        alive = bool(pid())
        did_crash = crashed()
        save_ok = grew if EXPECT[fault]["save"] == "ok" else not grew
        verdict = "PASS" if (save_ok and alive and not did_crash) else "FAIL"
        results.append((fault, verdict, grew, alive, did_crash))
        print(f"\n== {fault} == {verdict}")
        print(f"  files before={len(before)} after={len(after)} grew={grew}"
              f" (expected {'save' if EXPECT[fault]['save'] == 'ok' else 'refuse'})")
        print(f"  alive={alive} crashed={did_crash}")
        if after:
            print(f"  provider now holds: {after}")
    print("\n==== summary ====")
    bad = 0
    for fault, verdict, grew, alive, did_crash in results:
        print(f"{fault:14} {verdict}  grew={grew} alive={alive} crashed={did_crash}")
        if verdict != "PASS":
            bad += 1
    print(f"\n{len(results) - bad}/{len(results)} passed")
    return 0 if bad == 0 else 1


def main():
    global SERIAL
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", nargs="?", default="run",
                    choices=["devices", "install", "setup", "run", "fault"])
    ap.add_argument("name", nargs="?",
                    help="fault name for `fault`, or the APK path for `install`")
    ap.add_argument("-s", "--serial", help="device serial (default: auto)")
    args = ap.parse_args()

    if args.cmd == "devices":
        return cmd_devices()
    SERIAL = resolve_serial(args.serial)
    if args.cmd == "install":
        if not args.name:
            print("install needs an APK path")
            return 2
        return cmd_install(args.name)
    if args.cmd == "fault":
        if not args.name:
            print("fault needs a name; one of: " + ", ".join(FAULTS))
            return 2
        return cmd_fault(args.name)
    if args.cmd == "setup":
        return cmd_setup()
    return cmd_run()


if __name__ == "__main__":
    sys.exit(main())
