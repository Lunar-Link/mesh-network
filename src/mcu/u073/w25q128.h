/* Winbond W25Q128JV (U5), 16 MB SPI NOR flash on SPI2: read, page program, 4 KB sector erase, power-down. */
#ifndef W25Q128_H
#define W25Q128_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define W25Q_SECTOR 4096u
#define W25Q_PAGE 256u
#define W25Q_SIZE 0x1000000u

/* Wakes the chip and checks its JEDEC id (EF 40 18), then puts it back in power-down; false if it does not answer. */
bool w25q_init(void);
uint32_t w25q_jedec_id(void);
/* Each call powers the shared bus, wakes the chip, does its work and puts the chip back in power-down. */
bool w25q_read(uint32_t addr, void *out, size_t n);
bool w25q_program(uint32_t addr, const uint8_t *data, size_t n);
bool w25q_erase_sector(uint32_t addr);

#endif
