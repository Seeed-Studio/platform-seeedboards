/*
 * pd-sink: USB PD sink engine API (ported from WCH EVT USBPD_SNK).
 *
 * The engine lives in pd_process.c (plain C, register level, no Arduino
 * headers). main.cpp owns time (millis) and UART, feeds elapsed
 * milliseconds into PD_Task() and polls the event latch.
 *
 * PORT SAFETY CONTRACT: this board's VBUS path is 5V-only (D4 ESD5Z5V0
 * TVS, U7 GLF72101 load switch 6V abs-max, U11 BL8028 buck). The engine
 * requests Fixed 5V PDOs exclusively; no API below can express any other
 * voltage. See docs/sample-specs/pd-sink-spec.md section 3.6.
 */
#ifndef PD_PROCESS_H_
#define PD_PROCESS_H_

#include <stdint.h>
#include "ch32x035.h"
#include "usbpd_reg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- engine state machine (sink subset of EVT CC_STATUS) ---------------- */
typedef enum {
    STA_IDLE = 0,          /* no pending PD task */
    STA_DISCONNECT,        /* disconnection handling */
    STA_SRC_CONNECT,       /* source attached, waiting for Source_Capabilities */
    STA_RX_ACCEPT_WAIT,    /* Request sent, waiting for Accept */
    STA_RX_PS_RDY_WAIT,    /* Accept received, waiting for PS_RDY */
    STA_RX_PS_RDY,         /* PS_RDY received: contract live */
    STA_TX_SOFTRST,        /* sending Soft Reset (timeout recovery) */
    STA_TX_HRST,           /* sending Hard Reset (timeout recovery) */
} PD_ENGINE_STATE;

/* ---------------- control block (trimmed from EVT PD_CONTROL) ---------------- */
typedef union {
    struct {
        uint8_t Msg_Recvd : 1;       /* a PD frame is waiting in PD_Rx_Buf (set in IRQ) */
        uint8_t Connected : 1;       /* CC attach flag */
        uint8_t Stop_Det_Chk : 1;    /* 1 = connection detection disabled */
        uint8_t PD_Version : 1;      /* 0 = PD2.0 headers (fixed policy, never set) */
        uint8_t PR_Role : 1;         /* 0 = sink (fixed) */
        uint8_t Auto_Ack_PRRole : 1; /* GoodCRC header role bit (0 = sink) */
        uint8_t PD_Comm_Succ : 1;    /* PD communication happened since attach */
        uint8_t VDM_Version : 1;     /* VDM 1.0 / 2.0 (NAK reply shaping) */
    } Bit;
    uint16_t Bit_Flag;
} PD_BIT_FLAG;

typedef struct {
    PD_ENGINE_STATE PD_State;
    uint8_t Msg_ID;                  /* TX MessageID counter, step 2, x8 encoded */
    uint8_t Det_Timer;               /* attach/detach scan scheduler */
    uint8_t Det_Cnt;                 /* attach debounce counter */
    uint16_t PD_Comm_Timer;          /* shared protocol timeout */
    uint16_t PD_BusIdle_Timer;       /* bus idle timer */
    uint8_t Err_Op_Cnt;              /* SrcCap timeout ladder counter */
    uint8_t Adapter_Idle_Cnt;        /* adapter communication idle counter */
    PD_BIT_FLAG Flag;
} PD_CONTROL;

/* ---------------- event latch (set by engine, polled by main) ---------------- */
#define PD_EVT_ATTACH    (1u << 0)   /* CC attach, channel in PD_CC_Channel */
#define PD_EVT_DETACH    (1u << 1)   /* CC detach (100 ms consecutive-low) */
#define PD_EVT_CONTRACT  (1u << 2)   /* PS_RDY: contract established (always 5V fixed) */
#define PD_EVT_RESET_RX  (1u << 3)   /* Hard Reset received from source */
#define PD_EVT_RESET_TX  (1u << 4)   /* Hard Reset sent (STOP or timeout ladder) */
#define PD_EVT_LOST      (1u << 5)   /* contract ended without detach */
extern volatile uint8_t PD_Events;

/* ---------------- decoded Source_Capabilities snapshot ---------------- */
#define PD_MAX_PDO   7
#define PD_PDO_FIX   0               /* bits[31:30] == 00, fixed supply */
#define PD_PDO_BAT   1
#define PD_PDO_VAR   2
#define PD_PDO_APDO  3               /* PPS */

typedef struct {
    uint8_t count;                   /* PDOs in the last SrcCap, 0 = none seen */
    uint8_t selected;                /* policy-chosen index (1-based, 0 = none) */
    uint8_t type[PD_MAX_PDO];        /* PD_PDO_* */
    uint16_t volt_mv[PD_MAX_PDO];    /* fixed: voltage; variable: min voltage */
    uint16_t curr_ma[PD_MAX_PDO];
    uint16_t apdo_min_mv[PD_MAX_PDO];
    uint16_t apdo_max_mv[PD_MAX_PDO];
} PD_CAP_SNAPSHOT;
extern PD_CAP_SNAPSHOT PD_Cap;

/* ---------------- contract / attach telemetry ---------------- */
extern volatile uint8_t PD_Contract_Valid;
extern volatile uint8_t PD_Connected;
extern volatile uint8_t PD_CC_Channel;   /* 0 = none, 1 = CC1, 2 = CC2 */
extern uint16_t PD_Contract_Mv;          /* valid while PD_Contract_Valid */
extern uint16_t PD_Contract_Ma;
extern uint8_t PD_Contract_Pdo_Idx;

/* ---------------- API ---------------- */
void PD_Init(void);                      /* clocks, PHY, NVIC, RX mode */
void PD_Task(uint32_t elapsed_ms);       /* call every loop pass with millis() delta */
uint8_t PD_Get_Engine_State(void);
uint8_t PD_Scan_Rpcur(void);             /* threshold ladder on the active CC, 0..6 crossed */
void PD_Set_Enabled(uint8_t en);         /* STOP drops a live contract with Hard Reset first */
uint8_t PD_Get_Enabled(void);

/* delay bridge: implemented in main.cpp on the Arduino core delay
 * functions (read-only SysTick, IRQ-safe); the EVT Delay_Us that
 * reprograms SysTick must never be ported (it kills millis()). */
extern void pd_delay_us(uint32_t us);
extern void pd_delay_ms(uint32_t ms);

/* PD TX status */
#define DEF_PD_TX_OK    0x00
#define DEF_PD_TX_FAIL  0x01

#ifdef __cplusplus
}
#endif

#endif /* PD_PROCESS_H_ */
