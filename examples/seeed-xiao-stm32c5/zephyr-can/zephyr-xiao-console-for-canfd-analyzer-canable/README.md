# XIAO STM32C5 CANable Console — gs_usb, CAN FD and AMOLED UI

Turns the Seeed XIAO STM32C5 into a single-channel USB-to-CAN / CAN FD adapter
using the CANnectivity `gs_usb` device class. The firmware also drives the
0.95-inch SH8501A AMOLED and provides a three-page CAN console.

The USB descriptors use **VID `0x1d50` : PID `0x606f`**, the classic
gs_usb/CANable ID. Linux therefore binds the in-tree `gs_usb` driver and creates
a SocketCAN interface such as `can0` automatically.

For step-by-step host setup and verification, see [TEST_GUIDE.md](TEST_GUIDE.md).

## Features

- Classic CAN 2.0 with 11-bit standard and 29-bit extended IDs.
- CAN FD frames up to 64 bytes, with optional bit-rate switching (BRS).
- Native SocketCAN support on Linux; Python access through `gs_usb` or `candle`
  backends on supported hosts.
- SH8501A 120×240 AMOLED with a vendored LVGL v8.4 UI:
  - **STATS**: USB channel state, TX/RX counts, TEC/REC and bus-off state.
  - **CONFIG**: current CAN mode, nominal/data bitrates and FD state.
  - **FRAMES**: a 16-entry TX/RX history with selectable frame details.
- Single-button navigation on PA0.
- Physical USART1 debug console; no USB CDC serial port is exposed.

The UI is **read-only**. CAN mode and bitrates are configured by the USB host;
the button only navigates the display and frame history.

## Hardware

| Function | Pin(s) / details |
|---|---|
| MCU | Seeed XIAO STM32C5 (`seeed-xiao-stm32c5`), STM32C5A3CG, Cortex-M33 |
| CAN | FDCAN2: RX = PB5, TX = PB13; on-board transceiver |
| CAN standby | PB14, controlled by the board's Zephyr CAN driver |
| USB | Full-Speed DRD: PA11 / PA12, vendor-class gs_usb |
| Display | SH8501A 0.95-inch 120×240 AMOLED, write-only SPI3 |
| Display SPI | SCK = PE2, MOSI/SDA = PB15; MISO unused |
| Display control | CS = PB0, DC = PA3, RES = PA2 |
| UI button | PA0, active low, on-board pull-up |
| Debug console | USART1: PA9 TX / PA10 RX, 115200 8N1 |

FDCAN2 is selected through the board's `zephyr,canbus = &fdcan2` chosen node, so
this example needs no CAN channel overlay. The CAN driver supports a CAN FD data
phase up to 8 Mbit/s; the host and every other node on the bus must use compatible
nominal and data-phase settings.

## AMOLED console

### Button controls

| Screen / state | Short press | Long press (≥600 ms) | Double click |
|---|---|---|---|
| STATS | Next screen | No action | No action |
| CONFIG | Next screen | No action | No action |
| FRAMES list | Next screen | Freeze list / select next frame | Open selected frame |
| FRAMES detail | No action | Scroll detail | Close detail |

Short presses cycle **STATS → CONFIG → FRAMES → STATS**. On FRAMES, the first
long press freezes the list and subsequent long presses move the selection.
Double-clicking opens the selected frame; while the detail view is open, long
presses scroll a long FD payload and a double click returns to the frozen list.

### Displayed state

- **TX** counts frames submitted by the USB host to the CAN controller (USB →
  CAN); **RX** counts frames received from CAN (CAN → USB). Both counters start
  at zero after reset. TX submission does not guarantee a later bus ACK.
- **TEC/REC** come from the Zephyr CAN controller state. The error display also
  indicates bus-off.
- **MOUNTED** means the host has configured and started the gs_usb CAN channel.
  USB enumeration alone can leave the display at **NO HOST** until the host opens
  the interface, for example with `ip link set can0 up` or `can.Bus(...)`.
- **CONFIG** shows the last successful host configuration. Before the first
  configuration request, bitrate fields can still be zero.
- **FRAMES** retains the newest 16 entries and displays three rows at a time.
  Selecting a frame freezes the list view so its details remain readable.

## Build and flash

### Prerequisites

- PlatformIO Core or PlatformIO IDE.
- A checkout of this `platform-seeedboards` repository. `set_modules.py` locates
  the vendored CANnectivity module relative to the example, so no separate west
  workspace or CANnectivity clone is required.

From the repository root:

```bash
cd examples/seeed-xiao-stm32c5/zephyr-can/zephyr-xiao-console-for-canfd-analyzer-canable
pio run -e seeed-xiao-stm32c5
```

The UF2 image is generated at:

```text
.pio/build/seeed-xiao-stm32c5/firmware.uf2
```

Double-tap **RESET** to enter the `XIAOC5BOOT` UF2 volume, then copy
`firmware.uf2` to that volume. This firmware owns USB as a vendor-class gs_usb
device, so there is no CDC ACM port and the usual 1200-bps UF2 reset trigger is
not available.

After reset, the AMOLED should show STATS and USART1 should report firmware and
SH8501A initialization messages at 115200 8N1. The CAN bridge is initialized
before the display. If display initialization fails, the error is logged over
USART1 and USB remains gs_usb; there is no CDC fallback.

`jobs = 2` is pinned in `platformio.ini` to avoid exhausting Windows memory when
compiling the large Zephyr/picolibc module tree.

## Host quick start

### Linux: native SocketCAN

Install `can-utils` if necessary, then run:

```bash
sudo modprobe gs_usb                         # normally loaded automatically
ip link                                      # confirm that can0 exists
sudo ip link set can0 up type can bitrate 500000
candump can0
```

From another terminal, transmit a Classic CAN frame:

```bash
cansend can0 123#DEADBEEF
```

For CAN FD at 500 kbit/s nominal and 2 Mbit/s data phase:

```bash
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 dbitrate 2000000 fd on
candump can0
```

For example, send an FD frame with BRS enabled:

```bash
cansend can0 123##1DEADBEEF
```

SavvyCAN can connect to this interface through **SocketCAN** on Linux.

### Windows and other Python hosts

Install both backends used by the supplied tools:

```bash
python -m pip install "python-can[gs_usb]" python-can-candle pyusb
```

On Windows, confirm that Device Manager shows `VID_1D50&PID_606F` using WinUSB.
If an older Windows installation does not bind WinUSB automatically, use
[Zadig](https://zadig.akeo.ie/) to assign **WinUSB** to that interface. Close
other USB-CAN applications before running a test so they do not hold the device.

Choose the backend according to the test:

| Backend | Intended use in this example |
|---|---|
| `gs_usb` | Classic CAN open/send/receive tests |
| `candle` (`python-can-candle`) | CAN FD and data-phase bitrate tests; used by the FD scripts |

A Classic CAN bus can be opened with:

```python
import can

bus = can.Bus(interface="gs_usb", channel=0, bitrate=500000)
try:
    # Sending in normal mode requires another active CAN node for ACK.
    bus.send(can.Message(arbitration_id=0x123, data=b"\xDE\xAD\xBE\xEF",
                         is_extended_id=False))
    print(bus.recv(timeout=2.0))  # also requires the peer to transmit
finally:
    bus.shutdown()
```

For CAN FD, use the `candle` backend and configure both bitrates:

```python
import can

bus = can.Bus(interface="candle", channel=0, fd=True,
              bitrate=500000, data_bitrate=2000000)
try:
    bus.send(can.Message(arbitration_id=0x555, data=bytes(64),
                         is_extended_id=False, is_fd=True,
                         bitrate_switch=True))
finally:
    bus.shutdown()
```

> Some `python-can` `gs_usb` releases only convert bit timing for 48 MHz or
> 80 MHz CAN core clocks ([python-can #1747](https://github.com/hardbyte/python-can/issues/1747)).
> If that backend reports a bit/timing error, use native SocketCAN on Linux or
> the supplied `candle`-based tools. See [TEST_GUIDE.md](TEST_GUIDE.md) for the
> complete test matrix and troubleshooting steps.

Windows has no native SocketCAN interface for this device. Use Python or another
application with explicit gs_usb/candle support; SavvyCAN's Windows SocketCAN
connection is not applicable.

## CAN bus requirements

- Connect CANH to CANH, CANL to CANL and GND to GND.
- Fit 120 Ω termination at each physical end of the bus.
- Configure compatible nominal and, for FD+BRS, data-phase bitrates on all nodes.
- A real transmit test needs a second active node to acknowledge frames. A
  single board in normal mode is not a complete TX/RX test.

The wire protocol is binary gs_usb, not SLCAN ASCII. Host applications exchange
real SocketCAN / `can.Message` frames:

- Classic CAN: 11-bit or 29-bit arbitration ID, 0–8 data bytes.
- CAN FD: up to 64 data bytes, optional BRS at the configured data bitrate.

## Test tools

These are host-side Python tools, not code compiled into the firmware. Run the
commands from this example directory.

A minimal bring-up sequence without CAN traffic is:

```bash
python tools/diag.py
python tools/open_test.py
python tools/functional_check.py caps
```

Then connect a second active CAN node and use the traffic tests below. See each
script's header for additional arguments.

| Command | Purpose |
|---|---|
| `python tools/open_test.py` | Open channel 0 through `gs_usb`; no CAN peer required |
| `python tools/loop.py` | Send one Classic CAN frame and wait for RX; requires a peer |
| `python tools/functional_check.py caps` | Open through `candle` and report capabilities |
| `python tools/functional_check.py monitor 5` | Monitor for 5 seconds and write `capture.asc` |
| `python tools/functional_check.py tx` | Send standard, extended, RTR and FD test frames |
| `python tools/functional_check.py throughput 500` | Burst-send 500 frames and report throughput |
| `python tools/functional_check.py filter 0x200 0x700 5` | Test reception with a filter |
| `python tools/roundtrip.py` | Two-board Classic CAN + FD byte-for-byte test through `candle` |
| `python tools/roundtrip_classic.py` | Two-board Classic CAN test through `gs_usb` |
| `python tools/fd_roundtrip.py` | Two-board FD test selecting devices by USB serial number |
| `python tools/diag.py` | Enumerate `1d50:606f` and run low-level backend diagnostics |
| `python tools/candle_min.py` | Minimal `candle` probe followed by a `gs_usb` comparison |
| `python tools/candle_ch.py [channel]` | Open one `candle` channel with FD enabled |

Before running `fd_roundtrip.py`, replace its `SER_TX` and `SER_RX` constants
with the serial numbers of the two boards under test. If channel-based tests
open the same board twice, use this serial-number-based script instead.

## Firmware configuration

USB/CAN options are in `zephyr/prj.conf`; device-tree changes are in
`zephyr/app.overlay`.

- `CONFIG_USB_DEVICE_STACK_NEXT=y` and `CONFIG_USBD_GS_USB=y` select gs_usb on
  the USB device-next stack.
- `CONFIG_CANNECTIVITY_USB_VID=0x1d50` and
  `CONFIG_CANNECTIVITY_USB_PID=0x606f` select the CANable ID recognized by the
  Linux driver. CANnectivity's default `0x1209:0xca01` is not matched by the
  in-tree Linux `gs_usb` ID table. If these values are changed, update host
  driver binding and the diagnostic scripts accordingly.
- `CONFIG_CAN=y` and `CONFIG_CAN_FD_MODE=y` enable FDCAN2 with CAN FD.
- `app.overlay` creates `gs_usb0`, repurposes SPI3 for the write-only panel,
  disables ADC1 to release PB0/PA2/PA3, and routes the console to USART1.
- `src/ui_data.c` maintains the UI snapshots and 16-entry frame history. The
  example-local CAN proxy supplies TX/RX frames and host configuration, while
  CANnectivity's upstream `.event` callback supplies USB channel state.

## Source layout

| Path | Responsibility |
|---|---|
| `src/main.c` | gs_usb registration, CAN channel selection and LVGL main loop |
| `src/can_console_proxy.c`, `src/can_console_proxy.h` | Example-local CAN device that forwards the full CAN API and observes UI data |
| `src/usb.c` | CANnectivity USB descriptors, initialization and host identification |
| `src/ui_data.c`, `src/ui_data.h` | Thread-safe UI snapshots, counters and frame-history ring |
| `src/lv_ui_stats.c` | STATS screen |
| `src/lv_ui_config.c` | CONFIG screen |
| `src/lv_ui_frames.c` | FRAMES list, selection and detail view |
| `src/lv_ui_pages.c` | Page switching and PA0 button state machine |
| `src/sh8501a.c`, `src/sh8501a_init_seq.h` | SH8501A SPI driver and initialization sequence |
| `src/lv_port_disp.c` | LVGL display buffer and flush callback |
| `src/lvgl`, `src/lv_fonts` | Vendored LVGL v8.4 and UI fonts |
| `zephyr/prj.conf`, `zephyr/app.overlay` | Kconfig and device-tree configuration |
| `set_modules.py` | CANnectivity module discovery for PlatformIO |
| `tools/` | Host-side USB/CAN verification scripts |
| `TEST_GUIDE.md` | Detailed verification procedures and troubleshooting |

## Implementation notes

- CANnectivity remains unmodified. `src/can_console_proxy.c` registers an
  example-local Zephyr CAN device between CANnectivity and the real
  `zephyr,canbus` controller. It forwards the complete `can_driver_api`, records
  host-submitted TX frames, mirrors RX frames by wrapping each CANnectivity
  filter callback (the M_CAN invokes only the callback associated with the
  matching hardware filter), and captures timing/mode/start updates for CONFIG. Only the upstream `.event`
  callback is registered in `src/main.c`.
- The proxy is compiled only by this example. Other examples continue to pass
  their real CAN controller directly to CANnectivity or their own application.
- `set_modules.py` points `ZEPHYR_EXTRA_MODULES` at the unmodified CANnectivity
  module by default. Set `CANNECTIVITY_MODULE` to use a different compatible
  checkout.
- LVGL v8.4 is vendored under `src/lvgl` to match the reference Keil UI. The
  platform's Zephyr LVGL v9 module is not used (`CONFIG_LVGL` remains unset).
- The panel uses RGB565 high-byte-first over 8-bit SPI. `LV_COLOR_16_SWAP=1` is
  set and the flush callback sends the LVGL buffer without another byte swap.
- Optional CANnectivity LED, timestamp and termination features are disabled;
  their matching application sources would need to be added before enabling
  them.

## Related examples

| Example | Difference from this firmware |
|---|---|
| [Minimal gs_usb CAN FD bridge](../zephyr-can-bridge-gsusb/README.md) | No AMOLED console; retains CANnectivity's different default USB VID/PID |
| [SLCAN USB-to-CAN/CAN FD bridge](../zephyr-can-bridge-slcan/README.md) | USB CDC serial / LAWICEL interface for SavvyCAN instead of binary gs_usb |
