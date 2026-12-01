/* Message log on the SD card: every received message, every message state change and every send command from the
   console, appended to MSGS.LOG as the same JSON lines the console prints. Built with -DSD_CARD=1. Lines are queued
   in RAM by the event callback and written from the main loop, so the library never waits on the card. */
#ifndef MSGLOG_H
#define MSGLOG_H

#include <stdbool.h>
#include <stddef.h>

#include "lmesh/lmesh.h"
#include "sd.h"

#if SD_CARD
/* Mounts the card and opens the log; prints an "sd" event either way. */
void msglog_init(void);
/* Queues the console line of a message event (ignores other events). */
void msglog_event(const lmesh_event *ev, const char *text, size_t n);
/* Queues a console send, cmd or tel line once the library has accepted it. */
void msglog_sent(const char *line, const char *reply, size_t n);
/* Writes queued lines to the card, or retries the mount while lines wait; true if it did anything. */
bool msglog_poll(void);
/* Runs an "sd ..." console command; false if the line is not one. */
bool msglog_command(const char *line);
#endif

#endif
