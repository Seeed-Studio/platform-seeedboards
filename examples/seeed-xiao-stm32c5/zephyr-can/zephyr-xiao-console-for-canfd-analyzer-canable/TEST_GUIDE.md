# XIAO STM32C5 CANable Console — usage and test guide

This guide verifies the complete firmware: USB enumeration, gs_usb control and
data paths, Classic CAN / CAN FD traffic, the AMOLED console and the physical
UART debug output.

The firmware enumerates as **VID `0x1d50` : PID `0x606f`** (classic
gs_usb/CANable). It is not an SLCAN/CDC device and therefore exposes no USB
serial port.

## 1. Test matrix and prerequisites

| Host path | Classic CAN | CAN FD | Notes |
|---|---|---|---|
| Linux SocketCAN | Yes | Yes | Recommended; the kernel creates `can0` directly |
| Python `gs_usb` backend | Yes | Not used by the supplied FD tests | Some releases have the clock limitation described in §6 |
| Python `candle` backend | Yes | Yes | Install `python-can-candle`; used by the supplied FD scripts |

### Hardware

- One XIAO STM32C5 for USB enumeration and display checks.
- A second active CAN node for TX/RX tests. This can be another board running
  this firmware or a compatible CAN/CAN FD analyzer.
- CANH-to-CANH, CANL-to-CANL and common-ground wiring.
- 120 Ω termination at each physical end of the bus.
- Matching nominal bitrates on every node and matching data-phase bitrates for
  FD+BRS traffic.
- A USB-to-UART adapter on PA9/PA10 if USART1 diagnostics are needed.

A board in normal CAN mode needs another active node to acknowledge its frames.
USB-open and display tests do not need a CAN peer; real transmit tests do.

### Software

For Python-based tests, install all backends used by the tools:

```bash
python -m pip install "python-can[gs_usb]" python-can-candle pyusb
```

On Linux, also install `can-utils` for `candump` and `cansend`.

## 2. Build, flash and first boot

From the repository root:

```bash
cd examples/seeed-xiao-stm32c5/zephyr-can/zephyr-xiao-console-for-canfd-analyzer-canable
pio run -e seeed-xiao-stm32c5
```

Double-tap **RESET**, open the `XIAOC5BOOT` volume and copy:

```text
.pio/build/seeed-xiao-stm32c5/firmware.uf2
```

Do not use the CDC 1200-bps reset trigger: this firmware owns USB as gs_usb and
does not provide CDC ACM.

After reboot:

- Linux should create a SocketCAN interface such as `can0`.
- Windows Device Manager should show a `VID_1D50&PID_606F` device using WinUSB.
  If an older Windows installation does not bind WinUSB automatically, use
  [Zadig](https://zadig.akeo.ie/) to assign **WinUSB** to that interface.
- USART1 outputs diagnostics at **115200 8N1**, including SH8501A initialization
  status. There is no USB serial monitor output.

## 3. AMOLED and button smoke test

The display should boot to **STATS** and show USB, CAN statistics and error
state. All three screens are read-only: the host configures CAN, while PA0 only
navigates the UI. The FRAMES history retains the newest 16 entries. Use PA0 to
check all three screens:

| Screen / state | Short press | Long press | Double click |
|---|---|---|---|
| STATS | Go to CONFIG | No action | No action |
| CONFIG | Go to FRAMES | No action | No action |
| FRAMES list | Go to STATS | Select next frame | Open selected frame |
| FRAMES detail | No action | Scroll detail | Return to list |

Pass criteria:

1. Short presses cycle STATS → CONFIG → FRAMES → STATS.
2. On FRAMES, a long press changes the selected history entry.
3. A double click opens the selected entry and shows its ID, direction, flags
   and payload; another double click closes it.
4. During host traffic, TX/RX counters and history update, and CONFIG reflects
   the mode and bitrate supplied by the host.
5. With no host activity, the CAN bridge remains responsive to USB enumeration
   and the screen continues to refresh.

## 4. Linux verification

### 4.1 Enumeration and Classic CAN

```bash
sudo modprobe gs_usb
ip link
sudo ip link set can0 up type can bitrate 500000
candump can0
```

From another terminal:

```bash
cansend can0 123#DEADBEEF
```

The peer should receive standard ID `0x123` with payload `DE AD BE EF`. Traffic
received from the peer should appear in `candump` and on the FRAMES screen.

### 4.2 CAN FD

Bring the interface down before changing its configuration:

```bash
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 dbitrate 2000000 fd on
candump can0
```

Send FD traffic from a compatible peer, including a 64-byte frame with BRS. The
kernel computes bit timing from the device's reported clock and timing limits;
it is not restricted by the Python `gs_usb` clock conversion issue in §6.

SavvyCAN on Linux can use **Connection → SocketCAN → can0**.

## 5. Windows and other Python hosts

Windows does not create a native SocketCAN interface for gs_usb. Use the Python
backends below or another application with explicit gs_usb/candle support.
SavvyCAN's SocketCAN connection is Linux-specific; for SavvyCAN on Windows, use
the separate [SLCAN firmware](../zephyr-can-bridge-slcan/README.md) instead.

Close other programs that may already hold the USB device before starting a
test. Two-board scripts need exclusive access to both devices.

### 5.1 Tier 1 — USB open without a CAN peer

Run from this example directory:

```bash
python tools/open_test.py
# Optional channel and nominal bitrate:
python tools/open_test.py 0 500000
```

Pass criterion: `OPEN OK` and device `channel_info` are printed. This verifies
USB enumeration, WinUSB/libusb access and the gs_usb control channel without
sending a CAN frame.

For the `candle` backend used by the FD tools:

```bash
python tools/candle_ch.py 0
python tools/functional_check.py caps
```

### 5.2 Tier 2 — Classic CAN TX/RX with a peer

```bash
python tools/loop.py
```

The script sends `0x123#DEADBEEF` and waits two seconds for an inbound frame. A
successful send still requires a peer to ACK it; receiving a frame additionally
requires the peer to transmit.

For two boards running this firmware:

```bash
python tools/roundtrip_classic.py
```

This script opens channel 0 as TX and channel 1 as RX through `gs_usb`, then
checks standard/extended IDs and payloads byte-for-byte.

### 5.3 Tier 3 — CAN FD and functional coverage

The supplied FD scripts use `candle`, with 500 kbit/s nominal and 2 Mbit/s data
phase. Keep a compatible peer connected.

```bash
python tools/functional_check.py monitor 5
python tools/functional_check.py tx
python tools/functional_check.py throughput 500
python tools/functional_check.py filter 0x200 0x700 5
```

`monitor` also writes `capture.asc`. `tx` covers standard, extended, RTR, FD
without BRS and FD with BRS; a real bus peer is required for ACK and reception.

For a two-board Classic CAN + FD round trip:

```bash
python tools/roundtrip.py
```

For explicit board selection by USB serial number, edit `SER_TX` and `SER_RX` in
`tools/fd_roundtrip.py`, then run:

```bash
python tools/fd_roundtrip.py
```

Pass criterion: every case reports `PASS`, including FD 12-byte, FD 64-byte and
FD 64-byte+BRS, with matching IDs, flags and payload bytes.

## 6. Python `gs_usb` clock limitation

Some `python-can` `gs_usb` releases convert host bitrate requests only for
**48 MHz or 80 MHz CAN core clocks** ([python-can #1747](https://github.com/hardbyte/python-can/issues/1747)).
If `open_test.py` or `loop.py` reports a bit/timing/clock error, the USB device
may still be working; the failure can be in the host-side conversion.

Use one of these paths:

1. **Recommended:** verify through native SocketCAN on Linux.
2. Use the supplied `candle`-based tools for CAN FD and data-phase configuration.
3. Use a `gs_usb`/`python-can` version that supports the reported core clock.
4. Advanced: change the FDCAN2 core clock and regenerate firmware bit timing for
   a host backend that requires 48/80 MHz.

Do not troubleshoot this as a CAN wiring problem until USB open and the selected
host backend have been checked.

## 7. Tool reference

| Tool | Backend | CAN peer | Purpose |
|---|---|---|---|
| `open_test.py` | `gs_usb` | No | Open one channel and print device information |
| `loop.py` | `gs_usb` | Yes | Send one Classic CAN frame and wait for RX |
| `roundtrip_classic.py` | `gs_usb` | Two boards | Classic CAN byte-for-byte round trip |
| `functional_check.py` | `candle` | Depends on subcommand | Capabilities, monitor, TX, throughput and filtering |
| `roundtrip.py` | `candle` | Two boards | Classic CAN + FD byte-for-byte round trip |
| `fd_roundtrip.py` | `candle` | Two boards | FD round trip using configured USB serial numbers |
| `diag.py` | pyusb + both | No | Detailed enumeration and backend diagnostics |
| `candle_min.py` | `candle`, then `gs_usb` | No | Minimal backend comparison |
| `candle_ch.py` | `candle` | No | Open a selected channel with FD enabled |

## 8. Troubleshooting

| Symptom | Checks / action |
|---|---|
| No `can0` on Linux | Confirm VID:PID is `1d50:606f`, run `sudo modprobe gs_usb`, and inspect `dmesg` after reconnecting |
| Windows device has a driver warning | Assign WinUSB to the `VID_1D50&PID_606F` interface with Zadig |
| Python reports no device | Confirm this gs_usb firmware is flashed, check the VID:PID, install the backend packages, and close other USB-CAN programs |
| `gs_usb` open reports bit/timing/clock error | See §6; test Linux SocketCAN or the supplied `candle` tools |
| Device opens but TX fails or enters bus-off | Add an active peer, check ACK, bitrate, termination and CANH/CANL wiring |
| FD without BRS works but FD+BRS fails | Match `data_bitrate` on every node and use the `candle`-based FD tools |
| Two-board test opens the same board twice | Use distinct channels where supported, or select by serial number in `fd_roundtrip.py` |
| No USB serial monitor | Expected: this firmware has no CDC ACM; use USART1 PA9/PA10 at 115200 8N1 |
| AMOLED stays blank | Check USART1 for `sh8501a_init` status and verify the SPI3/CS/DC/RES connections listed in README.md |
| Button does nothing | Verify PA0 is not held by another circuit; short, long and double-click behavior depends on the current screen |

## 9. Choosing gs_usb or the separate SLCAN example

| | This firmware (gs_usb) | `zephyr-can-bridge-slcan` |
|---|---|---|
| USB interface | Vendor-class gs_usb | CDC ACM serial |
| Linux | Native SocketCAN | `slcand` / LAWICEL |
| Windows | Python or explicit gs_usb/candle application | SavvyCAN or serial/SLCAN application |
| SavvyCAN | SocketCAN on Linux | LAWICEL/SLCAN, including its CAN FD extension |
| CAN FD | Yes | Yes, through the SavvyCAN LAWICEL extension |
| AMOLED CAN console | Yes | Not part of that minimal bridge example |
| Relative throughput | Binary USB protocol | ASCII protocol has higher overhead |

Use this example when native Linux SocketCAN, binary gs_usb traffic and the
on-board console are the priorities. Use the SLCAN example when a serial-based
SavvyCAN workflow is more convenient.
