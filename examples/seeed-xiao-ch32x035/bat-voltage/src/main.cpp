/*
 * 14-bat-voltage v2.1.0: battery voltage readout (F&P item 13)
 *
 * Chain: VBAT -> U6 GLF72101 load switch (EN = PB9, active high)
 *        -> R9/R10 10K+10K divider (1/2) -> PC0 = ADC1_IN10
 *        Battery voltage = PC0 voltage * 2.0  (schematic note, BSP BAT_DIV_FACTOR)
 * Board has NO battery connector: inject/measure the battery source at TP7
 * (VBAT) against GND (TP8/TP12); see sample README for the wiring table.
 *
 * v2 adopts the verified 09-adc-scan ADC pattern:
 *  - direct SPL single-shot conversions instead of core analogRead()
 *    (on X035 the core never writes ADC_CTLR3, so the clock divider stays
 *    at its illegal reset encoding and the calibration block is compiled
 *    out - see 09-adc-scan spec appendix)
 *  - fADC = 48MHz/16 = 3MHz, matching the DS Table 3-25 error-spec
 *    conditions (offset/DNL/INL quoted at fADC=3MHz); also raises the RAIN
 *    limit for the divider's 5K source impedance (DS Table 3-24)
 *  - dummy conversion after each channel switch (Cs precharge) + a
 *    discarded VREFINT conversion to park Cs at ~1.2V between windows
 *    (WCH-official crosstalk mitigations)
 *  - v2.0: VREF_MV was the DMM-measured board LDO output (per-board
 *    constant). v2.1 replaces it with VREFINT self-calibration (same
 *    engine as 09-adc-scan v3): each round measures the internal
 *    reference (channel 15, DS Table 3-5: 1.16/1.2/1.24V, +-3.3%;
 *    directly selectable, no enable bit; slow sampling 11 cycles,
 *    dummy first + 16x averaged) and derives the actual ADC reference
 *
 *        K = 1200 * 4095 / raw_vrefint   (REF+ = VDDA, no VREF pin)
 *
 *    The 3V3 rail comes from VBUS via DCDC and drifts with port / load /
 *    temperature - a frozen DMM constant goes stale, K re-derives every
 *    round and tracks the rail. VDD is printed each line for DMM
 *    cross-check. Residual error: VREFINT tolerance (+-3.3% spec, the
 *    two chips measured so far were +0.5% / +3.2%) propagates 1:1 as a
 *    percentage + ADC INL/offset ~0.3% (gain error cancels ratiometric).
 *
 * Gating: the divider is switched by BAT_EN to keep its ~VBAT/20K (~210uA
 * @4.2V) leakage off the battery between measurements. Each 1s cycle opens
 * the switch for ~2ms only (enable -> 1ms settle -> dummy + 16 averaged
 * conversions -> disable).
 *
 * Console: USART1, TX = PB10 = XIAO_D6, 115200 8N1 (board_build.usb_cdc =
 * false, so Serial is the UART, not USB CDC). On VBUS power the board does
 * not run from VBAT; the real measurement is on battery, with no USB - the
 * log has to live on a wire that is still there.
 */
#include <Arduino.h>
#include "xiao_ch32x035.h"

#define PERIOD_MS      1000
#define ADC_FULL_SCALE 4095
#define ADC_CHANNEL    10   /* PC0 = ADC1_IN10 */
#define VREFINT_TYP_MV 1200
#define AVG_N          16

static uint32_t g_cycle_deadline;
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
    init.ADC_ScanConvMode = DISABLE;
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

/* After a channel switch, run one discarded conversion so Cs precharges to
 * the new pin, then take AVG_N real conversions and average them. */
static uint32_t adc_read_ch(uint8_t ch)
{
    (void)adc_convert(ch);                /* dummy: flush Cs onto this pin */
    uint32_t sum = 0;
    for (uint8_t i = 0; i < AVG_N; i++)
        sum += adc_convert(ch);
    return sum / AVG_N;
}

/* A discarded conversion on the internal ~1.2V reference (channel 15,
 * directly selectable on X035 - no enable bit) parks Cs at mid-scale
 * between measurement windows. */
static void adc_vref_flush(void)
{
    (void)adc_convert(ADC_Channel_Vrefint);
}

/* Self-calibration (v2.1): measure the internal reference with the same
 * dummy + average pattern and derive the actual ADC reference K[mV]. */
static uint32_t adc_vref_cal(void)
{
    (void)adc_convert(ADC_Channel_Vrefint);   /* dummy: mux settle */
    uint32_t sum = 0;
    for (uint8_t i = 0; i < AVG_N; i++)
        sum += adc_convert(ADC_Channel_Vrefint);
    return VREFINT_TYP_MV * ADC_FULL_SCALE / (sum / AVG_N);
}

/*
 * One gated measurement window: enable the divider switch, settle, convert
 * (dummy + 16 averaged inside adc_read_ch), disable the switch again.
 * Returns the averaged raw value.
 */
static uint32_t bat_measure_raw(void)
{
    digitalWrite(BAT_EN, HIGH);
    delay(1);                       /* GLF72101 turn-on + node charge through 5K */
    uint32_t raw = adc_read_ch(ADC_CHANNEL);
    digitalWrite(BAT_EN, LOW);
    return raw;
}

/* Battery-side mV from the divider raw count, using the self-calibrated
 * reference K. Local to this sample: xiao_bat_mv() in the BSP uses the
 * nominal 3300mV. */
static uint32_t bat_raw_to_mv(uint32_t raw, uint32_t k_mv)
{
    return (uint32_t)((uint64_t)raw * k_mv * BAT_DIV_FACTOR / ADC_FULL_SCALE);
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

    /* BAT_EN idle low (divider off) before anything else touches it */
    pinMode(BAT_EN, OUTPUT);
    digitalWrite(BAT_EN, LOW);

    /* PC0 as analog input */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);
    GPIO_InitTypeDef gpio = { 0 };
    gpio.GPIO_Pin = GPIO_Pin_0;
    gpio.GPIO_Mode = GPIO_Mode_AIN;
    GPIO_Init(GPIOC, &gpio);

    adc_single_init();

    Serial.begin(115200);                 /* USART1: PB10 TX = XIAO_D6 */
    Serial.println();
    Serial.println("14-bat-voltage v2.1: battery voltage via divider (F&P 13) - console USART1 D6");
    Serial.println("BAT: chain = VBAT -> GLF72101(EN=PB9) -> R9/R10 10K+10K div2 -> PC0 (ADC1_IN10)");
    Serial.println("BAT: no battery connector on board - inject/measure at TP7 (VBAT) vs GND (TP8/TP12)");
    Serial.println("BAT: VREFINT self-cal, K = 1200*4095/raw re-derived each round; mV = raw*K*2/4095");
    Serial.println("BAT: VDD printed per line (DMM cross-check); pass <= +/-50mV vs DMM at TP7");

    g_cycle_deadline = millis();          /* anchor at end of setup (dev-guide #18) */
    g_hb_t0 = millis();
    g_hb_on = false;
}

void loop()
{
    heartbeat_task();

    if (millis() - g_cycle_deadline < PERIOD_MS)
        return;
    g_cycle_deadline += PERIOD_MS;

    adc_vref_flush();                     /* park Cs at ~1.2V before the window */
    uint32_t k_mv = adc_vref_cal();       /* self-calibrate against VREFINT */
    uint32_t raw = bat_measure_raw();
    uint32_t mv = bat_raw_to_mv(raw, k_mv);

    Serial.print("BAT: ");
    Serial.print(mv);
    Serial.print("mV(raw=");
    Serial.print(raw);
    Serial.print(",div=2,VDD=");
    Serial.print(k_mv);
    Serial.println("mV)");
}
