/*
 * USBPD register bit definitions for the PD sink engine.
 *
 * The core system header (system/CH32X035/SRC/Peripheral/inc/ch32x035.h)
 * provides the complete USBPD_TypeDef (CONFIG/CONTROL/TX_SEL/BMC_TX_SZ/
 * DATA_BUF/STATUS/BMC_BYTE_CNT/PORT_CC1/PORT_CC2/DMA) but no bit
 * definitions. This set is copied from the official EVT header
 * evt/EVT/EXAM/SRC/Peripheral/inc/ch32x035_usbpd.h, extended from the
 * minimal comparator subset cc-orient carries.
 *
 * Names are PD_-prefixed to avoid colliding with any future core headers.
 */
#ifndef USBPD_REG_H
#define USBPD_REG_H

/* ---------------- USBPD->CONFIG ---------------- */
#define PD_FILT_ED         (1u << 0)    /* PD pin input filter enable */
#define PD_ALL_CLR         (1u << 1)    /* clear all interrupt flags */
#define PD_CC_SEL          (1u << 2)    /* PD communication port: 0 = CC1, 1 = CC2 */
#define PD_DMA_EN          (1u << 3)    /* enable DMA for USBPD */
#define PD_IE_PD_IO        (1u << 10)   /* PD IO interrupt enable */
#define PD_IE_RX_BIT       (1u << 11)   /* receive bit interrupt enable */
#define PD_IE_RX_BYTE      (1u << 12)   /* receive byte interrupt enable */
#define PD_IE_RX_ACT       (1u << 13)   /* receive completion interrupt enable */
#define PD_IE_RX_RESET     (1u << 14)   /* reset interrupt enable */
#define PD_IE_TX_END       (1u << 15)   /* transfer completion interrupt enable */

/* ---------------- USBPD->CONTROL ---------------- */
#define PD_TX_EN           (1u << 0)    /* transceiver mode and transmit enable */
#define PD_BMC_START       (1u << 1)    /* BMC send start signal */

/* ---------------- USBPD->STATUS ---------------- */
#define PD_BMC_AUX_MASK    (3u << 0)    /* BMC auxiliary information */
#define PD_BMC_AUX_INVALID (0u << 0)    /* 00 - invalid */
#define PD_BUF_ERR         (1u << 2)    /* buffer or DMA error interrupt flag */
#define PD_IF_RX_BIT       (1u << 3)    /* receive bit or 5bit interrupt flag */
#define PD_IF_RX_BYTE      (1u << 4)    /* receive byte or SOP interrupt flag */
#define PD_IF_RX_ACT       (1u << 5)    /* receive completion interrupt flag */
#define PD_IF_RX_RESET     (1u << 6)    /* receive reset interrupt flag */
#define PD_IF_TX_END       (1u << 7)    /* transfer completion interrupt flag */

/* ---------------- USBPD->PORT_CC1 / PORT_CC2 ---------------- */
#define PD_PA_CC_AI        (1u << 0)    /* comparator output: CC voltage above threshold */
#define PD_CC_PD           (1u << 1)    /* role marker only (no real Rd inside); MUST stay 0, board has external Rd */
#define PD_CC_LVE          (1u << 4)    /* CC port output low voltage enable (BMC TX drive) */
#define PD_CC_CMP_MASK     (7u << 5)
#define PD_CC_CMP_OFF      (0u << 5)    /* comparator off */
#define PD_CC_CMP_22       (2u << 5)    /* threshold 0.22 V (attach level) */
#define PD_CC_CMP_45       (3u << 5)    /* 0.45 V */
#define PD_CC_CMP_55       (4u << 5)    /* 0.55 V */
#define PD_CC_CMP_66       (5u << 5)    /* 0.66 V */
#define PD_CC_CMP_95       (6u << 5)    /* 0.95 V */
#define PD_CC_CMP_123      (7u << 5)    /* 1.23 V */

/* AFIO->CTLR bits for the USBPD PHY (same setup as EVT PD_Init) */
#define PD_USBPD_IN_HVT    (1u << 9)    /* high-threshold input on PC14/PC15 (~2.2V) */
#define PD_USBPD_PHY_V33   (1u << 8)    /* PHY pull-up rail VDD (3.3V board rail) */

/* ---------------- TX_SEL ordered-set codes ---------------- */
#define PD_TX_SEL1_SYNC1   (0u << 0)
#define PD_TX_SEL1_RST1    (1u << 0)
#define PD_TX_SEL2_SYNC1   (0u << 2)
#define PD_TX_SEL2_SYNC3   (1u << 2)
#define PD_TX_SEL2_RST1    (2u << 2)
#define PD_TX_SEL3_SYNC1   (0u << 4)
#define PD_TX_SEL3_SYNC3   (1u << 4)
#define PD_TX_SEL3_RST1    (2u << 4)
#define PD_TX_SEL4_SYNC2   (0u << 6)
#define PD_TX_SEL4_SYNC3   (1u << 6)
#define PD_TX_SEL4_RST2    (2u << 6)

#define UPD_SOP0           (PD_TX_SEL1_SYNC1 | PD_TX_SEL2_SYNC1 | PD_TX_SEL3_SYNC1 | PD_TX_SEL4_SYNC2)
#define UPD_HARD_RESET     (PD_TX_SEL1_RST1  | PD_TX_SEL2_RST1  | PD_TX_SEL3_RST1  | PD_TX_SEL4_RST2)

/* BMC bit timers at Fsys = 48 MHz */
#define UPD_TMR_TX_48M     (80 - 1)
#define UPD_TMR_RX_48M     (120 - 1)

/* STATUS[BMC_AUX] decoded frame type */
#define MASK_PD_STAT       0x03
#define PD_RX_SOP0         0x01         /* SOP ordered set received */

/* Control message types (header bits 4:0) */
#define DEF_TYPE_GOODCRC          0x01
#define DEF_TYPE_ACCEPT           0x03
#define DEF_TYPE_REJECT           0x04
#define DEF_TYPE_PS_RDY           0x06
#define DEF_TYPE_GET_SNK_CAP      0x08
#define DEF_TYPE_DR_SWAP          0x09
#define DEF_TYPE_PR_SWAP          0x0A
#define DEF_TYPE_VCONN_SWAP       0x0B
#define DEF_TYPE_WAIT             0x0C
#define DEF_TYPE_SOFT_RESET       0x0D
#define DEF_TYPE_GET_SRC_CAP_EX   0x11
#define DEF_TYPE_GET_STATUS       0x12
#define DEF_TYPE_GET_STATUS_R     0x02  /* extended header */

/* Data message types */
#define DEF_TYPE_SRC_CAP          0x01
#define DEF_TYPE_REQUEST          0x02
#define DEF_TYPE_SNK_CAP          0x04
#define DEF_TYPE_VENDOR_DEFINED   0x0F

#endif /* USBPD_REG_H */
