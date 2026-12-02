# PWM duty (100 kHz, D9)

Fixed 100 kHz PWM on XIAO D9 (PA6 = TIM3_CH1, the only XIAO connector
pin with core-reachable hardware PWM) with AT commands setting the duty
cycle. At 100 kHz the ARR+1 is 480, so 25/50/75 % land on exact CCR
counts (120/240/360) and the duty step is 0.208 %. Responses read the
live PSC/ARR/CCR registers back, so duty quantization is never silent.

Console is USB CDC (115200, CRLF line ending, input case-insensitive):

| Command | Effect |
| --- | --- |
| `AT` | link check |
| `AT+HELP` | command list |
| `AT+PWM:D9=<duty_pct>` | set duty 0..100 % |
| `AT+PWM:D9?` | query effective settings |
| `AT+PWM:D9=STOP` | stop PWM, drive D9 low |
| `AT+PWM:CYCLE=START\|STOP` | auto-cycle duty 25/50/75 % every 2 s |

Example:

```text
AT+PWM:D9=25
+PWM:D9=STATE=RUN,FREQ=100000Hz,DUTY=25.000%,PSC=0,ARR=479,CCR=120,STEP=1/480
OK
```

The PWM runs from power-up at the default 50 % — a DMM on the pin reads
the average (3V3 supply: 25 % ≈ 0.83 V, 50 % ≈ 1.65 V, 75 % ≈ 2.48 V).

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
