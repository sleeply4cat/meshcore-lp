#!/usr/bin/env python3
"""Flash one explicitly selected board through the Adafruit serial bootloader."""
import os
import shutil
import subprocess
import sys
import time

import serial
from serial.tools import list_ports

BOOT_IDS = {(0x239A, 0x00B3)}
APP_IDS = {(0x239A, 0x8029), (0x239A, 0x0029)}


def is_boot(port):
    ids = (port.vid, port.pid)
    if ids in APP_IDS:
        return False
    if ids in BOOT_IDS:
        # Some Arduino applications use the ProMicro bootloader VID/PID.
        return port.interface != "TinyUSB Serial"
    raise SystemExit("unsupported USB device")


def identity(port):
    # The interface suffix may change when switching USB configurations.
    return port.serial_number, (port.location or "").split(":")[0]


def select_target(path):
    if path == "auto":
        matches = [p for p in list_ports.comports() if (p.vid, p.pid) in APP_IDS | BOOT_IDS]
        if len(matches) != 1:
            raise SystemExit("set PORT explicitly when more than one board or no board is detected")
    else:
        matches = [p for p in list_ports.comports() if os.path.realpath(p.device) == os.path.realpath(path)]
    if len(matches) != 1 or not any(identity(matches[0])):
        raise SystemExit("cannot uniquely identify PORT by USB serial number or location")
    return matches[0]


def find_boot(target):
    matches = [p for p in list_ports.comports()
               if (p.vid, p.pid) in BOOT_IDS and is_boot(p)
               and all(not expected or expected == value
                       for expected, value in zip(target, identity(p)))]
    if len(matches) > 1:
        raise SystemExit("ambiguous bootloader identity")
    return matches[0].device if matches else None


def main():
    if len(sys.argv) != 3 or not os.path.isfile(sys.argv[2]):
        sys.exit("usage: dfu.py PORT existing-package.zip")
    port, pkg = sys.argv[1:]
    nrfutil = os.path.join(os.path.dirname(sys.executable), "adafruit-nrfutil")
    if not os.path.isfile(nrfutil):
        nrfutil = shutil.which("adafruit-nrfutil")
    if not nrfutil:
        sys.exit("adafruit-nrfutil not found")
    app = select_target(port)
    target = identity(app)
    if not is_boot(app):
        print(f"touching {app.device} at 1200 baud")
        try:
            with serial.Serial(app.device, 1200) as s:
                s.dtr = False
                time.sleep(0.1)
        except (serial.SerialException, OSError) as e:
            print("touch:", e)  # disconnect during reset is normal
        for _ in range(100):
            time.sleep(0.1)
            if find_boot(target):
                break
        else:
            sys.exit("selected bootloader port not found")
    for attempt in range(3):
        time.sleep(4)  # let modem managers finish probing the new port
        boot = find_boot(target)
        if not boot:
            sys.exit("selected bootloader disappeared")
        print(f"bootloader on {boot}, flashing {pkg} (attempt {attempt + 1})")
        r = subprocess.run([nrfutil, "dfu", "serial", "-pkg", pkg, "-p", boot, "-b", "115200", "--singlebank"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(r.stdout, end="")
        # Some nrfutil versions return zero even after a failed transfer.
        if r.returncode == 0 and "Failed to upgrade target" not in r.stdout:
            return
    sys.exit("serial DFU failed")


if __name__ == "__main__":
    main()
