/* Files on the node board's microSD card (FatFs): the boot config NODE.CFG, the received-packet log RXLOG.CSV, the
   charger log POWER.CSV, a mirror of the message store STORE.CSV, and a boot counter BOOTS.TXT. With no card, or a
   card that fails, every call returns at once and the node runs on. */
#ifndef SDFILES_H
#define SDFILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bq25798.h"
#include "lmesh/lmesh.h"

/* Called for each key=value line of NODE.CFG, with the key and value trimmed. */
typedef void (*sdfiles_config_fn)(const char *key, const char *value);

/* Mounts a card that is in at start-up and counts the boot. Returns true if NODE.CFG was read (each line through
   fn); if the card has no NODE.CFG, writes the template text there and returns false. */
bool sdfiles_boot(sdfiles_config_fn fn, const char *template_text);
/* Mounts and unmounts on insertion and removal, writes the buffered packet log, and rewrites the store mirror when
   it changed; true if it wrote anything. */
bool sdfiles_poll(lmesh_node *node);
/* Queues one row of the packet log; frame is the lmesh frame as the driver handed it over. */
void sdfiles_rx(const uint8_t *frame, size_t len, int16_t rssi, int8_t snr);
/* Appends one row of the charger log. */
void sdfiles_power(const charger_reading *r);
bool sdfiles_mounted(void);
/* Boot number from BOOTS.TXT, 0 until a card has been mounted */
uint32_t sdfiles_boot_number(void);

#endif
