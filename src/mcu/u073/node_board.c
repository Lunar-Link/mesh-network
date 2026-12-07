/* Board hooks for the LR2021 node board: brings up the card supply and detect (first, so SPI2 stops driving the
   unpowered card), the RTC, USB console, the card's config file, the storage flash, the charger and the watchdog after
   board_init; applies NODE.CFG to the identity and the radio; polls everything from the main loop and feeds the
   watchdog; logs packets and charger readings to the card; reports the reset cause; routes the EXTI callbacks.
   BRINGUP_NO_CARD and BRINGUP_NO_FLASH (mcu.h) leave the card unmounted and the flash unread. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "bq25798.h"
#include "console.h"
#include "node_config.h"
#include "sdcard.h"
#include "sdfiles.h"
#include "usb_console.h"
#include "w25q128.h"
#if defined(RADIO_LR2021)
#include "lr2021.h"
#endif

void mcu_rtc_init(void);

/* What NODE.CFG asked for; anything it leaves out keeps the compiled-in value. */
static struct {
    bool read;
    bool radio_rejected;
    bool have_node;
    uint8_t node_id;
    bool have_station;
    uint8_t station_len;
    char station[LMESH_STATION_ID_MAX];
    char bad_key[16];
} conf;
#if defined(RADIO_LR2021)
static lr2021_settings radio_conf;
#endif

#if NODE_WATCHDOG && !U073_STOP2
#define USE_WATCHDOG 1
static IWDG_HandleTypeDef watchdog;
#else
#define USE_WATCHDOG 0
#endif

static const char *reset_cause = "other";
static bool flash_ok;
static bool charger_ok;
static bool announced;
static uint32_t logged_seq;

static bool parse_u32(const char *v, uint32_t *out)
{
    char *end = NULL;
    if (*v < '0' || *v > '9') {
        return false;
    }
    unsigned long x = strtoul(v, &end, 10);
    if (*end != '\0') {
        return false;
    }
    *out = (uint32_t)x;
    return true;
}

static void bad(const char *key)
{
    if (conf.bad_key[0] == '\0') {
        strncpy(conf.bad_key, key, sizeof conf.bad_key - 1u);
    }
}

#if defined(RADIO_LR2021)
/* Radio keys; false if the key is not one of them or the value does not parse. Ranges are lr2021_configure's. */
static bool radio_key(const char *key, const char *value)
{
    uint32_t x = 0;
    if (strcmp(key, "freq_hz") == 0 && parse_u32(value, &x)) {
        radio_conf.freq_hz = x;
    } else if (strcmp(key, "sf") == 0 && parse_u32(value, &x) && x <= 255u) {
        radio_conf.sf = (uint8_t)x;
    } else if (strcmp(key, "bw_khz") == 0 && (strcmp(value, "62.5") == 0 || (parse_u32(value, &x) && x <= 500u))) {
        radio_conf.bw_khz = (uint16_t)(strcmp(value, "62.5") == 0 ? 62u : x);
    } else if (strcmp(key, "cr") == 0 && ((strncmp(value, "4/", 2) == 0 && parse_u32(value + 2, &x)) ||
                                           parse_u32(value, &x)) &&
               x >= 5u && x <= 8u) {
        radio_conf.cr = (uint8_t)(x - 4u);
    } else if (strcmp(key, "power_dbm") == 0 && parse_u32(value, &x) && x <= 22u) {
        radio_conf.power_dbm = (int8_t)x;
    } else if (strcmp(key, "preamble") == 0 && parse_u32(value, &x) && x <= 65535u) {
        radio_conf.preamble = (uint16_t)x;
    } else {
        return false;
    }
    return true;
}
#endif

__attribute__((unused)) static void config_line(const char *key, const char *value)
{
    uint32_t x = 0;
    size_t len = strlen(value);
    if (strcmp(key, "node_id") == 0 && parse_u32(value, &x) && x >= 1u && x <= 254u) {
        conf.have_node = true;
        conf.node_id = (uint8_t)x;
#if defined(RADIO_LR2021)
        radio_conf.node_id = (uint8_t)x;
#endif
    } else if (strcmp(key, "station_id") == 0 && len <= LMESH_STATION_ID_MAX) {
        conf.have_station = true;
        conf.station_len = (uint8_t)len;
        memcpy(conf.station, value, len);
    }
#if defined(RADIO_LR2021)
    else if (!radio_key(key, value)) {
        bad(key);
    }
#else
    else {
        bad(key);
    }
#endif
}

/* NODE.CFG written to a card that has none: the compiled-in values, ready to edit */
__attribute__((unused)) static void config_template(char *out, size_t size)
{
    int n = snprintf(out, size,
                     "# Lunar-Link node config, read at start-up. A missing line keeps the compiled-in value.\n"
                     "node_id=%d\nstation_id=%s\n",
                     NODE_ID, STATION_ID);
#if defined(RADIO_LR2021)
    lr2021_settings d;
    lr2021_defaults(&d);
    if (n > 0 && (size_t)n < size) {
        snprintf(&out[n], size - (size_t)n,
                 "# Radio: every node must match. bw_khz 62.5, 125, 250 or 500; cr 4/5 to 4/8; power_dbm 0 to 22\n"
                 "freq_hz=%lu\nsf=%u\nbw_khz=%u\ncr=4/%u\npower_dbm=%d\npreamble=%u\n",
                 (unsigned long)d.freq_hz, d.sf, d.bw_khz, d.cr + 4u, d.power_dbm, d.preamble);
    }
#else
    (void)n;
#endif
}

/* Read once, then cleared, so the next reset reports only its own cause */
static void read_reset_cause(void)
{
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST)) {
        reset_cause = "watchdog";
    } else if (__HAL_RCC_GET_FLAG(RCC_FLAG_SFTRST)) {
        reset_cause = "software";
    } else if (__HAL_RCC_GET_FLAG(RCC_FLAG_PWRRST)) {
        reset_cause = "power";
    } else if (__HAL_RCC_GET_FLAG(RCC_FLAG_PINRST)) {
        reset_cause = "pin";
    } else if (__HAL_RCC_GET_FLAG(RCC_FLAG_LPWRRST)) {
        reset_cause = "low_power";
    }
    __HAL_RCC_CLEAR_RESET_FLAGS();
}

/* About 8 s: LSI 32 kHz / 64 = 500 Hz, reload 4000. Frozen while a debugger halts the core. */
static void watchdog_start(void)
{
#if USE_WATCHDOG
    __HAL_RCC_DBGMCU_CLK_ENABLE();
    __HAL_DBGMCU_FREEZE_IWDG();
    watchdog.Instance = IWDG;
    watchdog.Init.Prescaler = IWDG_PRESCALER_64;
    watchdog.Init.Reload = 4000u;
    watchdog.Init.Window = IWDG_WINDOW_DISABLE;
    watchdog.Init.EWI = IWDG_EWI_DISABLE;
    (void)HAL_IWDG_Init(&watchdog);
#endif
}

void board_extra_init(void)
{
    GPIO_InitTypeDef g = {0};
    static char template_text[512];

    read_reset_cause();
    sd_init();
    mcu_rtc_init();
    usb_console_init();
#if defined(RADIO_LR2021)
    lr2021_defaults(&radio_conf);
#endif
#if !BRINGUP_NO_CARD
    config_template(template_text, sizeof template_text);
    conf.read = sdfiles_boot(config_line, template_text);
#else
    (void)template_text;
#endif
#if defined(RADIO_LR2021)
    conf.radio_rejected = conf.read && !lr2021_configure(&radio_conf);
#endif
    flash_ok = !BRINGUP_NO_FLASH && w25q_init();
    charger_ok = charger_init();

    /* The unused radio DIOs stay inputs with pull-downs, so they do not float */
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLDOWN;
    g.Pin = RADIO_DIO7_PIN | RADIO_DIO8_PIN;
    HAL_GPIO_Init(RADIO_DIO7_PORT, &g);
    g.Pin = RADIO_DIO11_PIN;
    HAL_GPIO_Init(RADIO_DIO11_PORT, &g);
    watchdog_start();
}

void board_identity(lmesh_identity *ident)
{
    if (conf.have_node) {
        ident->id = conf.node_id;
    }
    if (conf.have_station) {
        memset(ident->station_id, 0, sizeof ident->station_id);
        memcpy(ident->station_id, conf.station, conf.station_len);
        ident->station_id_len = conf.station_len;
    }
}

void board_rx_packet(const uint8_t *frame, size_t len, int16_t rssi, int8_t snr)
{
#if !BRINGUP_NO_CARD
    sdfiles_rx(frame, len, rssi, snr);
#else
    (void)frame;
    (void)len;
    (void)rssi;
    (void)snr;
#endif
}

bool board_keep_awake(void)
{
    return usb_console_active() || charger_usb_present();
}

/* Start-up results, printed on the first pass and again whenever a host opens the USB port */
static void announce(void)
{
    char text[240];
    snprintf(text, sizeof text,
             "{\"ev\":\"board\",\"board\":\"lr2021_node\",\"mcu\":\"%s\",\"reset\":\"%s\",\"bringup\":%s,\"flash\":%s,"
             "\"jedec\":\"%06lx\",\"charger\":%s,\"card\":%s,\"boot\":%lu}",
             MCU_NAME, reset_cause, BRINGUP ? "true" : "false", flash_ok ? "true" : "false",
             (unsigned long)w25q_jedec_id(), charger_ok ? "true" : "false", sdfiles_mounted() ? "true" : "false",
             (unsigned long)sdfiles_boot_number());
    console_line(text);
    snprintf(text, sizeof text, "{\"ev\":\"config\",\"source\":\"%s\",\"radio\":\"%s\",\"bad_key\":\"%s\"}",
             conf.read ? "card" : "compiled", conf.radio_rejected ? "rejected" : "ok", conf.bad_key);
    console_line(text);
    announced = true;
}

bool board_service(lmesh_node *node)
{
#if USE_WATCHDOG
    (void)HAL_IWDG_Refresh(&watchdog);
#endif
    bool did = usb_console_task();
    if (!announced || usb_console_take_opened()) {
        announce();
        return true;
    }
    did = sd_poll() || did;
    did = charger_poll() || did;
    const charger_reading *r = charger_last();
    if (r->valid && r->seq != logged_seq) {
        logged_seq = r->seq;
#if !BRINGUP_NO_CARD
        sdfiles_power(r);
#endif
        did = true;
    }
#if !BRINGUP_NO_CARD
    did = sdfiles_poll(node) || did;
#else
    (void)node;
#endif
    return did;
}

void HAL_GPIO_EXTI_Falling_Callback(uint16_t pin)
{
    if (pin == CHG_INT_PIN) {
        charger_irq();
    } else if (pin == SD_CD_PIN) {
        sd_detect_edge();
    }
}

void HAL_GPIO_EXTI_Rising_Callback(uint16_t pin)
{
    if (pin == SD_CD_PIN) {
        sd_detect_edge();
    }
}
