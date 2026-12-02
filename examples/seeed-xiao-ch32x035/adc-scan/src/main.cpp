/*
 * 09-adc-scan v3.0.0 (VREFINT self-calibrated, pending board verify)
 *
 * A0~A3 four-channel ADC voltage stream, covering F&P item 8.
 *
 * v3 replaces the v2.2 DMM-measured per-board VREF constant with a
 * runtime self-calibration against the internal reference:
 *
 *  (a) each scan round measures VREFINT (channel 15, DS Table 3-5:
 *      1.16/1.2/1.24V over -40~85C, +-3.3%; directly selectable, no
 *      enable bit; slow sampling 11 cycles) - dummy first, then 16x
 *      averaged
 *  (b) K = 1200 * 4095 / raw_vrefint  = the actual rail, i.e. the real
 *      ADC reference (REF+ = VDDA, no VREF pin on this chip)
 *  (c) all mV outputs are converted with K: mV = raw * K / 4095
 *
 * Why: the 3V3 rail comes from VBUS via DCDC and drifts with port /
 * load / temperature - a frozen DMM constant goes stale, K re-derives
 * every round and tracks the rail. Each line prints VDD so a DMM can
 * cross-check the self-calibration at any time.
 *
 * Error budget (residual): VREFINT tolerance +-3.3% spec / ~+0.5% for
 * the two chips measured so far (propagates 1:1 as a percentage) + ADC
 * INL/offset ~0.3% (gain error cancels in the ratiometric measurement).
 * For deliverable-grade accuracy keep the v2.2 path as reference: DMM
 * constant per board beats self-cal on a frozen rail, self-cal wins on
 * a drifting one.
 *
 * Unchanged from v2.2 (WCH-official crosstalk mitigations, all three
 * applicable ones): 11-cycle sample time, fADC 3MHz (Div16, DS Table
 * 3-25 error-spec condition, CTLR3 reset value is an illegal divider
 * encoding and must be programmed), one discarded conversion after each
 * channel switch, a discarded VREFINT conversion between channels to
 * park Cs at mid-scale, single software-triggered conversions (no scan,
 * no DMA). v3 additionally averages 16 real conversions per channel.
 *
 * Test procedure still applies: unused analog inputs must be tied to
 * GND (dev-guide #20) - floating pins read charge-sharing ghosts.
 */
#include <Arduino.h>
#include "xiao_ch32x035.h"

#define SCAN_PERIOD_MS  500
#define ADC_FULL_SCALE  4095
#define VREFINT_TYP_MV  1200
#define AVG_N           16

/* XIAO A0..A3 = PA0..PA3 = ADC1_IN0..IN3 */
static const uint8_t adc_chan[] = { 0, 1, 2, 3 };
static const char *adc_name[] = { "A0", "A1", "A2", "A3" };
#define CH_COUNT (sizeof(adc_chan) / sizeof(adc_chan[0]))

static uint32_t g_scan_deadline;
static uint32_t g_hb_t0;
static bool g_hb_on;

static void adc_single_init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_ADC1, ENABLE);
    ADC_CLKConfig(ADC1, ADC_CLK_Div16);   /* 48MHz/16 = 3MHz fADC - aligns
                                              with the DS Table 3-25 error
                                              spec conditions (fADC=3MHz);
                                              CTLR3 reset value is an illegal
                                              divider encoding and must be
                                              programmed (RM 10.3.15) */

    ADC_InitTypeDef init = { 0 };
    init.ADC_Mode = ADC_Mode_Independent;
    init.ADC_ScanConvMode = DISABLE;      /* one channel at a time (item 4) */
    init.ADC_ContinuousConvMode = DISABLE;
    init.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
    init.ADC_DataAlign = ADC_DataAlign_Right;
    init.ADC_NbrOfChannel = 1;
    ADC_Init(ADC1, &init);

    ADC_Cmd(ADC1, ENABLE);                /* single wake-up write: ADON was 0
                                             (writing 1 twice would start a
                                             conversion, RM 10.3.3) */
    delay(2);
}

/* One software-triggered conversion on ch at the maximum sample time.
 * Returns the raw result; the caller decides to use or discard it. */
static uint16_t adc_convert(uint8_t ch)
{
    ADC_RegularChannelConfig(ADC1, ch, 1, ADC_SampleTime_11Cycles);
    ADC1->STATR = 0;
    ADC_SoftwareStartConvCmd(ADC1, ENABLE);
    while (!ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC))
        ;
    return ADC1->RDATAR;
}

/* Workaround (4): after a channel switch, run one discarded conversion
 * so Cs precharges to the new pin, then take AVG_N real conversions
 * and average them (noise). */
static uint32_t adc_read_ch(uint8_t ch)
{
    (void)adc_convert(ch);                /* dummy: flush Cs onto this pin */
    uint32_t sum = 0;
    for (uint8_t i = 0; i < AVG_N; i++)
        sum += adc_convert(ch);
    return sum / AVG_N;
}

/* Workaround (1): a discarded conversion on the internal ~1.2V reference
 * (channel 15, directly selectable on X035 - no enable bit) parks Cs at
 * mid-scale between channels. */
static void adc_vref_flush(void)
{
    (void)adc_convert(ADC_Channel_Vrefint);
}

/* Self-calibration (v3): measure the internal reference with the same
 * dummy + average pattern and derive the actual ADC reference K[mV]. */
static uint32_t adc_vref_cal(void)
{
    (void)adc_convert(ADC_Channel_Vrefint);   /* dummy: mux settle */
    uint32_t sum = 0;
    for (uint8_t i = 0; i < AVG_N; i++)
        sum += adc_convert(ADC_Channel_Vrefint);
    uint32_t raw = sum / AVG_N;
    return VREFINT_TYP_MV * ADC_FULL_SCALE / raw;
}

static void blink_user(uint8_t times, uint16_t on_ms, uint16_t off_ms)
{
    while (times--) {
        digitalWrite(LED_USER, LED_USER_ON);
        delay(on_ms);
        digitalWrite(LED_USER, LED_USER_OFF);
        delay(off_ms);
    }
}

/* 1s heartbeat, 50ms on, non-blocking (app-alive marker; the bootloader
 * DFU pattern is a double blink with a long pause, dev-guide #17). */
static void heartbeat_task(void)
{
    uint32_t now = millis();
    if (g_hb_on) {
        if (now - g_hb_t0 >= 50) {
            digitalWrite(LED_USER, LED_USER_OFF);
            g_hb_on = false;
            g_hb_t0 = now;
        }
    } else if (now - g_hb_t0 >= 950) {
        digitalWrite(LED_USER, LED_USER_ON);
        g_hb_on = true;
        g_hb_t0 = now;
    }
}

void setup()
{
    led_user_init();
    blink_user(3, 60, 120);

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_InitTypeDef gpio = { 0 };
    gpio.GPIO_Pin = GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_2 | GPIO_Pin_3;
    gpio.GPIO_Mode = GPIO_Mode_AIN;
    GPIO_Init(GPIOA, &gpio);

    adc_single_init();

    Serial.begin(115200);
    /* The core CDC writer drops output until the host opens the port
     * (DTR). Wait bounded so the banner is not lost. */
    uint32_t t_serial = millis();
    while (!Serial && millis() - t_serial < 2500) {
        delay(10);
    }
    Serial.println();
    Serial.println("09-adc-scan v3: A0~A3 (PA0~PA3, ADC1_IN0~IN3) voltage monitor (F&P 8)");
    Serial.println("ADC: VREFINT self-cal, K = 1200*4095/raw re-derived each round");
    Serial.println("ADC: 12-bit, full-scale 4095; mV = raw*K/4095; VDD printed per line");
    Serial.println("ADC: drive every pin under test; tie unused inputs to GND");
    Serial.println("ADC: WCH crosstalk mitigations on: dummy conv per channel + VREFINT flush");

    g_scan_deadline = millis();           /* anchor at end of setup (dev-guide #18) */
    g_hb_t0 = millis();
    g_hb_on = false;
}

void loop()
{
    heartbeat_task();

    if (millis() - g_scan_deadline < SCAN_PERIOD_MS)
        return;
    g_scan_deadline += SCAN_PERIOD_MS;

    uint32_t k_mv = adc_vref_cal();       /* self-calibrate against VREFINT */

    Serial.print("ADC:");
    Serial.print(" VDD=");
    Serial.print(k_mv);
    Serial.print("mV");
    for (uint8_t i = 0; i < CH_COUNT; i++) {
        if (i)
            adc_vref_flush();             /* park Cs at ~1.2V between channels */
        uint32_t raw = adc_read_ch(adc_chan[i]);
        Serial.print(" ");
        Serial.print(adc_name[i]);
        Serial.print("=");
        Serial.print(k_mv * raw / ADC_FULL_SCALE);
        Serial.print("mV(");
        Serial.print(raw);
        Serial.print(")");
    }
    Serial.println();
}
