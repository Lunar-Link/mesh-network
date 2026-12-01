/* SD card in SPI mode on the aux SPI (SD Physical Layer Simplified Specification, Section 7): CMD0, CMD8, ACMD41,
   CMD58 start-up, CID and CSD for identity and size, single-block CMD17 reads and CMD24 writes. */
#include "sd.h"

#if SD_CARD
#include <string.h>

#include "board.h"

#define INIT_PRESCALER SPI_BAUDRATEPRESCALER_256 /* 312 kHz at 80 MHz; the start-up must run at 100 to 400 kHz */
#define BYTE_TIMEOUT_MS 10u
#define INIT_TIMEOUT_MS 1500u /* ACMD41 may take up to 1 s */
#define READ_TIMEOUT_MS 200u  /* 100 ms read access limit, with margin */
#define BUSY_TIMEOUT_MS 600u  /* 250 ms write limit for SDHC, 500 ms for SDXC, with margin */

#define CMD0 0u
#define CMD8 8u
#define CMD9 9u
#define CMD10 10u
#define CMD16 16u
#define CMD17 17u
#define CMD24 24u
#define CMD55 55u
#define CMD58 58u
#define ACMD41 (0x80u | 41u)

#define TOKEN_DATA 0xFEu
#define DATA_ACCEPTED 0x05u

static sd_info card;
static bool ready;
static const char *error = "not_started";

static uint8_t xfer(uint8_t b)
{
    uint8_t rx = 0xFF;
    if (HAL_SPI_TransmitReceive(&board_aux_spi, &b, &rx, 1, BYTE_TIMEOUT_MS) != HAL_OK) {
        return 0xFF;
    }
    return rx;
}

static bool rx_block(uint8_t *buf, size_t n)
{
    /* In two-line master mode the HAL clocks out the buffer's own bytes while it receives, so fill it with 0xFF */
    memset(buf, 0xFF, n);
    return HAL_SPI_Receive(&board_aux_spi, buf, (uint16_t)n, 50u) == HAL_OK;
}

static bool tx_block(const uint8_t *buf, size_t n)
{
    return HAL_SPI_Transmit(&board_aux_spi, (uint8_t *)buf, (uint16_t)n, 50u) == HAL_OK;
}

static void set_prescaler(uint32_t prescaler)
{
    __HAL_SPI_DISABLE(&board_aux_spi);
    MODIFY_REG(board_aux_spi.Instance->CR1, SPI_CR1_BR, prescaler);
    board_aux_spi.Init.BaudRatePrescaler = prescaler;
}

static bool wait_ready(uint32_t timeout_ms)
{
    uint32_t start = HAL_GetTick();
    do {
        if (xfer(0xFF) == 0xFF) {
            return true;
        }
    } while (HAL_GetTick() - start < timeout_ms);
    return false;
}

static void deselect(void)
{
    HAL_GPIO_WritePin(AUX_NSS_PORT, AUX_NSS_PIN, GPIO_PIN_SET);
    xfer(0xFF); /* the card releases MISO on the clock after CS rises */
}

static bool select_card(void)
{
    HAL_GPIO_WritePin(AUX_NSS_PORT, AUX_NSS_PIN, GPIO_PIN_RESET);
    xfer(0xFF);
    if (wait_ready(BUSY_TIMEOUT_MS)) {
        return true;
    }
    deselect();
    return false;
}

/* Sends a command with the card selected and returns its R1, 0xFF if the card never answered. CMD0 skips the ready
   wait, since a card in an unknown state may hold MISO low. The card stays selected for the caller. */
static uint8_t send_cmd(uint8_t cmd, uint32_t arg)
{
    if (cmd & 0x80u) {
        cmd &= 0x7Fu;
        uint8_t r = send_cmd(CMD55, 0);
        if (r > 1u) {
            return r;
        }
    }
    if (cmd == CMD0) {
        HAL_GPIO_WritePin(AUX_NSS_PORT, AUX_NSS_PIN, GPIO_PIN_RESET);
        xfer(0xFF);
    } else {
        deselect();
        if (!select_card()) {
            return 0xFF;
        }
    }
    uint8_t crc = cmd == CMD0 ? 0x95u : cmd == CMD8 ? 0x87u : 0x01u; /* CRC is checked only before SPI mode is on */
    xfer((uint8_t)(0x40u | cmd));
    xfer((uint8_t)(arg >> 24));
    xfer((uint8_t)(arg >> 16));
    xfer((uint8_t)(arg >> 8));
    xfer((uint8_t)arg);
    xfer(crc);
    uint8_t r = 0xFF;
    for (int i = 0; i < 10 && (r & 0x80u); i++) {
        r = xfer(0xFF);
    }
    return r;
}

static bool read_data(uint8_t *buf, size_t n)
{
    uint32_t start = HAL_GetTick();
    uint8_t t;
    do {
        t = xfer(0xFF);
    } while (t == 0xFF && HAL_GetTick() - start < READ_TIMEOUT_MS);
    if (t != TOKEN_DATA || !rx_block(buf, n)) {
        return false;
    }
    xfer(0xFF); /* CRC, not checked */
    xfer(0xFF);
    return true;
}

static uint32_t csd_blocks(const uint8_t *csd)
{
    if ((csd[0] >> 6) == 1u) {
        uint32_t c_size = (uint32_t)(csd[7] & 0x3Fu) << 16 | (uint32_t)csd[8] << 8 | csd[9];
        return (c_size + 1u) * 1024u;
    }
    uint32_t c_size = (uint32_t)(csd[6] & 3u) << 10 | (uint32_t)csd[7] << 2 | csd[8] >> 6;
    uint32_t mult = (uint32_t)(csd[9] & 3u) << 1 | csd[10] >> 7;
    uint32_t bl_len = csd[5] & 0x0Fu;
    return (uint32_t)(((uint64_t)(c_size + 1u) << (mult + 2u + bl_len)) / SD_BLOCK);
}

static bool fail(const char *step)
{
    deselect();
    set_prescaler(AUX_SPI_PRESCALER);
    error = step;
    ready = false;
    return false;
}

bool sd_init(void)
{
    memset(&card, 0, sizeof card);
    ready = false;
    set_prescaler(INIT_PRESCALER);

    /* 74 or more clocks with CS high put the card in its native mode, ready for CMD0 */
    HAL_GPIO_WritePin(AUX_NSS_PORT, AUX_NSS_PIN, GPIO_PIN_SET);
    for (int i = 0; i < 10; i++) {
        xfer(0xFF);
    }

    uint8_t r = 0xFF;
    for (int i = 0; i < 5 && r != 0x01u; i++) {
        r = send_cmd(CMD0, 0);
    }
    if (r != 0x01u) {
        return fail(r == 0xFF ? "no_card" : "cmd0");
    }

    if (send_cmd(CMD8, 0x1AAu) == 0x01u) {
        uint8_t r7[4];
        for (int i = 0; i < 4; i++) {
            r7[i] = xfer(0xFF);
        }
        if (r7[2] != 0x01u || r7[3] != 0xAAu) {
            return fail("voltage");
        }
        card.v2 = true;
    }

    uint32_t start = HAL_GetTick();
    do {
        r = send_cmd(ACMD41, card.v2 ? 0x40000000u : 0u);
    } while (r == 0x01u && HAL_GetTick() - start < INIT_TIMEOUT_MS);
    if (r != 0x00u) {
        return fail("acmd41");
    }

    if (card.v2) {
        if (send_cmd(CMD58, 0) != 0x00u) {
            return fail("cmd58");
        }
        for (int i = 0; i < 4; i++) {
            card.ocr = card.ocr << 8 | xfer(0xFF);
        }
        card.block_addr = (card.ocr & 0x40000000u) != 0;
    }
    if (!card.block_addr && send_cmd(CMD16, SD_BLOCK) != 0x00u) {
        return fail("cmd16");
    }
    if (send_cmd(CMD10, 0) != 0x00u || !read_data(card.cid, sizeof card.cid)) {
        return fail("cid");
    }
    if (send_cmd(CMD9, 0) != 0x00u || !read_data(card.csd, sizeof card.csd)) {
        return fail("csd");
    }
    card.blocks = csd_blocks(card.csd);
    deselect();

    set_prescaler(AUX_SPI_PRESCALER);
    ready = true;
    error = "none";
    return true;
}

bool sd_ready(void)
{
    return ready;
}

const sd_info *sd_card(void)
{
    return &card;
}

const char *sd_error(void)
{
    return error;
}

const char *sd_type_name(void)
{
    if (!ready) {
        return "none";
    }
    return card.v2 ? (card.block_addr ? "SDHC/SDXC" : "SDSC v2") : "SDSC v1";
}

static uint32_t address(uint32_t block)
{
    return card.block_addr ? block : block * SD_BLOCK;
}

bool sd_read(uint8_t *buf, uint32_t block, uint32_t count)
{
    if (!ready || count == 0 || block + count > card.blocks || block + count < block) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (send_cmd(CMD17, address(block + i)) != 0x00u || !read_data(buf + i * SD_BLOCK, SD_BLOCK)) {
            deselect();
            error = "read";
            return false;
        }
    }
    deselect();
    return true;
}

bool sd_write(const uint8_t *buf, uint32_t block, uint32_t count)
{
    if (!ready || count == 0 || block + count > card.blocks || block + count < block) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (send_cmd(CMD24, address(block + i)) != 0x00u) {
            deselect();
            error = "write_cmd";
            return false;
        }
        xfer(0xFF);
        xfer(TOKEN_DATA);
        if (!tx_block(buf + i * SD_BLOCK, SD_BLOCK)) {
            deselect();
            error = "write_spi";
            return false;
        }
        xfer(0xFF); /* CRC, ignored in SPI mode */
        xfer(0xFF);
        uint8_t resp = xfer(0xFF);
        if ((resp & 0x1Fu) != DATA_ACCEPTED) {
            deselect();
            error = "write_rejected";
            return false;
        }
        /* The card holds MISO low while it programs; the next command's select waits for it */
    }
    deselect();
    return true;
}

bool sd_sync(void)
{
    if (!ready) {
        return false;
    }
    bool ok = select_card();
    deselect();
    if (!ok) {
        error = "busy";
    }
    return ok;
}
#endif
