/* W25Q128JV driver on SPI2 with FLASH_CS (PB12): standard SPI commands from Winbond's datasheet, the chip kept in
   power-down (1 uA) between operations, and the card supply held on while the shared bus is in use. */
#include "w25q128.h"

#include "board.h"
#include "sdcard.h"

#define CMD_WRITE_ENABLE 0x06u
#define CMD_READ_STATUS1 0x05u
#define CMD_READ_DATA 0x03u
#define CMD_PAGE_PROGRAM 0x02u
#define CMD_SECTOR_ERASE 0x20u
#define CMD_POWER_DOWN 0xB9u
#define CMD_RELEASE_POWER_DOWN 0xABu
#define CMD_JEDEC_ID 0x9Fu
#define STATUS_BUSY 0x01u
#define JEDEC_W25Q128JV 0xEF4018u

#define SPI_TIMEOUT_MS 20u
#define PROGRAM_TIMEOUT_MS 5u /* tPP max 3 ms */
#define ERASE_TIMEOUT_MS 500u /* tSE max 400 ms */

static uint32_t jedec;

static void select(void)
{
    HAL_GPIO_WritePin(FLASH_CS_PORT, FLASH_CS_PIN, GPIO_PIN_RESET);
}

static void deselect(void)
{
    HAL_GPIO_WritePin(FLASH_CS_PORT, FLASH_CS_PIN, GPIO_PIN_SET);
}

static bool tx(const uint8_t *p, size_t n)
{
    return HAL_SPI_Transmit(&board_aux_spi, (uint8_t *)(uintptr_t)p, (uint16_t)n, SPI_TIMEOUT_MS) == HAL_OK;
}

static bool rx(uint8_t *p, size_t n)
{
    return HAL_SPI_Receive(&board_aux_spi, p, (uint16_t)n, SPI_TIMEOUT_MS) == HAL_OK;
}

static bool command(uint8_t cmd)
{
    select();
    bool ok = tx(&cmd, 1);
    deselect();
    return ok;
}

static bool wait_idle(uint32_t timeout_ms)
{
    uint32_t start = HAL_GetTick();
    uint8_t cmd = CMD_READ_STATUS1;
    uint8_t status = STATUS_BUSY;
    select();
    bool ok = tx(&cmd, 1);
    while (ok && (status & STATUS_BUSY)) {
        ok = rx(&status, 1) && HAL_GetTick() - start <= timeout_ms;
    }
    deselect();
    return ok;
}

/* tRES1 is 3 us; a 1 ms delay covers it without a microsecond timer. */
static void begin(void)
{
    sd_power_acquire(SD_POWER_FLASH);
    (void)command(CMD_RELEASE_POWER_DOWN);
    HAL_Delay(1);
}

static void end(void)
{
    (void)command(CMD_POWER_DOWN);
    sd_power_release(SD_POWER_FLASH);
}

static void address(uint8_t *cmd, uint8_t op, uint32_t addr)
{
    cmd[0] = op;
    cmd[1] = (uint8_t)(addr >> 16);
    cmd[2] = (uint8_t)(addr >> 8);
    cmd[3] = (uint8_t)addr;
}

bool w25q_init(void)
{
    uint8_t cmd = CMD_JEDEC_ID;
    uint8_t id[3] = {0, 0, 0};
    begin();
    select();
    bool ok = tx(&cmd, 1) && rx(id, sizeof id);
    deselect();
    end();
    jedec = (uint32_t)id[0] << 16 | (uint32_t)id[1] << 8 | id[2];
    return ok && jedec == JEDEC_W25Q128JV;
}

uint32_t w25q_jedec_id(void)
{
    return jedec;
}

bool w25q_read(uint32_t addr, void *out, size_t n)
{
    uint8_t cmd[4];
    if (addr + n > W25Q_SIZE) {
        return false;
    }
    address(cmd, CMD_READ_DATA, addr);
    begin();
    select();
    bool ok = tx(cmd, sizeof cmd);
    uint8_t *p = out;
    while (ok && n > 0) {
        size_t part = n > 0xFFFFu ? 0xFFFFu : n;
        ok = rx(p, part);
        p += part;
        n -= part;
    }
    deselect();
    end();
    return ok;
}

bool w25q_program(uint32_t addr, const uint8_t *data, size_t n)
{
    uint8_t cmd[4];
    if (addr + n > W25Q_SIZE) {
        return false;
    }
    bool ok = true;
    begin();
    while (ok && n > 0) {
        size_t part = W25Q_PAGE - (addr % W25Q_PAGE);
        if (part > n) {
            part = n;
        }
        address(cmd, CMD_PAGE_PROGRAM, addr);
        ok = command(CMD_WRITE_ENABLE);
        if (ok) {
            select();
            ok = tx(cmd, sizeof cmd) && tx(data, part);
            deselect();
        }
        ok = ok && wait_idle(PROGRAM_TIMEOUT_MS);
        addr += (uint32_t)part;
        data += part;
        n -= part;
    }
    end();
    return ok;
}

bool w25q_erase_sector(uint32_t addr)
{
    uint8_t cmd[4];
    if (addr % W25Q_SECTOR != 0 || addr >= W25Q_SIZE) {
        return false;
    }
    address(cmd, CMD_SECTOR_ERASE, addr);
    begin();
    bool ok = command(CMD_WRITE_ENABLE);
    if (ok) {
        select();
        ok = tx(cmd, sizeof cmd);
        deselect();
    }
    ok = ok && wait_idle(ERASE_TIMEOUT_MS);
    end();
    return ok;
}
