/* Semtech LR2021 driver for the node board, 433 MHz LoRa on the sub-GHz (LF) path: own SPI command layer with BUSY
   handling, patch RAM load, bring-up, LoRa frames in the REYAX modules' on-air form (or raw), CAD channel sensing.
   The radio stays in continuous receive between transmissions (always-on RX). The -D settings are the defaults;
   lr2021_configure replaces them at start-up.
   Opcodes, field layouts and the patch RAM come from Semtech's lr20xx_driver v2.1.0 (Lora-net/SWL2001,
   lbm/smtc_radio_interface/radio_drivers/lr20xx_driver, Clear BSD); PA settings from its sub-600 MHz table. */
#include <stdio.h>
#include <string.h>

#include "base64url.h"
#include "board.h"
#include "console.h"
#include "lr2021.h"
#include "lr20xx_pram_lr2021.h"
#include "node_config.h"
#include "radio.h"

/* RF settings, each overridable with a -D flag; every node in the network must match. */
#ifndef LR2021_BAND_HZ
#define LR2021_BAND_HZ 433000000
#endif
#ifndef LR2021_POWER_DBM
#define LR2021_POWER_DBM 22
#endif
#ifndef LR2021_SF
#define LR2021_SF 9
#endif
#ifndef LR2021_BW_KHZ
#define LR2021_BW_KHZ 125 /* 62 (62.5 kHz), 125, 250 or 500 */
#endif
#ifndef LR2021_CR
#define LR2021_CR 1 /* coding rate 4/(4+CR), short interleaver */
#endif
#ifndef LR2021_PREAMBLE
#define LR2021_PREAMBLE 12
#endif
#ifndef LR2021_SYNC_WORD
#define LR2021_SYNC_WORD 0x12
#endif
#ifndef LR2021_RAMP
#define LR2021_RAMP 5 /* 48 us, as Semtech's board support uses for every PA setting */
#endif
#ifndef LR2021_RX_BOOST
#define LR2021_RX_BOOST 0 /* 0 to 7; Semtech's board support uses 0 */
#endif
#ifndef LR2021_REG_MODE
#define LR2021_REG_MODE 2 /* 2: DC-DC (SIMO, L11 fitted), 0: LDO only */
#endif
#ifndef LR2021_ERROR_MASK
#define LR2021_ERROR_MASK 0xFFFDu /* every GetErrors flag except the 32 kHz crystal, which the radio does not have */
#endif
#ifndef LR2021_IRQ_DIO
#define LR2021_IRQ_DIO 9
#endif

/* PA: LF PA, single-ended. The rows come from Semtech's table for 150 to 600 MHz (its own match); the board's 433 MHz
   match is different, so measure on the bench and set LR2021_PA_HALF_DBM, LR2021_PA_DUTY and LR2021_PA_SLICES, which
   then replace the row for every power. */
typedef struct pa_row {
    int8_t dbm;
    uint8_t half_dbm;
    uint8_t duty;
    uint8_t slices;
} pa_row;
static const pa_row pa_table[] = {{22, 44, 7, 7}, {14, 30, 7, 5}, {10, 30, 5, 1}, {0, 22, 1, 1}};
#if defined(LR2021_PA_HALF_DBM)
_Static_assert(LR2021_PA_DUTY <= 7 && LR2021_PA_SLICES <= 7 && LR2021_PA_HALF_DBM <= 44, "PA setting out of range");
#endif

/* Channel sensing before queued frames; set LR2021_CAD to 0 to send without it. */
#ifndef LR2021_CAD
#define LR2021_CAD 1
#endif
#ifndef LR2021_CAD_SYMBOLS
#define LR2021_CAD_SYMBOLS 4
#endif
/* Semtech's recommended detection peaks by SF (5 to 12) and symbols (1 to 4), lr20xx_radio_lora_types.h; set
   LR2021_CAD_PEAK to use one value for every SF. */
static const uint8_t cad_peaks[8][4] = {{60, 56, 51, 51}, {60, 56, 51, 51}, {60, 56, 52, 51}, {64, 58, 54, 54},
                                        {64, 58, 56, 56}, {66, 60, 60, 60}, {70, 64, 60, 60}, {74, 68, 65, 64}};
#ifndef LR2021_CAD_PNR_DELTA
#define LR2021_CAD_PNR_DELTA 0 /* 8 turns on Semtech's best-effort early stop */
#endif

#ifndef LR2021_TX_MARGIN_MS
#define LR2021_TX_MARGIN_MS 10
#endif
#ifndef LR2021_TEST_CW_MS
#define LR2021_TEST_CW_MS 0 /* above 0: unmodulated carrier for this long after bring-up, for the power check */
#endif
#ifndef LR2021_REYAX
#define LR2021_REYAX 1 /* 1: REYAX on-air framing like the LR1121 driver, so RYLR498 nodes hear this one */
#endif
#ifndef LR2021_RX_DUMP
#define LR2021_RX_DUMP 0
#endif

_Static_assert(LR2021_REYAX == 0 || LR2021_REYAX == 1, "LR2021_REYAX is 0 or 1");
_Static_assert(NODE_ID >= 1 && NODE_ID <= 254, "NODE_ID is 1 to 254");
_Static_assert(LR2021_BAND_HZ >= 410000000 && LR2021_BAND_HZ <= 510000000,
               "the board's sub-GHz match is for 433 MHz; stay inside 410 to 510 MHz");
_Static_assert(LR2021_POWER_DBM >= 0 && LR2021_POWER_DBM <= 22, "the PA table covers 0 to +22 dBm");
_Static_assert(LR2021_SF >= 5 && LR2021_SF <= 12, "spreading factor is 5 to 12");
_Static_assert(LR2021_BW_KHZ == 62 || LR2021_BW_KHZ == 125 || LR2021_BW_KHZ == 250 || LR2021_BW_KHZ == 500,
               "bandwidth is 62, 125, 250 or 500 kHz");
_Static_assert(LR2021_CR >= 1 && LR2021_CR <= 4, "coding rate is 1 to 4");
_Static_assert(LR2021_PREAMBLE >= 8 && LR2021_PREAMBLE <= 65535, "preamble is 8 to 65535 symbols");
_Static_assert(LR2021_RAMP >= 0 && LR2021_RAMP <= 0x12, "ramp code is 0 to 0x12");
_Static_assert(LR2021_RX_BOOST >= 0 && LR2021_RX_BOOST <= 7, "RX boost is 0 to 7");
_Static_assert(LR2021_REG_MODE == 0 || LR2021_REG_MODE == 2, "regulator mode is 0 (LDO) or 2 (DC-DC)");
_Static_assert(LR2021_IRQ_DIO >= 5 && LR2021_IRQ_DIO <= 11, "IRQ DIO is 5 to 11");
_Static_assert(LR2021_CAD_SYMBOLS >= 1 && LR2021_CAD_SYMBOLS <= 4, "CAD runs over 1 to 4 symbols here");
_Static_assert(LMESH_MAX_FRAME <= 255, "an LR2021 LoRa packet carries at most 255 bytes");

/* Opcodes (lr20xx_system.c, lr20xx_radio_common.c, lr20xx_radio_lora.c, lr20xx_radio_fifo.c, lr20xx_regmem.c,
   lr20xx_pram.c) */
#define OP_READ_RX_FIFO 0x0001u
#define OP_WRITE_TX_FIFO 0x0002u
#define OP_GET_VERSION 0x0101u
#define OP_WRITE_REGMEM32 0x0104u
#define OP_READ_REGMEM32 0x0106u
#define OP_GET_ERRORS 0x0110u
#define OP_CLEAR_ERRORS 0x0111u
#define OP_SET_DIO_FUNC 0x0112u
#define OP_SET_DIO_IRQ 0x0115u
#define OP_CLEAR_IRQ 0x0116u
#define OP_GET_AND_CLEAR_IRQ 0x0117u
#define OP_CFG_LF_CLK 0x0118u
#define OP_CLEAR_RX_FIFO 0x011Eu
#define OP_CLEAR_TX_FIFO 0x011Fu
#define OP_SET_REG_MODE 0x0121u
#define OP_CALIBRATE 0x0122u
#define OP_CALIBRATE_FRONT_END 0x0123u
#define OP_SET_SLEEP 0x0127u
#define OP_SET_STANDBY 0x0128u
#define OP_ENABLE_PRAM 0x012Du
#define OP_SET_RF_FREQ 0x0200u
#define OP_SET_RX_PATH 0x0201u
#define OP_SET_PA_CFG 0x0202u
#define OP_SET_TX_PARAMS 0x0203u
#define OP_SET_FALLBACK 0x0206u
#define OP_SET_PKT_TYPE 0x0207u
#define OP_SET_RX 0x020Cu
#define OP_SET_TX 0x020Du
#define OP_SET_TX_TEST 0x020Eu
#define OP_GET_RX_PKT_LEN 0x0212u
#define OP_LORA_MOD_PARAMS 0x0220u
#define OP_LORA_PKT_PARAMS 0x0221u
#define OP_LORA_SYNC_WORD 0x0223u
#define OP_LORA_CAD_PARAMS 0x0227u
#define OP_LORA_SET_CAD 0x0228u
#define OP_LORA_PKT_STATUS 0x022Au

#define OP(x) (uint8_t)((x) >> 8), (uint8_t)((x) & 0xFFu)
#define BYTE(x, n) (uint8_t)(((x) >> (n)) & 0xFF)

#define IRQ_PREAMBLE (1ul << 5)
#define IRQ_HEADER_VALID (1ul << 6)
#define IRQ_CAD_DETECTED (1ul << 7)
#define IRQ_HEADER_ERROR (1ul << 9)
#define IRQ_ERROR (1ul << 16)
#define IRQ_CMD_ERROR (1ul << 17)
#define IRQ_RX_DONE (1ul << 18)
#define IRQ_TX_DONE (1ul << 19)
#define IRQ_CAD_DONE (1ul << 20)
#define IRQ_TIMEOUT (1ul << 21)
#define IRQ_CRC_ERROR (1ul << 22)
#define IRQ_LEN_ERROR (1ul << 23)
#define IRQ_MASK (IRQ_PREAMBLE | IRQ_HEADER_VALID | IRQ_CAD_DETECTED | IRQ_HEADER_ERROR | IRQ_ERROR | IRQ_CMD_ERROR | \
                  IRQ_RX_DONE | IRQ_TX_DONE | IRQ_CAD_DONE | IRQ_TIMEOUT | IRQ_CRC_ERROR | IRQ_LEN_ERROR)

#define STANDBY_RC 0x00u
#define STANDBY_XOSC 0x01u
#define FALLBACK_XOSC 0x02u
#define PKT_TYPE_LORA 0x00u
#define LF_CLK_RC 0x00u
#define CALIBRATE_ALL 0x6Fu /* Semtech's RAL value: LF RC, HF RC, PLL, AAF, MU, PA offset */
#define DIO_FUNC_IRQ 0x01u
#define RX_PATH_LF 0x00u
#define PA_SEL_LF 0x00u
#define CAD_EXIT_FALLBACK 0x00u
#define TX_TEST_CW 0x02u
#define RX_CONTINUOUS 0xFFFFFFu

#define PRAM_BASE 0x801000u
#define PRAM_MAGIC_ADDR 0x800FF8u
#define PRAM_MAGIC 0x600DB002u
#define PRAM_BLOCK 32u
#define PRAM_BLOCKS ((sizeof pram_lr2021 / sizeof pram_lr2021[0] + PRAM_BLOCK - 1u) / PRAM_BLOCK)


#define RESET_MS 2u
#define BOOT_SETTLE_MS 10u
#define BOOT_MS 500u
#define STEP_MS 1000u
#define READY_MS 20u
#define SPI_TIMEOUT_MS 10u
#define SEND_GRACE_MS 2000u
#define RETRY_MS 2000u
#define STATUS_BYTES 2u /* a read's second transaction starts with Stat1 and Stat2 */

#define REYAX_HEADER 5u
#define REYAX_MAX (REYAX_HEADER + BASE64URL_LEN(LMESH_MAX_FRAME))
#if LR2021_REYAX
#define AIR_LEN(n) (REYAX_HEADER + BASE64URL_LEN(n))
#else
#define AIR_LEN(n) (n)
#endif
#define RX_MAX (REYAX_MAX > LMESH_MAX_FRAME ? REYAX_MAX : LMESH_MAX_FRAME)
#define PRAM_SPI (5u + 4u * PRAM_BLOCK)
#define SPI_MAX ((STATUS_BYTES + RX_MAX) > PRAM_SPI ? (STATUS_BYTES + RX_MAX) : PRAM_SPI)
_Static_assert(REYAX_MAX <= 240u + REYAX_HEADER, "the REYAX modules carry at most 240 characters");

typedef struct step {
    uint8_t len;
    uint8_t bytes[11];
} step;

/* Bring-up runs in this order: version, patch RAM blocks, patch enable and check, these steps, the error check, then
   the radio steps (Semtech's ral_lr20xx_init order). */
static step setup_steps[8];
static step radio_steps[11];

#define N_SETUP (sizeof setup_steps / sizeof setup_steps[0])
#define N_RADIO (sizeof radio_steps / sizeof radio_steps[0])
#define STEP_VERSION 0u
#define STEP_PRAM 1u
#define STEP_PRAM_ENABLE (STEP_PRAM + PRAM_BLOCKS)
#define STEP_PRAM_CHECK (STEP_PRAM_ENABLE + 1u)
#define STEP_SETUP (STEP_PRAM_CHECK + 1u)
#define STEP_ERRORS (STEP_SETUP + N_SETUP)
#define STEP_RADIO (STEP_ERRORS + 1u)
#define STEP_DONE (STEP_RADIO + N_RADIO)

typedef enum state { S_RESET, S_BOOT, S_CONFIG, S_PAUSE, S_CW, S_IDLE, S_TX, S_SLEEP } state;

static uint8_t out_buf[SPI_MAX];
static uint8_t in_buf[SPI_MAX];

static state st;
static lr2021_settings cfg;
static bool cfg_set;
static pa_row pa;
static uint8_t bw_code;
static uint32_t bw_hz;
static uint32_t tsym_us;
static uint8_t ldro;
static uint8_t cad_peak;
static uint32_t deadline;
static unsigned step_index;
static char version[8];
static bool rx_on;
static bool rx_hold;
static uint32_t rx_until;

/* Counters for the debugger */
static uint32_t rx_frames;
static uint32_t rx_bad;
static uint32_t tx_errors;
static uint32_t resets;
static uint32_t chip_errors;
#if LR2021_CAD
static uint32_t cad_runs;
static uint32_t cad_busy;
#endif

static bool busy_high(void)
{
    return HAL_GPIO_ReadPin(RADIO_BUSY_PORT, RADIO_BUSY_PIN) == GPIO_PIN_SET;
}

static bool irq_high(void)
{
    return HAL_GPIO_ReadPin(RADIO_DIO0_PORT, RADIO_DIO0_PIN) == GPIO_PIN_SET;
}

static bool wait_ready(void)
{
    uint32_t start = HAL_GetTick();
    while (busy_high()) {
        if (HAL_GetTick() - start >= READY_MS) {
            return false;
        }
    }
    return true;
}

static bool transfer(size_t n)
{
    if (!wait_ready()) {
        return false;
    }
    HAL_GPIO_WritePin(RADIO_NSS_PORT, RADIO_NSS_PIN, GPIO_PIN_RESET);
    HAL_StatusTypeDef r = HAL_SPI_TransmitReceive(&board_radio_spi, out_buf, in_buf, (uint16_t)n, SPI_TIMEOUT_MS);
    HAL_GPIO_WritePin(RADIO_NSS_PORT, RADIO_NSS_PIN, GPIO_PIN_SET);
    return r == HAL_OK;
}

static bool write_cmd(const uint8_t *cmd, size_t n)
{
    memcpy(out_buf, cmd, n);
    return transfer(n);
}

/* The reply comes in a second transaction, zeros on MOSI: Stat1, Stat2, then the reply at in_buf[2]. */
static bool read_cmd(const uint8_t *cmd, size_t n, size_t reply)
{
    if (!write_cmd(cmd, n)) {
        return false;
    }
    memset(out_buf, 0, STATUS_BYTES + reply);
    return transfer(STATUS_BYTES + reply);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool set_standby(uint8_t mode)
{
    const uint8_t cmd[] = {OP(OP_SET_STANDBY), mode};
    return write_cmd(cmd, sizeof cmd);
}

static bool set_packet(size_t payload)
{
    const uint8_t cmd[] = {OP(OP_LORA_PKT_PARAMS), BYTE(cfg.preamble, 8), BYTE(cfg.preamble, 0), (uint8_t)payload,
                           (0u << 2) | (1u << 1) | 0u};
    return write_cmd(cmd, sizeof cmd);
}

static bool start_rx(void)
{
    static const uint8_t clear[] = {OP(OP_CLEAR_RX_FIFO)};
    static const uint8_t cmd[] = {OP(OP_SET_RX), BYTE(RX_CONTINUOUS, 16), BYTE(RX_CONTINUOUS, 8), BYTE(RX_CONTINUOUS, 0)};
    if (!set_packet(255) || !write_cmd(clear, sizeof clear) || !write_cmd(cmd, sizeof cmd)) {
        return false;
    }
    rx_on = true;
    return true;
}

static bool take_irq(uint32_t *irq)
{
    static const uint8_t cmd[] = {OP(OP_GET_AND_CLEAR_IRQ)};
    if (!read_cmd(cmd, sizeof cmd, 4)) {
        return false;
    }
    *irq = get32(&in_buf[STATUS_BYTES]);
    return true;
}

/* Semtech's time-on-air formula for SF7 and up, explicit header, CRC on. */
static uint32_t lora_airtime_us(size_t payload)
{
    const uint32_t sf = cfg.sf;
    int32_t num = 8 * (int32_t)payload - 4 * (int32_t)sf + 28 + 16;
    int32_t den = 4 * (int32_t)(sf - 2u * ldro);
    uint32_t blocks = num > 0 ? (uint32_t)((num + den - 1) / den) : 0u;
    uint32_t symbols = 8u + blocks * (cfg.cr + 4u);
    uint64_t quarters = 4u * (uint64_t)cfg.preamble + 17u + 4u * symbols;
    return (uint32_t)(quarters * (1u << sf) * 1000000u / (4u * bw_hz));
}

static void report_ready(void)
{
    char text[200];
    snprintf(text, sizeof text,
             "{\"ev\":\"radio\",\"driver\":\"lr2021\",\"state\":\"ready\",\"version\":\"%s\",\"band_hz\":%lu,\"sf\":%d,\"bw_khz\":%d,"
             "\"cr\":%d,\"preamble\":%d,\"power_dbm\":%d,\"framing\":\"%s\"}",
             version, (unsigned long)cfg.freq_hz, cfg.sf, cfg.bw_khz, cfg.cr, cfg.preamble, pa.dbm,
             LR2021_REYAX ? "reyax" : "raw");
    console_line(text);
}

static void report_error(const char *reply)
{
    char text[120];
    snprintf(text, sizeof text, "{\"ev\":\"radio\",\"driver\":\"lr2021\",\"state\":\"error\",\"cmd\":\"step %u\",\"reply\":\"%s\"}",
             step_index, reply);
    console_line(text);
}

static void start_reset(void)
{
    resets++;
    rx_on = false;
    rx_hold = false;
    board_radio_reset(true);
    st = S_RESET;
    deadline = HAL_GetTick() + RESET_MS;
}

static void fail(lmesh_node *node, const char *reply)
{
    if (st == S_TX) {
        tx_errors++;
        lmesh_radio_tx_done(node, false);
    }
    report_error(reply);
    rx_on = false;
    st = S_PAUSE;
    deadline = HAL_GetTick() + RETRY_MS;
}

static void check_version(lmesh_node *node)
{
    static const uint8_t cmd[] = {OP(OP_GET_VERSION)};
    if (!read_cmd(cmd, sizeof cmd, 2)) {
        fail(node, "spi");
        return;
    }
    uint8_t major = in_buf[STATUS_BYTES];
    uint8_t minor = in_buf[STATUS_BYTES + 1u];
    if ((major == 0x00u && minor == 0x00u) || (major == 0xFFu && minor == 0xFFu)) {
        fail(node, "no reply");
        return;
    }
    snprintf(version, sizeof version, "%02x.%02x", major, minor);
    step_index++;
}

/* One block of up to 32 words of patch RAM, words big-endian, at PRAM_BASE plus four bytes a word */
static void load_pram_block(lmesh_node *node, unsigned block)
{
    const size_t words = sizeof pram_lr2021 / sizeof pram_lr2021[0];
    size_t first = (size_t)block * PRAM_BLOCK;
    size_t count = words - first < PRAM_BLOCK ? words - first : PRAM_BLOCK;
    uint32_t addr = PRAM_BASE + (uint32_t)first * 4u;
    uint8_t *p = out_buf;
    *p++ = BYTE(OP_WRITE_REGMEM32, 8);
    *p++ = BYTE(OP_WRITE_REGMEM32, 0);
    *p++ = BYTE(addr, 16);
    *p++ = BYTE(addr, 8);
    *p++ = BYTE(addr, 0);
    for (size_t i = 0; i < count; i++) {
        uint32_t w = pram_lr2021[first + i];
        *p++ = BYTE(w, 24);
        *p++ = BYTE(w, 16);
        *p++ = BYTE(w, 8);
        *p++ = BYTE(w, 0);
    }
    if (transfer((size_t)(p - out_buf))) {
        step_index++;
    } else {
        fail(node, "spi");
    }
}

static void check_pram(lmesh_node *node)
{
    static const uint8_t cmd[] = {OP(OP_READ_REGMEM32), BYTE(PRAM_MAGIC_ADDR, 16), BYTE(PRAM_MAGIC_ADDR, 8),
                                  BYTE(PRAM_MAGIC_ADDR, 0), 1};
    if (!read_cmd(cmd, sizeof cmd, 4)) {
        fail(node, "spi");
    } else if (get32(&in_buf[STATUS_BYTES]) != PRAM_MAGIC) {
        fail(node, "patch ram not running");
    } else {
        step_index++;
    }
}

static void check_errors(lmesh_node *node)
{
    static const uint8_t cmd[] = {OP(OP_GET_ERRORS)};
    if (!read_cmd(cmd, sizeof cmd, 2)) {
        fail(node, "spi");
        return;
    }
    uint32_t errors = (uint32_t)in_buf[STATUS_BYTES] << 8 | in_buf[STATUS_BYTES + 1u];
    if ((errors & LR2021_ERROR_MASK) != 0) {
        char reply[32];
        snprintf(reply, sizeof reply, "errors 0x%04lx", (unsigned long)errors);
        fail(node, reply);
    } else {
        step_index++;
    }
}

static void finish_bring_up(lmesh_node *node)
{
    report_ready();
#if LR2021_TEST_CW_MS > 0
    static const uint8_t cw[] = {OP(OP_SET_TX_TEST), TX_TEST_CW};
    if (write_cmd(cw, sizeof cw)) {
        st = S_CW;
        deadline = HAL_GetTick() + LR2021_TEST_CW_MS;
    } else {
        fail(node, "spi");
    }
#else
    if (start_rx()) {
        st = S_IDLE;
    } else {
        fail(node, "spi");
    }
#endif
}

static void run_table_step(lmesh_node *node, const step *s)
{
    if (write_cmd(s->bytes, s->len)) {
        step_index++;
    } else {
        fail(node, "spi");
    }
}

static void run_step(lmesh_node *node)
{
    static const step enable = {3, {OP(OP_ENABLE_PRAM), 0}};
    if (step_index == STEP_VERSION) {
        check_version(node);
    } else if (step_index < STEP_PRAM_ENABLE) {
        load_pram_block(node, step_index - STEP_PRAM);
    } else if (step_index == STEP_PRAM_ENABLE) {
        run_table_step(node, &enable);
    } else if (step_index == STEP_PRAM_CHECK) {
        check_pram(node);
    } else if (step_index < STEP_ERRORS) {
        run_table_step(node, &setup_steps[step_index - STEP_SETUP]);
    } else if (step_index == STEP_ERRORS) {
        check_errors(node);
    } else if (step_index < STEP_DONE) {
        run_table_step(node, &radio_steps[step_index - STEP_RADIO]);
    } else {
        finish_bring_up(node);
    }
}

static size_t reyax_unwrap(const uint8_t *air, size_t len, uint8_t *frame)
{
    if (len <= REYAX_HEADER || air[4] != len - REYAX_HEADER) {
        return 0;
    }
    return base64url_decode((const char *)&air[REYAX_HEADER], len - REYAX_HEADER, frame, LMESH_MAX_FRAME);
}

#if LR2021_RX_DUMP
static void dump_rx(const uint8_t *air, size_t len, size_t flen)
{
    char text[120];
    int n = snprintf(text, sizeof text, "{\"ev\":\"radio\",\"driver\":\"lr2021\",\"state\":\"rx\",\"len\":%u,\"frame\":%u,\"head\":\"",
                     (unsigned)len, (unsigned)flen);
    for (size_t i = 0; i < len && i < 16u && n > 0 && (size_t)n + 5u < sizeof text; i++) {
        n += snprintf(&text[n], sizeof text - (size_t)n, "%02x", air[i]);
    }
    if (n > 0 && (size_t)n + 3u < sizeof text) {
        snprintf(&text[n], sizeof text - (size_t)n, "\"}");
    }
    console_line(text);
}
#endif

/* Length, then the LoRa packet status (RSSI in -dBm at byte 3, SNR in quarter dB at byte 2), then the FIFO in one
   direct read. */
static void receive(lmesh_node *node)
{
    static const uint8_t get_len[] = {OP(OP_GET_RX_PKT_LEN)};
    static const uint8_t get_status[] = {OP(OP_LORA_PKT_STATUS)};
    static const uint8_t clear[] = {OP(OP_CLEAR_RX_FIFO)};
    uint8_t air[RX_MAX];
    uint8_t frame[LMESH_MAX_FRAME];

    if (!read_cmd(get_len, sizeof get_len, 2)) {
        rx_bad++;
        return;
    }
    size_t len = (size_t)in_buf[STATUS_BYTES] << 8 | in_buf[STATUS_BYTES + 1u];
    if (len == 0 || len > RX_MAX || !read_cmd(get_status, sizeof get_status, 9)) {
        rx_bad++;
        (void)write_cmd(clear, sizeof clear);
        return;
    }
    int8_t snr = (int8_t)((int8_t)in_buf[STATUS_BYTES + 2u] / 4);
    int16_t rssi = (int16_t)(-(int16_t)in_buf[STATUS_BYTES + 3u]);
    memset(out_buf, 0, 2u + len);
    out_buf[0] = BYTE(OP_READ_RX_FIFO, 8);
    out_buf[1] = BYTE(OP_READ_RX_FIFO, 0);
    if (!transfer(2u + len)) {
        rx_bad++;
        return;
    }
    memcpy(air, &in_buf[2], len);
    size_t flen = reyax_unwrap(air, len, frame);
    if (flen == 0 && len <= LMESH_MAX_FRAME) {
        memcpy(frame, air, len);
        flen = len;
    }
#if LR2021_RX_DUMP
    dump_rx(air, len, flen);
#endif
    if (flen == 0) {
        rx_bad++;
        return;
    }
    rx_frames++;
    board_rx_packet(frame, flen, rssi, snr);
    lmesh_radio_rx(node, frame, flen, rssi, snr);
}

static bool service(lmesh_node *node)
{
    static const uint8_t clear[] = {OP(OP_CLEAR_RX_FIFO)};
    uint32_t irq = 0;
    if (!take_irq(&irq)) {
        fail(node, "spi");
        return true;
    }
    uint32_t now = HAL_GetTick();
    if (irq & (IRQ_CMD_ERROR | IRQ_ERROR)) {
        chip_errors++;
    }
    if (irq & IRQ_PREAMBLE) {
        rx_hold = true;
        rx_until = now + (cfg.preamble + 13u) * tsym_us / 1000u;
    }
    if (irq & IRQ_HEADER_VALID) {
        rx_hold = true;
        rx_until = now + (lora_airtime_us(RX_MAX) + 999u) / 1000u + LR2021_TX_MARGIN_MS;
    }
    if (irq & (IRQ_RX_DONE | IRQ_HEADER_ERROR | IRQ_CRC_ERROR | IRQ_LEN_ERROR)) {
        rx_hold = false;
    }
    if (st == S_TX) {
        if (irq & IRQ_TX_DONE) {
            st = S_IDLE;
            rx_on = false;
            (void)start_rx();
            lmesh_radio_tx_done(node, true);
            return true;
        }
        if (irq & IRQ_TIMEOUT) {
            fail(node, "tx timeout");
            return true;
        }
        return false;
    }
    if (irq & (IRQ_HEADER_ERROR | IRQ_CRC_ERROR | IRQ_LEN_ERROR)) {
        rx_bad++;
        (void)write_cmd(clear, sizeof clear);
    } else if (irq & IRQ_RX_DONE) {
        receive(node);
        return true;
    }
    return false;
}

static uint8_t bw_to_code(uint16_t khz)
{
    switch (khz) {
    case 62:
        return 3;
    case 125:
        return 4;
    case 250:
        return 5;
    case 500:
        return 6;
    default:
        return 0;
    }
}

void lr2021_defaults(lr2021_settings *s)
{
    s->freq_hz = LR2021_BAND_HZ;
    s->power_dbm = LR2021_POWER_DBM;
    s->sf = LR2021_SF;
    s->bw_khz = LR2021_BW_KHZ;
    s->cr = LR2021_CR;
    s->preamble = LR2021_PREAMBLE;
    s->node_id = NODE_ID;
}

/* Works out the PA row, bandwidth code, symbol time, low data rate flag and CAD peak for the settings. */
static void apply(const lr2021_settings *s)
{
    cfg = *s;
    pa = pa_table[sizeof pa_table / sizeof pa_table[0] - 1u];
    for (size_t i = 0; i < sizeof pa_table / sizeof pa_table[0]; i++) {
        if (s->power_dbm >= pa_table[i].dbm) {
            pa = pa_table[i];
            break;
        }
    }
#if defined(LR2021_PA_HALF_DBM)
    pa.dbm = s->power_dbm;
    pa.half_dbm = LR2021_PA_HALF_DBM;
    pa.duty = LR2021_PA_DUTY;
    pa.slices = LR2021_PA_SLICES;
#endif
    cfg.power_dbm = pa.dbm;
    bw_code = bw_to_code(s->bw_khz);
    bw_hz = 62500u << (bw_code - 3u);
    tsym_us = (1u << cfg.sf) * 1000000u / bw_hz;
    ldro = tsym_us > 16000u ? 1u : 0u;
#if defined(LR2021_CAD_PEAK)
    cad_peak = LR2021_CAD_PEAK;
#else
    cad_peak = cad_peaks[cfg.sf - 5u][LR2021_CAD_SYMBOLS - 1];
#endif
    cfg_set = true;
}

static void ensure_settings(void)
{
    if (!cfg_set) {
        lr2021_settings d;
        lr2021_defaults(&d);
        apply(&d);
    }
}

bool lr2021_configure(const lr2021_settings *s)
{
    bool ok = s->freq_hz >= 410000000u && s->freq_hz <= 510000000u && s->power_dbm >= 0 && s->power_dbm <= 22 &&
              s->sf >= 5 && s->sf <= 12 && bw_to_code(s->bw_khz) != 0 && s->cr >= 1 && s->cr <= 4 &&
              s->preamble >= 8 && s->node_id >= 1 && s->node_id <= 254;
    if (ok) {
        apply(s);
    }
    return ok;
}

void lr2021_current(lr2021_settings *s)
{
    ensure_settings();
    *s = cfg;
}

/* The command bytes that depend on the settings, in Semtech's ral_lr20xx_init order */
static void build_steps(void)
{
    const uint32_t f = cfg.freq_hz;
    const uint32_t fe = (f + 3999999u) / 4000000u; /* LF path, 4 MHz steps, rounded up */
    const step setup[] = {
        {3, {OP(OP_SET_STANDBY), STANDBY_RC}},
        {3, {OP(OP_SET_REG_MODE), LR2021_REG_MODE}},
        {2, {OP(OP_CLEAR_ERRORS)}},
        {3, {OP(OP_CALIBRATE), CALIBRATE_ALL}},
        {3, {OP(OP_CFG_LF_CLK), LF_CLK_RC}},
        {4, {OP(OP_SET_DIO_FUNC), LR2021_IRQ_DIO, DIO_FUNC_IRQ << 4}},
        {7, {OP(OP_SET_DIO_IRQ), LR2021_IRQ_DIO, BYTE(IRQ_MASK, 24), BYTE(IRQ_MASK, 16), BYTE(IRQ_MASK, 8),
             BYTE(IRQ_MASK, 0)}},
        {4, {OP(OP_CALIBRATE_FRONT_END), BYTE(fe, 8), BYTE(fe, 0)}},
    };
    const step radio[] = {
        {3, {OP(OP_SET_PKT_TYPE), PKT_TYPE_LORA}},
        {6, {OP(OP_SET_RF_FREQ), BYTE(f, 24), BYTE(f, 16), BYTE(f, 8), BYTE(f, 0)}},
        {4, {OP(OP_SET_RX_PATH), RX_PATH_LF, LR2021_RX_BOOST}},
        {5, {OP(OP_SET_PA_CFG), PA_SEL_LF << 7, (uint8_t)(pa.duty << 4 | pa.slices), 0}},
        {4, {OP(OP_SET_TX_PARAMS), pa.half_dbm, LR2021_RAMP}},
        {3, {OP(OP_SET_FALLBACK), FALLBACK_XOSC}},
        {4, {OP(OP_LORA_MOD_PARAMS), (uint8_t)(cfg.sf << 4 | bw_code), (uint8_t)(cfg.cr << 4 | ldro)}},
        {3, {OP(OP_LORA_SYNC_WORD), LR2021_SYNC_WORD}},
        {9, {OP(OP_LORA_CAD_PARAMS), LR2021_CAD_SYMBOLS, LR2021_CAD_PNR_DELTA, CAD_EXIT_FALLBACK, 0, 0, 0, cad_peak}},
        {6, {OP(OP_CLEAR_IRQ), 0xFF, 0xFF, 0xFF, 0xFF}},
        {2, {OP(OP_CLEAR_RX_FIFO)}},
    };
    _Static_assert(sizeof setup == sizeof setup_steps && sizeof radio == sizeof radio_steps, "step table sizes");
    memcpy(setup_steps, setup, sizeof setup);
    memcpy(radio_steps, radio, sizeof radio);
}

void radio_init(void)
{
    ensure_settings();
    build_steps();
    version[0] = '\0';
    step_index = STEP_VERSION;
    start_reset();
}

uint32_t radio_airtime_ms(size_t len)
{
    return (lora_airtime_us(AIR_LEN(len)) + 999u) / 1000u + LR2021_TX_MARGIN_MS;
}

int radio_send(const uint8_t *frame, size_t len)
{
    static const uint8_t clear[] = {OP(OP_CLEAR_TX_FIFO)};
    static const uint8_t set_tx[] = {OP(OP_SET_TX), 0, 0, 0};
    if (st != S_IDLE || len == 0 || len > LMESH_MAX_FRAME) {
        return -1;
    }
    size_t air = AIR_LEN(len);
    if (!set_standby(STANDBY_XOSC) || !set_packet(air) || !write_cmd(clear, sizeof clear)) {
        fail(NULL, "spi");
        return -1;
    }
    out_buf[0] = BYTE(OP_WRITE_TX_FIFO, 8);
    out_buf[1] = BYTE(OP_WRITE_TX_FIFO, 0);
#if LR2021_REYAX
    uint8_t *h = &out_buf[2];
    h[0] = 0;
    h[1] = 0;
    h[2] = cfg.node_id;
    h[3] = 0;
    h[4] = (uint8_t)(air - REYAX_HEADER);
    (void)base64url_encode(frame, len, (char *)&h[REYAX_HEADER]);
#else
    memcpy(&out_buf[2], frame, len);
#endif
    if (!transfer(2u + air) || !write_cmd(set_tx, sizeof set_tx)) {
        fail(NULL, "spi");
        return -1;
    }
    rx_on = false;
    rx_hold = false;
    st = S_TX;
    deadline = HAL_GetTick() + radio_airtime_ms(len) + SEND_GRACE_MS;
    return 0;
}

#if LR2021_CAD
/* Runs one LoRa CAD and leaves the chip in standby if the channel is clear, ready for the radio_send that follows. */
bool radio_channel_busy(void)
{
    static const uint8_t set_cad[] = {OP(OP_LORA_SET_CAD)};
    if (st != S_IDLE) {
        return false;
    }
    uint32_t now = HAL_GetTick();
    if (irq_high() || (rx_hold && (int32_t)(rx_until - now) > 0)) {
        cad_busy++;
        return true;
    }
    rx_hold = false;
    cad_runs++;
    if (!set_standby(STANDBY_XOSC) || !write_cmd(set_cad, sizeof set_cad)) {
        fail(NULL, "spi");
        return false;
    }
    rx_on = false;
    uint32_t seen = 0;
    while ((seen & IRQ_CAD_DONE) == 0) {
        if (HAL_GetTick() - now >= LR2021_CAD_SYMBOLS * tsym_us / 1000u + 20u) {
            fail(NULL, "cad timeout");
            return false;
        }
        uint32_t irq = 0;
        if (irq_high() && !take_irq(&irq)) {
            fail(NULL, "spi");
            return false;
        }
        seen |= irq;
    }
    if (seen & IRQ_CAD_DETECTED) {
        cad_busy++;
        (void)start_rx();
        return true;
    }
    return false;
}
#endif

void lr2021_sleep(void)
{
    const uint8_t cmd[] = {OP(OP_SET_SLEEP), 0, 0, 0, 0, 0};
    if (st == S_IDLE && write_cmd(cmd, sizeof cmd)) {
        rx_on = false;
        rx_hold = false;
        st = S_SLEEP;
    }
}

void lr2021_wake(void)
{
    if (st == S_SLEEP) {
        start_reset();
    }
}

bool radio_poll(lmesh_node *node)
{
    bool did = false;
    uint32_t now = HAL_GetTick();
    bool due = (int32_t)(now - deadline) >= 0;
    switch (st) {
    case S_RESET:
        if (due) {
            board_radio_reset(false);
            st = S_BOOT;
            deadline = now + BOOT_MS;
        }
        break;
    case S_BOOT:
        if ((int32_t)(now - (deadline - BOOT_MS + BOOT_SETTLE_MS)) >= 0 && !busy_high()) {
            step_index = STEP_VERSION;
            st = S_CONFIG;
            deadline = now + STEP_MS;
        } else if (due) {
            fail(node, "boot timeout");
        }
        break;
    case S_CONFIG:
        if (!busy_high()) {
            deadline = now + STEP_MS;
            run_step(node);
        } else if (due) {
            fail(node, "busy timeout");
        }
        break;
    case S_PAUSE:
        if (due) {
            start_reset();
        }
        break;
    case S_CW:
        if (due) {
            if (set_standby(STANDBY_XOSC) && start_rx()) {
                st = S_IDLE;
            } else {
                fail(node, "spi");
            }
        }
        break;
    case S_IDLE:
        if (!rx_on && !start_rx()) {
            fail(node, "spi");
            did = true;
        } else if (irq_high()) {
            did = service(node);
        }
        break;
    case S_TX:
        if (irq_high()) {
            did = service(node);
        } else if (due) {
            fail(node, "tx timeout");
            did = true;
        }
        break;
    case S_SLEEP:
        break;
    }
    return did;
}
