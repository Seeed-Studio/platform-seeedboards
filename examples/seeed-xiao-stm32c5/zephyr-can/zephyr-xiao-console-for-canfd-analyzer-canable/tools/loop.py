#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# Firmware A (gs_usb / CANnectivity) — Tier 2 CAN loop test.
# WARNING: needs a second CAN node (classic CAN TX requires an ACK). Run
# open_test.py first and confirm it passes.
#
# Usage:  python loop.py                   # channel=0, bitrate=500000

import sys
import can

channel = int(sys.argv[1]) if len(sys.argv) > 1 else 0
bitrate = int(sys.argv[2]) if len(sys.argv) > 2 else 500000

bus = can.Bus(interface="gs_usb", channel=channel, bitrate=bitrate)
print("opened:", bus.channel_info)

# Send one frame (needs a peer on the bus to ACK, otherwise bus-off)
frame = can.Message(arbitration_id=0x123, data=[0xDE, 0xAD, 0xBE, 0xEF],
                    is_extended_id=False)
try:
    bus.send(frame, timeout=2.0)
    print(f"sent  {frame}")
except can.CanError as e:
    print("send FAILED (single node without ACK -> bus-off? add a second CAN node):", e)

# Receive (only works if the peer is transmitting)
print("waiting 2s for inbound frames...")
msg = bus.recv(timeout=2.0)
print("recv:", msg)

# CAN FD (supported by A; data-phase rate per your bus config):
#   fd = can.Message(arbitration_id=0x456, data=bytes(range(64)),
#                     is_fd=True, bitrate_switch=True)
#   bus.send(fd)

bus.shutdown()