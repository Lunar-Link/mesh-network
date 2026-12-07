/* microSD files for the node board with FatFs: mount on insertion (card supply held while mounted), the boot config
   NODE.CFG, buffered appends to RXLOG.CSV, rows of POWER.CSV, STORE.CSV rewritten when the message store changes,
   and the boot counter. Files are opened, written and closed each time, so pulling the card loses at most the rows
   still in RAM. A failed mount or write unmounts the card and tries again a minute later. */
#include "sdfiles.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "ff.h"
#include "sdcard.h"

#ifndef SDFILES_RX_FLUSH_MS
#define SDFILES_RX_FLUSH_MS 10000u /* the packet log is written at least this often while rows wait */
#endif
#ifndef SDFILES_STORE_CHECK_MS
#define SDFILES_STORE_CHECK_MS 10000u
#endif
#ifndef SDFILES_STORE_REFRESH_MS
#define SDFILES_STORE_REFRESH_MS 600000u /* rewrite this often anyway, so the lifetimes on the card stay current */
#endif
#define RETRY_MS 60000u
#define RX_BUF 1024u
#define RX_FLUSH_AT 768u
#define LINE 160u
#define CONFIG_MAX 1024u

static const char RX_FILE[] = "RXLOG.CSV";
static const char POWER_FILE[] = "POWER.CSV";
static const char STORE_FILE[] = "STORE.CSV";
static const char CONFIG_FILE[] = "NODE.CFG";
static const char BOOT_FILE[] = "BOOTS.TXT";
static const char RX_HEADER[] = "boot,t_ms,rssi_dbm,snr_db,tx,rx,type,seq,network,len\n";
static const char POWER_HEADER[] =
    "boot,t_ms,vbat_mv,vbus_mv,vsol_mv,vsys_mv,ibat_ma,ts_pct,chg_stat,vbus_stat,status0\n";
static const char STORE_HEADER[] = "boot,t_ms,origin,id,dest,type,prio,state,role,lifetime_s,attempts,hops\n";

static FATFS fs;
static bool mounted;
static uint32_t retry_at;
static uint32_t boot_number;
static char rx_buf[RX_BUF];
static size_t rx_len;
static uint32_t rx_first;
static uint32_t rx_dropped;
static uint32_t store_checked;
static uint32_t store_written;
static uint32_t store_hash;
static bool store_valid;
static lmesh_msg_info msgs[LMESH_STORE_SIZE];
static uint32_t write_errors;

static void unmount(void)
{
    if (mounted) {
        (void)f_mount(NULL, "", 0);
        mounted = false;
        sd_power_release(SD_POWER_CARD);
    }
}

static void failed(void)
{
    write_errors++;
    unmount();
    retry_at = HAL_GetTick() + RETRY_MS;
}

/* Appends text to a file, writing the header first if the file is new or empty. */
static bool append(const char *name, const char *header, const char *text, size_t len)
{
    FIL f;
    UINT n = 0;
    if (f_open(&f, name, FA_OPEN_APPEND | FA_WRITE) != FR_OK) {
        return false;
    }
    bool ok = true;
    if (f_size(&f) == 0 && header != NULL) {
        size_t h = strlen(header);
        ok = f_write(&f, header, (UINT)h, &n) == FR_OK && n == h;
    }
    ok = ok && f_write(&f, text, (UINT)len, &n) == FR_OK && n == len;
    return f_close(&f) == FR_OK && ok;
}

static void count_boot(void)
{
    FIL f;
    char text[16] = {0};
    UINT n = 0;
    uint32_t last = 0;
    if (f_open(&f, BOOT_FILE, FA_READ) == FR_OK) {
        if (f_read(&f, text, sizeof text - 1u, &n) == FR_OK) {
            for (UINT i = 0; i < n && text[i] >= '0' && text[i] <= '9'; i++) {
                last = last * 10u + (uint32_t)(text[i] - '0');
            }
        }
        (void)f_close(&f);
    }
    boot_number = last + 1u;
    int len = snprintf(text, sizeof text, "%lu\n", (unsigned long)boot_number);
    if (f_open(&f, BOOT_FILE, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
        (void)f_write(&f, text, (UINT)len, &n);
        (void)f_close(&f);
    }
}

static bool mount(void)
{
    sd_power_acquire(SD_POWER_CARD);
    mounted = f_mount(&fs, "", 1) == FR_OK;
    if (!mounted) {
        sd_power_release(SD_POWER_CARD);
        retry_at = HAL_GetTick() + RETRY_MS;
        return false;
    }
    if (boot_number == 0) {
        count_boot();
    }
    store_valid = false;
    return true;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1u] == ' ' || s[n - 1u] == '\t' || s[n - 1u] == '\r')) {
        s[--n] = '\0';
    }
    return s;
}

/* Reads NODE.CFG into the packet-log buffer (empty at start-up) and hands each key=value line to fn. */
static bool read_config(sdfiles_config_fn fn)
{
    FIL f;
    UINT n = 0;
    _Static_assert(CONFIG_MAX <= RX_BUF, "the config is read through the packet-log buffer");
    if (f_open(&f, CONFIG_FILE, FA_READ) != FR_OK) {
        return false;
    }
    bool ok = f_read(&f, rx_buf, CONFIG_MAX - 1u, &n) == FR_OK;
    (void)f_close(&f);
    if (!ok) {
        return false;
    }
    rx_buf[n] = '\0';
    char *line = rx_buf;
    while (line != NULL && *line != '\0') {
        char *next = strchr(line, '\n');
        if (next != NULL) {
            *next++ = '\0';
        }
        char *eq = strchr(line, '=');
        char *key = trim(line);
        if (*key != '#' && eq != NULL) {
            *eq = '\0';
            fn(trim(key), trim(eq + 1));
        }
        line = next;
    }
    rx_len = 0;
    return true;
}

bool sdfiles_boot(sdfiles_config_fn fn, const char *template_text)
{
    if (!sd_card_present() || !mount()) {
        return false;
    }
    if (read_config(fn)) {
        return true;
    }
    FIL f;
    UINT n = 0;
    size_t len = strlen(template_text);
    if (f_open(&f, CONFIG_FILE, FA_CREATE_NEW | FA_WRITE) == FR_OK) {
        (void)f_write(&f, template_text, (UINT)len, &n);
        (void)f_close(&f);
    }
    return false;
}

bool sdfiles_mounted(void)
{
    return mounted;
}

uint32_t sdfiles_boot_number(void)
{
    return boot_number;
}

void sdfiles_rx(const uint8_t *frame, size_t len, int16_t rssi, int8_t snr)
{
    char line[LINE];
    if (!mounted) {
        return;
    }
    /* Header bytes per SPEC.md Section 5: version and type, network, sender, receiver, sequence */
    unsigned type = len > 0 ? frame[0] & 0x0Fu : 0u;
    unsigned net = len > 1 ? frame[1] : 0u;
    unsigned tx = len > 2 ? frame[2] : 0u;
    unsigned rx = len > 3 ? frame[3] : 0u;
    unsigned seq = len > 4 ? frame[4] : 0u;
    int n = snprintf(line, sizeof line, "%lu,%lu,%d,%d,%u,%u,%u,%u,%u,%u\n", (unsigned long)boot_number,
                     (unsigned long)HAL_GetTick(), rssi, snr, tx, rx, type, seq, net, (unsigned)len);
    if (n <= 0 || rx_len + (size_t)n > sizeof rx_buf) {
        rx_dropped++;
        return;
    }
    if (rx_len == 0) {
        rx_first = HAL_GetTick();
    }
    memcpy(&rx_buf[rx_len], line, (size_t)n);
    rx_len += (size_t)n;
}

void sdfiles_power(const charger_reading *r)
{
    char line[LINE];
    if (!mounted || !r->valid) {
        return;
    }
    int n = snprintf(line, sizeof line, "%lu,%lu,%u,%u,%u,%u,%d,%u.%u,%u,%u,%u\n", (unsigned long)boot_number,
                     (unsigned long)HAL_GetTick(), r->vbat_mv, r->vbus_mv, r->vsol_mv, r->vsys_mv, r->ibat_ma,
                     r->ts_pct10 / 10u, r->ts_pct10 % 10u, (unsigned)(r->status1 >> 5),
                     (unsigned)((r->status1 >> 1) & 0x0Fu), r->status0);
    if (n > 0 && !append(POWER_FILE, POWER_HEADER, line, (size_t)n)) {
        failed();
    }
}

static const char *name_of(const char *const *names, size_t count, unsigned i)
{
    return i < count ? names[i] : "?";
}

#define NAME(table, i) name_of(table, sizeof table / sizeof table[0], (unsigned)(i))

static bool write_store(size_t count)
{
    static const char *const types[] = {"text", "command", "telemetry", "receipt"};
    static const char *const prios[] = {"urgent", "normal", "routine"};
    static const char *const states[] = {"queued", "transmitted", "delivered", "expired", "failed"};
    static const char *const roles[] = {"free", "origin_copy", "origin_shadow", "relay", "history"};
    char line[LINE];
    FIL f;
    UINT w = 0;
    if (f_open(&f, STORE_FILE, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        return false;
    }
    size_t h = strlen(STORE_HEADER);
    bool ok = f_write(&f, STORE_HEADER, (UINT)h, &w) == FR_OK && w == h;
    for (size_t i = 0; ok && i < count; i++) {
        const lmesh_msg_info *m = &msgs[i];
        int n = snprintf(line, sizeof line, "%lu,%lu,%u,%u,%u,%s,%s,%s,%s,%lu,%u,%u\n", (unsigned long)boot_number,
                         (unsigned long)HAL_GetTick(), m->ref.origin, m->ref.id, m->dest, NAME(types, m->type),
                         NAME(prios, m->prio), NAME(states, m->state), NAME(roles, m->role),
                         (unsigned long)m->lifetime_s, m->attempts, m->hops);
        ok = n > 0 && f_write(&f, line, (UINT)n, &w) == FR_OK && w == (UINT)n;
    }
    return f_close(&f) == FR_OK && ok;
}

/* FNV-1a over the rows without their lifetimes, which count down every second */
static uint32_t store_digest(size_t count)
{
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < count; i++) {
        lmesh_msg_info m = msgs[i];
        m.lifetime_s = 0;
        const uint8_t *p = (const uint8_t *)&m;
        for (size_t j = 0; j < sizeof m; j++) {
            hash = (hash ^ p[j]) * 16777619u;
        }
    }
    return hash ^ (uint32_t)count;
}

static bool mirror_store(lmesh_node *node, uint32_t now)
{
    if (now - store_checked < SDFILES_STORE_CHECK_MS && store_valid) {
        return false;
    }
    store_checked = now;
    memset(msgs, 0, sizeof msgs);
    size_t count = lmesh_messages(node, msgs, LMESH_STORE_SIZE);
    uint32_t hash = store_digest(count);
    if (store_valid && hash == store_hash && now - store_written < SDFILES_STORE_REFRESH_MS) {
        return false;
    }
    if (!write_store(count)) {
        failed();
        return true;
    }
    store_hash = hash;
    store_valid = true;
    store_written = now;
    return true;
}

bool sdfiles_poll(lmesh_node *node)
{
    uint32_t now = HAL_GetTick();
    if (!sd_card_present()) {
        unmount();
        rx_len = 0;
        retry_at = now;
        return false;
    }
    if (!mounted) {
        if ((int32_t)(now - retry_at) < 0) {
            return false;
        }
        (void)mount();
        return true;
    }
    if (rx_len > 0 && (rx_len >= RX_FLUSH_AT || now - rx_first >= SDFILES_RX_FLUSH_MS)) {
        bool ok = append(RX_FILE, RX_HEADER, rx_buf, rx_len);
        rx_len = 0;
        if (!ok) {
            failed();
        }
        return true;
    }
    return mirror_store(node, now);
}
