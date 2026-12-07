/* STM32U0 (U083 or U073): 16 MHz MSI locked to the 32.768 kHz LSE, I2C1, ADC1, a random seed from the RNG, the RTC as a
   free-running binary counter, and board_sleep: Sleep mode (__WFI), or with U073_STOP2=1 Stop 2 with the RTC wake-up
   timer while no USB host or USB power is present. The radio stays in receive either way and wakes the core. */
#include "board.h"
#include "usb_console.h"

#ifndef U073_STOP2
#define U073_STOP2 0
#endif

/* RTC in binary mode: the subsecond register counts down at LSE / (RTC_ASYNC + 1) = 1024 Hz */
#define RTC_ASYNC 31u
#define RTC_HZ 1024u
#define STOP2_MIN_MS 3u
#define STOP2_MAX_MS 30000u

static RTC_HandleTypeDef rtc;
static RNG_HandleTypeDef rng;
static bool rtc_ok;

/* MSI range 8 is 16 MHz; with the LSE running, MSI PLL mode trims it to the crystal, which keeps SysTick accurate.
   16 MHz needs no flash wait state in range 1.
   LSE drive: Y2 is an Epson FC-135, CL 9 pF, ESR 70 kOhm max, C0 about 1 pF. By AN2867, gm_crit = 4 * ESR * (2 pi f)^2
   * (C0 + CL)^2 = 4 * 70e3 * (2 pi 32768)^2 * (10 pF)^2 = 1.19 uA/V, above the medium-low drive's 0.75 uA/V and below
   medium-high's 1.7 uA/V (STM32U073 datasheet, LSE characteristics), so medium-high. */
void mcu_clock_init(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK) {
        board_fail_code(BOARD_FAIL_CLOCK);
    }
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_MEDIUMHIGH);
    osc.OscillatorType = RCC_OSCILLATORTYPE_MSI | RCC_OSCILLATORTYPE_LSE;
    osc.LSEState = RCC_LSE_ON;
    osc.MSIState = RCC_MSI_ON;
    osc.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
    osc.MSIClockRange = RCC_MSIRANGE_8;
    osc.PLL.PLLState = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        /* No LSE (crystal not fitted or not starting): run from the MSI alone */
        osc.OscillatorType = RCC_OSCILLATORTYPE_MSI;
        if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
            board_fail_code(BOARD_FAIL_CLOCK);
        }
    } else {
        HAL_RCCEx_EnableMSIPLLMode();
    }
    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_MSI;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_0) != HAL_OK) {
        board_fail_code(BOARD_FAIL_CLOCK);
    }
}

/* 100 kHz standard mode; timing word for a 16 MHz I2C clock (CubeMX's value for this clock) */
void mcu_i2c_init(void)
{
    I2C_HandleTypeDef *h = &board_sensor_i2c;
    h->Instance = SENSOR_I2C;
    h->Init.Timing = 0x00503D58u;
    h->Init.OwnAddress1 = 0;
    h->Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    h->Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    h->Init.OwnAddress2 = 0;
    h->Init.OwnAddress2Masks = I2C_OA2_NOMASK;
    h->Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    h->Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(h) != HAL_OK || HAL_I2CEx_ConfigAnalogFilter(h, I2C_ANALOGFILTER_ENABLE) != HAL_OK ||
        HAL_I2CEx_ConfigDigitalFilter(h, 0) != HAL_OK) {
        board_fail_code(BOARD_FAIL_I2C);
    }
}

static bool adc_ok;

/* ADC1 on PCLK / 2, calibrated once. No board pin is wired to it and the battery is read from the charger, so a
   failure only makes mcu_adc_read return false; it never stops the board. */
void mcu_adc_init(void)
{
    ADC_HandleTypeDef *h = &board_adc;
    h->Instance = ADC1;
    h->Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV2;
    h->Init.Resolution = ADC_RESOLUTION_12B;
    h->Init.DataAlign = ADC_DATAALIGN_RIGHT;
    h->Init.ScanConvMode = ADC_SCAN_DISABLE;
    h->Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    h->Init.LowPowerAutoWait = DISABLE;
    h->Init.LowPowerAutoPowerOff = ENABLE;
    h->Init.ContinuousConvMode = DISABLE;
    h->Init.NbrOfConversion = 1;
    h->Init.DiscontinuousConvMode = DISABLE;
    h->Init.ExternalTrigConv = ADC_SOFTWARE_START;
    h->Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    h->Init.DMAContinuousRequests = DISABLE;
    h->Init.Overrun = ADC_OVR_DATA_OVERWRITTEN;
    h->Init.SamplingTimeCommon1 = ADC_SAMPLETIME_160CYCLES_5;
    h->Init.SamplingTimeCommon2 = ADC_SAMPLETIME_160CYCLES_5;
    h->Init.OversamplingMode = DISABLE;
    h->Init.TriggerFrequencyMode = ADC_TRIGGER_FREQ_LOW;
    adc_ok = HAL_ADC_Init(h) == HAL_OK && HAL_ADCEx_Calibration_Start(h) == HAL_OK;
}

bool mcu_adc_read(uint32_t channel, uint32_t *raw)
{
    ADC_ChannelConfTypeDef ch = {0};
    if (!adc_ok) {
        return false;
    }
    ch.Channel = channel;
    ch.Rank = ADC_REGULAR_RANK_1;
    ch.SamplingTime = ADC_SAMPLINGTIME_COMMON_1;
    if (HAL_ADC_ConfigChannel(&board_adc, &ch) != HAL_OK || HAL_ADC_Start(&board_adc) != HAL_OK ||
        HAL_ADC_PollForConversion(&board_adc, 10) != HAL_OK) {
        HAL_ADC_Stop(&board_adc);
        return false;
    }
    *raw = HAL_ADC_GetValue(&board_adc);
    HAL_ADC_Stop(&board_adc);
    return true;
}

/* One word from the RNG on the HSI48, which is switched on for it and off again unless USB runs on it. On a failure
   the device id and the tick stand in; only jitter and the first flood sequence number depend on it. */
uint32_t board_entropy(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_PeriphCLKInitTypeDef p = {0};
    uint32_t v = 0;
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSI48;
    osc.HSI48State = RCC_HSI48_ON;
    osc.PLL.PLLState = RCC_PLL_NONE;
    p.PeriphClockSelection = RCC_PERIPHCLK_RNG;
    p.RngClockSelection = RCC_RNGCLKSOURCE_HSI48;
    rng.Instance = RNG;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK || HAL_RCCEx_PeriphCLKConfig(&p) != HAL_OK || HAL_RNG_Init(&rng) != HAL_OK ||
        HAL_RNG_GenerateRandomNumber(&rng, &v) != HAL_OK) {
        v = HAL_GetUIDw0() ^ HAL_GetUIDw1() ^ HAL_GetUIDw2() ^ HAL_GetTick() ^ SysTick->VAL;
    }
    HAL_RNG_DeInit(&rng);
    if (!__HAL_RCC_USB_IS_CLK_ENABLED()) {
        osc.HSI48State = RCC_HSI48_OFF;
        (void)HAL_RCC_OscConfig(&osc);
    }
    return v;
}

void HAL_RNG_MspInit(RNG_HandleTypeDef *h)
{
    if (h->Instance == RNG) {
        __HAL_RCC_RNG_CLK_ENABLE();
    }
}

void HAL_RNG_MspDeInit(RNG_HandleTypeDef *h)
{
    if (h->Instance == RNG) {
        __HAL_RCC_RNG_CLK_DISABLE();
    }
}

void HAL_ADC_MspInit(ADC_HandleTypeDef *h)
{
    if (h->Instance == ADC1) {
        __HAL_RCC_ADC_CLK_ENABLE();
    }
}

void HAL_RTC_MspInit(RTC_HandleTypeDef *h)
{
    if (h->Instance == RTC) {
        RCC_PeriphCLKInitTypeDef p = {0};
        p.PeriphClockSelection = RCC_PERIPHCLK_RTC;
        p.RTCClockSelection = RCC_RTCCLKSOURCE_LSE;
        if (HAL_RCCEx_PeriphCLKConfig(&p) == HAL_OK) {
            __HAL_RCC_RTC_ENABLE();
            __HAL_RCC_RTCAPB_CLK_ENABLE();
        }
    }
}

/* The RTC as a binary down-counter at 1024 Hz on the LSE, for Stop 2 wake-ups and the time slept */
void mcu_rtc_init(void)
{
    if (!__HAL_RCC_GET_FLAG(RCC_FLAG_LSERDY)) {
        return;
    }
    rtc.Instance = RTC;
    rtc.Init.HourFormat = RTC_HOURFORMAT_24;
    rtc.Init.AsynchPrediv = RTC_ASYNC;
    rtc.Init.SynchPrediv = 0;
    rtc.Init.OutPut = RTC_OUTPUT_DISABLE;
    rtc.Init.OutPutRemap = RTC_OUTPUT_REMAP_NONE;
    rtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
    rtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
    rtc.Init.OutPutPullUp = RTC_OUTPUT_PULLUP_NONE;
    rtc.Init.BinMode = RTC_BINARY_ONLY;
    rtc.Init.BinMixBcdU = RTC_BINARY_MIX_BCDU_0;
    rtc_ok = HAL_RTC_Init(&rtc) == HAL_OK;
    if (rtc_ok) {
        HAL_NVIC_SetPriority(RTC_TAMP_IRQn, 3, 0);
        HAL_NVIC_EnableIRQ(RTC_TAMP_IRQn);
    }
}

void RTC_TAMP_IRQHandler(void)
{
    HAL_RTCEx_WakeUpTimerIRQHandler(&rtc);
}

#if U073_STOP2
/* Stops SysTick, sleeps in Stop 2 until the wake-up timer or any EXTI line (radio, charger, card detect), then adds
   the time the RTC counted to the HAL tick. USB needs the HSI48 and the core awake, so while a host is attached or
   USB power is present (the charger's INT wakes the core on a plug-in) only Sleep mode is used; short sleeps too. */
void board_sleep(uint32_t max_ms)
{
    if (!rtc_ok || max_ms < STOP2_MIN_MS || board_keep_awake()) {
        __WFI();
        return;
    }
    if (max_ms > STOP2_MAX_MS) {
        max_ms = STOP2_MAX_MS;
    }
    uint32_t ticks = max_ms * (32768u / 16u) / 1000u;
    if (HAL_RTCEx_SetWakeUpTimer_IT(&rtc, ticks - 1u, RTC_WAKEUPCLOCK_RTCCLK_DIV16, 0) != HAL_OK) {
        __WFI();
        return;
    }
    uint32_t before = RTC->SSR;
    HAL_SuspendTick();
    HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
    mcu_clock_init();
    if (__HAL_RCC_USB_IS_CLK_ENABLED()) {
        usb_console_clock();
    }
    uint32_t after = RTC->SSR;
    (void)HAL_RTCEx_DeactivateWakeUpTimer(&rtc);
    uint32_t slept_ms = (before - after) * 1000u / RTC_HZ;
    uwTick += slept_ms;
    HAL_ResumeTick();
}
#endif
