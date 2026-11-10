# XIAO STM32C5 — gs_usb (CANable) USB-to-CAN / CAN FD bridge

Turns the Seeed XIAO STM32C5 into a native SocketCAN USB-CAN adapter using the
CANnectivity `gs_usb` device class, ported from the Keil + CubeMX CANable
firmware. It enumerates as **VID `0x1d50` : PID `0x606f`** — the classic
gs_usb/CANable ID — so the in-tree Linux `gs_usb` host driver auto-binds it and
creates a real `can0` on plug, with no host-side action.

On top of the bare bridge it carries a **0.95" 120×240 AMOLED (SH8501A)** with a
three-page LVGL v8.4 UI — CAN statistics, live configuration, and a TX/RX frame
history with CAN FD detail — plus a single-button page controller.

```bash
modprobe gs_usb                                        # usually auto-loaded
ip link set can0 up type can bitrate 500000
candump can0
# CAN FD:
ip link set can0 up type can bitrate 500000 dbitrate 2000000 fd on
```

python-can reaches it cross-platform via `can.Bus(interface='gs_usb', ...)`.

## Hardware

| Function | Pin(s) |
|---|---|
| MCU | Seeed XIAO STM32C5 (`seeed-xiao-stm32c5`), STM32C5A3CG (Cortex-M33) |
| CAN | FDCAN2 — RX = PB5, TX = PB13; on-board transceiver (standby PB14 driven by the board's CAN driver) |
| USB | DRD Full-Speed, PA11 / PA12 (vendor-class gs_usb) |
| Display | SH8501A 0.95" 120×240 AMOLED; SPI3 write-only — SCK = PE2, MOSI/SDA = PB15, CS = PB0, DC = PA3, RES = PA2 |
| Button | PA0 (active low, on-board pull-up) |
| Debug console | USART1 — PA9 (TX) / PA10 (RX), 115200 8N1 |

* FDCAN2 is auto-bound via the board `zephyr,canbus = &fdcan2` chosen node — the
  example needs **no channel overlay**. CAN FD up to 8 Mb/s data phase.
* The panel is RGB565 **high-byte-first** on an 8-bit SPI, so `LV_COLOR_16_SWAP=1`
  and the flush callback sends the LVGL draw buffer as-is (no manual byte swap).
* Button: **short press** = next page, **long press** = select frame / scroll
  detail, **double click** = open / close the frame detail.

## Build and flash

```bash
cd stm32c5/zephyr-can/zephyr-canable
pio run -e seeed-xiao-stm32c5    # -> .pio/build/seeed-xiao-stm32c5/firmware.uf2
```

Flash: **double-tap RESET** to drop into the `XIAOC5BOOT` UF2 volume, then drag
`firmware.uf2` onto it. This firmware owns the USB device stack as gs_usb, so the
CDC 1200-bps UF2 trigger does **not** apply.

`jobs = 2` is pinned in `platformio.ini` to keep a full `-j<cores>` build from
OOM-ing `cc1.exe` on Windows (the Zephyr/picolibc module tree is huge).

## Configuration

All USB/CAN tuning lives in `zephyr/prj.conf`; pin conflicts are released in
`zephyr/app.overlay`.

* `CONFIG_USB_DEVICE_STACK_NEXT=y` + `CONFIG_USBD_GS_USB=y` — gs_usb over the
  device-next USB stack.
* `CONFIG_CANNECTIVITY_USB_VID=0x1d50` / `..._PID=0x606f` — the gs_usb/CANable ID
  the kernel driver matches. CANnectivity's own `0x1209:0xca01` is **not** in the
  kernel `id_table`, so it would never auto-create `can0`.
* `CONFIG_CAN=y` + `CONFIG_CAN_FD_MODE=y` — FDCAN2 with CAN FD.
* `app.overlay`:
  * `gs_usb0` device node (no explicit channel — CANnectivity auto-binds the
    board's `zephyr,canbus`).
  * SPI3 repurposed for the panel: MISO dropped, `st,soft-nss`, ADC1 disabled so
    PB0 / PA2 / PA3 fall back to GPIO.
  * Console `chosen` → `&usart1`, so `printk` reaches the physical UART instead of
    the (absent) CDC-ACM port.
* The LCD/UI data layer is `src/ui_data.c`, fed by optional gs_usb hooks
  (`.frame`, `.config`, `.event`) added to the CANnectivity module — see Notes.

## Frame format

There is no SLCAN-style ASCII framing here — frames are real SocketCAN /
`can.Message` objects end to end:

* **CAN 2.0**: 11-bit (std) or 29-bit (ext) arbitration ID, DLC 0–8.
* **CAN FD**: DLC 8–64, optional BRS with the data phase at the configured
  `dbitrate`.

Host side:

```python
can.Message(arbitration_id=0x123, data=b"...", is_extended_id=False)
can.Message(arbitration_id=0x555, data=bytes(64), is_fd=True, bitrate_switch=True)
```

## Test

Linux (the home turf — kernel bittiming works for **any** core clock):

```bash
sudo modprobe gs_usb
ip link                                         # should show can0
sudo ip link set can0 up type can bitrate 500000
candump can0 & cansend can0 123#DEADBEEF
```

Windows / cross-platform (python-can control channel, Tier 1):

```python
import can
bus = can.Bus(interface='gs_usb', channel=0, bitrate=500000)
bus.send(can.Message(arbitration_id=0x123, data=[0xDE,0xAD,0xBE,0xEF],
                     is_extended_id=False))
print(bus.recv(timeout=2.0))
bus.shutdown()
```

> Mind the python-can gs_usb bitrate clock quirk — its bittiming math hardcodes
> 48/80 MHz core clocks (python-can #1747). If `bitrate=500000` throws a
> bit/timing error on Windows, verify on Linux instead, or see `TEST_GUIDE.md` §4.

Run the helper scripts from `tools/` (see `TEST_GUIDE.md` §3–§5 for the expected
test tiers):

| Script | What it does |
|---|---|
| `open_test.py` | Tier 1 — open the device via `gs_usb`; no CAN peer needed |
| `loop.py` | Tier 2 — send/recv a frame (needs a second CAN node for ACK) |
| `functional_check.py` | Full functional pass — `caps` / `monitor` / `tx` / `throughput` / `filter` subcommands |
| `roundtrip.py` | Two-board byte-for-byte round-trip (classic + FD, `candle`) |
| `roundtrip_classic.py` | Two-board classic-CAN round-trip (`gs_usb`) |
| `fd_roundtrip.py` | Two-board CAN-FD round-trip, selected by serial number (`candle`) |
| `diag.py` | pyusb enumeration + open; prints each board's serial number |
| `candle_min.py` / `candle_ch.py` | Minimal `candle` / `gs_usb` channel-open probes |

## Notes

* Owns the USB device stack → no CDC-ACM monitor, no 1200-bps UF2 reset. Flash via
  double-tap RESET.
* **gs_usb hooks**: the `.frame` / `.config` / `.event` callbacks used by the UI
  data layer (`src/main.c` → `src/ui_data.c`) are part of the CANnectivity module
  vendored in this repo at `<repo>/zephyr/modules/cannectivity/` (`.event` is
  upstream; `.frame` / `.config` are added in
  `include/cannectivity/usb/class/gs_usb.h` and
  `subsys/usb/device_next/class/gs_usb.c`). `set_modules.py` points
  `ZEPHYR_EXTRA_MODULES` at that vendored module by default; set
  `$CANNECTIVITY_MODULE` to build against a different checkout. No platform-package
  edit is needed.
* LVGL v8.4 is vendored under `src/lvgl` (matching the reference Keil firmware);
  the platform's Zephyr lvgl v9 module stays off (`CONFIG_LVGL` unset).
* Optional CANnectivity app features (LED, timestamps, termination) are off;
  vendor the matching `app/src/*.c` and turn on the Kconfig to enable them.