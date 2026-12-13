/* Compile-time parameters. Every value can be overridden with a -D flag. See SPEC.md Section 13. */
#ifndef LMESH_CONFIG_H
#define LMESH_CONFIG_H

#ifndef LMESH_MAX_FRAME
#define LMESH_MAX_FRAME 120
#endif
#define LMESH_HEADER_LEN 8
#define LMESH_TAG_LEN 4
#define LMESH_MAX_PAYLOAD (LMESH_MAX_FRAME - LMESH_HEADER_LEN - LMESH_TAG_LEN)
#define LMESH_MSG_HEADER_LEN 10
#define LMESH_MAX_CONTENT (LMESH_MAX_PAYLOAD - LMESH_MSG_HEADER_LEN)
#define LMESH_FLOOD_HEADER_LEN 3

#ifndef LMESH_MAX_NODES
#define LMESH_MAX_NODES 16
#endif
#ifndef LMESH_MAX_NEIGHBORS
#define LMESH_MAX_NEIGHBORS 16
#endif

#ifndef LMESH_TXQ_SIZE
#define LMESH_TXQ_SIZE 8
#endif
#ifndef LMESH_HOP_RETRIES
#define LMESH_HOP_RETRIES 3
#endif
#ifndef LMESH_ACK_GUARD_MS
#define LMESH_ACK_GUARD_MS 200
#endif
#ifndef LMESH_LINK_FAIL_LIMIT
#define LMESH_LINK_FAIL_LIMIT 3
#endif

#ifndef LMESH_MAX_HOPS
#define LMESH_MAX_HOPS 8
#endif
#ifndef LMESH_FLOOD_HOPS
#define LMESH_FLOOD_HOPS LMESH_MAX_HOPS
#endif
#ifndef LMESH_ROUTE_REQ_HOPS
#define LMESH_ROUTE_REQ_HOPS LMESH_MAX_NODES
#endif
#ifndef LMESH_FLOOD_CACHE
#define LMESH_FLOOD_CACHE 32
#endif

#ifndef LMESH_HELLO_PERIOD_MS
#define LMESH_HELLO_PERIOD_MS 10000
#endif
#ifndef LMESH_HELLO_JITTER_PCT
#define LMESH_HELLO_JITTER_PCT 20
#endif
#ifndef LMESH_HELLO_MISS_LIMIT
#define LMESH_HELLO_MISS_LIMIT 3
#endif
/* Delay before a HELLO or route request that found the transmit queue full is tried again. */
#ifndef LMESH_SEND_RETRY_MS
#define LMESH_SEND_RETRY_MS 1000
#endif
#ifndef LMESH_ETX_WINDOW
#define LMESH_ETX_WINDOW 16
#endif

/* Phi accrual liveness (SPEC.md Section 7.3). With LMESH_PHI_ACCRUAL 0 the fixed miss limit above is used instead;
 * phi is still computed for the interface either way. */
#ifndef LMESH_PHI_ACCRUAL
#define LMESH_PHI_ACCRUAL 1
#endif
#ifndef LMESH_PHI_WINDOW
#define LMESH_PHI_WINDOW 16
#endif
#ifndef LMESH_PHI_THRESHOLD
#define LMESH_PHI_THRESHOLD 800
#endif
#ifndef LMESH_PHI_MIN_SD_MS
#define LMESH_PHI_MIN_SD_MS (LMESH_HELLO_PERIOD_MS / 2)
#endif
#ifndef LMESH_PHI_PAUSE_MS
#define LMESH_PHI_PAUSE_MS 0
#endif
/* Ceiling on the learned silence limit, so a link that degrades step by step cannot stretch its own timeout. */
#ifndef LMESH_PHI_MAX_SILENCE_MS
#define LMESH_PHI_MAX_SILENCE_MS (9 * LMESH_HELLO_PERIOD_MS)
#endif
/* Silence after which an up neighbor is asked for a HELLO, once per HELLO period until it answers or is declared down.
 * The default is just past two periods at full jitter, so two HELLOs in a row were lost. 0 turns probing off. */
#ifndef LMESH_PROBE_AFTER_MS
#define LMESH_PROBE_AFTER_MS (LMESH_HELLO_PERIOD_MS * 5 / 2)
#endif
/* Least time between a node's probes, whichever neighbors they go to. Each is a full HELLO and costs another in reply. */
#ifndef LMESH_PROBE_GAP_MS
#define LMESH_PROBE_GAP_MS LMESH_HELLO_PERIOD_MS
#endif

#ifndef LMESH_ROUTE_HOLD_MS
#define LMESH_ROUTE_HOLD_MS 35000
#endif
#ifndef LMESH_ROUTE_HYSTERESIS
#define LMESH_ROUTE_HYSTERESIS 4
#endif
#ifndef LMESH_RETRACT_REPEATS
#define LMESH_RETRACT_REPEATS 3
#endif
#ifndef LMESH_TRIGGER_DELAY_MS
#define LMESH_TRIGGER_DELAY_MS 1000
#endif
#ifndef LMESH_TRIGGER_MIN_GAP_MS
#define LMESH_TRIGGER_MIN_GAP_MS 2000
#endif
#ifndef LMESH_ROUTE_REQ_GAP_MS
#define LMESH_ROUTE_REQ_GAP_MS 5000
#endif
#ifndef LMESH_SEQNO_BOOT_MARGIN
#define LMESH_SEQNO_BOOT_MARGIN 16
#endif

#ifndef LMESH_STORE_SIZE
#define LMESH_STORE_SIZE 64
#endif
#ifndef LMESH_MSGID_SAVE_EVERY
#define LMESH_MSGID_SAVE_EVERY 16
#endif
#ifndef LMESH_MSGID_BOOT_MARGIN
#define LMESH_MSGID_BOOT_MARGIN 64
#endif
#ifndef LMESH_FWD_BACKOFF_MIN_MS
#define LMESH_FWD_BACKOFF_MIN_MS 2000
#endif
#ifndef LMESH_FWD_BACKOFF_MAX_MS
#define LMESH_FWD_BACKOFF_MAX_MS 60000
#endif
#ifndef LMESH_REFUSE_BACKOFF_MS
#define LMESH_REFUSE_BACKOFF_MS 5000
#endif
#ifndef LMESH_E2E_RETRY_MIN_MS
#define LMESH_E2E_RETRY_MIN_MS 30000
#endif
#ifndef LMESH_E2E_RETRY_MAX_MS
#define LMESH_E2E_RETRY_MAX_MS 300000
#endif
#ifndef LMESH_FWD_CACHE
#define LMESH_FWD_CACHE 64
#endif
#ifndef LMESH_FWD_CACHE_HOLD_MS
#define LMESH_FWD_CACHE_HOLD_MS 600000
#endif
#ifndef LMESH_WRR_URGENT
#define LMESH_WRR_URGENT 4
#endif
#ifndef LMESH_WRR_NORMAL
#define LMESH_WRR_NORMAL 2
#endif
#ifndef LMESH_WRR_ROUTINE
#define LMESH_WRR_ROUTINE 1
#endif
#ifndef LMESH_DEDUP_WINDOW_BITS
#define LMESH_DEDUP_WINDOW_BITS 128
#endif
#ifndef LMESH_DEDUP_CMD_HISTORY
#define LMESH_DEDUP_CMD_HISTORY 4
#endif
#ifndef LMESH_HISTORY_HOLD_MS
#define LMESH_HISTORY_HOLD_MS 600000
#endif
#ifndef LMESH_RESULT_MAX
#define LMESH_RESULT_MAX 32
#endif
#ifndef LMESH_LIFETIME_TEXT_S
#define LMESH_LIFETIME_TEXT_S 600
#endif
#ifndef LMESH_LIFETIME_COMMAND_S
#define LMESH_LIFETIME_COMMAND_S 120
#endif

#ifndef LMESH_STATUS_PERIOD_MS
#define LMESH_STATUS_PERIOD_MS 60000
#endif
#ifndef LMESH_STATUS_JITTER_MS
#define LMESH_STATUS_JITTER_MS 10000
#endif
#ifndef LMESH_STATUS_RETRY_MS
#define LMESH_STATUS_RETRY_MS 5000
#endif
#ifndef LMESH_NODE_STALE_MS
#define LMESH_NODE_STALE_MS 150000
#endif
#ifndef LMESH_STATION_ID_MAX
#define LMESH_STATION_ID_MAX 8
#endif
#ifndef LMESH_LOW_BATTERY_MV
#define LMESH_LOW_BATTERY_MV 3300
#endif

#ifndef LMESH_TICK_MAX_SLEEP_MS
#define LMESH_TICK_MAX_SLEEP_MS 1000
#endif

#ifndef LMESH_TAG_CMAC
#define LMESH_TAG_CMAC 0
#endif

#endif
