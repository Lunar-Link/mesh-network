/* TI BQ25798 solar MPPT charger (U9) on I2C1: start-up settings, interrupt handling and one-shot ADC readings. */
#ifndef BQ25798_H
#define BQ25798_H

#include <stdbool.h>
#include <stdint.h>

typedef struct charger_reading {
    bool valid;
    uint16_t vbat_mv;
    uint16_t vbus_mv;
    uint16_t vsol_mv; /* VAC2, the SOLAR/DC input on J8 */
    uint16_t vsys_mv;
    int16_t ibat_ma;  /* positive while charging */
    uint16_t ts_pct10; /* TS as tenths of a percent of REGN */
    uint8_t status0;  /* REG1B: VBUS_PRESENT, AC1/AC2_PRESENT, PG_STAT, ... */
    uint8_t status1;  /* REG1C: CHG_STAT[7:5], VBUS_STAT[4:1] */
    uint32_t seq;     /* counts ADC readings, so a logger can tell a new one */
} charger_reading;

/* Checks the part number and writes the start-up settings; false if the charger does not answer. */
bool charger_init(void);
/* Runs from the main loop: handles INT, re-applies settings after a charger reset, starts and collects ADC readings,
   and reports changes on the console; true if it did something. */
bool charger_poll(void);
/* Charger INT edge, from the EXTI callback */
void charger_irq(void);
const charger_reading *charger_last(void);
/* USB-C input (VAC1) present, from the last status read; the node stays out of Stop 2 while it is, so USB can
   enumerate. */
bool charger_usb_present(void);

#endif
