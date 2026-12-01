/* FatFs disk functions (lib/fatfs/diskio.h) on the SPI SD card driver; drive 0 is the card. */
#include "sd.h"

#if SD_CARD
#include "diskio.h"

static DSTATUS status = STA_NOINIT;

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv != 0) {
        return STA_NOINIT;
    }
    status = (sd_ready() || sd_init()) ? 0 : STA_NOINIT;
    return status;
}

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != 0) {
        return STA_NOINIT;
    }
    return sd_ready() ? status : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, DWORD sector, UINT count)
{
    if (pdrv != 0 || count == 0) {
        return RES_PARERR;
    }
    if (!sd_ready()) {
        return RES_NOTRDY;
    }
    return sd_read(buff, sector, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, DWORD sector, UINT count)
{
    if (pdrv != 0 || count == 0) {
        return RES_PARERR;
    }
    if (!sd_ready()) {
        return RES_NOTRDY;
    }
    return sd_write(buff, sector, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != 0) {
        return RES_PARERR;
    }
    if (!sd_ready()) {
        return RES_NOTRDY;
    }
    switch (cmd) {
    case CTRL_SYNC:
        return sd_sync() ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        *(DWORD *)buff = sd_card()->blocks;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = SD_BLOCK;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = 1; /* erase block unknown */
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
#endif
