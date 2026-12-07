/* microSD socket J7 on the node board: card detect with debounce, the switched card supply (SD_EN, U8) shared with
   the W25Q128 on SPI2. The file system is in sdfiles.c and sd_diskio.c. */
#ifndef SDCARD_H
#define SDCARD_H

#include <stdbool.h>
#include <stdint.h>

/* Users of the card supply. SPI2 is shared with U5, and an unpowered card clamps the bus, so the flash driver holds the
   supply on while it talks to U5 (pcb/SPEC.md, Revision 3.3 firmware notes). */
#define SD_POWER_CARD 0x01u
#define SD_POWER_FLASH 0x02u

void sd_init(void);
/* Debounces card detect and reports insertion and removal on the console; true if the state changed. */
bool sd_poll(void);
bool sd_card_present(void);
/* Takes or gives back the supply for one user; the first taker waits for the 5 ms turn-on. */
void sd_power_acquire(uint8_t user);
void sd_power_release(uint8_t user);
bool sd_powered(void);
/* Card detect edge, from the EXTI callback */
void sd_detect_edge(void);

#endif
