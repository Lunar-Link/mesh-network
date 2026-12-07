/* Storage log flash on the node board: the first STORAGE_PAGES 4 KB sectors of the W25Q128 (U5) behind
   storage_flash.h. The rest of the chip is free for a message log. */
#include "storage_flash.h"
#include "w25q128.h"

_Static_assert(STORAGE_PAGE == W25Q_SECTOR && STORAGE_ADDR % W25Q_SECTOR == 0 &&
                   STORAGE_ADDR + STORAGE_PAGES * STORAGE_PAGE <= W25Q_SIZE,
               "the log must be whole sectors inside the W25Q128");

/* NOR flash has no ECC; a write cut off by power loss reads back as wrong bits, which the record CRCs catch. With
   BRINGUP_NO_FLASH every call fails, so the store starts empty and nothing touches SPI2. */
bool storage_flash_read(uint32_t off, void *out, size_t n)
{
    return !BRINGUP_NO_FLASH && w25q_read(STORAGE_ADDR + off, out, n);
}

bool storage_flash_erase(unsigned page)
{
    return !BRINGUP_NO_FLASH && w25q_erase_sector(STORAGE_ADDR + (uint32_t)page * STORAGE_PAGE);
}

bool storage_flash_program(uint32_t off, const uint8_t *data, size_t n)
{
    return !BRINGUP_NO_FLASH && w25q_program(STORAGE_ADDR + off, data, n);
}
