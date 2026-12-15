# USB PD sink (5 V contract)

On CC attach this sample runs the full USB PD sink protocol with the
source (Source_Capabilities -> Request -> Accept -> PS_RDY) and
negotiates the Fixed 5 V PDO with the highest available current. It is
fully automatic at power-up: plug a PD source and the contract stands
within ~100 ms — Type-C alone caps current at 3 A, a PD contract
unlocks more.

The engine (`src/pd_process.c`) is a plain-C, register-level port of the
WCH EVT USBPD_SNK stack; `main.cpp` owns time and console and feeds
`millis()` deltas into `PD_Task()`. The CC1/CC2 lines land on PC14/PC15
with on-board 5.1k Rd (UFP/sink role).

**Safety — read before flashing anything else to this board**: the
XIAO CH32X035 VBUS path is 5 V-only (ESD5Z5V0 TVS, GLF72101 load switch
and BL8028 buck, all 6 V-class). This engine only ever requests Fixed
5 V PDOs and re-asserts <= 5000 mV before every transmission; the
`AT+PD:VOLT` command accepts no other value. Never run firmware that
requests a higher voltage on this board.

Console is USB CDC (115200, CRLF, input case-insensitive), so it needs a
host that carries USB data: a PD wall charger powers the board and the
contract is still negotiated, but there is no console to talk to. Main
commands: `AT+HELP`, `AT+PD:STATUS?` (state / CC channel / contract /
error count), `AT+PD:CAP?` (decoded source capabilities), `AT+PD:REQ=
START|STOP` (negotiation gate), `AT+PD:VOLT=5000`. Events such as
`+PD:EVT=ATTACH,CC=CC1,RPCUR=3A` and `+PD:EVT=CONTRACT,VOLT=5000,
CURR=3000,PDO=1` are reported automatically; a status line prints every
5 s.

The board is powered from the port under test — unplugging reboots it.

## Build and upload

```shell
pio run                # build
pio run -t upload      # UF2 upload via the 1200-bps CDC touch
pio device monitor     # 115200
```
