#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# CLASSIC CAN round-trip self-test between two boards (both flashed with firmware A),
# using the gs_usb backend (verified able to reach the device; candle is access-denied
# on Windows, and FD cannot use it for now).
# channel=0 sends, channel=1 receives, compared byte-for-byte.
#
#   python roundtrip_classic.py

import can

print("Open two boards via gs_usb (classic 500k): channel=0(TX) + channel=1(RX)")
try:
    tx = can.Bus(interface="gs_usb", channel=0, bitrate=500000)
    rx = can.Bus(interface="gs_usb", channel=1, bitrate=500000)
except Exception as e:
    print("Open failed:", repr(e))
    print(">> If channel=0 OK, channel=1 FAIL: are both boards plugged in? both firmware A?")
    raise SystemExit(1)

print("  tx:", tx.channel_info, " rx:", rx.channel_info)

cases = [
    # Note: python-can's can.Message defaults is_extended_id=True! Std frames must set False explicitly.
    ("std 8B",   0x123,    b"\x11\x22\x33\x44\x55\x66\x77\x88", {"is_extended_id": False}),
    ("std 4B",   0x456,    b"\xDE\xAD\xBE\xEF", {"is_extended_id": False}),
    ("std 1B",   0x100,    b"\xA5", {"is_extended_id": False}),
    ("std 0B",   0x101,    b"", {"is_extended_id": False}),
    ("ext 8B",   0x1ABCDE, b"\xAA\xBB\xCC\xDD\xEE\xFF\x00\x11", {"is_extended_id": True}),
    ("ext 3B",   0x1F004,  b"\x01\x02\x03", {"is_extended_id": True}),
]
allok = True
for name, aid, data, extra in cases:
    rx.recv(timeout=0)  # drain any leftover
    sent = can.Message(arbitration_id=aid, data=data, **extra)
    try:
        tx.send(sent, timeout=2.0)
    except can.CanError as e:
        print(f"  FAIL {name:8}: send failed {e}"); allok = False; continue
    got = rx.recv(timeout=2.0)
    if got is None:
        print(f"  FAIL {name:8}: receiver got nothing in 2s"); allok = False; continue
    match = (got.arbitration_id == aid
             and bytes(got.data) == data
             and got.is_extended_id == extra.get("is_extended_id", False))
    allok = allok and match
    print(f"  {'PASS' if match else 'FAIL'} {name:8} id={aid:#06x} data={data.hex()}")

print("\n=== All PASS (classic end-to-end, bytes intact) ===" if allok
      else "\n=== Some FAILED, see each line above ===")
for b in (tx, rx):
    try:
        b.shutdown()
    except Exception:
        pass