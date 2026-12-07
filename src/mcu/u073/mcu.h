/* STM32U0 on the LR2021 node board (STM32U083CCT6 from 2026-12-06, pin-identical to the STM32U073CCT6 it replaced;
   a U073 build runs on either): chip specifics behind board.h and the storage log. The board is the only one with this
   chip, so its charger, card and external storage flash live in this folder too. */
#ifndef MCU_H
#define MCU_H

#include <stdbool.h>

#include "stm32u0xx_hal.h"

#include "pins_lr2021_node.h"

#define MCU_NAME "STM32U083"

/* The Cortex-M0+ has 2 priority bits (0 to 3); board.c's defaults (5 and 6) would alias */
#define RADIO_DIO0_PRIO 1
#define HOST_UART_PRIO 2
#define RADIO_UART_PRIO 1
/* SPI2 at 8 MHz needs no fast edges; slower ones ring less on the card and flash lines */
#define AUX_SPI_SPEED GPIO_SPEED_FREQ_MEDIUM

/* Bring-up: -DBRINGUP=1 (env lr2021_u073_bringup) leaves the charger at its power-on settings, the card unmounted and
   the storage flash unused, so a first board shows its clock, USB console and radio alone. Each can be set alone. */
#ifndef BRINGUP
#define BRINGUP 0
#endif
#ifndef BRINGUP_NO_CHARGER_WRITES
#define BRINGUP_NO_CHARGER_WRITES BRINGUP
#endif
#ifndef BRINGUP_NO_CARD
#define BRINGUP_NO_CARD BRINGUP
#endif
#ifndef BRINGUP_NO_FLASH
#define BRINGUP_NO_FLASH BRINGUP
#endif

/* Independent watchdog: about 8 s on the 32 kHz LSI, fed from board_service, frozen while a debugger halts the core.
   Off with Stop 2, whose sleeps last up to 30 s. */
#ifndef NODE_WATCHDOG
#define NODE_WATCHDOG 1
#endif

#define MCU_AF_INPUT GPIO_MODE_AF_PP
#define MCU_SET_AF(init, af) ((init).Alternate = (af))

/* 16 MHz core from the MSI, locked to the LSE; APB undivided. Radio SPI at 8 MHz (the LR2021 allows 16), SPI2 at
   8 MHz for the W25Q128 (a card is started at 250 kHz and raised later by the card code) */
#define MCU_SYSCLK_HZ 16000000u
#define RADIO_SPI_PRESCALER SPI_BAUDRATEPRESCALER_2
#define AUX_SPI_PRESCALER SPI_BAUDRATEPRESCALER_2

/* No battery divider on this board: board_battery_mv() reads VBAT from the charger's ADC */
#define BOARD_BATTERY_FROM_CHARGER 1

/* Storage log: 64 sectors of 4 KB at the start of the W25Q128; offsets count from STORAGE_ADDR in the flash chip */
#define STORAGE_ADDR 0x000000u
#define STORAGE_PAGES 64u
#define STORAGE_PAGE 4096u

/* Console transmit ring: half the default, so the tables and the stack fit in 40 KB */
#define CONSOLE_TX_SIZE 4096

/* From node_board.c: true while USB is attached or powered, or anything else needs the core out of Stop 2 */
bool board_keep_awake(void);

#endif
