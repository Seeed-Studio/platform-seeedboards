/*
 * pd-sink: USB PD sink engine, ported from WCH EVT USBPD_SNK
 * (evt/EVT/EXAM/USBPD/USBPD_SNK/User/PD_Process.c, V1.0.1 2026/10/14).
 *
 * Port notes (see docs/sample-specs/pd-sink-spec.md section 3.7):
 * - No TIMx handler: the Arduino core owns the TIM1..TIM10 IRQ vectors
 *   (cores/arduino/HardwareTimer.cpp, non-weak, always linked), so the
 *   EVT TIM1 millisecond tick cannot be ported (duplicate symbol, same
 *   failure class as openwch issue #172). PD_Task() is fed elapsed
 *   milliseconds from millis() in main.cpp instead.
 * - EVT Delay_Us reprograms SysTick and would kill millis()/micros()
 *   after the first call; every delay goes through pd_delay_us()/
 *   pd_delay_ms(), bridged in main.cpp to the core delay functions.
 * - CC_PD stays 0 (board has external Rd 5.1k on both CC lines); the
 *   EVT attach path gated on the CC_PD bit is restructured to run
 *   unconditionally with the 0.22V threshold (EVT enables CC_PD because
 *   the EVT board has no external Rd).
 * - SAFETY: the VBUS path on this board is 5V-only (D4 ESD5Z5V0 TVS,
 *   U7 GLF72101 load switch, U11 BL8028 buck). pd_policy_select() only
 *   accepts Fixed 5V PDOs and PDO_Request() re-asserts <= 5000 mV right
 *   before transmission. No code path in this file can request a higher
 *   voltage.
 * - printf removed: Source_Capabilities are decoded into the PD_Cap
 *   snapshot; the AT layer dumps them on request only (a 7-PDO print at
 *   115200 would block ~24 ms inside the SrcCap response window).
 * - EVT defects fixed by the port: blind PDO_INDEX_1 selection, the
 *   while(1) on a bad index, MessageID not cleared on Hard Reset, no
 *   received-MessageID dedup, no detach detection, dishonest sink
 *   capabilities, silent DR_SWAP/PR_SWAP.
 */

#include <string.h>
#include "pd_process.h"

void USBPD_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

/* internal engine functions (definitions below) */
static void PD_Rx_Mode(void);
static void PD_SINK_Init(void);
static void PD_PHY_Reset(void);
static void PD_Phy_SendPack(uint8_t mode, uint8_t *pbuf, uint8_t len, uint8_t sop);
static void PD_Load_Header(uint8_t ex, uint8_t msg_type);
static uint8_t PD_Send_Handle(uint8_t *pbuf, uint8_t len);
static void PD_Det_Proc(void);
static void PD_Main_Proc(void);
static uint8_t PD_Detect(void);
static void PD_Save_Adapter_SrcCap(void);
static void PD_PDO_Analyse(uint8_t pdo_idx, const uint8_t *srccap,
                           uint16_t *current, uint16_t *voltage);
static uint8_t pd_policy_select(void);
static uint8_t PDO_Request(uint8_t pdo_index);

/* ---------------- buffers and state ---------------- */

__attribute__((aligned(4))) uint8_t PD_Rx_Buf[34];   /* PD receive buffer (DMA target) */
__attribute__((aligned(4))) uint8_t PD_Tx_Buf[34];   /* PD send buffer */

static uint8_t PD_Ack_Buf[2];                        /* GoodCRC frame */

static volatile uint8_t Tmr_Ms_Dlt;                  /* ms delta fed by PD_Task() */

PD_CONTROL PD_Ctl = {0};

static uint8_t Adapter_SrcCap[30];                   /* working PDO list, PPS truncated (EVT format) */
static uint8_t PDO_Len;                              /* entries in the working list */

PD_CAP_SNAPSHOT PD_Cap;
volatile uint8_t PD_Events;
volatile uint8_t PD_Contract_Valid;
volatile uint8_t PD_Connected;
volatile uint8_t PD_CC_Channel;
uint16_t PD_Contract_Mv;
uint16_t PD_Contract_Ma;
uint8_t PD_Contract_Pdo_Idx;

static uint8_t g_enabled = 1;                        /* AUTO on at boot (AT+PD:REQ gate) */
static uint8_t g_detach_cnt;                         /* consecutive low reads on the active CC */
static uint8_t g_last_srccap_msgid = 0xFF;           /* RX MessageID dedup for SrcCap */
static uint16_t g_req_mv, g_req_ma;                  /* values of the pending Request */

/* Honest sink capabilities: exactly one Fixed 5V PDO, 5A operational,
 * USB-communications-capable set, no dual-role flags (the EVT table
 * falsely claimed DRP/HigherCap). Bytes LE: word = (1<<26)|(100<<10)|500. */
static const uint8_t SinkCap_5V5A_Tab[4] = { 0xF4, 0x91, 0x01, 0x04 };

/* PD3.0-flavored canned replies kept from the EVT (a PD3 source may ask;
 * harmless and keeps the port close to the reference behaviour) */
static const uint8_t SrcCap_Ext_Tab[28] = {
    0x18, 0x80, 0x63, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x07, 0x03,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x03,
    0x00, 0x12, 0x00, 0x00,
};
static const uint8_t Status_Ext_Tab[8] = {
    0x06, 0x80, 0x16, 0x00,
    0x00, 0x00, 0x00, 0x00,
};

/* comparator threshold ladder for PD_Scan_Rpcur() */
static const uint16_t s_thr[6] = {
    PD_CC_CMP_22, PD_CC_CMP_45, PD_CC_CMP_55,
    PD_CC_CMP_66, PD_CC_CMP_95, PD_CC_CMP_123,
};

/* ---------------- small helpers ---------------- */

static uint32_t pdo_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---------------- IRQ: frame reception, software GoodCRC ---------------- */

void USBPD_IRQHandler(void)
{
    if (USBPD->STATUS & PD_IF_RX_ACT) {
        USBPD->STATUS |= PD_IF_RX_ACT;
        if ((USBPD->STATUS & MASK_PD_STAT) == PD_RX_SOP0) {
            if (USBPD->BMC_BYTE_CNT >= 6) {
                /* answer GoodCRC unless this frame already is one */
                if ((USBPD->BMC_BYTE_CNT != 6) || ((PD_Rx_Buf[0] & 0x1F) != DEF_TYPE_GOODCRC)) {
                    pd_delay_us(30);            /* EVT-proven settle inside the ~195us window */
                    PD_Ack_Buf[0] = 0x41;
                    PD_Ack_Buf[1] = (PD_Rx_Buf[1] & 0x0E) | PD_Ctl.Flag.Bit.Auto_Ack_PRRole;
                    USBPD->CONFIG |= PD_IE_TX_END;
                    PD_Phy_SendPack(0, PD_Ack_Buf, 2, UPD_SOP0);
                }
            }
        }
    }
    if (USBPD->STATUS & PD_IF_TX_END) {
        /* GoodCRC send done; leave further processing to the main loop */
        USBPD->PORT_CC1 &= ~PD_CC_LVE;
        USBPD->PORT_CC2 &= ~PD_CC_LVE;
        NVIC_DisableIRQ(USBPD_IRQn);
        PD_Ctl.Flag.Bit.Msg_Recvd = 1;
        USBPD->STATUS |= PD_IF_TX_END;
    }
    if (USBPD->STATUS & PD_IF_RX_RESET) {
        USBPD->STATUS |= PD_IF_RX_RESET;
        PD_PHY_Reset();
        PD_Ctl.Msg_ID = 0;                      /* spec: MessageID counters reset on Hard Reset */
        if (PD_Contract_Valid) {
            PD_Contract_Valid = 0;              /* source returned itself to vSafe5V */
            PD_Events |= PD_EVT_LOST;
        }
        PD_Events |= PD_EVT_RESET_RX;
    }
}

/* ---------------- PHY primitives (EVT-verbatim logic) ---------------- */

void PD_Rx_Mode(void)
{
    USBPD->CONFIG |= PD_ALL_CLR;
    USBPD->CONFIG &= ~PD_ALL_CLR;
    USBPD->CONFIG |= PD_IE_RX_ACT | PD_IE_RX_RESET | PD_DMA_EN;
    USBPD->DMA = (uint32_t)(uint8_t *)PD_Rx_Buf;
    USBPD->CONTROL &= ~PD_TX_EN;
    USBPD->BMC_CLK_CNT = UPD_TMR_RX_48M;
    USBPD->CONTROL |= PD_BMC_START;
    NVIC_EnableIRQ(USBPD_IRQn);
}

void PD_SINK_Init(void)
{
    PD_Ctl.Flag.Bit.PR_Role = 0;                /* sink */
    PD_Ctl.Flag.Bit.Auto_Ack_PRRole = 0;        /* GoodCRC header role: sink */
    /* Park both comparators at the 0.22V attach threshold. CC_PD stays 0:
     * the board carries external Rd 5.1k (R1/R5); the internal pull-down
     * in parallel (~2.55k) would push a default-Rp host (0.42V) below
     * this threshold. */
    USBPD->PORT_CC1 = PD_CC_CMP_22;
    USBPD->PORT_CC2 = PD_CC_CMP_22;
}

void PD_PHY_Reset(void)
{
    PD_SINK_Init();
    PD_Ctl.Flag.Bit.Stop_Det_Chk = 0;
    PD_Ctl.PD_State = STA_IDLE;
    PD_Ctl.Flag.Bit.PD_Comm_Succ = 0;
}

void PD_Phy_SendPack(uint8_t mode, uint8_t *pbuf, uint8_t len, uint8_t sop)
{
    if ((USBPD->CONFIG & PD_CC_SEL) == PD_CC_SEL) {
        USBPD->PORT_CC2 |= PD_CC_LVE;
    } else {
        USBPD->PORT_CC1 |= PD_CC_LVE;
    }

    USBPD->BMC_CLK_CNT = UPD_TMR_TX_48M;
    USBPD->DMA = (uint32_t)(uint8_t *)pbuf;
    USBPD->TX_SEL = sop;
    USBPD->BMC_TX_SZ = len;
    USBPD->CONTROL |= PD_TX_EN;
    USBPD->STATUS &= PD_BMC_AUX_INVALID;
    USBPD->CONTROL |= PD_BMC_START;

    if (mode) {
        /* blocking: wait for TX end (EVT: always completes, no timeout) */
        while ((USBPD->STATUS & PD_IF_TX_END) == 0) {
        }
        USBPD->STATUS |= PD_IF_TX_END;
        if ((USBPD->CONFIG & PD_CC_SEL) == PD_CC_SEL) {
            USBPD->PORT_CC2 &= ~PD_CC_LVE;
        } else {
            USBPD->PORT_CC1 &= ~PD_CC_LVE;
        }
        /* re-arm RX to catch the GoodCRC for this frame */
        USBPD->CONFIG |= PD_ALL_CLR;
        USBPD->CONFIG &= ~(PD_ALL_CLR);
        USBPD->CONTROL &= ~(PD_TX_EN);
        USBPD->DMA = (uint32_t)(uint8_t *)PD_Rx_Buf;
        USBPD->BMC_CLK_CNT = UPD_TMR_RX_48M;
        USBPD->CONTROL |= PD_BMC_START;
    }
}

void PD_Load_Header(uint8_t ex, uint8_t msg_type)
{
    /* Message Header: [4:0] type, [5] data role, [7:6] revision,
     * [8] power role, [10:8] MessageID, [14:12] NDO, [15] extended.
     * PD2.0 revision (0x40), UFP data role, sink power role. */
    PD_Tx_Buf[0] = msg_type | 0x40;
    PD_Tx_Buf[1] = PD_Ctl.Msg_ID & 0x0E;
    if (ex) {
        PD_Tx_Buf[1] |= 0x80;
    }
}

uint8_t PD_Send_Handle(uint8_t *pbuf, uint8_t len)
{
    uint8_t pd_tx_trycnt;
    uint8_t cnt;

    if ((len % 4) != 0 || len > 28) {
        return DEF_PD_TX_FAIL;
    }

    cnt = len >> 2;
    PD_Tx_Buf[1] |= (cnt << 4);
    for (cnt = 0; cnt != len; cnt++) {
        PD_Tx_Buf[2 + cnt] = pbuf[cnt];
    }

    pd_tx_trycnt = 4;
    while (--pd_tx_trycnt) {                    /* up to 3 attempts (spec nTransmitRetry) */
        NVIC_DisableIRQ(USBPD_IRQn);
        PD_Phy_SendPack(0x01, PD_Tx_Buf, (uint8_t)(len + 2), UPD_SOP0);

        /* wait ~750us for the partner GoodCRC */
        cnt = 250;
        while (--cnt) {
            if ((USBPD->STATUS & PD_IF_RX_ACT) == PD_IF_RX_ACT) {
                USBPD->STATUS |= PD_IF_RX_ACT;
                if ((USBPD->BMC_BYTE_CNT == 6) && ((PD_Rx_Buf[0] & 0x1F) == DEF_TYPE_GOODCRC)) {
                    PD_Ctl.Msg_ID += 2;
                    break;
                }
            }
            pd_delay_us(3);
        }
        if (cnt != 0) {
            break;
        }
    }

    PD_Rx_Mode();
    return pd_tx_trycnt ? DEF_PD_TX_OK : DEF_PD_TX_FAIL;
}

/* ---------------- init ---------------- */

void PD_Init(void)
{
    GPIO_InitTypeDef gpio = {0};
    NVIC_InitTypeDef nvic = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBPD, ENABLE);

    gpio.GPIO_Pin = GPIO_Pin_14 | GPIO_Pin_15;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOC, &gpio);

    AFIO->CTLR |= PD_USBPD_IN_HVT | PD_USBPD_PHY_V33;

    USBPD->CONFIG = PD_DMA_EN;
    USBPD->STATUS = PD_BUF_ERR | PD_IF_RX_BIT | PD_IF_RX_BYTE |
                    PD_IF_RX_ACT | PD_IF_RX_RESET | PD_IF_TX_END;

    memset(&PD_Ctl, 0, sizeof(PD_CONTROL));
    memset(&PD_Cap, 0, sizeof(PD_Cap));
    PD_Contract_Valid = 0;
    PD_Connected = 0;
    PD_CC_Channel = 0;
    PD_Events = 0;
    PDO_Len = 0;
    g_enabled = 1;
    g_detach_cnt = 0;
    g_last_srccap_msgid = 0xFF;

    /* EVT relied on reset defaults for the NVIC config; set it explicitly */
    nvic.NVIC_IRQChannel = USBPD_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 0;
    nvic.NVIC_IRQChannelSubPriority = 0;
    nvic.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&nvic);

    PD_PHY_Reset();
    PD_Rx_Mode();
}

/* ---------------- attach / detach ---------------- */

/* 0 = none, 1 = CC1, 2 = CC2; CC1 priority covers dual-Rp cables.
 * Thresholds stay parked at 0.22V, so a plain comparator read is enough. */
static uint8_t PD_Detect(void)
{
    if (USBPD->PORT_CC1 & PD_PA_CC_AI) {
        return 1;
    }
    if (USBPD->PORT_CC2 & PD_PA_CC_AI) {
        return 2;
    }
    return 0;
}

void PD_Det_Proc(void)
{
    if (PD_Ctl.Flag.Bit.Connected) {
        /* Detach watch on the active channel only. The EVT leaves this
         * empty (it suggests VBUS sensing, which this board cannot do);
         * a PD-legal detach is approximated by 20 consecutive low reads
         * (~100 ms) because BMC bursts make single reads dip low. */
        volatile uint16_t *port =
            (USBPD->CONFIG & PD_CC_SEL) ? &USBPD->PORT_CC2 : &USBPD->PORT_CC1;
        if (*port & PD_PA_CC_AI) {
            g_detach_cnt = 0;
        } else if (++g_detach_cnt >= 20) {
            g_detach_cnt = 0;
            PD_Ctl.Flag.Bit.Connected = 0;
            PD_Connected = 0;
            PD_CC_Channel = 0;
            PD_Contract_Valid = 0;
            PD_Cap.selected = 0;
            PD_PHY_Reset();
            PD_Rx_Mode();
            PD_Events |= PD_EVT_DETACH;
        }
    } else {
        uint8_t status = PD_Detect();
        if (status == 0) {
            PD_Ctl.Det_Cnt = 0;
        } else if (++PD_Ctl.Det_Cnt >= 5) {
            /* ~25 ms stable: attached. The EVT gated the channel select
             * and state change on the CC_PD bit; with CC_PD=0 fixed for
             * this board the attach path runs unconditionally. */
            PD_Ctl.Det_Cnt = 0;
            PD_Ctl.Flag.Bit.Connected = 1;
            PD_Connected = 1;
            PD_Ctl.Err_Op_Cnt = 0;
            PD_Ctl.Flag.Bit.PD_Comm_Succ = 0;
            g_detach_cnt = 0;
            g_last_srccap_msgid = 0xFF;
            if (status == 1) {
                USBPD->CONFIG &= ~PD_CC_SEL;
            } else {
                USBPD->CONFIG |= PD_CC_SEL;
            }
            PD_CC_Channel = status;
            PD_Ctl.PD_State = STA_SRC_CONNECT;
            PD_Ctl.PD_Comm_Timer = 0;
            PD_Events |= PD_EVT_ATTACH;
        }
    }
}

/* ---------------- capability handling ---------------- */

/* Decode the received SrcCap into the full PD_Cap snapshot (dumped by
 * AT+PD:CAP?) and into the PPS-truncated working list the policy uses. */
static void PD_Save_Adapter_SrcCap(void)
{
    uint8_t i, len;
    uint32_t w;

    len = (PD_Rx_Buf[1] >> 4) & 0x07;           /* NDO from the message header */
    if (len > PD_MAX_PDO) {
        len = PD_MAX_PDO;
    }

    PD_Cap.count = len;
    for (i = 0; i < len; i++) {
        w = pdo_word(&PD_Rx_Buf[2 + (i << 2)]);
        PD_Cap.type[i] = (uint8_t)((w >> 30) & 0x03);
        if (PD_Cap.type[i] == PD_PDO_APDO) {
            /* PPS APDO: maxV [24:17] and minV [15:8] in 100mV, I [6:0] in 50mA */
            PD_Cap.apdo_max_mv[i] = (uint16_t)(((w >> 17) & 0xFF) * 100);
            PD_Cap.apdo_min_mv[i] = (uint16_t)(((w >> 8) & 0xFF) * 100);
            PD_Cap.curr_ma[i] = (uint16_t)((w & 0x7F) * 50);
            PD_Cap.volt_mv[i] = 0;
        } else {
            /* fixed: V [19:10] in 50mV, I [9:0] in 10mA; variable/battery
             * share the dump layout ([19:10] is min V for variable) */
            PD_Cap.volt_mv[i] = (uint16_t)(((w >> 10) & 0x3FF) * 50);
            PD_Cap.curr_ma[i] = (uint16_t)((w & 0x3FF) * 10);
            PD_Cap.apdo_min_mv[i] = 0;
            PD_Cap.apdo_max_mv[i] = 0;
        }
    }

    /* working list for the policy: stop at the first PPS entry (EVT) */
    for (i = 0; i < len; i++) {
        if ((PD_Rx_Buf[2 + (i << 2) + 3] & 0xC0) == 0xC0) {
            break;
        }
    }
    PDO_Len = i;
    Adapter_SrcCap[0] = i;
    memcpy(&Adapter_SrcCap[1], &PD_Rx_Buf[2], (uint8_t)(i << 2));
}

static void PD_PDO_Analyse(uint8_t pdo_idx, const uint8_t *srccap,
                           uint16_t *current, uint16_t *voltage)
{
    uint32_t w = pdo_word(&srccap[(pdo_idx - 1) << 2]);

    if (current != NULL) {
        *current = (uint16_t)((w & 0x000003FF) * 10);
    }
    if (voltage != NULL) {
        *voltage = (uint16_t)(((w >> 10) & 0x000003FF) * 50);
    }
}

/*
 * 5V-ONLY POLICY. Candidates are Fixed Supply PDOs (bits[31:30] == 00)
 * decoding to exactly 5000 mV; the one with the highest current wins.
 * APDO/PPS, Variable and Battery offers are structurally excluded, and
 * PD requires every source to expose a Fixed 5V PDO, so a legal source
 * always yields a candidate. Returns a 1-based index or 0 (REFUSED:
 * no Request is ever transmitted).
 */
static uint8_t pd_policy_select(void)
{
    uint8_t best = 0;
    uint16_t best_ma = 0;
    uint8_t i;

    for (i = 1; i <= PDO_Len; i++) {
        uint32_t w = pdo_word(&Adapter_SrcCap[4 * (i - 1) + 1]);
        if (((w >> 30) & 0x03) != PD_PDO_FIX) {
            continue;                           /* fixed supply only */
        }
        if (((w >> 10) & 0x3FF) != 100) {
            continue;                           /* 100 x 50mV = 5000 mV only */
        }
        uint16_t ma = (uint16_t)((w & 0x3FF) * 10);
        if (ma > best_ma) {
            best_ma = ma;
            best = i;
        }
    }
    return best;
}

/*
 * Build and send the Request for the given working-list index (EVT byte
 * ops kept: object position in B28:26, USB-comm-capable B25 +
 * no-USB-suspend B24, operating = max = the PDO max current).
 */
static uint8_t PDO_Request(uint8_t pdo_index)
{
    uint16_t current_ma, voltage_mv;
    uint8_t status;

    if (pdo_index == 0 || pdo_index > PDO_Len) {
        return DEF_PD_TX_FAIL;                  /* EVT trapped in while(1) here */
    }

    memcpy(&PD_Rx_Buf[2], &Adapter_SrcCap[4 * (pdo_index - 1) + 1], 4);
    PD_PDO_Analyse(1, &PD_Rx_Buf[2], &current_ma, &voltage_mv);

    /* belt and braces: nothing above 5V may ever leave this chip, even
     * if the working list were corrupted (D4/U7/U11 are 6V-class parts) */
    if (voltage_mv > 5000) {
        PD_Cap.selected = 0;
        return DEF_PD_TX_FAIL;
    }

    PD_Load_Header(0x00, DEF_TYPE_REQUEST);
    PD_Rx_Buf[5] = 0x03;
    PD_Rx_Buf[5] |= pdo_index << 4;
    PD_Rx_Buf[3] = PD_Rx_Buf[3] & 0x03;
    PD_Rx_Buf[3] |= (PD_Rx_Buf[2] << 2);
    PD_Rx_Buf[4] = PD_Rx_Buf[3];
    PD_Rx_Buf[4] <<= 2;
    PD_Rx_Buf[4] = PD_Rx_Buf[4] & 0x0C;
    PD_Rx_Buf[4] |= (PD_Rx_Buf[2] >> 6);

    PD_Cap.selected = pdo_index;
    g_req_mv = voltage_mv;
    g_req_ma = current_ma;

    status = PD_Send_Handle(&PD_Rx_Buf[2], 4);
    if (status == DEF_PD_TX_OK) {
        PD_Ctl.PD_State = STA_RX_ACCEPT_WAIT;
        PD_Ctl.Flag.Bit.PD_Comm_Succ = 1;
    } else {
        PD_Ctl.PD_State = STA_TX_SOFTRST;
    }
    PD_Ctl.PD_Comm_Timer = 0;
    return status;
}

/* ---------------- protocol main loop ---------------- */

void PD_Main_Proc(void)
{
    uint8_t status;
    uint8_t pd_header;

    PD_Ctl.PD_BusIdle_Timer += Tmr_Ms_Dlt;

    switch (PD_Ctl.PD_State) {
        case STA_DISCONNECT:
            PD_PHY_Reset();
            break;

        case STA_SRC_CONNECT:
            /* no SrcCap within 1 s: PHY reset, give up after 5 rounds */
            PD_Ctl.PD_Comm_Timer += Tmr_Ms_Dlt;
            if (PD_Ctl.PD_Comm_Timer > 999) {
                PD_Ctl.Err_Op_Cnt++;
                PD_Ctl.PD_Comm_Timer = 0;
                if (PD_Ctl.Err_Op_Cnt > 5) {
                    PD_Ctl.Err_Op_Cnt = 0;
                    if (PD_Ctl.Flag.Bit.PD_Comm_Succ) {
                        PD_Contract_Valid = 0;
                        PD_Events |= PD_EVT_LOST;   /* had PD once, ladder done */
                    }
                    PD_Ctl.PD_State = STA_IDLE;     /* non-PD source: stay attached, silent */
                } else {
                    PD_PHY_Reset();
                }
            }
            break;

        case STA_RX_ACCEPT_WAIT:
        case STA_RX_PS_RDY_WAIT:
            PD_Ctl.PD_Comm_Timer += Tmr_Ms_Dlt;
            if (PD_Ctl.PD_Comm_Timer > 499) {
                PD_Ctl.Flag.Bit.Stop_Det_Chk = 0;
                PD_Ctl.PD_State = STA_TX_SOFTRST;
                PD_Ctl.PD_Comm_Timer = 0;
            }
            break;

        case STA_RX_PS_RDY:
            /* contract live; the policy guarantees it is a Fixed 5V one */
            PD_Ctl.PD_State = STA_IDLE;
            PD_Contract_Valid = 1;
            PD_Contract_Mv = g_req_mv;
            PD_Contract_Ma = g_req_ma;
            PD_Contract_Pdo_Idx = PD_Cap.selected;
            PD_Events |= PD_EVT_CONTRACT;
            break;

        case STA_TX_SOFTRST:
            PD_Load_Header(0x00, DEF_TYPE_SOFT_RESET);
            status = PD_Send_Handle(NULL, 0);
            if (status == DEF_PD_TX_OK) {
                PD_Ctl.PD_State = STA_IDLE;
            } else {
                PD_Ctl.PD_State = STA_TX_HRST;
            }
            PD_Ctl.PD_Comm_Timer = 0;
            break;

        case STA_TX_HRST:
            PD_Ctl.Flag.Bit.Stop_Det_Chk = 1;
            if (PD_Contract_Valid) {
                PD_Contract_Valid = 0;
                PD_Events |= PD_EVT_LOST;
            }
            PD_Events |= PD_EVT_RESET_TX;
            PD_Ctl.Msg_ID = 0;                  /* both ends resync counters on Hard Reset */
            PD_Phy_SendPack(0x01, NULL, 0, UPD_HARD_RESET);
            PD_Rx_Mode();
            PD_Ctl.PD_State = STA_IDLE;
            PD_Ctl.PD_Comm_Timer = 0;
            break;

        default:
            break;
    }

    if (PD_Ctl.Flag.Bit.Msg_Recvd) {
        PD_Ctl.Adapter_Idle_Cnt = 0;
        pd_header = PD_Rx_Buf[0] & 0x1F;

        switch (pd_header) {
            case DEF_TYPE_SRC_CAP: {
                uint8_t mid = (PD_Rx_Buf[1] >> 1) & 0x07;
                if (mid == g_last_srccap_msgid) {
                    break;                      /* retried duplicate: already handled */
                }
                g_last_srccap_msgid = mid;
                pd_delay_ms(1);                 /* EVT used 5 ms; budget <= 10 ms total */
                PD_Ctl.Flag.Bit.Stop_Det_Chk = 0;
                PD_Save_Adapter_SrcCap();
                if (g_enabled) {
                    uint8_t pick = pd_policy_select();
                    if (pick != 0) {
                        PDO_Request(pick);
                    } else {
                        /* no Fixed 5V offer (illegal source): refuse */
                        PD_Cap.selected = 0;
                    }
                } else {
                    PD_Cap.selected = 0;        /* STOPped by user: observe only */
                }
                break;
            }

            case DEF_TYPE_ACCEPT:
                PD_Ctl.PD_State = STA_RX_PS_RDY_WAIT;
                PD_Ctl.PD_Comm_Timer = 0;
                break;

            case DEF_TYPE_PS_RDY:
                PD_Ctl.PD_State = STA_RX_PS_RDY;
                break;

            case DEF_TYPE_WAIT:
                /* source asks us to wait; the 500 ms ladder covers it */
                break;

            case DEF_TYPE_GET_SNK_CAP:
                pd_delay_ms(1);
                PD_Load_Header(0x00, DEF_TYPE_SNK_CAP);
                PD_Send_Handle((uint8_t *)SinkCap_5V5A_Tab, sizeof(SinkCap_5V5A_Tab));
                break;

            case DEF_TYPE_SOFT_RESET:
                pd_delay_ms(1);
                PD_Load_Header(0x00, DEF_TYPE_ACCEPT);
                PD_Send_Handle(NULL, 0);
                break;

            case DEF_TYPE_DR_SWAP:
            case DEF_TYPE_PR_SWAP:
                /* EVT fell through to the silent default; reject so the
                 * source does not wait for a timeout */
            case DEF_TYPE_VCONN_SWAP:
                pd_delay_ms(1);
                PD_Load_Header(0x00, DEF_TYPE_REJECT);
                PD_Send_Handle(NULL, 0);
                break;

            case DEF_TYPE_GET_SRC_CAP_EX:
                pd_delay_ms(1);
                PD_Load_Header(0x01, DEF_TYPE_SRC_CAP);
                PD_Send_Handle((uint8_t *)SrcCap_Ext_Tab, sizeof(SrcCap_Ext_Tab));
                break;

            case DEF_TYPE_GET_STATUS:
                pd_delay_ms(1);
                PD_Load_Header(0x01, DEF_TYPE_GET_STATUS_R);
                PD_Send_Handle((uint8_t *)Status_Ext_Tab, sizeof(Status_Ext_Tab));
                break;

            case DEF_TYPE_VENDOR_DEFINED:
                /* structured VDM request: reply NAK (house-protocol
                 * chargers settle at 5V default after this) */
                if ((PD_Rx_Buf[2] & 0xC0) == 0) {
                    pd_delay_ms(1);
                    PD_Load_Header(0x00, DEF_TYPE_VENDOR_DEFINED);
                    PD_Ctl.Flag.Bit.VDM_Version = ((PD_Rx_Buf[3] & 0x60) == 0) ? 0 : 1;
                    PD_Rx_Buf[2] |= 0x80;
                    PD_Send_Handle(&PD_Rx_Buf[2], 4);
                }
                break;

            default:
                /* unsupported: GoodCRC was already sent in the IRQ */
                break;
        }

        PD_Rx_Mode();                           /* re-arm reception */
        PD_Ctl.Flag.Bit.Msg_Recvd = 0;
        PD_Ctl.PD_BusIdle_Timer = 0;
    }
}

/* ---------------- scheduler bridge ---------------- */

void PD_Task(uint32_t elapsed_ms)
{
    if (elapsed_ms > 200) {
        elapsed_ms = 200;                       /* cap for the uint8_t delta */
    }
    Tmr_Ms_Dlt = (uint8_t)elapsed_ms;

    PD_Ctl.Det_Timer += Tmr_Ms_Dlt;
    if (PD_Ctl.Det_Timer > 4) {                 /* ~5 ms attach/detach cadence */
        PD_Ctl.Det_Timer = 0;
        PD_Det_Proc();
    }
    PD_Main_Proc();
}

/* ---------------- misc API ---------------- */

uint8_t PD_Get_Engine_State(void)
{
    return (uint8_t)PD_Ctl.PD_State;
}

/*
 * Threshold ladder on the active CC channel (Rp current class). The
 * USBPD IRQ is masked around the register read-modify-writes so a
 * concurrent GoodCRC TX-END cannot interleave (bounded ~40 us, well
 * inside the 195 us GoodCRC window).
 */
uint8_t PD_Scan_Rpcur(void)
{
    volatile uint16_t *port;
    uint8_t crossed = 0;
    uint8_t i;

    if (!PD_Ctl.Flag.Bit.Connected) {
        return 0;
    }
    port = (USBPD->CONFIG & PD_CC_SEL) ? &USBPD->PORT_CC2 : &USBPD->PORT_CC1;

    NVIC_DisableIRQ(USBPD_IRQn);
    for (i = 0; i < 6; i++) {
        *port &= ~(PD_CC_CMP_MASK | PD_PA_CC_AI);
        *port |= s_thr[i];
        pd_delay_us(5);
        if (!(*port & PD_PA_CC_AI)) {
            break;
        }
        crossed++;
    }
    /* re-park at the attach threshold */
    *port &= ~(PD_CC_CMP_MASK | PD_PA_CC_AI);
    *port |= PD_CC_CMP_22;
    NVIC_EnableIRQ(USBPD_IRQn);
    return crossed;
}

void PD_Set_Enabled(uint8_t en)
{
    if (!en && g_enabled) {
        /* STOP gates FUTURE negotiation only; a live contract is KEPT.
         * Ending a contract requires a Hard Reset, and a PD source
         * answers a Hard Reset by dropping VBUS to vSafe0V and
         * re-applying 5V - this board is powered from that VBUS, so
         * resetting the contract power-cycles the board (and AUTO
         * re-contracts after boot, losing the gate). On this hardware
         * the only way to drop a contract is to unplug. Caveat: if the
         * source spontaneously re-advertises SrcCap while stopped, it
         * eventually hard-resets on its own - same power cycle. */
        g_enabled = 0;
    } else if (en && !g_enabled) {
        /* START: the next SrcCap the source issues is answered again */
        g_enabled = 1;
        g_last_srccap_msgid = 0xFF;
    }
}

uint8_t PD_Get_Enabled(void)
{
    return g_enabled;
}
