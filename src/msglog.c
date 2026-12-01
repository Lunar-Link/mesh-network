/* Message log on the SD card (see msglog.h), and the "sd" console commands:
     sd            card and log status
     sd mount      start the card again and reopen the log
     sd ls         files in the root directory
     sd tail [N]   the last N bytes of the log (default 1024, at most 2048), one line per entry
     sd note TEXT  append a note line to the log
     sd test [KB]  write TEST.BIN (default 32 KB, at most 1024), read it back and compare, with timings
     sd clear      delete the log and start a new one */
#include "msglog.h"

#if SD_CARD
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "console.h"
#include "ff.h"
#include "node_config.h"

#define LOG_NAME "MSGS.LOG"
#define TEST_NAME "TEST.BIN"
#define QUEUE_SIZE 4096u
#define RETRY_MS 30000u
#define TAIL_DEFAULT 1024u
#define TAIL_MAX 2048u
#define TEST_KB_DEFAULT 32u
#define TEST_KB_MAX 1024u
#define TEXT_MAX 300u
#define LINE_OUT_MAX 800u /* a log line, at most one console event (768 bytes) */

static FATFS fs;
static FIL log_file;
static bool mounted;
static char queue[QUEUE_SIZE];
static size_t queued;
static uint32_t dropped;
static uint32_t write_errors;
static uint32_t lines_written;
static uint32_t retry_at;
static uint8_t block[SD_BLOCK];

static const char *fr_name(FRESULT fr)
{
    static const char *const names[] = {
        "ok", "disk_err", "int_err", "not_ready", "no_file", "no_path", "invalid_name", "denied", "exist",
        "invalid_object", "write_protected", "invalid_drive", "not_enabled", "no_filesystem", "mkfs_aborted",
        "timeout", "locked", "not_enough_core", "too_many_open_files", "invalid_parameter",
    };
    return (unsigned)fr < sizeof names / sizeof names[0] ? names[fr] : "unknown";
}

/* Copies src into a JSON string body: quotes and backslashes escaped, control characters as '?'. */
static size_t esc(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (; *src && o + 3 < cap; src++) {
        char c = *src;
        if (c == '"' || c == '\\') {
            dst[o++] = '\\';
            dst[o++] = c;
        } else {
            dst[o++] = (c >= 0x20 && c < 0x7F) ? c : '?';
        }
    }
    dst[o] = '\0';
    return o;
}

static void enqueue(const char *s, size_t n)
{
    bool newline = n > 0 && s[n - 1] == '\n';
    size_t need = n + (newline ? 0u : 1u);
    if (n == 0 || queued + need > sizeof queue) {
        dropped++;
        return;
    }
    memcpy(&queue[queued], s, n);
    queued += n;
    if (!newline) {
        queue[queued++] = '\n';
    }
}

static uint32_t free_mb(void)
{
    /* FAT32 keeps the free count in its FSINFO sector, read at mount; counting clusters would read the whole FAT */
    if (fs.free_clst > fs.n_fatent - 2u) {
        return UINT32_MAX;
    }
    return (uint32_t)((uint64_t)fs.free_clst * fs.csize * SD_BLOCK >> 20);
}

static void report_mount(const char *state, const char *reason)
{
    char text[200];
    if (mounted) {
        uint32_t mb = free_mb();
        char free_text[16] = "null";
        if (mb != UINT32_MAX) {
            snprintf(free_text, sizeof free_text, "%lu", (unsigned long)mb);
        }
        snprintf(text, sizeof text,
                 "{\"ev\":\"sd\",\"state\":\"%s\",\"type\":\"%s\",\"mb\":%lu,\"free_mb\":%s,\"fat\":%u,\"log\":\"%s\","
                 "\"log_bytes\":%lu}",
                 state, sd_type_name(), (unsigned long)(sd_card()->blocks / 2048u), free_text, fs.fs_type, LOG_NAME,
                 (unsigned long)f_size(&log_file));
    } else {
        snprintf(text, sizeof text, "{\"ev\":\"sd\",\"state\":\"%s\",\"reason\":\"%s\"}", state, reason);
    }
    console_line(text);
}

static bool mount(void)
{
    if (mounted) {
        f_close(&log_file);
    }
    mounted = false;
    f_mount(NULL, "", 0);
    if (!sd_init()) {
        report_mount("unmounted", sd_error());
        return false;
    }
    FRESULT fr = f_mount(&fs, "", 1);
    if (fr == FR_OK) {
        fr = f_open(&log_file, LOG_NAME, FA_OPEN_APPEND | FA_WRITE);
    }
    if (fr != FR_OK) {
        report_mount("unmounted", fr_name(fr));
        return false;
    }
    mounted = true;
    report_mount("mounted", NULL);

    char text[120];
    int n = snprintf(text, sizeof text, "{\"ev\":\"log_start\",\"t\":%lu,\"node\":%d,\"station\":\"%s\"}",
                     (unsigned long)HAL_GetTick(), NODE_ID, STATION_ID);
    enqueue(text, (size_t)n);
    return true;
}

/* Writes the queue and syncs the file, so a power cut loses at most the lines still queued. */
static bool flush(void)
{
    if (!mounted || queued == 0) {
        return mounted;
    }
    UINT bw = 0;
    FRESULT fr = f_write(&log_file, queue, (UINT)queued, &bw);
    if (fr == FR_OK) {
        fr = f_sync(&log_file);
    }
    for (UINT i = 0; i < bw; i++) {
        lines_written += queue[i] == '\n';
    }
    memmove(queue, &queue[bw], queued - bw);
    queued -= bw;
    if (fr != FR_OK || queued != 0) {
        write_errors++;
        mounted = false;
        retry_at = HAL_GetTick() + RETRY_MS;
        char text[96];
        snprintf(text, sizeof text, "{\"ev\":\"sd\",\"state\":\"error\",\"op\":\"write\",\"fr\":\"%s\",\"card\":\"%s\"}",
                 fr_name(fr), sd_error());
        console_line(text);
        return false;
    }
    return true;
}

void msglog_init(void)
{
    retry_at = HAL_GetTick() + RETRY_MS;
    mount();
}

void msglog_event(const lmesh_event *ev, const char *text, size_t n)
{
    if (ev->type == LMESH_EV_MSG_RECEIVED || ev->type == LMESH_EV_MSG_STATE) {
        enqueue(text, n);
    }
}

static bool starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

void msglog_sent(const char *line, const char *reply, size_t n)
{
    if (!(starts_with(line, "send ") || starts_with(line, "cmd ") || starts_with(line, "tel ")) ||
        !starts_with(reply, "{\"ok\":true")) {
        return;
    }
    while (n > 0 && (reply[n - 1] == '\n' || reply[n - 1] == '\r')) {
        n--;
    }
    char cmd[TEXT_MAX];
    esc(cmd, sizeof cmd, line);
    char text[TEXT_MAX + 200];
    int len = snprintf(text, sizeof text, "{\"ev\":\"send\",\"t\":%lu,\"cmd\":\"%s\",\"reply\":%.*s}",
                       (unsigned long)HAL_GetTick(), cmd, (int)n, reply);
    if (len > 0 && (size_t)len < sizeof text) {
        enqueue(text, (size_t)len);
    } else {
        dropped++;
    }
}

bool msglog_poll(void)
{
    if (!mounted) {
        if (queued == 0 || (int32_t)(HAL_GetTick() - retry_at) < 0) {
            return false;
        }
        retry_at = HAL_GetTick() + RETRY_MS;
        if (!mount()) {
            return true;
        }
    }
    if (queued == 0) {
        return false;
    }
    flush();
    return true;
}

/* Commands */

static void reply_fail(const char *reason)
{
    char text[80];
    snprintf(text, sizeof text, "{\"ok\":false,\"reason\":\"%s\"}", reason);
    console_line(text);
}

static void cmd_status(void)
{
    char text[300];
    if (!mounted) {
        snprintf(text, sizeof text,
                 "{\"ok\":true,\"mounted\":false,\"card\":\"%s\",\"error\":\"%s\",\"queued\":%u,\"dropped\":%lu,"
                 "\"write_errors\":%lu}",
                 sd_type_name(), sd_error(), (unsigned)queued, (unsigned long)dropped, (unsigned long)write_errors);
    } else {
        uint32_t mb = free_mb();
        char free_text[16] = "null";
        if (mb != UINT32_MAX) {
            snprintf(free_text, sizeof free_text, "%lu", (unsigned long)mb);
        }
        snprintf(text, sizeof text,
                 "{\"ok\":true,\"mounted\":true,\"card\":\"%s\",\"mb\":%lu,\"free_mb\":%s,\"log\":\"%s\",\"log_bytes\":%lu,"
                 "\"lines_written\":%lu,\"queued\":%u,\"dropped\":%lu,\"write_errors\":%lu}",
                 sd_type_name(), (unsigned long)(sd_card()->blocks / 2048u), free_text, LOG_NAME,
                 (unsigned long)f_size(&log_file), (unsigned long)lines_written, (unsigned)queued,
                 (unsigned long)dropped, (unsigned long)write_errors);
    }
    console_line(text);
}

static void cmd_ls(void)
{
    DIR dir;
    FILINFO info;
    FRESULT fr = f_opendir(&dir, "/");
    if (fr != FR_OK) {
        reply_fail(fr_name(fr));
        return;
    }
    char text[96];
    while ((fr = f_readdir(&dir, &info)) == FR_OK && info.fname[0]) {
        snprintf(text, sizeof text, "{\"name\":\"%s\",\"bytes\":%lu,\"dir\":%s}", info.fname, (unsigned long)info.fsize,
                 (info.fattrib & AM_DIR) ? "true" : "false");
        console_line(text);
    }
    f_closedir(&dir);
    console_line("{\"end\":\"sd_ls\"}");
}

static void cmd_tail(const char *arg)
{
    unsigned long want = *arg ? strtoul(arg, NULL, 10) : TAIL_DEFAULT;
    if (want == 0 || want > TAIL_MAX) {
        reply_fail("bad_length");
        return;
    }
    if (!flush()) {
        reply_fail("write_failed");
        return;
    }
    FIL f;
    FRESULT fr = f_open(&f, LOG_NAME, FA_READ);
    if (fr != FR_OK) {
        reply_fail(fr_name(fr));
        return;
    }
    FSIZE_t size = f_size(&f);
    FSIZE_t start = size > want ? size - want : 0;
    f_lseek(&f, start);
    static char text[LINE_OUT_MAX];
    size_t len = 0;
    bool skip = start > 0; /* drop the partial first line */
    UINT br;
    char chunk[128];
    while (f_read(&f, chunk, sizeof chunk, &br) == FR_OK && br > 0) {
        for (UINT i = 0; i < br; i++) {
            char c = chunk[i];
            if (c == '\n') {
                if (!skip && len > 0) {
                    text[len] = '\0';
                    console_line(text);
                }
                skip = false;
                len = 0;
            } else if (!skip && len + 1 < sizeof text) {
                text[len++] = c;
            }
        }
    }
    f_close(&f);
    console_line("{\"end\":\"sd_tail\"}");
}

static void cmd_note(const char *arg)
{
    if (!*arg) {
        reply_fail("missing_text");
        return;
    }
    char body[TEXT_MAX];
    esc(body, sizeof body, arg);
    char text[TEXT_MAX + 60];
    int n = snprintf(text, sizeof text, "{\"ev\":\"note\",\"t\":%lu,\"text\":\"%s\"}", (unsigned long)HAL_GetTick(), body);
    enqueue(text, (size_t)n);
    if (!flush()) {
        reply_fail("write_failed");
        return;
    }
    console_line("{\"ok\":true}");
}

static void fill_block(uint32_t index)
{
    for (size_t i = 0; i < sizeof block; i++) {
        block[i] = (uint8_t)(index * 7u + i * 13u + (i >> 8));
    }
}

static void cmd_test(const char *arg)
{
    unsigned long kb = *arg ? strtoul(arg, NULL, 10) : TEST_KB_DEFAULT;
    if (kb == 0 || kb > TEST_KB_MAX) {
        reply_fail("bad_size");
        return;
    }
    uint32_t blocks = (uint32_t)kb * 2u;
    FIL f;
    UINT n;
    FRESULT fr = f_open(&f, TEST_NAME, FA_CREATE_ALWAYS | FA_WRITE);
    uint32_t t0 = HAL_GetTick();
    for (uint32_t b = 0; fr == FR_OK && b < blocks; b++) {
        fill_block(b);
        fr = f_write(&f, block, sizeof block, &n);
        if (fr == FR_OK && n != sizeof block) {
            fr = FR_DENIED; /* disk full */
        }
    }
    if (fr == FR_OK) {
        fr = f_close(&f);
    } else {
        f_close(&f);
    }
    uint32_t write_ms = HAL_GetTick() - t0;
    if (fr != FR_OK) {
        reply_fail(fr_name(fr));
        return;
    }

    uint32_t bad = 0;
    fr = f_open(&f, TEST_NAME, FA_READ);
    t0 = HAL_GetTick();
    static uint8_t expect[SD_BLOCK];
    for (uint32_t b = 0; fr == FR_OK && b < blocks; b++) {
        fr = f_read(&f, expect, sizeof expect, &n);
        fill_block(b);
        if (fr == FR_OK && (n != sizeof expect || memcmp(expect, block, sizeof block) != 0)) {
            bad++;
        }
    }
    f_close(&f);
    uint32_t read_ms = HAL_GetTick() - t0;
    if (fr != FR_OK) {
        reply_fail(fr_name(fr));
        return;
    }
    char text[200];
    snprintf(text, sizeof text,
             "{\"ok\":%s,\"file\":\"%s\",\"kb\":%lu,\"write_ms\":%lu,\"read_ms\":%lu,\"write_kbps\":%lu,"
             "\"read_kbps\":%lu,\"bad_blocks\":%lu}",
             bad ? "false" : "true", TEST_NAME, kb, (unsigned long)write_ms, (unsigned long)read_ms,
             write_ms ? kb * 1000u / write_ms : 0, read_ms ? kb * 1000u / read_ms : 0, (unsigned long)bad);
    console_line(text);
}

static void cmd_clear(void)
{
    f_close(&log_file);
    FRESULT fr = f_unlink(LOG_NAME);
    if (fr == FR_OK || fr == FR_NO_FILE) {
        fr = f_open(&log_file, LOG_NAME, FA_OPEN_APPEND | FA_WRITE);
    }
    if (fr != FR_OK) {
        mounted = false;
        reply_fail(fr_name(fr));
        return;
    }
    queued = 0;
    console_line("{\"ok\":true}");
}

bool msglog_command(const char *line)
{
    if (strncmp(line, "sd", 2) != 0 || (line[2] != '\0' && line[2] != ' ' && line[2] != '\r' && line[2] != '\n')) {
        return false;
    }
    char cmd[16] = "";
    const char *p = line + 2;
    while (*p == ' ') {
        p++;
    }
    size_t k = 0;
    while (*p && *p != ' ' && *p != '\r' && *p != '\n' && k + 1 < sizeof cmd) {
        cmd[k++] = *p++;
    }
    cmd[k] = '\0';
    while (*p == ' ') {
        p++;
    }
    char arg[TEXT_MAX];
    size_t a = 0;
    while (*p && *p != '\r' && *p != '\n' && a + 1 < sizeof arg) {
        arg[a++] = *p++;
    }
    arg[a] = '\0';

    if (cmd[0] == '\0' || strcmp(cmd, "status") == 0) {
        cmd_status();
    } else if (strcmp(cmd, "mount") == 0) {
        mount();
        cmd_status();
    } else if (!mounted) {
        reply_fail("not_mounted");
    } else if (strcmp(cmd, "ls") == 0) {
        cmd_ls();
    } else if (strcmp(cmd, "tail") == 0) {
        cmd_tail(arg);
    } else if (strcmp(cmd, "note") == 0) {
        cmd_note(arg);
    } else if (strcmp(cmd, "test") == 0) {
        cmd_test(arg);
    } else if (strcmp(cmd, "clear") == 0) {
        cmd_clear();
    } else {
        reply_fail("unknown_command");
    }
    return true;
}
#endif
