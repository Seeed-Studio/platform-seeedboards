# XIAO STM32C5 gs_usb bridge (firmware A / CANnectivity) — usage & test guide

Turns the XIAO STM32C5 into a **gs_usb** USB-CAN adapter (CANnectivity firmware).
It enumerates as a vendor-class USB device: **VID `0x1d50` : PID `0x606f`** — the classic
gs_usb/CANable ID. The Linux `gs_usb` driver auto-binds it, and Windows auto-loads
WinUSB via WCID.

> **Windows vs Linux reality**: A's home turf is **Linux native SocketCAN**
> (`modprobe gs_usb` → `can0`, bittiming works for any clock, SavvyCAN works via
> SocketCAN). Windows has no SocketCAN / kernel gs_usb, so it **only works through
> python-can's `gs_usb` backend** (via WinUSB), and there is a **bitrate clock gotcha**
> (see §4). SavvyCAN cannot reach A on Windows.

---

## 0. What it is / is not

- **Is**: a gs_usb vendor-class USB-CAN with **CAN FD** (up to 8 Mb/s data phase).
  Native SocketCAN (Linux) + python-can (all platforms).
- **Is not**: Serial/SLCAN (that is firmware B). A owns the USB vendor-class, has **no
  CDC serial port**, so the 1200-bps UF2 trigger does not apply — flash with double-tap
  RESET.
- On Windows A **only works through python-can** (not SavvyCAN).

---

## 1. Prerequisites (Windows)

```powershell
pip install "python-can[gs_usb]"
# installs python-can + the gs_usb package (jxltom/gs_usb, with libusb bindings)
```
- One data-capable USB cable.
- CAN TX/RX testing (Tier 2) needs a **second CAN node** (another XIAO / CAN analyzer /
  motor), with CANH/CANL + 120 Ω termination + common ground.

---

## 2. Build and flash

```bash
cd stm32c5/zephyr-can/zephyr-canable
pio run                   # produces firmware.uf2 (see platformio.ini for the env)
```
Flash: **double-tap RESET** → enter the `XIAOC5BOOT` volume → drag
`.pio/build/seeed-xiao-stm32c5/firmware.uf2` onto it.
(A owns the USB device stack, so `pio run -t upload`'s 1200-bps trigger is unavailable.)

After plugging in, Windows Device Manager should show a **VID 1D50 / PID 606F** device,
auto-loaded with **WinUSB** (no yellow bang).

> If there is a yellow bang (driver not auto-loaded, occasional on older Windows): use
> [Zadig](https://zadig.akeo.ie/) to set the VID 1D50:606F interface driver to
> **WinUSB** (replace/install), then continue.

---

## 3. Tier 1 — enumerate + python-can open (no CAN peer needed)

This step verifies the **USB vendor-class device + WinUSB + python-can control channel**
without sending CAN frames or needing a peer. Run:

```python
# open_test.py
import can
try:
    bus = can.Bus(interface='gs_usb', channel=0, bitrate=500000)
    print("OPEN OK ->", bus.channel_info)
    bus.shutdown()
except Exception as e:
    print("OPEN FAILED:", repr(e))
    s = str(e).lower()
    if any(k in s for k in ("bit", "clock", "timing", "sample", "brp", "tseg")):
        print(">> This is the §4 bitrate clock gotcha (core clock is not 48/80MHz). Go to §4.")
    elif any(k in s for k in ("no device", "not found", "find")):
        print(">> No device found. Check §2's WinUSB enumeration / VID:PID.")
```

**Pass criterion**: `OPEN OK` prints `channel_info` (with the gs_usb device info). This
proves A's device side works on Windows.

> Note: `bitrate=500000` sends BITTIMING at open time; if it hits §4's clock gotcha,
> **this step FAILs** — read §4 first.

---

## 4. ⚠️ Top Windows gotcha: bitrate only supports 48/80MHz core clocks

python-can's gs_usb implementation **hardcodes bittiming conversion for 48 MHz and
80 MHz CAN core clocks only** ([python-can #1747](https://github.com/hardbyte/python-can/issues/1747)).
Our STM32C5 FDCAN2 core clock is not necessarily either. If opening with
`bitrate=500000` reports a bit/timing error, this is why.

**How to confirm the core-clock value**: python-can's error, or `bus.channel_info`, usually
carries the gs_usb-reported `btconst`/`fclk_can` (core clock in Hz). Note this value.

**Three mitigations (by preference)**:

1. **Verify A on Linux** (easiest): the Linux kernel gs_usb driver computes bittiming for
   **any** core clock (using the kernel CAN bittiming calculator).
   `ip link set can0 up type can bitrate 500000` just works. A was designed for Linux
   native SocketCAN — see §6.
2. **Set the STM32C5 FDCAN2 core clock to 48 or 80 MHz** (overlay + reflash), so
   python-can's 48/80 conversion applies.
3. **Upgrade `gs_usb` / `python-can`** to a version that supports arbitrary clocks (if
   upstream has fixed #1747).

> This is also why **B is better for first verification on Windows**: B's SLCAN bitrate is
> set by the firmware itself via Zephyr's `can_set_bitrate` (supports any clock), bypassing
> python-can's 48/80 limitation.

---

## 5. Tier 2 — CAN TX/RX (needs a second CAN node)

Classic CAN TX requires a peer to ACK; a single node goes bus-off. So TX/RX needs a peer
(second XIAO / CAN analyzer / motor).

### Windows: python-can gs_usb

```python
# loop.py  (needs a CAN peer; recv only gets frames the peer sends)
import can, time
bus = can.Bus(interface='gs_usb', channel=0, bitrate=500000)
print("opened:", bus.channel_info)

# Send a frame (needs peer ACK)
bus.send(can.Message(arbitration_id=0x123, data=[0xDE,0xAD,0xBE,0xEF],
                      is_extended_id=False))
print("sent 0x123#DEADBEEF")

# Receive (only if the peer is transmitting)
msg = bus.recv(timeout=2.0)
print("recv:", msg)

# CAN FD frame example (A supports FD; data-phase rate per your bus config)
# bus.send(can.Message(arbitration_id=0x456, data=bytes(range(64)),
#                       is_fd=True, bitrate_switch=True))
bus.shutdown()
```

CAN FD: A supports it. `can.Message(..., is_fd=True, bitrate_switch=True, data=64 bytes)`.

---

## 6. Linux path (A's home turf, smoothest)

On Linux A is **native SocketCAN** — its biggest value over B, and the cleanest way
around §4's clock gotcha:

```bash
sudo modprobe gs_usb                 # usually already loaded; VID 1D50:606F is in the kernel id_table
ip link                              # should show can0
sudo ip link set can0 up type can bitrate 500000   # kernel computes bittiming, any clock works
candump -i can0                      # receive
cansend can0 123#DEADBEEF            # send
# CAN FD:
# sudo ip link set can0 up type can bitrate 500000 dbitrate 2000000 fd on
```

**SavvyCAN (Linux only)**: Connection → SocketCAN → `can0`. SavvyCAN cannot reach A on
Windows.

---

## 7. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Yellow bang in Device Manager | WinUSB not auto-loaded → Zadig sets 1D50:606F to WinUSB. |
| python-can "no device / not found" | VID:PID not recognized by the gs_usb package; or driver not set to WinUSB; or the board is not flashed with A (B has no such device). |
| Open reports bit/timing/clock error | **§4 clock gotcha**. Confirm the core-clock value and apply a §4 mitigation. |
| `OPEN OK` but no ACK / bus-off after `send` | Single node without a peer. Add a second CAN node. |
| TX/RX completely silent | ① transceiver standby (PB14); ② mismatched bitrates; ③ CANH/CANL swapped; ④ missing 120 Ω termination; ⑤ no common ground. |
| Want CAN self-test without extra hardware | A has no serial loopback handshake like B; gs_usb loopback mode is only partially exposed by python-can. Prefer Linux `ip link ... type can` + self TX/RX, or temporarily set CANnectivity to loopback (advanced). |

## 8. Known limitations & comparison with B

| | Firmware A (gs_usb) | Firmware B (SLCAN) |
|---|---|---|
| Windows verification | python-can (WinUSB); has the §4 clock gotcha | Serial + SavvyCAN/python-can, no clock gotcha |
| Linux verification | Native SocketCAN `can0` (smoothest) | `slcand` → SocketCAN |
| SavvyCAN | Linux only | All platforms (Lawicel) |
| CAN FD | ✅ supported | ❌ classic CAN only |
| Driver-free | Linux kernel gs_usb; Windows WCID WinUSB | Serial, driver-free everywhere |
| Standalone no-hardware self-test | Harder (no serial loopback) | ✅ `V→V1013` + loopback mode |

**Recommendation**: on Windows, **verify the link with B first** (easiest); do A's real
validation on Linux (native SocketCAN, avoids the clock gotcha). Verifying A on Windows
mainly confirms enumeration + python-can can open; if CAN TX/RX hits §4, apply the
mitigations.