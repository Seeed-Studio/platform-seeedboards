/*
 * WS2812_CH32.cpp - see WS2812_CH32.h for the route and the timing.
 */
#include "WS2812_CH32.h"

#if !defined(CH32X035)
#error "WS2812_CH32: only the CH32X035 DMA request map is coded (RM V2.0 Fig. 9-1)."
#endif

/* WS2812B-2020 bit geometry, and the hard limit that decides whether the
 * DMA route is possible at all: a 0-bit's high must stay below T0H max. */
#define WS2812_BIT_TARGET_NS  1250u
#define WS2812_T0H_TARGET_NS   300u
#define WS2812_T1H_TARGET_NS   750u
#define WS2812_T0H_MAX_NS      380u
#define WS2812_RESET_US        300u /* V6 latches after >280 us of DIN low */
#define WS2812_PROBE_WORDS     512u
/* Leading no-op words (BSHR gets 0). After a frame the timer runs a few
 * update events longer than the DMA, and a request that arrives while the
 * channel is disabled stays pending: it would fire the instant the channel
 * is re-enabled and write the first `set` early - one long high = a leading
 * 1 bit, every colour shifted into green. The pending request is served by
 * a no-op instead; with nothing pending the frame merely starts one tick
 * later, which the LED cannot tell. */
#define WS2812_LEAD_WORDS      2u

/* SysTick counts HCLK ticks and reloads every millisecond (CMP + 1 ticks);
 * its 64-bit counter is only read coarsely here, never in a pulse path
 * (mcycle traps on this core). */
#define WS_TICKS_PER_MS ((uint32_t)SysTick->CMP + 1u)
#define WS_NOW()        ((uint32_t)SysTick->CNT)

static uint32_t ws_since(uint32_t t0)
{
    uint32_t t1 = WS_NOW();
    uint32_t d = t1 - t0;

    if (t1 < t0) {
        d += WS_TICKS_PER_MS; /* the 1 ms reload landed in between */
    }
    return d;
}

static void ws_wait_reload(void)
{
    uint32_t c = WS_NOW();

    while ((int32_t)(WS_NOW() - c) >= 0) {
        /* until the counter restarts */
    }
}

static uint32_t ws_round_div(uint64_t n, uint64_t d)
{
    return (uint32_t)((n + d / 2) / d);
}

static uint32_t ws_probe_word; /* 0: a BSHR write that moves no pin */

WS2812_CH32::WS2812_CH32(uint32_t pin, uint16_t numPixels, Timer timer)
    : _pin(pin), _numPixels(numPixels), _timer(timer), _port(0), _setMask(0),
      _clrMask(0), _tim(0), _ch(0), _flagTc(0), _flagAll(0), _timClk(0),
      _dmaCyc(0), _cyclesPerTick(0), _ticksPerBit(0), _t0hTicks(0),
      _t1hTicks(0), _tickHz(0), _bitNs(0), _t0hNs(0), _t1hNs(0), _frameUs(0),
      _total(0), _buf(0), _pixels(0)
{
}

WS2812_CH32::~WS2812_CH32()
{
    end();
}

/* The timer's real clock: its free-running counter over one SysTick
 * period. RCC's HCLK tells how long that period is. */
bool WS2812_CH32::probeTimerClock()
{
    RCC_ClocksTypeDef clocks;
    uint32_t c;

    RCC_GetClocksFreq(&clocks);
    NVIC_DisableIRQ(SysTicK_IRQn); /* keep the 1 kHz handler out of the window */
    TIM_SetCounter(_tim, 0);
    TIM_Cmd(_tim, ENABLE);
    ws_wait_reload();
    TIM_SetCounter(_tim, 0);
    ws_wait_reload();
    c = _tim->CNT;
    TIM_Cmd(_tim, DISABLE);
    NVIC_EnableIRQ(SysTicK_IRQn);

    if (c < 1000u || c > 0xF000u) {
        return false; /* no timer clock, or too fast for a 16-bit count */
    }
    _timClk = (uint32_t)((uint64_t)c * clocks.HCLK_Frequency / WS_TICKS_PER_MS);
    return _timClk != 0;
}

/* The DMA's real cost per word: the timer drives WS2812_PROBE_WORDS zero
 * words into the pin's BSHR through the real channel while SysTick times
 * the transfer. Timer-paced when the DMA keeps up; otherwise the elapsed
 * time reveals the DMA's own period and the tick widens to fit it. */
bool WS2812_CH32::probeDma()
{
    DMA_InitTypeDef dma;
    uint32_t elapsed, per, t0;
    bool paced = false;

    _cyclesPerTick = ws_round_div((uint64_t)_timClk * WS2812_BIT_TARGET_NS,
                                  (uint64_t)WS2812_CH32_TICKS_PER_BIT * 1000000000ull);
    if (_cyclesPerTick == 0) {
        _cyclesPerTick = 1;
    }

    DMA_StructInit(&dma);
    dma.DMA_PeripheralBaseAddr = (uint32_t)&_port->BSHR;
    dma.DMA_MemoryBaseAddr = (uint32_t)&ws_probe_word;
    dma.DMA_DIR = DMA_DIR_PeripheralDST;
    dma.DMA_BufferSize = WS2812_PROBE_WORDS;
    dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
    dma.DMA_MemoryInc = DMA_MemoryInc_Disable;
    dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Word;
    dma.DMA_MemoryDataSize = DMA_MemoryDataSize_Word;
    dma.DMA_Mode = DMA_Mode_Normal;
    dma.DMA_Priority = DMA_Priority_VeryHigh;
    dma.DMA_M2M = DMA_M2M_Disable;
    DMA_Init(_ch, &dma);

    for (int iter = 0; iter < 4 && !paced; iter++) {
        _tim->ATRLR = (uint16_t)(_cyclesPerTick - 1u);
        DMA_ClearFlag(_flagAll);
        DMA_SetCurrDataCounter(_ch, WS2812_PROBE_WORDS);
        DMA_Cmd(_ch, ENABLE);
        TIM_SetCounter(_tim, 0);
        TIM_ClearFlag(_tim, TIM_FLAG_Update);
        t0 = WS_NOW();
        TIM_Cmd(_tim, ENABLE);
        while (DMA_GetFlagStatus(_flagTc) == RESET) {
            if (ws_since(t0) > WS_TICKS_PER_MS * 5u) {
                TIM_Cmd(_tim, DISABLE);
                DMA_Cmd(_ch, DISABLE);
                DMA_ClearFlag(_flagAll);
                return false;
            }
        }
        elapsed = ws_since(t0);
        TIM_Cmd(_tim, DISABLE);
        DMA_Cmd(_ch, DISABLE);
        DMA_ClearFlag(_flagAll);

        per = elapsed / WS2812_PROBE_WORDS;
        if (iter == 0) {
            _dmaCyc = per; /* at the desired tick: the cost, or "kept up" */
        }
        if (elapsed <= WS2812_PROBE_WORDS * _cyclesPerTick + 256u) {
            paced = true; /* timer-paced: every request served in its slot */
        } else {
            _cyclesPerTick = per + 2u; /* DMA-paced: widen the tick past it */
        }
    }
    return paced;
}

bool WS2812_CH32::begin()
{
    TIM_TimeBaseInitTypeDef tim;
    DMA_InitTypeDef dma;
    uint32_t tickNs, tgt;

    if (_buf) {
        return true; /* already up */
    }
    if (_numPixels == 0) {
        return false;
    }

    /* Pin: push-pull output, low (idle = reset level). The DMA writes BSHR
     * bit-atomically, so the app may drive other pins of the port meanwhile. */
    pinMode(_pin, OUTPUT);
    digitalWrite(_pin, LOW);
    _port = digitalPinToPort(_pin);
    _setMask = digitalPinToBitMask(_pin);
    _clrMask = _setMask << 16;
    if (!_port || !_setMask) {
        _port = 0;
        return false;
    }

    switch (_timer) {
    case TIM_2:
        _tim = TIM2;
        _ch = DMA1_Channel2;
        _flagTc = DMA1_FLAG_TC2;
        _flagAll = DMA1_FLAG_GL2;
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);
        break;
    case TIM_1:
    default:
        _tim = TIM1;
        _ch = DMA1_Channel5;
        _flagTc = DMA1_FLAG_TC5;
        _flagAll = DMA1_FLAG_GL5;
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_TIM1, ENABLE);
        break;
    }
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_DMA1, ENABLE);

    /* Timer: free-running counter for the two probes, no pins, no interrupt.
     * The time base init pulses UG (an update event), so it runs before the
     * update DMA request is enabled, or it would steal a word. */
    TIM_TimeBaseStructInit(&tim);
    tim.TIM_Prescaler = 0;
    tim.TIM_Period = 0xFFFF;
    tim.TIM_CounterMode = TIM_CounterMode_Up;
    tim.TIM_ClockDivision = TIM_CKD_DIV1;
    tim.TIM_RepetitionCounter = 0;
    TIM_TimeBaseInit(_tim, &tim);
    TIM_ClearFlag(_tim, TIM_FLAG_Update);

    if (!probeTimerClock()) {
        end();
        return false;
    }
    TIM_DMACmd(_tim, TIM_DMA_Update, ENABLE);
    if (!probeDma()) {
        end();
        return false;
    }

    /* Solve the bit geometry for the tick that came out. */
    tickNs = (uint32_t)((uint64_t)_cyclesPerTick * 1000000000ull / _timClk);
    if (tickNs > WS2812_T0H_MAX_NS) {
        end(); /* even a 1-tick T0H would read as 1: DMA too slow for WS2812 */
        return false;
    }
    tgt = ws_round_div(WS2812_BIT_TARGET_NS, tickNs);
    if (tgt > WS2812_CH32_TICKS_PER_BIT) {
        tgt = WS2812_CH32_TICKS_PER_BIT;
    }
    _t0hTicks = (uint8_t)ws_round_div(WS2812_T0H_TARGET_NS, tickNs);
    if (_t0hTicks < 1) {
        _t0hTicks = 1;
    }
    _t1hTicks = (uint8_t)ws_round_div(WS2812_T1H_TARGET_NS, tickNs);
    if (_t1hTicks <= _t0hTicks) {
        _t1hTicks = (uint8_t)(_t0hTicks + 1);
    }
    if (tgt <= _t1hTicks) {
        tgt = (uint32_t)_t1hTicks + 1u;
    }
    _ticksPerBit = (uint8_t)tgt;

    _tickHz = _timClk / _cyclesPerTick;
    _bitNs = (uint32_t)_ticksPerBit * tickNs;
    _t0hNs = (uint32_t)_t0hTicks * tickNs;
    _t1hNs = (uint32_t)_t1hTicks * tickNs;
    _tim->ATRLR = (uint16_t)(_cyclesPerTick - 1u); /* the tick show() runs at */
    _total = WS2812_LEAD_WORDS + (uint32_t)_numPixels * 24u * _ticksPerBit;
    if (_total > 65535u) {
        end(); /* one DMA transfer must carry the whole frame */
        return false;
    }
    _frameUs = (uint32_t)(((uint64_t)_total * _cyclesPerTick * 1000000ull) / _timClk + 1u);

    _buf = new uint32_t[_total];
    _pixels = new uint8_t[(uint32_t)_numPixels * 3u];
    if (!_buf || !_pixels) {
        end();
        return false;
    }
    for (uint32_t i = 0; i < WS2812_LEAD_WORDS; i++) {
        _buf[i] = 0; /* never overwritten: show() encodes from _buf + LEAD */
    }
    clear();

    /* DMA for real: memory -> GPIO BSHR, one word per update event. */
    DMA_StructInit(&dma);
    dma.DMA_PeripheralBaseAddr = (uint32_t)&_port->BSHR;
    dma.DMA_MemoryBaseAddr = (uint32_t)_buf;
    dma.DMA_DIR = DMA_DIR_PeripheralDST;
    dma.DMA_BufferSize = (uint16_t)_total;
    dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
    dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
    dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Word;
    dma.DMA_MemoryDataSize = DMA_MemoryDataSize_Word;
    dma.DMA_Mode = DMA_Mode_Normal;
    dma.DMA_Priority = DMA_Priority_VeryHigh;
    dma.DMA_M2M = DMA_M2M_Disable;
    DMA_Init(_ch, &dma);
    DMA_ClearFlag(_flagAll);
    return true;
}

void WS2812_CH32::end()
{
    if (_tim) {
        TIM_Cmd(_tim, DISABLE);
        TIM_DMACmd(_tim, TIM_DMA_Update, DISABLE);
    }
    if (_ch) {
        DMA_Cmd(_ch, DISABLE);
        DMA_ClearFlag(_flagAll);
    }
    _port = 0;
    _tim = 0;
    _ch = 0;
    delete[] _buf;
    delete[] _pixels;
    _buf = 0;
    _pixels = 0;
}

void WS2812_CH32::setPixel(uint16_t index, uint8_t r, uint8_t g, uint8_t b)
{
    if (!_pixels || index >= _numPixels) {
        return;
    }
    _pixels[(uint32_t)index * 3u + 0u] = r;
    _pixels[(uint32_t)index * 3u + 1u] = g;
    _pixels[(uint32_t)index * 3u + 2u] = b;
}

void WS2812_CH32::clear()
{
    if (!_pixels) {
        return;
    }
    for (uint32_t i = 0; i < (uint32_t)_numPixels * 3u; i++) {
        _pixels[i] = 0;
    }
}

bool WS2812_CH32::show()
{
    uint32_t *p, started, limit;

    if (!_buf) {
        return false;
    }

    /* Encode after the leading no-ops: per bit one set at tick 0, the clear
     * at T0H/T1H ticks, 0 (no-op) elsewhere; GRB order, MSB first. */
    p = _buf + WS2812_LEAD_WORDS;
    for (uint32_t i = 0; i < _numPixels; i++) {
        const uint8_t grb[3] = { _pixels[i * 3u + 1u], _pixels[i * 3u + 0u], _pixels[i * 3u + 2u] };
        for (uint8_t b = 0; b < 3; b++) {
            uint8_t v = grb[b];
            for (uint8_t k = 0; k < 8; k++) {
                uint32_t high = (v & 0x80) ? _t1hTicks : _t0hTicks;

                *p++ = _setMask;
                for (uint32_t t = 1; t < _ticksPerBit; t++) {
                    *p++ = (t == high) ? _clrMask : 0u;
                }
                v <<= 1;
            }
        }
    }

    /* Arm the DMA before the timer, so the first update event finds it; the
     * stale update flag goes first, before the channel can act on it. */
    TIM_SetCounter(_tim, 0);
    TIM_ClearFlag(_tim, TIM_FLAG_Update);
    DMA_ClearFlag(_flagAll);
    DMA_SetCurrDataCounter(_ch, (uint16_t)_total);
    DMA_Cmd(_ch, ENABLE);
    TIM_Cmd(_tim, ENABLE);

    started = micros();
    limit = _frameUs * 4u + 1000u;
    while (DMA_GetFlagStatus(_flagTc) == RESET) {
        if (micros() - started > limit) {
            TIM_Cmd(_tim, DISABLE);
            DMA_Cmd(_ch, DISABLE);
            DMA_ClearFlag(_flagAll);
            return false;
        }
    }
    TIM_Cmd(_tim, DISABLE);
    DMA_Cmd(_ch, DISABLE);
    DMA_ClearFlag(_flagAll);

    /* The last word was a clear: DIN is low, hold it for the latch. */
    delayMicroseconds(WS2812_RESET_US);
    return true;
}
