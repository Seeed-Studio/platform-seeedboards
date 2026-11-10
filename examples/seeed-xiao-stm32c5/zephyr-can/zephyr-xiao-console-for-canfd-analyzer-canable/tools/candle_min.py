#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# Minimal candle probe: try candle channel=0 alone and cleanly (no pyusb enumeration,
# no gs_usb, so an in-process handle chain is ruled out). Confirms whether candle can
# reach the device at all.
#
#   python candle_min.py

import can

print("--- open candle channel=0 alone ---")
try:
    b = can.Bus(interface="candle", channel=0, fd=True,
                bitrate=500000, data_bitrate=2000000)
    print("OK:", b.channel_info)
    try:
        b.shutdown()
    except Exception:
        pass
except Exception as e:
    print("FAIL:", repr(e))

print("\n--- Compare: open gs_usb channel=0 alone (same process; candle failing does not affect it) ---")
try:
    b = can.Bus(interface="gs_usb", channel=0, bitrate=500000)
    print("OK:", b.channel_info)
    try:
        b.shutdown()
    except Exception:
        pass
except Exception as e:
    print("FAIL:", repr(e))