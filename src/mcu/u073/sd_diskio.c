/* FatFs disk layer for the microSD card in SPI mode on SPI2 (shared with the W25Q128): card start-up at 250 kHz
   (CMD0, CMD8, ACMD41, CMD58), then 8 MHz single and multiple block reads and writes. SDv1, SDv2 and SDHC/SDXC
   cards; no MMC. Every wait has a timeout, so a card that stops answering returns an error instead of hanging the
   node. Card power and detect are sdcard.c's; the caller powers the card before disk_initialize. */
#include "ff.h"
#include "diskio.h"

#include "board.h"
#include "sdcard.h"

#define CMD0 0u
#define CMD8 8u
#define CMD12 12u
#define CMD16 16u
#define CMD17 17u
#define CMD18 18u
#define CMD24 24u
#define CMD25 25u
#define CMD55 55u
#define CMD58 58u
#define ACMD41 (0x80u | 41u)

#define SLOW_PRESCALER SPI_BAUDRATEPRESCALER_64 /* 16 MHz / 64 = 250 kHz for start-up */
#define INIT_MS 1000u
#define READY_MS 500u
#define TOKEN_MS 200u
#define SPI_TIMEOUT_MS 10u
#define SECTOR 512u

#define TYPE_V1 0x01u
#define TYPE_V2 0x02u
#define TYPE_BLOCK 0x04u /* SDHC/SDXC: sector addresses instead of byte addresses */

static DSTATUS status = STA_NOINIT;
static uint8_t card_type;

static void set_prescaler(uint32_t prescaler)
{
    __HAL_SPI_DISABLE(&board_aux_spi);
    MODIFY_REG(board_aux_spi.Instance->CR1, SPI_CR1_BR, prescaler);
    board_aux_spi.Init.BaudRatePrescaler = prescaler;
}

static uint8_t xchg(uint8_t out)
{
    uint8_t in = 0xFF;
    if (HAL_SPI_TransmitReceive(&board_aux_spi, &out, &in, 1, SPI_TIMEOUT_MS) != HAL_OK) {
        return 0xFF;
    }
    return in;
}

/* Clocks n bytes in with 0xFF on MOSI: the HAL sends the buffer's contents while it receives into it. */
static bool receive(uint8_t *buf, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) {
        buf[i] = 0xFF;
    }
    return HAL_SPI_Receive(&board_aux_spi, buf, n, SPI_TIMEOUT_MS + n / 64u) == HAL_OK;
}

static bool transmit(const uint8_t *buf, uint16_t n)
{
    return HAL_SPI_Transmit(&board_aux_spi, (uint8_t *)(uintptr_t)buf, n, SPI_TIMEOUT_MS + n / 64u) == HAL_OK;
}

static bool wait_ready(uint32_t ms)
{
    uint32_t start = HAL_GetTick();
    do {
        if (xchg(0xFF) == 0xFF) {
            return true;
        }
    } while (HAL_GetTick() - start < ms);
    return false;
}

static void deselect(void)
{
    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_SET);
    (void)xchg(0xFF);
}

static bool select_card(void)
{
    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_RESET);
    (void)xchg(0xFF);
    if (wait_ready(READY_MS)) {
        return true;
    }
    deselect();
    return false;
}

/* Sends a command and returns its R1 response (0xFF if none came); ACMDs go out after CMD55. */
static uint8_t send_cmd(uint8_t cmd, uint32_t arg)
{
    uint8_t r1;
    if (cmd & 0x80u) {
        cmd &= 0x7Fu;
        r1 = send_cmd(CMD55, 0);
        if (r1 > 1u) {
            return r1;
        }
    }
    if (cmd != CMD12) {
        deselect();
        if (!select_card()) {
            return 0xFF;
        }
    }
    uint8_t crc = cmd == CMD0 ? 0x95u : cmd == CMD8 ? 0x87u : 0x01u;
    const uint8_t frame[6] = {(uint8_t)(0x40u | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8),
                              (uint8_t)arg, crc};
    if (!transmit(frame, sizeof frame)) {
        return 0xFF;
    }
    if (cmd == CMD12) {
        (void)xchg(0xFF);
    }
    unsigned tries = 10;
    do {
        r1 = xchg(0xFF);
    } while ((r1 & 0x80u) && --tries);
    return r1;
}

static bool read_block(uint8_t *buf)
{
    uint32_t start = HAL_GetTick();
    uint8_t token;
    do {
        token = xchg(0xFF);
    } while (token == 0xFF && HAL_GetTick() - start < TOKEN_MS);
    if (token != 0xFE) {
        return false;
    }
    uint8_t crc[2];
    return receive(buf, SECTOR) && receive(crc, sizeof crc);
}

/* token 0xFE (single), 0xFC (multiple) with data; 0xFD (stop) without */
static bool write_block(const uint8_t *buf, uint8_t token)
{
    if (!wait_ready(READY_MS)) {
        return false;
    }
    (void)xchg(token);
    if (token == 0xFD) {
        return true;
    }
    const uint8_t crc[2] = {0xFF, 0xFF};
    if (!transmit(buf, SECTOR) || !transmit(crc, sizeof crc)) {
        return false;
    }
    return (xchg(0xFF) & 0x1Fu) == 0x05u;
}

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != 0) {
        return STA_NOINIT;
    }
    if (!sd_card_present() || !sd_powered()) {
        status |= STA_NOINIT;
        return (DSTATUS)(status | STA_NODISK);
    }
    return status;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    uint8_t ocr[4];
    if (pdrv != 0) {
        return STA_NOINIT;
    }
    status = STA_NOINIT;
    card_type = 0;
    if (!sd_card_present() || !sd_powered()) {
        return STA_NOINIT | STA_NODISK;
    }
    set_prescaler(SLOW_PRESCALER);
    HAL_GPIO_WritePin(SD_CS_PORT, SD_CS_PIN, GPIO_PIN_SET);
    for (unsigned i = 0; i < 10u; i++) {
        (void)xchg(0xFF);
    }
    uint32_t start = HAL_GetTick();
    if (send_cmd(CMD0, 0) == 1u) {
        if (send_cmd(CMD8, 0x1AA) == 1u) {
            if (receive(ocr, sizeof ocr) && ocr[2] == 0x01u && ocr[3] == 0xAAu) {
                while (HAL_GetTick() - start < INIT_MS && send_cmd(ACMD41, 1ul << 30) != 0) {
                }
                if (HAL_GetTick() - start < INIT_MS && send_cmd(CMD58, 0) == 0 && receive(ocr, sizeof ocr)) {
                    card_type = (ocr[0] & 0x40u) ? (TYPE_V2 | TYPE_BLOCK) : TYPE_V2;
                }
            }
        } else {
            while (HAL_GetTick() - start < INIT_MS && send_cmd(ACMD41, 0) != 0) {
            }
            if (HAL_GetTick() - start < INIT_MS && send_cmd(CMD16, SECTOR) == 0) {
                card_type = TYPE_V1;
            }
        }
    }
    deselect();
    set_prescaler(AUX_SPI_PRESCALER);
    if (card_type != 0) {
        status = 0;
    }
    return status;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || count == 0) {
        return RES_PARERR;
    }
    if (disk_status(pdrv) & STA_NOINIT) {
        return RES_NOTRDY;
    }
    uint32_t addr = (card_type & TYPE_BLOCK) ? (uint32_t)sector : (uint32_t)sector * SECTOR;
    if (count == 1u) {
        if (send_cmd(CMD17, addr) == 0 && read_block(buff)) {
            count = 0;
        }
    } else if (send_cmd(CMD18, addr) == 0) {
        while (count > 0 && read_block(buff)) {
            buff += SECTOR;
            count--;
        }
        (void)send_cmd(CMD12, 0);
    }
    deselect();
    return count == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || count == 0) {
        return RES_PARERR;
    }
    if (disk_status(pdrv) & STA_NOINIT) {
        return RES_NOTRDY;
    }
    uint32_t addr = (card_type & TYPE_BLOCK) ? (uint32_t)sector : (uint32_t)sector * SECTOR;
    if (count == 1u) {
        if (send_cmd(CMD24, addr) == 0 && write_block(buff, 0xFE)) {
            count = 0;
        }
    } else if (send_cmd(CMD25, addr) == 0) {
        while (count > 0 && write_block(buff, 0xFC)) {
            buff += SECTOR;
            count--;
        }
        if (!write_block(NULL, 0xFD)) {
            count = 1;
        }
    }
    deselect();
    return count == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    (void)buff;
    if (pdrv != 0) {
        return RES_PARERR;
    }
    if (disk_status(pdrv) & STA_NOINIT) {
        return RES_NOTRDY;
    }
    if (cmd != CTRL_SYNC) {
        return RES_PARERR;
    }
    bool ok = select_card();
    deselect();
    return ok ? RES_OK : RES_ERROR;
}
