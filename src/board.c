/* Board setup shared by every board: pins, SPI, UARTs, battery sense, and the radio interrupt line. The pin map is
   per board (pins_nucleo64.h, pins_bluepill.h, pins_lr2021_node.h); the clock, I2C, ADC and random seed are per chip,
   in src/mcu/<chip>/mcu.c, which may also override the weak board hooks at the end. */
#include "board.h"

#ifndef RADIO_SPI_AF
#define RADIO_SPI_AF GPIO_AF5_SPI1
#endif
#ifndef AUX_SPI_AF
#define AUX_SPI_AF GPIO_AF5_SPI2
#endif
#ifndef SENSOR_I2C_AF
#define SENSOR_I2C_AF GPIO_AF4_I2C1
#endif
#if defined(SENSOR_I2C_EXTERNAL_PULLUPS) && SENSOR_I2C_EXTERNAL_PULLUPS
#define SENSOR_I2C_PULL GPIO_NOPULL
#else
#define SENSOR_I2C_PULL GPIO_PULLUP
#endif

SPI_HandleTypeDef board_radio_spi;
SPI_HandleTypeDef board_aux_spi;
I2C_HandleTypeDef board_sensor_i2c;
#ifdef HOST_UART
UART_HandleTypeDef board_host_uart;
#endif
UART_HandleTypeDef board_radio_uart;
ADC_HandleTypeDef board_adc;

#ifndef RADIO_DIO0_PRIO
#define RADIO_DIO0_PRIO 5
#endif
#ifndef HOST_UART_PRIO
#define HOST_UART_PRIO 6
#endif
#ifndef RADIO_UART_PRIO
#define RADIO_UART_PRIO 5
#endif
#ifndef AUX_SPI_SPEED
#define AUX_SPI_SPEED GPIO_SPEED_FREQ_HIGH
#endif

#ifdef LED1_PIN
/* A busy wait that needs no timer or interrupt; the core may be on any clock here */
static void fail_wait(uint32_t loops)
{
    for (volatile uint32_t i = 0; i < loops; i++) {
    }
}
#endif

void board_fail_code(unsigned code)
{
    __disable_irq();
    for (;;) {
#ifdef LED1_PIN
        for (unsigned i = 0; i < code; i++) {
            HAL_GPIO_WritePin(LED1_PORT, LED1_PIN, GPIO_PIN_SET);
            fail_wait(150000u);
            HAL_GPIO_WritePin(LED1_PORT, LED1_PIN, GPIO_PIN_RESET);
            fail_wait(250000u);
        }
        fail_wait(1200000u);
#else
        (void)code;
#endif
    }
}

static void output(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState level)
{
    GPIO_InitTypeDef g = {0};
    HAL_GPIO_WritePin(port, pin, level);
    g.Pin = pin;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(port, &g);
}

/* Hands a pin to a peripheral. A macro so that af, which the F1 has no names for, is dropped there before it is
   compiled (MCU_SET_AF in mcu.h); a pin the peripheral only reads takes MCU_AF_INPUT as its mode. */
#define alternate(port, pin, af, mode, pull) alternate_at(port, pin, af, mode, pull, GPIO_SPEED_FREQ_HIGH)
#define alternate_at(port, pin, af, mode, pull, speed) \
    do { \
        GPIO_InitTypeDef init_ = {0}; \
        init_.Pin = (pin); \
        init_.Mode = (mode); \
        init_.Pull = (pull); \
        init_.Speed = (speed); \
        MCU_SET_AF(init_, af); \
        HAL_GPIO_Init((port), &init_); \
    } while (0)

static void gpio_init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    output(RADIO_NSS_PORT, RADIO_NSS_PIN, GPIO_PIN_SET);
    output(RADIO_RESET_PORT, RADIO_RESET_PIN, GPIO_PIN_SET);
    output(AUX_NSS_PORT, AUX_NSS_PIN, GPIO_PIN_SET);
#ifdef LED1_PIN
    output(LED1_PORT, LED1_PIN, GPIO_PIN_RESET);
    output(LED2_PORT, LED2_PIN, GPIO_PIN_RESET);
#endif

    g.Pin = RADIO_DIO0_PIN;
    g.Mode = GPIO_MODE_IT_RISING;
    g.Pull = GPIO_PULLDOWN;
    HAL_GPIO_Init(RADIO_DIO0_PORT, &g);
    HAL_NVIC_SetPriority(RADIO_DIO0_IRQN, RADIO_DIO0_PRIO, 0);
    HAL_NVIC_EnableIRQ(RADIO_DIO0_IRQN);

    g.Pin = RADIO_BUSY_PIN;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLDOWN;
    HAL_GPIO_Init(RADIO_BUSY_PORT, &g);

#ifdef BUTTON_PIN
    /* Pulled up: the button pulls the pin to ground and the node board has no resistor, so a floating input would toggle
       on noise. On the STM32U0, PC13 edges disturb the LSE beside it (erratum ES0602 2.1.1), so the pin is never an
       output and nothing toggles it. */
    g.Pin = BUTTON_PIN;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(BUTTON_PORT, &g);
#endif
}

static void spi_init(SPI_HandleTypeDef *h, SPI_TypeDef *instance, uint32_t prescaler)
{
    h->Instance = instance;
    h->Init.Mode = SPI_MODE_MASTER;
    h->Init.Direction = SPI_DIRECTION_2LINES;
    h->Init.DataSize = SPI_DATASIZE_8BIT;
    h->Init.CLKPolarity = SPI_POLARITY_LOW;
    h->Init.CLKPhase = SPI_PHASE_1EDGE;
    h->Init.NSS = SPI_NSS_SOFT;
    h->Init.BaudRatePrescaler = prescaler;
    h->Init.FirstBit = SPI_FIRSTBIT_MSB;
    h->Init.TIMode = SPI_TIMODE_DISABLE;
    h->Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    h->Init.CRCPolynomial = 7;
    if (HAL_SPI_Init(h) != HAL_OK) {
        board_fail_code(BOARD_FAIL_SPI);
    }
}

#if defined(HOST_UART) || defined(RADIO_UART)
static void uart_init(UART_HandleTypeDef *h, USART_TypeDef *instance, uint32_t baud)
{
    h->Instance = instance;
    h->Init.BaudRate = baud;
    h->Init.WordLength = UART_WORDLENGTH_8B;
    h->Init.StopBits = UART_STOPBITS_1;
    h->Init.Parity = UART_PARITY_NONE;
    h->Init.Mode = UART_MODE_TX_RX;
    h->Init.HwFlowCtl = UART_HWCONTROL_NONE;
    h->Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(h) != HAL_OK) {
        board_fail_code(BOARD_FAIL_UART);
    }
}
#endif

void board_init(void)
{
    mcu_clock_init();
    gpio_init();
    spi_init(&board_radio_spi, RADIO_SPI, RADIO_SPI_PRESCALER);
    spi_init(&board_aux_spi, AUX_SPI, AUX_SPI_PRESCALER);
    mcu_i2c_init();
#ifdef HOST_UART
    uart_init(&board_host_uart, HOST_UART, HOST_UART_BAUD);
#endif
#ifdef RADIO_UART
    uart_init(&board_radio_uart, RADIO_UART, RADIO_UART_BAUD);
#endif
    mcu_adc_init();
    board_extra_init();
}

void board_radio_reset(bool asserted)
{
    HAL_GPIO_WritePin(RADIO_RESET_PORT, RADIO_RESET_PIN, asserted ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

#if defined(BOARD_BATTERY_FROM_CHARGER) && BOARD_BATTERY_FROM_CHARGER
uint16_t board_battery_mv(void)
{
    return board_charger_battery_mv();
}
#else
uint16_t board_battery_mv(void)
{
    uint32_t raw;
    if (!mcu_adc_read(BATTERY_ADC_CHANNEL, &raw)) {
        return 0;
    }
    return (uint16_t)(raw * ADC_VREF_MV * BATTERY_DIVIDER_NUM / (4095u * BATTERY_DIVIDER_DEN));
}
#endif

void __attribute__((weak)) board_extra_init(void)
{
}

bool __attribute__((weak)) board_service(lmesh_node *node)
{
    (void)node;
    return false;
}

void __attribute__((weak)) board_identity(lmesh_identity *ident)
{
    (void)ident;
}

void __attribute__((weak)) board_rx_packet(const uint8_t *frame, size_t len, int16_t rssi, int8_t snr)
{
    (void)frame;
    (void)len;
    (void)rssi;
    (void)snr;
}

void __attribute__((weak)) board_sleep(uint32_t max_ms)
{
    (void)max_ms;
    __WFI();
}

/* HAL hooks: pin and clock setup per peripheral, called from the HAL init functions above. */

void HAL_SPI_MspInit(SPI_HandleTypeDef *h)
{
    if (h->Instance == RADIO_SPI) {
        __HAL_RCC_SPI1_CLK_ENABLE();
        alternate(RADIO_SCK_PORT, RADIO_SCK_PIN, RADIO_SPI_AF, GPIO_MODE_AF_PP, GPIO_NOPULL);
        alternate(RADIO_MISO_PORT, RADIO_MISO_PIN, RADIO_SPI_AF, MCU_AF_INPUT, GPIO_NOPULL);
        alternate(RADIO_MOSI_PORT, RADIO_MOSI_PIN, RADIO_SPI_AF, GPIO_MODE_AF_PP, GPIO_NOPULL);
    } else if (h->Instance == AUX_SPI) {
        __HAL_RCC_SPI2_CLK_ENABLE();
        alternate_at(AUX_SCK_PORT, AUX_SCK_PIN, AUX_SPI_AF, GPIO_MODE_AF_PP, GPIO_NOPULL, AUX_SPI_SPEED);
        alternate_at(AUX_MISO_PORT, AUX_MISO_PIN, AUX_SPI_AF, MCU_AF_INPUT, GPIO_NOPULL, AUX_SPI_SPEED);
        alternate_at(AUX_MOSI_PORT, AUX_MOSI_PIN, AUX_SPI_AF, GPIO_MODE_AF_PP, GPIO_NOPULL, AUX_SPI_SPEED);
    }
}

void HAL_I2C_MspInit(I2C_HandleTypeDef *h)
{
    if (h->Instance == SENSOR_I2C) {
        __HAL_RCC_I2C1_CLK_ENABLE();
        alternate(SENSOR_SCL_PORT, SENSOR_SCL_PIN, SENSOR_I2C_AF, GPIO_MODE_AF_OD, SENSOR_I2C_PULL);
        alternate(SENSOR_SDA_PORT, SENSOR_SDA_PIN, SENSOR_I2C_AF, GPIO_MODE_AF_OD, SENSOR_I2C_PULL);
    }
}

#if defined(HOST_UART) || defined(RADIO_UART)
void HAL_UART_MspInit(UART_HandleTypeDef *h)
{
#ifdef HOST_UART
    if (h->Instance == HOST_UART) {
        HOST_UART_CLK_ENABLE();
        alternate(HOST_TX_PORT, HOST_TX_PIN, HOST_UART_AF, GPIO_MODE_AF_PP, GPIO_NOPULL);
        alternate(HOST_RX_PORT, HOST_RX_PIN, HOST_UART_AF, MCU_AF_INPUT, GPIO_PULLUP);
        HAL_NVIC_SetPriority(HOST_UART_IRQN, HOST_UART_PRIO, 0);
        HAL_NVIC_EnableIRQ(HOST_UART_IRQN);
    }
#endif
#ifdef RADIO_UART
    if (h->Instance == RADIO_UART) {
        RADIO_UART_CLK_ENABLE();
        alternate(RADIO_UART_TX_PORT, RADIO_UART_TX_PIN, RADIO_UART_AF, GPIO_MODE_AF_PP, GPIO_NOPULL);
        alternate(RADIO_UART_RX_PORT, RADIO_UART_RX_PIN, RADIO_UART_AF, MCU_AF_INPUT, GPIO_PULLUP);
        HAL_NVIC_SetPriority(RADIO_UART_IRQN, RADIO_UART_PRIO, 0);
        HAL_NVIC_EnableIRQ(RADIO_UART_IRQN);
    }
#endif
}
#endif
