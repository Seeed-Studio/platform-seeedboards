#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# CAN round-trip self-test between two boards (both flashed with firmware A) — full
# classic + CAN FD coverage. The board on channel=0 sends, channel=1 receives, compared
# byte-for-byte (including 64-byte FD frames). Uses the candle backend (python-can-candle)
# — the built-in gs_usb package is classic-only and crashes on FD.
#
# Prerequisites: both XIAO boards flashed with firmware A; CAN_H to CAN_H and
# CAN_L to CAN_L, common ground, 120 ohm termination; both USB-powered.
# Install: pip install python-can python-can-candle
#
#   python roundtrip.py

import can

# Varying 64/12-byte patterns to verify byte integrity (truncation/swap/misalignment detectable)
FD64 = bytes((i * 7 + 3) & 0xFF for i in range(64))
FD12 = bytes((i * 7 + 3) & 0xFF for i in range(12))

print("Open two boards via candle (fd=True, nominal 500k / data 2M): channel=0(TX) + channel=1(RX)")
try:
    tx = can.Bus(interface="candle", channel=0, fd=True, bitrate=500000, data_bitrate=2000000)
    rx = can.Bus(interface="candle", channel=1, fd=True, bitrate=500000, data_bitrate=2000000)
except Exception as e:
    print("Open failed:", repr(e))
    print(">> Check: pip install python-can-candle; both boards flashed with firmware A; both USB-plugged.")
    raise SystemExit(1)

print("  tx:", tx.channel_info, " rx:", rx.channel_info)
print("  (If both infos are identical = channel did not map to two boards; fix addressing.)\n")

cases = [
    ("std 8B",       0x123,     b"\x11\x22\x33\x44\x55\x66\x77\x88", {}),
    ("std 4B",       0x456,     b"\xDE\xAD\xBE\xEF", {}),
    ("std 0B",       0x101,     b"", {}),
    ("ext 8B",       0x1ABCDE,  b"\xAA\xBB\xCC\xDD\xEE\xFF\x00\x11", {"is_extended_id": True}),
    # CAN FD (firmware A's headline feature; both boards need fd=True to round-trip):
    ("FD 12B",       0x557,     FD12, {"is_fd": True}),
    ("FD 64B noBRS", 0x555,     FD64, {"is_fd": True}),
    ("FD 64B +BRS",  0x556,     FD64, {"is_fd": True, "bitrate_switch": True}),
]

allok = True
for name, aid, data, extra in cases:
    rx.recv(timeout=0)  # drain receiver leftover
    sent = can.Message(arbitration_id=aid, data=data, **extra)
    try:
        tx.send(sent, timeout=2.0)
    except can.CanError as e:
        print(f"  FAIL {name:14}: send failed {e}")
        allok = False
        continue
    got = rx.recv(timeout=2.0)
    if got is None:
        print(f"  FAIL {name:14}: receiver got nothing in 2s (CAN wiring/termination/channel addressing?)")
        allok = False
        continue
    match = (got.arbitration_id == aid
             and bytes(got.data) == data
             and got.is_extended_id == extra.get("is_extended_id", False)
             and got.is_fd == extra.get("is_fd", False)
             and got.bitrate_switch == extra.get("bitrate_switch", False))
    allok = allok and match
    head = data[:8].hex()
    tail = ".." if len(data) > 8 else ""
    print(f"  {'PASS' if match else 'FAIL'} {name:14} id={aid:#06x} "
          f"data={head}{tail}({len(data)}B) fd={extra.get('is_fd', False)} "
          f"brs={extra.get('bitrate_switch', False)}")

print("\n=== All PASS (classic+FD end-to-end, bytes intact) ===" if allok
      else "\n=== Some FAILED, see each line above ===")

for b in (tx, rx):
    try:
        b.shutdown()
    except Exception:
        pass   # libusb Windows shutdown occasionally access-violates, ignore