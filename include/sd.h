/* SD card on the aux SPI in SPI mode (pins in pins_nucleo64.h): start-up, 512-byte block reads and writes. Built
   with -DSD_CARD=1; blocking, called from the main loop only. */
#ifndef SD_H
#define SD_H

#include <stdbool.h>
#include <stdint.h>

#ifndef SD_CARD
#define SD_CARD 0
#endif

#define SD_BLOCK 512u

typedef struct sd_info {
    bool v2;         /* answered CMD8: SD version 2 or later */
    bool block_addr; /* SDHC/SDXC: addressed by block, not byte */
    uint32_t blocks; /* capacity in 512-byte blocks */
    uint32_t ocr;
    uint8_t cid[16];
    uint8_t csd[16];
} sd_info;

/* Runs the card start-up at 312 kHz, then sets the bus to its working speed. False if no card answered or the
   start-up failed; sd_error() names the step. */
bool sd_init(void);
bool sd_ready(void);
const sd_info *sd_card(void);
const char *sd_error(void);
bool sd_read(uint8_t *buf, uint32_t block, uint32_t count);
bool sd_write(const uint8_t *buf, uint32_t block, uint32_t count);
/* Waits until the card has finished its last write. */
bool sd_sync(void);
/* Short card description for a JSON field, such as "SDHC/SDXC". */
const char *sd_type_name(void);

#endif
