/* Peripheral handles and board functions for the node board: a Nucleo-F446RE, a Nucleo-L476RG, a Blue Pill
   (STM32F103C8) or the Lunar-Link LR2021 node (STM32U073). The pin map is per board, in include/pins_*.h, and what
   differs per chip (clock, I2C, ADC, random numbers, flash) is in src/mcu/<chip>/; the chip's mcu.h brings in both. */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>

#include "lmesh/lmesh.h"
#include "mcu.h"

/* Battery divider and ADC reference, the same on every board */
#define BATTERY_DIVIDER_NUM 2u /* battery volts = pin volts * NUM / DEN */
#define BATTERY_DIVIDER_DEN 1u
#define ADC_VREF_MV 3300u

extern SPI_HandleTypeDef board_radio_spi;
extern SPI_HandleTypeDef board_aux_spi;
extern I2C_HandleTypeDef board_sensor_i2c;
#ifdef HOST_UART
extern UART_HandleTypeDef board_host_uart;
#endif
extern UART_HandleTypeDef board_radio_uart;
extern ADC_HandleTypeDef board_adc;

void board_init(void);
uint16_t board_battery_mv(void);
void board_radio_reset(bool asserted);
/* Halts with interrupts off; for setup that cannot go on. On a board with LEDs, LED1 blinks the code (that many
   blinks, a pause, again), so a board with no console still says where it stopped. */
#define BOARD_FAIL_OTHER 1u
#define BOARD_FAIL_CLOCK 2u
#define BOARD_FAIL_SPI 3u
#define BOARD_FAIL_I2C 4u
#define BOARD_FAIL_UART 5u
#define BOARD_FAIL_FAULT 6u /* HardFault */
void board_fail_code(unsigned code);
#define board_fail() board_fail_code(BOARD_FAIL_OTHER)

/* Board hooks with weak defaults in board.c that do nothing (board_sleep waits for an interrupt); a chip folder
   overrides them for parts beyond the radio, such as a charger or a card. board_service runs from the main loop and
   returns true if it did something; board_sleep may sleep up to max_ms, or less if an interrupt comes; board_identity
   may change the compiled-in identity (from a card's config file); board_rx_packet sees every frame a driver hands to
   the library, for logging. */
void board_extra_init(void);
bool board_service(lmesh_node *node);
void board_sleep(uint32_t max_ms);
void board_identity(lmesh_identity *ident);
void board_rx_packet(const uint8_t *frame, size_t len, int16_t rssi, int8_t snr);
#if defined(BOARD_BATTERY_FROM_CHARGER) && BOARD_BATTERY_FROM_CHARGER
uint16_t board_charger_battery_mv(void);
#endif

/* Provided by src/mcu/<chip>/mcu.c */
void mcu_clock_init(void);
void mcu_i2c_init(void);
void mcu_adc_init(void);
/* One 12-bit conversion of an ADC1 channel; false if the ADC did not finish. */
bool mcu_adc_read(uint32_t channel, uint32_t *raw);
/* A seed for the port's random numbers, different on each start: the L476's hardware RNG, or on the F446 and F103,
   which have no RNG, the device id mixed with ADC noise. */
uint32_t board_entropy(void);

#endif
