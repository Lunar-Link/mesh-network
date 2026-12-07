/* LR2021 driver extras beyond the radio interface: settings that can change at start-up (from the node board's card
   config file), and power control. R1 policy is always-on receive, so nothing calls lr2021_sleep yet. */
#ifndef LR2021_H
#define LR2021_H

#include <stdbool.h>
#include <stdint.h>

typedef struct lr2021_settings {
    uint32_t freq_hz;
    int8_t power_dbm;  /* rounded down to a row of the PA table: 22, 14, 10 or 0 dBm */
    uint8_t sf;        /* 5 to 12 */
    uint16_t bw_khz;   /* 62 (62.5), 125, 250 or 500 */
    uint8_t cr;        /* coding rate 4/(4+cr), 1 to 4 */
    uint16_t preamble; /* symbols, 8 to 65535 */
    uint8_t node_id;   /* source address in the REYAX header */
} lr2021_settings;

/* The compiled-in settings (the LR2021_* -D flags and NODE_ID) */
void lr2021_defaults(lr2021_settings *s);
/* Takes new settings before radio_init; false, and the old settings kept, if any is out of range. */
bool lr2021_configure(const lr2021_settings *s);
/* The settings in use, after rounding the power */
void lr2021_current(lr2021_settings *s);

/* Puts the chip to sleep without retention from idle. The configuration and patch RAM are lost, so waking runs the full
   bring-up. */
void lr2021_sleep(void);
void lr2021_wake(void);

#endif
