# Blink

Blinks the green user LED (PA4, active low) once per second and prints one
line per second over USB CDC.

## Reading the LED

The LED doubles as a port-state indicator, no serial tool needed:

| LED pattern            | Meaning                                        |
| ---------------------- | ---------------------------------------------- |
| plain 1 Hz square wave | running, host has not opened the serial port   |
| double flash per second | the host opened the port (DTR seen)           |

## Serial

115200 8N1 over USB CDC. The core drops everything written before the host
opens the port (DTR), so the sketch prints a `CDC connected after N ms`
line at the moment the port opens instead of waiting for the host at boot.
The terminal must assert DTR: some Windows serial tools leave the DTR
checkbox off by default and then see nothing while the LED keeps the
plain square wave - enable DTR and the LED switches to the double flash.
Lines printed before the port opens are dropped, not buffered.

Find the port by the board's USB identity `2886:8035` (not by COM number,
which changes between machines):

```
pio device monitor --baud 115200
```

PlatformIO's port autodetect can pick a wrong COM port when several
adapters are attached - pass the board's port explicitly if the monitor
stays silent while the LED already shows the double flash.
