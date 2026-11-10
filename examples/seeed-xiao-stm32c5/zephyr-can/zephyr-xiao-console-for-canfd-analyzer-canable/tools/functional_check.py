#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# Firmware A (gs_usb / CANnectivity) — full functional verification + python-can tutorial
# ===========================================================================
# This script is both a verification tool and a python-can quick-start. Each subcommand
# is commented to explain the corresponding python-can concept.
#
# Usage:
#   python functional_check.py caps              # 1) open + print device capabilities
#   python functional_check.py monitor 5         # 2) monitor 5s: live print + write capture.asc
#   python functional_check.py tx                # 3) send a full set of test frames (std/ext/RTR/FD)
#   python functional_check.py throughput 500    # 4) burst-send 500 frames to measure rate + success
#   python functional_check.py filter 0x200 0x700 5  # 5) monitor 5s after hardware filtering
#   python functional_check.py all 3             # run caps->monitor->tx->throughput in order
#
# Prerequisites: board flashed with firmware A; a peer node on the bus (CAN TX needs ACK).
# Install: pip install python-can python-can-candle
#          (the built-in gs_usb package is classic-only and crashes with struct.error on
#           FD frames; use the candle backend for FD)

import sys
import time
import can

# The core python-can object is can.Bus — every interaction starts from it.
# The gs_usb backend talks to the device over libusb/WinUSB (control transfers set
# parameters + bulk transfers send/receive frames).


# Which USB-CAN backend to use:
#   "candle"  -> python-can-candle, supports CAN FD (required for FD; built-in gs_usb is
#                classic-only and crashes)
#   "gs_usb"  -> built into python-can, classic CAN only
INTERFACE = "candle"


def open_bus(bitrate=500000, data_bitrate=2000000, filters=None):
    """Open the bus.
    - bitrate      : nominal (arbitration) rate, used by both classic and FD.
    - data_bitrate : FD data-phase rate (BRS frames); only used by candle.
    """
    if INTERFACE == "candle":
        bus = can.Bus(interface="candle", channel=0, fd=True,
                      bitrate=bitrate, data_bitrate=data_bitrate)
    else:
        bus = can.Bus(interface="gs_usb", channel=0, bitrate=bitrate)
    if filters:
        bus.set_filters(filters)  # hardware/driver-level filtering, only matching frames pass
    return bus


# ---------------------------------------------------------------------------
# 1) Capabilities probe
# ---------------------------------------------------------------------------
def cmd_caps():
    """Open the device and print the capabilities it reports. First confirm FD support
    and controller readiness."""
    bus = open_bus()
    print("=== gs_usb device ===")
    print("  channel_info :", bus.channel_info)
    # protocol==CAN_FD(1) means the device supports CAN FD; state should be ERROR_ACTIVE.
    print("  protocol     :", getattr(bus, "protocol", "n/a"),
          "(only CAN_FD=1 supports FD)")
    print("  state        :", getattr(bus, "state", "n/a"))
    print("\nNote: whether FD really works is decided by whether the FD frames in `tx` pass.")
    bus.shutdown()


# ---------------------------------------------------------------------------
# 2) Monitor (Notifier + Listener pattern — python-can's recommended RX style)
# ---------------------------------------------------------------------------
def cmd_monitor(duration=5):
    """Notifier starts a background thread running bus.recv() and dispatches each
    can.Message to a list of Listeners:
      - can.Printer()      -> print to screen
      - can.Logger(p.asc)  -> write a file (Vector ASC format, replayable in SavvyCAN)
    """
    bus = open_bus()
    print(f"=== Monitor {duration}s (also writing capture.asc, replayable in SavvyCAN) ===")
    notifier = can.Notifier(bus, [can.Printer(), can.Logger("capture.asc")])
    time.sleep(duration)
    notifier.stop()
    bus.shutdown()
    print("--> capture.asc written. SavvyCAN: File -> Load Vehicle / Bus Traffic -> ASC.")


# ---------------------------------------------------------------------------
# 3) Full TX — verify the send path category by category
# ---------------------------------------------------------------------------
def cmd_tx():
    """Send a representative set of frames. gs_usb's bus.send() returns only after the
    device TX-completes (i.e. got its ACK), so no exception = really on the bus."""
    bus = open_bus()

    def tx(label, msg):
        try:
            bus.send(msg, timeout=1.0)
            print(f"  OK   {label:22} {msg}")
        except can.CanError as e:
            print(f"  FAIL {label:22} {e}")

    print("=== Full TX ===")
    # can.Message fields: arbitration_id, data, is_extended_id(29bit), is_fd, bitrate_switch(BRS),
    #                     is_remote_frame(RTR). DLC is decided by len(data) (FD supports the
    #                     non-linear 0..64 DLC).
    # Note: is_extended_id defaults to True! Std frames must set False explicitly.
    tx("std 11-bit 8B",      can.Message(arbitration_id=0x123, is_extended_id=False,
                                         data=b"\x11\x22\x33\x44\x55\x66\x77\x88"))
    tx("std 0-byte",         can.Message(arbitration_id=0x100, is_extended_id=False))
    tx("ext 29-bit 8B",      can.Message(arbitration_id=0x1ABCDE, is_extended_id=True,
                                         data=b"\xAA\xBB\xCC\xDD\xEE\xFF\x00\x11"))
    tx("std RTR",            can.Message(arbitration_id=0x200, is_extended_id=False,
                                         is_remote_frame=True))
    # CAN FD (firmware A's headline feature):
    tx("FD 64B noBRS",       can.Message(arbitration_id=0x555, data=bytes(64),
                                         is_fd=True, bitrate_switch=False))
    tx("FD 64B +BRS",        can.Message(arbitration_id=0x556, data=bytes(64),
                                         is_fd=True, bitrate_switch=True))
    tx("FD 12B (DLC=12)",    can.Message(arbitration_id=0x557, data=bytes(12), is_fd=True))
    bus.shutdown()
    print("Note: if FD+BRS fails, data_bitrate is probably not set (older gs_usb); FD without BRS usually passes.")


# ---------------------------------------------------------------------------
# 4) Throughput / frame loss
# ---------------------------------------------------------------------------
def cmd_throughput(n=500):
    """Burst-send n frames to measure the real rate and success ratio. The rate is limited
    by the CAN bus + ACK round-trip, not the host CPU. A FAIL means bus congestion or the
    peer cannot keep up."""
    bus = open_bus()
    print(f"=== Burst TX {n} frames ===")
    t0 = time.time()
    ok = 0
    for i in range(n):
        try:
            bus.send(can.Message(arbitration_id=0x300 + (i & 0x0F), data=bytes([i & 0xFF] * 4)),
                     timeout=0.5)
            ok += 1
        except can.CanError:
            pass
    dt = max(time.time() - t0, 1e-6)
    print(f"  success {ok}/{n}, took {dt:.2f}s, rate {ok / dt:.0f} frames/s")
    bus.shutdown()


# ---------------------------------------------------------------------------
# 5) Filtering
# ---------------------------------------------------------------------------
def cmd_filter(can_id, mask, duration=5):
    """Hardware filtering: only frames matching (id & mask)==(can_id & mask) pass. mask=1
    means "care about this bit". Example: filter 0x200 0x700 -> only frames whose id's high
    3 bits == 010 (0x200..0x2FF) are received."""
    bus = open_bus(filters=[{"can_id": can_id, "can_mask": mask, "extended": False}])
    print(f"=== Filter id&{mask:#x}=={can_id & mask:#x}, monitor {duration}s ===")
    end = time.time() + duration
    seen = 0
    while time.time() < end:
        msg = bus.recv(timeout=0.5)
        if msg:
            print("  ", msg)
            seen += 1
    print(f"  received {seen} frames after filtering.")
    bus.shutdown()


# ---------------------------------------------------------------------------
def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "caps"
    if cmd == "caps":
        cmd_caps()
    elif cmd == "monitor":
        cmd_monitor(int(sys.argv[2]) if len(sys.argv) > 2 else 5)
    elif cmd == "tx":
        cmd_tx()
    elif cmd == "throughput":
        cmd_throughput(int(sys.argv[2]) if len(sys.argv) > 2 else 500)
    elif cmd == "filter":
        cmd_filter(int(sys.argv[2], 0), int(sys.argv[3], 0),
                   int(sys.argv[4]) if len(sys.argv) > 4 else 5)
    elif cmd == "all":
        d = int(sys.argv[2]) if len(sys.argv) > 2 else 3
        cmd_caps(); cmd_monitor(d); cmd_tx(); cmd_throughput(500)
    else:
        print(__doc__)


if __name__ == "__main__":
    main()