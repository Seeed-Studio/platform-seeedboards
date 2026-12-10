.. _xiao_nrf54lm20b:

XIAO nRF54LM20B
###############

Overview
========

The XIAO nRF54LM20B is a compact development board from Seeed Technology based on the
Nordic nRF54LM20B SoC with the Axon NPU (Neural Processing Unit).

Hardware
========

- Nordic nRF54LM20B SoC (ARM Cortex-M33 + RISC-V FLPR core)
- 512 KB SRAM
- 2 MB RRAM (code flash)
- 128 Mbit SPI NOR flash (PY25Q128HA)
- Bluetooth LE (SoftDevice Controller)
- IEEE 802.15.4
- NFC
- USB HS
- nPM1300 PMIC with battery charging
- LSM6DSV16X 6-axis IMU
- MSM261DGT006 PDM microphone
- RGB LED
- User button
- XIAO 28-pin header (D0-D27, with ADC, I2C, SPI, UART)

Supported Features
==================

- ADC
- Counter
- DMIC
- GPIO
- I2C
- I2S
- PWM
- SPI
- Watchdog
- Bluetooth LE
- IEEE 802.15.4
- USB

Connections and IOs
===================

LEDs
----

- Red LED   : P1.22 (GPIO1.22, active high)
- Blue LED  : P1.23 (GPIO1.23, active high)
- Green LED : P1.24 (GPIO1.24, active high)

Push Buttons
------------

- Button 0  : P0.09 (GPIO0.09, active low with pull-up)

Serial Port
-----------

- Console UART (UART20): TX=P1.11, RX=P1.10
- XIAO UART (UART21):   TX=P1.08, RX=P1.09

I2C
---

- XIAO I2C (I2C22): SDA=P1.03, SCL=P1.07
- IMU I2C (I2C30):  SDA=P0.08, SCL=P0.07

SPI
---

- XIAO SPI (SPI23): SCK=P1.04, MOSI=P1.06, MISO=P1.05
- Flash SPI (SPI00): SCK=P2.01, MOSI=P2.02, MISO=P2.04, CS=P2.05

Programming and Debugging
=========================

This board supports the following debug interfaces:

- J-Link
- nrfutil

Flashing
--------

Applications are flashed over USB, no debug probe needed. ``west flash``
opens the application's CDC ACM port at 1200 baud, the board reboots into
its factory MCUboot firmware loader, and the loader takes the signed
application image (``dfu_application.zip``) over its own USB MCUmgr port.
This needs ``nrfutil`` with its mcu-manager plugin. The nrfutil of the nRF
Connect SDK toolchain does not include it; ``nrfutil install mcu-manager``
adds it. The bootloader itself is never replaced.

An application that does not answer the 1200-bps request (it crashed, or it
was built with ``CONFIG_CDC_TOUCH_DFU=n``) is recovered by holding Button 0
while pressing reset; ``west flash`` then finds the loader on its own.

With a debug probe on the SWD pads instead:

.. code-block:: console

   west flash --runner nrfutil
   west flash --runner jlink

These write whole images. The bootloader a build compiles is not the factory
one, so flash the application slot alone (``zephyr.signed.bin``), not
``merged.hex``.

Debugging
---------

.. code-block:: console

   west debug --runner jlink
