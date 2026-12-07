/* microSD on the node board: card-detect switch on PB3 (EXTI3, both edges, debounced in the main loop), card supply
   switch U8 on SD_EN (PB5) shared with the flash, and chip select PA15. */
#include "sdcard.h"

#include <stdio.h>

#include "board.h"
#include "console.h"

/* Level of SD_CD with a card in. HRO's datasheet does not say how the switch closes, so check it on the bench and set
   -DSD_CD_CARD_IN_LEVEL=1 if a card reads high. R53 (1 MOhm from Revision 3.6) pulls the line up. */
#ifndef SD_CD_CARD_IN_LEVEL
#define SD_CD_CARD_IN_LEVEL 0
#endif
#ifndef SD_DEBOUNCE_MS
#define SD_DEBOUNCE_MS 15u
#endif
#define SD_POWER_ON_MS 5u
#define SD_SLOW_PRESCALER SPI_BAUDRATEPRESCALER_64 /* 16 MHz / 64 = 250 kHz */
#define SD_SPI_TIMEOUT_MS 10u

_Static_assert(SD_CD_CARD_IN_LEVEL == 0 || SD_CD_CARD_IN_LEVEL == 1, "SD_CD_CARD_IN_LEVEL is 0 or 1");
_Static_assert(SD_DEBOUNCE_MS >= 10u && SD_DEBOUNCE_MS <= 20u, "debounce card detect for 10 to 20 ms");

static volatile bool edge_pending;
static volatile uint32_t edge_at;
static bool present;
static bool reported;
static uint8_t power_users;

static bool read_present(void)
{
    GPIO_PinState level = HAL_GPIO_ReadPin(SD_CD_PORT, SD_CD_PIN);
    return (level == GPIO_PIN_SET) == (SD_CD_CARD_IN_LEVEL == 1);
}

static uint8_t xchg(uint8_t out)
{
    uint8_t in = 0xFF;
    if (HAL_SPI_TransmitReceive(&board_aux_spi, &out, &in, 1, SD_SPI_TIMEOUT_MS) != HAL_OK) {
        return 0xFF;
    }
    return in;
}

static void set_prescaler(uint32_t prescaler)
{
    __HAL_SPI_DISABLE(&board_aux_spi);
    MODIFY_REG(board_aux_spi.Instance->CR1, SPI_CR1_BR, prescaler);
    board_aux_spi.Init.BaudRatePrescaler = prescaler;
}

/* A card that has just been powered starts in native SD mode, where it ignores CS and listens on CLK/CMD (SCK/MOSI),
   so the flash traffic that follows would reach it. 80 clocks with CS high and then CMD0 with CS low put it into SPI
   mode, where it stays off the bus while deselected. Run at 250 kHz (identification speed), then back to full speed. */
static void enter_spi_mode(void)
{
    static const uint8_t cmd0[6] = {0x40u, 0x00u, 0x00u, 0x00u, 0x00u, 0x95u};
    uint32_t saved = board_aux_spi.Init.BaudRatePrescaler;

    set_prescaler(SD_SLOW_PRESCALER);
    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_SET);
    for (unsigned i = 0; i < 10u; i++) {
        (void)xchg(0xFF);
    }
    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_RESET);
    for (unsigned i = 0; i < sizeof cmd0; i++) {
        (void)xchg(cmd0[i]);
    }
    for (unsigned i = 0; i < 8u && (xchg(0xFF) & 0x80u); i++) {
    }
    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_SET);
    (void)xchg(0xFF);
    set_prescaler(saved);
}

/* With the card off, its chip select is driven low and the SPI2 pins are let go (analog), so no driven line feeds the
   unpowered card through its input clamps; with it on, they go back to SPI2, the card is deselected and, if one is
   in the slot, put into SPI mode. Only called on the off-to-on change, so never while a card is mounted (the mount
   holds the supply). */
static void set_supply(bool on)
{
    if (on) {
        HAL_GPIO_WritePin(SD_EN_PORT, SD_EN_PIN, GPIO_PIN_SET);
        HAL_Delay(SD_POWER_ON_MS);
        HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_SET);
        HAL_SPI_MspInit(&board_aux_spi);
        if (read_present()) {
            enter_spi_mode();
        }
    } else {
        HAL_GPIO_DeInit(AUX_SCK_PORT, AUX_SCK_PIN | AUX_MISO_PIN | AUX_MOSI_PIN);
        HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(SD_EN_PORT, SD_EN_PIN, GPIO_PIN_RESET);
    }
}

void sd_init(void)
{
    GPIO_InitTypeDef g = {0};

    HAL_GPIO_WritePin(SD_EN_PORT, SD_EN_PIN, GPIO_PIN_RESET);
    g.Pin = SD_EN_PIN;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(SD_EN_PORT, &g);

    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_RESET);
    g.Pin = SD_CS_PIN;
    HAL_GPIO_Init(SD_CS_PORT, &g);

    g.Pin = SD_CD_PIN;
    g.Mode = GPIO_MODE_IT_RISING_FALLING;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(SD_CD_PORT, &g);
    HAL_NVIC_SetPriority(SD_CD_IRQN, 3, 0);
    HAL_NVIC_EnableIRQ(SD_CD_IRQN);

    power_users = 0;
    set_supply(false);
    present = read_present();
    reported = false;
    edge_pending = false;
}

void sd_detect_edge(void)
{
    edge_at = HAL_GetTick();
    edge_pending = true;
}

void SD_CD_IRQHANDLER(void)
{
    HAL_GPIO_EXTI_IRQHandler(SD_CD_PIN);
}

static void report(void)
{
    char text[64];
    snprintf(text, sizeof text, "{\"ev\":\"sd\",\"card\":\"%s\",\"powered\":%s}", present ? "in" : "out",
             sd_powered() ? "true" : "false");
    console_line(text);
}

bool sd_poll(void)
{
    if (!reported) {
        reported = true;
        report();
        return true;
    }
    if (!edge_pending || HAL_GetTick() - edge_at < SD_DEBOUNCE_MS) {
        return false;
    }
    edge_pending = false;
    bool now = read_present();
    if (now == present) {
        return false;
    }
    present = now;
    if (!present && (power_users & SD_POWER_CARD)) {
        sd_power_release(SD_POWER_CARD);
    }
    report();
    return true;
}

bool sd_card_present(void)
{
    return present;
}

void sd_power_acquire(uint8_t user)
{
    bool was_on = power_users != 0;
    power_users |= user;
    if (!was_on) {
        set_supply(true);
    }
}

void sd_power_release(uint8_t user)
{
    power_users &= (uint8_t)~user;
    if (power_users == 0) {
        set_supply(false);
    }
}

bool sd_powered(void)
{
    return power_users != 0;
}
