#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# Diagnostic: why candle/gs_usb fails to open two boards on Windows.
# Lists how many 1209:CA01 devices pyusb sees, their serial numbers / interface
# classes, and whether candle can open each channel.

import logging
# Enable full python-can / pyusb internal logging
logging.basicConfig(level=logging.DEBUG)
for n in ("can", "can.interfaces.gs_usb", "gs_usb", "usb", "usb.backend"):
    logging.getLogger(n).setLevel(logging.DEBUG)

print("=" * 60)
print("1) pyusb enumerate VID 1209 : PID CA01")
print("=" * 60)
import usb.core
import usb.util

devs = list(usb.core.find(find_all=True, idVendor=0x1209, idProduct=0xCA01))
print(f"\nFound {len(devs)} 1209:CA01 device(s):")
for i, d in enumerate(devs):
    try:
        sn = usb.util.get_string(d, d.iSerialNumber) if d.iSerialNumber else "(no iSerialNumber)"
    except Exception as e:
        sn = f"(read serial failed: {e})"
    try:
        prod = usb.util.get_string(d, d.iProduct) if d.iProduct else "(no iProduct)"
    except Exception:
        prod = "?"
    print(f"  [{i}] bus={d.bus} address={d.address} serial={sn!r} product={prod!r}")
    for cfg in d:
        for itf in cfg:
            print(f"        cfg{cfg.bConfigurationValue} "
                  f"itf{itf.bInterfaceNumber} class=0x{itf.bInterfaceClass:02x} "
                  f"(expected vendor=0xff)")

print("\n" + "=" * 60)
print("2) try candle channel 0 / 1 one at a time (open then close, to avoid mutual occupation)")
print("=" * 60)
import can

for ch in (0, 1):
    try:
        b = can.Bus(interface="candle", channel=ch, fd=True,
                    bitrate=500000, data_bitrate=2000000)
        print(f"  channel={ch}: OK   info={b.channel_info}")
        try:
            b.shutdown()
        except Exception as e:
            print(f"    (shutdown ignored: {e})")
    except Exception as e:
        print(f"  channel={ch}: FAIL  {e!r}")

print("\n" + "=" * 60)
print("3) also try gs_usb (to confirm it is not a candle-only issue)")
print("=" * 60)
for ch in (0, 1):
    try:
        b = can.Bus(interface="gs_usb", channel=ch, bitrate=500000)
        print(f"  gs_usb channel={ch}: OK   info={b.channel_info}")
        try:
            b.shutdown()
        except Exception:
            pass
    except Exception as e:
        print(f"  gs_usb channel={ch}: FAIL  {e!r}")