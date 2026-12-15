/*
 * pd-sink: USB PD sink 5V max-current negotiation
 *
 * On CC attach the firmware runs the full PD sink protocol with the
 * source (Source_Capabilities -> Request -> Accept -> PS_RDY) and
 * negotiates the Fixed 5V PDO with the highest available current
 * (AUTO at power-up, zero operator interaction: EE plugs the 5V/5A
 * source and the contract stands within ~100 ms; the 4A electronic
 * load on the 5V castellated pad then rides on that contract).
 *
 * SAFETY: the board VBUS path is 5V-only (D4 ESD5Z5V0 TVS, U7 GLF72101
 * load switch, U11 BL8028 buck - all 6V-class). The engine (pd_process.c)
 * only ever requests Fixed 5V PDOs and re-asserts <= 5000 mV before
 * every transmission; AT+PD:VOLT rejects any other value with RANGE.
 * Never run firmware on this board that requests a higher voltage.
 *
 * Time base: no TIMx handler exists in this sample - the Arduino core
 * owns all timer IRQ vectors (HardwareTimer.cpp, non-weak). millis()
 * deltas feed the engine through PD_Task(); EVT Delay_Us (SysTick
 * reprogramming) is replaced by the pd_delay_us/ms bridge below.
 *
 * Control port: USB CDC (board_build.usb_cdc, on by default), 115200
 * 8N1, CRLF (lone CR/LF accepted); with the CDC stack off it is USART1
 * on D6(TX)/D7(RX). AT-style, not a strict port: the boot banner and a
 * 5s status line stay. The CDC console needs a host that carries USB
 * data - a PD wall charger powers the board and the contract is still
 * negotiated, but there is nobody to talk to.
 *
 * Power note: powered from the port under test, unplugging reboots the
 * board (banner re-reports after replug). Live DETACH/LOST distinction
 * needs battery (TP7 pads) or auxiliary 3V3.
 */

#include <Arduino.h>
#include "ch32x035.h"
#include "xiao_ch32x035.h"
#include "pd_process.h"

/* ---------------- delay bridge (engine is C, no Arduino headers) ---------------- */

extern "C" void pd_delay_us(uint32_t us)
{
    delayMicroseconds(us);
}

extern "C" void pd_delay_ms(uint32_t ms)
{
    delay(ms);
}

/* ---------------- constants / report state ---------------- */

#define STATUS_PERIOD_MS   5000UL
#define CMD_BUF_LEN        256

enum {
    RS_UNATTACHED = 0,   /* no CC attach */
    RS_ATTACHED,         /* attached, no PD yet (non-PD source or negotiating) */
    RS_NEGOTIATING,      /* Request sent / Accept pending */
    RS_CONTRACTED,       /* PS_RDY seen: 5V contract live */
    RS_REFUSED,          /* SrcCap had no Fixed 5V PDO (illegal source) */
    RS_STOPPED,          /* AT+PD:REQ=STOP gate */
    RS_RECOVERING,       /* soft/hard reset ladder active */
};

static const char *const g_state_str[] = {
    "UNATTACHED", "ATTACHED", "NEGOTIATING", "CONTRACTED",
    "REFUSED", "STOPPED", "RECOVERING",
};

static const char *const g_type_str[] = { "FIX", "BAT", "VAR", "APDO" };

static uint8_t g_err_cnt = 0;              /* RESET/LOST occurrences */
static const char *g_last_err = "NONE";

static uint8_t g_rpcur_crossed = 0;        /* ladder result at ATTACH time */

static uint32_t g_last_ms = 0;             /* millis() feed anchor */
static uint32_t g_hb_last_ms = 0;          /* heartbeat anchor */

static char g_line[CMD_BUF_LEN];
static uint16_t g_line_len = 0;
static bool g_line_overflow = false;

/* ---------------- helpers ---------------- */

/* Blocking boot blink; only used in setup() (family boot language). */
static void blink_user(uint8_t times, uint32_t on_ms, uint32_t off_ms)
{
    for (uint8_t i = 0; i < times; i++) {
        digitalWrite(LED_USER, LED_USER_ON);
        delay(on_ms);
        digitalWrite(LED_USER, LED_USER_OFF);
        delay(off_ms);
    }
}

/* Rp current class from the ladder result. */
static const char *rpcur_str(uint8_t crossed)
{
    switch (crossed) {
    case 1:  return "DEFAULT";   /* 0.22-0.45V, default Rp (0.5/0.9A) */
    case 2:
    case 3:  return "UNKNOWN";   /* 0.45-0.66V, non-standard level */
    case 4:
    case 5:  return "1.5A";      /* 0.66-1.23V */
    case 6:  return "3A";        /* above 1.23V */
    default: return "NONE";      /* below 0.22V */
    }
}

/* Derive the AT-visible state from engine signals. STOPPED only when no
 * contract is live: a contract needs no keepalive, so a kept contract
 * still reports CONTRACTED while the gate is closed (dropping a contract
 * on this board means unplugging - a Hard Reset power-cycles VBUS). */
static uint8_t report_state(void)
{
    uint8_t es;

    if (!PD_Connected) {
        return RS_UNATTACHED;
    }
    if (!PD_Get_Enabled() && !PD_Contract_Valid) {
        return RS_STOPPED;
    }
    es = PD_Get_Engine_State();
    if (es == STA_RX_ACCEPT_WAIT || es == STA_RX_PS_RDY_WAIT) {
        return RS_NEGOTIATING;
    }
    if (es == STA_TX_SOFTRST || es == STA_TX_HRST) {
        return RS_RECOVERING;
    }
    if (PD_Contract_Valid) {
        return RS_CONTRACTED;
    }
    if (PD_Cap.count > 0 && PD_Cap.selected == 0) {
        return RS_REFUSED;
    }
    return RS_ATTACHED;
}

static const char *cc_str(void)
{
    if (PD_CC_Channel == 1) return "CC1";
    if (PD_CC_Channel == 2) return "CC2";
    return "-";
}

/* ---------------- event latch polling ---------------- */

static void pd_event_poll(void)
{
    uint8_t ev;

    /* read-and-clear under masked interrupts so a bit latched by the
     * engine between the load and the store is not lost */
    __disable_irq();
    ev = PD_Events;
    PD_Events = 0;
    __enable_irq();

    if (ev & PD_EVT_RESET_RX) {
        g_err_cnt++;
        g_last_err = "RESET";
    }
    if (ev & PD_EVT_RESET_TX) {
        g_err_cnt++;
        g_last_err = "RESET";
    }
    if (ev & PD_EVT_LOST) {
        g_err_cnt++;
        g_last_err = "LOST";
    }

    if (ev & PD_EVT_ATTACH) {
        g_rpcur_crossed = PD_Scan_Rpcur();
        Serial.print(F("+PD:EVT=ATTACH,CC="));
        Serial.print(cc_str());
        Serial.print(F(",RPCUR="));
        Serial.println(rpcur_str(g_rpcur_crossed));
    }
    if (ev & PD_EVT_RESET_RX) {
        Serial.println(F("+PD:EVT=RESET,TYPE=HARD"));
    }
    if (ev & PD_EVT_RESET_TX) {
        Serial.println(F("+PD:EVT=RESET,TYPE=HARD"));
    }
    if (ev & PD_EVT_CONTRACT) {
        Serial.print(F("+PD:EVT=CONTRACT,VOLT="));
        Serial.print(PD_Contract_Mv);
        Serial.print(F(",CURR="));
        Serial.print(PD_Contract_Ma);
        Serial.print(F(",PDO="));
        Serial.println(PD_Contract_Pdo_Idx);
    }
    if (ev & PD_EVT_LOST) {
        Serial.println(F("+PD:EVT=LOST"));
    }
    if (ev & PD_EVT_DETACH) {
        Serial.println(F("+PD:EVT=DETACH"));
    }
}

/* ---------------- status / heartbeat ---------------- */

static void print_pd_status(void)
{
    Serial.print(F("PD: STATE="));
    Serial.print(g_state_str[report_state()]);
    Serial.print(F(",CC="));
    Serial.print(cc_str());
    Serial.print(F(",VOLT="));
    Serial.print(PD_Contract_Valid ? PD_Contract_Mv : 0);
    Serial.print(F(",CURR="));
    Serial.print(PD_Contract_Valid ? PD_Contract_Ma : 0);
    Serial.print(F(",PDO="));
    Serial.print(PD_Contract_Valid ? PD_Contract_Pdo_Idx : 0);
    Serial.print(F(",ERRCNT="));
    Serial.println(g_err_cnt);
}

/* ---------------- AT command handlers ---------------- */

static void at_error(const char *code, const char *detail)
{
    Serial.print(F("+ERR:CODE="));
    Serial.print(code);
    Serial.print(F(",MODULE=PD,DETAIL="));
    Serial.println(detail);
    Serial.println(F("ERROR"));
}

static void cmd_help(void)
{
    Serial.println(F("+HELP:AT                        link check"));
    Serial.println(F("+HELP:AT+HELP                   this help"));
    Serial.println(F("+HELP:AT+INFO?                  sample/chip/protocol info"));
    Serial.println(F("+HELP:AT+TEST:STATUS?           engine health, uptime, error count"));
    Serial.println(F("+HELP:AT+PD:STATUS?             state, CC channel, contract, error count"));
    Serial.println(F("+HELP:AT+PD:CAP?                decoded source capability list (SEL = chosen PDO)"));
    Serial.println(F("+HELP:AT+PD:REQ=START|STOP      negotiation gate; a live contract is kept (drop = replug)"));
    Serial.println(F("+HELP:AT+PD:VOLT=5000           the only accepted voltage (5V-ONLY board)"));
    Serial.println(F("+HELP:auto: attach -> contract runs standalone, no AT needed"));
    Serial.println(F("+HELP:safety: >5V PDOs are never requested (D4/U7/U11 are 6V-class)"));
    Serial.println(F("+HELP:USB replug reboots; live DETACH needs battery power"));
    Serial.println(F("OK"));
}

static void cmd_info(void)
{
    Serial.println(F("+INFO:SAMPLE=pd-sink,VER=1.0,CHIP=CH32X035G8U6,"
                    "BOARD=XIAO-CH32X035,PD=2.0,5V-ONLY"));
    Serial.println(F("OK"));
}

static void cmd_test_status(void)
{
    Serial.print(F("+TEST:STATUS=PHY=OK,SNKCAP=5V-ONLY,UPTIME="));
    Serial.print(millis() / 1000);
    Serial.print(F(",ERRCNT="));
    Serial.print(g_err_cnt);
    Serial.print(F(",LASTERR="));
    Serial.println(g_last_err);
    Serial.println(F("OK"));
}

static void cmd_pd_status(void)
{
    Serial.print(F("+PD:STATUS=STATE="));
    Serial.print(g_state_str[report_state()]);
    Serial.print(F(",CC="));
    Serial.print(cc_str());
    Serial.print(F(",RPCUR="));
    Serial.print(rpcur_str(g_rpcur_crossed));
    Serial.print(F(",VOLT="));
    Serial.print(PD_Contract_Valid ? PD_Contract_Mv : 0);
    Serial.print(F(",CURR="));
    Serial.print(PD_Contract_Valid ? PD_Contract_Ma : 0);
    Serial.print(F(",PDO="));
    Serial.print(PD_Contract_Valid ? PD_Contract_Pdo_Idx : 0);
    Serial.print(F(",ERRCNT="));
    Serial.println(g_err_cnt);
    Serial.println(F("OK"));
}

static void cmd_pd_cap(void)
{
    uint8_t i;

    Serial.print(F("+PD:CAP=STATE="));
    Serial.print(g_state_str[report_state()]);
    Serial.print(F(",N="));
    Serial.print(PD_Cap.count);
    Serial.print(F(",SEL="));
    Serial.println(PD_Cap.selected);
    for (i = 0; i < PD_Cap.count && i < PD_MAX_PDO; i++) {
        Serial.print(F("+PD:CAP:PDO="));
        Serial.print(i + 1);
        Serial.print(F(",TYPE="));
        Serial.print(g_type_str[PD_Cap.type[i]]);
        if (PD_Cap.type[i] == PD_PDO_APDO) {
            Serial.print(F(",MINV="));
            Serial.print(PD_Cap.apdo_min_mv[i]);
            Serial.print(F(",MAXV="));
            Serial.print(PD_Cap.apdo_max_mv[i]);
            Serial.print(F(",CURR="));
            Serial.print(PD_Cap.curr_ma[i]);
        } else {
            Serial.print(F(",VOLT="));
            Serial.print(PD_Cap.volt_mv[i]);
            Serial.print(F(",CURR="));
            Serial.print(PD_Cap.curr_ma[i]);
        }
        Serial.print(F(",SEL="));
        Serial.println((PD_Cap.selected == (i + 1)) ? 1 : 0);
    }
    Serial.println(F("OK"));
}

static void cmd_pd_req(const char *args, uint32_t len)
{
    if (len == 5 && strncmp(args, "START", 5) == 0) {
        PD_Set_Enabled(1);
        Serial.println(F("OK"));
    } else if (len == 4 && strncmp(args, "STOP", 4) == 0) {
        PD_Set_Enabled(0);
        Serial.println(F("OK"));           /* +PD:EVT=RESET follows if a contract was live */
    } else {
        at_error("FORMAT", "need START or STOP");
    }
}

/* Unsigned decimal only; no silent defaults on parse errors. */
static bool parse_u32(const char *s, uint32_t len, uint32_t *out)
{
    uint32_t v = 0;
    uint32_t i;

    if (len == 0 || len > 9) {
        return false;
    }
    for (i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return true;
}

static void cmd_pd_volt(const char *args, uint32_t len)
{
    uint32_t mv;

    if (!parse_u32(args, len, &mv)) {
        at_error("FORMAT", "need voltage in mV, e.g. AT+PD:VOLT=5000");
        return;
    }
    if (mv != 5000) {
        /* the wall this sample is built around: AT+PD:VOLT=9000 etc. */
        at_error("RANGE", "5V-ONLY: TYPEC_5V path D4 ESD5Z5V0 6.2V / U7 GLF72101 "
                          "6V ABSMAX / U11 BL8028; >5V FORBIDDEN ON THIS BOARD");
        return;
    }
    Serial.println(F("OK"));
}

static void process_line(void)
{
    /* Input was uppercased on receive; commands are uppercase ASCII. */
    if (strcmp(g_line, "AT") == 0) {
        Serial.println(F("OK"));
        return;
    }
    if (strcmp(g_line, "AT+HELP") == 0) {
        cmd_help();
        return;
    }
    if (strcmp(g_line, "AT+INFO?") == 0) {
        cmd_info();
        return;
    }
    if (strcmp(g_line, "AT+TEST:STATUS?") == 0) {
        cmd_test_status();
        return;
    }
    if (strcmp(g_line, "AT+PD:STATUS?") == 0) {
        cmd_pd_status();
        return;
    }
    if (strcmp(g_line, "AT+PD:CAP?") == 0) {
        cmd_pd_cap();
        return;
    }
    if (strncmp(g_line, "AT+PD:REQ=", 10) == 0) {
        cmd_pd_req(g_line + 10, g_line_len - 10);
        return;
    }
    if (strncmp(g_line, "AT+PD:VOLT=", 11) == 0) {
        cmd_pd_volt(g_line + 11, g_line_len - 11);
        return;
    }
    at_error("UNKNOWN", "command not recognized, try AT+HELP");
}

/*
 * Uppercase and buffer one line; CR, LF or CRLF all terminate it.
 * An overlong line reports FORMAT once and its remainder is swallowed.
 *
 * Drains Serial.read() until it returns -1; the same loop serves the USB
 * CDC console (USBSerial, default) and USART1 (HardwareSerial, with the
 * CDC stack off) - no backend-specific call.
 */
static void serial_rx_poll(void)
{
    int c;
    while ((c = Serial.read()) >= 0) {
        char ch = (char)c;
        if (ch == '\r' || ch == '\n') {
            if (g_line_overflow) {
                g_line_overflow = false;
                g_line_len = 0;
                continue;
            }
            if (g_line_len > 0) {
                g_line[g_line_len] = '\0';
                process_line();
                g_line_len = 0;
            }
            continue;
        }
        if (g_line_overflow) {
            continue;
        }
        if (g_line_len >= CMD_BUF_LEN - 1) {
            g_line_overflow = true;
            at_error("FORMAT", "line longer than 255 bytes");
            continue;
        }
        g_line[g_line_len++] = (ch >= 'a' && ch <= 'z') ? (ch - 'a' + 'A') : ch;
    }
}

/* ---------------- Arduino entry points ---------------- */

void setup()
{
    led_user_init();
    blink_user(3, 60, 120);               /* family boot language */

    Serial.begin(115200);
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }

    PD_Init();

    Serial.println(F("pd-sink: USB PD sink 5V max-current negotiation"));
    Serial.println(F("PD: AUTO on attach - requests the Fixed 5V PDO with the highest current"));
    Serial.println(F("PD: board VBUS path is 5V-ONLY (D4/U7/U11 are 6V-class), >5V never requested"));
    Serial.println(F("PD: AT+HELP for commands; USB replug reboots; live DETACH needs battery"));

    /* Anchor every millis() deadline at the end of setup(). */
    g_last_ms = millis();
    g_hb_last_ms = millis();
}

void loop()
{
    uint32_t now = millis();

    serial_rx_poll();

    /* feed the engine with the elapsed milliseconds of this pass */
    uint32_t d = now - g_last_ms;
    g_last_ms = now;
    PD_Task(d);

    pd_event_poll();

    /* periodic status line */
    if (now - g_hb_last_ms >= STATUS_PERIOD_MS) {
        g_hb_last_ms += STATUS_PERIOD_MS;
        print_pd_status();
    }
}
