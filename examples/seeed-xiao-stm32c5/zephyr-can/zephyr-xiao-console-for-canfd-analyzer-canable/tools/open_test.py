#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# Firmware A (gs_usb / CANnectivity) — Tier 1 open test.
# Verifies the USB vendor-class device + WinUSB/libusb + python-can control
# channel. Does not send CAN frames and needs no CAN peer.
#
# Install:  pip install "python-can[gs_usb]"
# Usage:    python open_test.py                 # channel=0, bitrate=500000
#           python open_test.py 0 250000        # specify channel / bitrate

import sys
import can

channel = int(sys.argv[1]) if len(sys.argv) > 1 else 0
bitrate = int(sys.argv[2]) if len(sys.argv) > 2 else 500000

print(f"python-can {can.__version__}  ->  open gs_usb channel={channel} bitrate={bitrate}")

try:
    bus = can.Bus(interface="gs_usb", channel=channel, bitrate=bitrate)
except Exception as e:
    print("\nOPEN FAILED:", repr(e))
    low = str(e).lower()
    if any(k in low for k in ("bit", "clock", "timing", "sample", "brp", "tseg", "sjw")):
        print("\n>> Known gotcha: python-can's gs_usb bitrate math only supports 48/80 MHz core clocks")
        print("   (python-can #1747). The STM32C5 FDCAN2 core clock is most likely neither.")
        print("   Fix in TEST_GUIDE.md §4 — paste back the core-clock value from the error,")
        print("   then set FDCAN2 to 48/80 MHz accordingly.")
    elif any(k in low for k in ("no device", "not found", "could not find", "no matching")):
        print("\n>> No gs_usb device found. Check:")
        print("   - the board is flashed with firmware A (gs_usb), not B (SLCAN);")
        print("   - VID 1209:PID CA01 is loaded with WinUSB in Device Manager (no yellow bang),")
        print("     if there is a bang, use Zadig to set it to WinUSB;")
        print('   - pip install "python-can[gs_usb]" is installed.')
    else:
        print("\n>> Unknown error, paste the full line above.")
    sys.exit(1)

print("\nOPEN OK")
print("  channel_info:", getattr(bus, "channel_info", "n/a"))
print("\nPASS: firmware A device + WinUSB/libusb + python-can control channel OK (no CAN frames sent).")
print("Next: connect a second CAN node and run loop.py to verify TX/RX.")

try:
    bus.shutdown()
except Exception:
    pass