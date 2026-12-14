/* HELLO transmission and reception: periodic, triggered, and ping sends, route-list pagination, decoding, vector
 * replacement. */
#include <string.h>

#include "hello.h"
#include "link.h"
#include "neighbor.h"
#include "route.h"

#define HELLO_FIXED_LEN 6u
#define HELLO_NEIGHBOR_LEN 2u
#define HELLO_ROUTE_LEN 4u
#define HELLO_JITTER_MS ((uint32_t)LMESH_HELLO_PERIOD_MS * LMESH_HELLO_JITTER_PCT / 100u)
#define NO_SLOT 0xFFu

typedef struct hello_entry {
    lmesh_node_id dest;
    uint8_t metric8;
    uint8_t retract_slot;
    uint16_t seqno;
} hello_entry;

/* What sending an encoded HELLO uses up; applied only once the frame is in the transmit queue. */
typedef struct hello_use {
    uint8_t next_page;
    bool retracted[LMESH_MAX_NODES];
} hello_use;

static size_t route_list(const lmesh_node *node, hello_entry *list)
{
    size_t m = 0;
    list[m++] = (hello_entry){node->ident.id, 0, NO_SLOT, node->route.own_seqno};
    for (size_t s = 0; s < LMESH_MAX_NODES; s++) {
        const lmesh_route *r = &node->route.table[s];
        if (r->used && r->metric8 != LMESH_METRIC_INF) {
            list[m++] = (hello_entry){r->dest, r->metric8, NO_SLOT, r->seqno};
        }
    }
    for (size_t s = 0; s < LMESH_MAX_NODES; s++) {
        const lmesh_route *r = &node->route.table[s];
        if (r->used && r->metric8 == LMESH_METRIC_INF && r->retract_left > 0) {
            list[m++] = (hello_entry){r->dest, LMESH_METRIC_INF, (uint8_t)s, r->seqno};
        }
    }
    return m;
}

static size_t encode(const lmesh_node *node, uint8_t *out, size_t out_max, uint8_t flags, hello_use *use)
{
    size_t max = out_max < LMESH_MAX_PAYLOAD ? out_max : LMESH_MAX_PAYLOAD;
    if (!out || max < HELLO_FIXED_LEN + HELLO_ROUTE_LEN) {
        return 0;
    }

    memset(use, 0, sizeof *use);
    size_t pos = HELLO_FIXED_LEN - 1u;
    size_t neighbor_room = (max - HELLO_FIXED_LEN - HELLO_ROUTE_LEN) / HELLO_NEIGHBOR_LEN;
    uint8_t n_count = 0;
    for (size_t i = 0; i < LMESH_MAX_NEIGHBORS && n_count < neighbor_room; i++) {
        const lmesh_neighbor *n = &node->nbr.table[i];
        if (n->used && n->up) {
            out[pos++] = n->id;
            out[pos++] = n->rx_quality;
            n_count++;
        }
    }

    hello_entry list[LMESH_MAX_NODES + 1];
    size_t total = route_list(node, list);
    size_t per_page = (max - pos - 1u) / HELLO_ROUTE_LEN;
    size_t first = (size_t)node->hello.page * per_page;
    if (first >= total) {
        first = 0;
    }
    size_t last = first + per_page < total ? first + per_page : total;

    out[pos++] = (uint8_t)(last - first);
    for (size_t k = first; k < last; k++) {
        out[pos] = list[k].dest;
        lmesh_put16(out + pos + 1, list[k].seqno);
        out[pos + 3] = list[k].metric8;
        pos += HELLO_ROUTE_LEN;
        if (list[k].retract_slot != NO_SLOT) {
            use->retracted[list[k].retract_slot] = true;
        }
    }
    if (last < total) {
        flags = (uint8_t)(flags | LMESH_HELLO_MORE);
        use->next_page = (uint8_t)(first / per_page + 1u);
    }

    out[0] = node->nbr.hello_seq;
    lmesh_put16(out + 1, node->route.own_seqno);
    out[3] = flags;
    out[4] = n_count;
    return pos;
}

static void commit(lmesh_node *node, const hello_use *use)
{
    node->nbr.hello_seq++;
    node->hello.page = use->next_page;
    for (size_t s = 0; s < LMESH_MAX_NODES; s++) {
        if (use->retracted[s]) {
            node->route.table[s].retract_left--;
        }
    }
}

size_t lmesh_hello_encode(lmesh_node *node, uint8_t *out, size_t out_max)
{
    hello_use use;
    size_t len = encode(node, out, out_max, 0, &use);
    if (len > 0) {
        commit(node, &use);
    }
    return len;
}

static lmesh_err send_hello(lmesh_node *node, lmesh_node_id to, uint8_t flags)
{
    uint8_t buf[LMESH_MAX_PAYLOAD];
    hello_use use;
    size_t len = encode(node, buf, sizeof buf, flags, &use);
    if (len == 0) {
        return LMESH_ERR_TOO_LONG;
    }
    lmesh_err err = lmesh_link_send(node, LMESH_FT_HELLO, to, buf, len, LMESH_PRIO_NORMAL, node->now_ms, false,
                                    LMESH_OWNER_HELLO, 0);
    if (err == LMESH_OK) {
        commit(node, &use);
    }
    return err;
}

void lmesh_hello_init(lmesh_node *node)
{
    lmesh_hello_state *h = &node->hello;
    h->trigger_pending = false;
    h->page = 0;
    h->next_ms = node->now_ms + lmesh_rand_range(node, 0, LMESH_HELLO_PERIOD_MS);
    h->last_triggered_ms = node->now_ms - LMESH_TRIGGER_MIN_GAP_MS;
    h->last_ping_ms = node->now_ms - LMESH_TRIGGER_MIN_GAP_MS;
    lmesh_wake_at(node, h->next_ms);
}

void lmesh_hello_tick(lmesh_node *node)
{
    lmesh_hello_state *h = &node->hello;
    bool periodic = lmesh_time_reached(node->now_ms, h->next_ms);
    bool triggered = h->trigger_pending && (periodic || lmesh_time_reached(node->now_ms, h->trigger_at_ms));

    if (periodic || triggered) {
        uint8_t flags = (uint8_t)((periodic ? LMESH_HELLO_PERIODIC : 0u) | (triggered ? LMESH_HELLO_TRIGGERED : 0u));
        if (send_hello(node, LMESH_ID_ALL, flags) != LMESH_OK) {
            uint32_t retry_ms = node->now_ms + LMESH_SEND_RETRY_MS;
            h->next_ms = periodic ? retry_ms : h->next_ms;
            h->trigger_at_ms = triggered ? retry_ms : h->trigger_at_ms;
            periodic = false;
            triggered = false;
        }
    }
    if (triggered) {
        h->trigger_pending = false;
        h->last_triggered_ms = node->now_ms;
    }
    if (periodic) {
        h->next_ms = node->now_ms + lmesh_rand_range(node, LMESH_HELLO_PERIOD_MS - HELLO_JITTER_MS,
                                                     LMESH_HELLO_PERIOD_MS + HELLO_JITTER_MS);
    }
    if (!h->trigger_pending && lmesh_time_reached(node->now_ms, h->last_triggered_ms + LMESH_TRIGGER_MIN_GAP_MS)) {
        h->last_triggered_ms = node->now_ms - LMESH_TRIGGER_MIN_GAP_MS;
    }
    lmesh_wake_at(node, h->next_ms);
    if (h->trigger_pending) {
        lmesh_wake_at(node, h->trigger_at_ms);
    }
}

void lmesh_hello_trigger(lmesh_node *node)
{
    lmesh_hello_state *h = &node->hello;
    if (!h->trigger_pending) {
        uint32_t at = node->now_ms + lmesh_rand_range(node, 0, LMESH_TRIGGER_DELAY_MS);
        uint32_t earliest = h->last_triggered_ms + LMESH_TRIGGER_MIN_GAP_MS;
        if ((int32_t)(at - earliest) < 0) {
            at = earliest;
        }
        h->trigger_pending = true;
        h->trigger_at_ms = at;
    }
    lmesh_wake_at(node, h->trigger_at_ms);
}

/* An on-demand HELLO, sent at once, that asks every neighbor hearing it to answer with a triggered HELLO. It refreshes
 * this node's entry at its neighbors like any HELLO but is not a periodic sample for their phi estimate. */
lmesh_err lmesh_hello_ping(lmesh_node *node)
{
    if (!node) {
        return LMESH_ERR_ARG;
    }
    lmesh_hello_state *h = &node->hello;
    if (!lmesh_time_reached(node->now_ms, h->last_ping_ms + LMESH_TRIGGER_MIN_GAP_MS)) {
        return LMESH_ERR_STATE;
    }
    lmesh_err err = send_hello(node, LMESH_ID_ALL, LMESH_HELLO_PING);
    if (err == LMESH_OK) {
        h->last_ping_ms = node->now_ms;
        node->stats.tx_pings++;
    }
    return err;
}

/* A ping addressed to one neighbor: everyone in range uses it as a HELLO, but only that neighbor answers. */
lmesh_err lmesh_hello_probe(lmesh_node *node, lmesh_node_id id)
{
    lmesh_err err = send_hello(node, id, LMESH_HELLO_PING);
    if (err == LMESH_OK) {
        node->stats.tx_pings++;
    }
    return err;
}

static bool well_formed(const uint8_t *p, size_t len)
{
    if (!p || len < HELLO_FIXED_LEN) {
        return false;
    }
    size_t n = p[4];
    size_t route_count_at = HELLO_FIXED_LEN - 1u + n * HELLO_NEIGHBOR_LEN;
    if (len < route_count_at + 1u) {
        return false;
    }
    size_t m = p[route_count_at];
    return len == route_count_at + 1u + m * HELLO_ROUTE_LEN;
}

static bool echoes_old_self(const lmesh_node *node, const uint8_t *routes, size_t m)
{
    for (size_t k = 0; k < m; k++, routes += HELLO_ROUTE_LEN) {
        if (routes[0] == node->ident.id) {
            return lmesh_get16(routes + 1) != node->route.own_seqno;
        }
    }
    return false;
}

static bool lists(const uint8_t *routes, size_t m, lmesh_node_id dest)
{
    for (size_t k = 0; k < m; k++, routes += HELLO_ROUTE_LEN) {
        if (routes[0] == dest) {
            return true;
        }
    }
    return false;
}

static void drop_unlisted(lmesh_node *node, lmesh_neighbor *n, const uint8_t *routes, size_t m)
{
    for (size_t s = 0; s < LMESH_MAX_NODES; s++) {
        const lmesh_route *r = &node->route.table[s];
        if (r->used && n->adv[s].valid && r->dest != n->id && !lists(routes, m, r->dest)) {
            lmesh_route_withdraw(node, n, r->dest);
        }
    }
}

void lmesh_hello_rx(lmesh_node *node, const lmesh_frame_hdr *hdr, const uint8_t *payload, size_t len, int16_t rssi,
                    int8_t snr)
{
    if (!hdr || !well_formed(payload, len) || hdr->tx == LMESH_ID_NONE || hdr->tx == LMESH_ID_ALL) {
        node->stats.rx_malformed++;
        return;
    }
    lmesh_node_id tx = hdr->tx;
    lmesh_node_id self = node->ident.id;
    lmesh_neighbor *n = lmesh_neighbor_touch(node, tx, rssi, snr);
    if (!n) {
        return;
    }

    size_t n_count = payload[4];
    const uint8_t *p = payload + HELLO_FIXED_LEN - 1u;
    bool listed_us = false;
    uint8_t their_quality = 0;
    for (size_t i = 0; i < n_count; i++, p += HELLO_NEIGHBOR_LEN) {
        if (p[0] == self) {
            listed_us = true;
            their_quality = p[1];
        }
    }
    uint16_t their_seqno = lmesh_get16(payload + 1);
    bool replaced = lmesh_neighbor_restart_check(node, n, payload[0], their_seqno);
    lmesh_neighbor_hello_seen(node, n, payload[0], listed_us, their_quality);
    lmesh_neighbor_hello_timing(node, n, (payload[3] & LMESH_HELLO_PERIODIC) != 0);
    if ((payload[3] & LMESH_HELLO_PING) && (hdr->rx == LMESH_ID_ALL || hdr->rx == self)) {
        lmesh_hello_trigger(node);
        node->stats.rx_pings++;
        lmesh_event ev = {.type = LMESH_EV_PING_HEARD, .t_ms = node->now_ms};
        ev.u.neighbor.id = tx;
        ev.u.neighbor.rssi = rssi;
        ev.u.neighbor.snr = snr;
        lmesh_emit(node, &ev);
    }
    lmesh_route_update(node, n, tx, their_seqno, 0);

    size_t m = *p++;
    const uint8_t *routes = p;
    bool stale = echoes_old_self(node, routes, m);
    for (size_t k = 0; k < m; k++, p += HELLO_ROUTE_LEN) {
        if (p[0] == self || p[0] == tx || (stale && p[3] != LMESH_METRIC_INF)) {
            continue;
        }
        lmesh_route_update(node, n, p[0], lmesh_get16(p + 1), p[3]);
    }
    bool complete = (payload[3] & LMESH_HELLO_MORE) == 0 && m > 0 && routes[0] == tx;
    if (complete || replaced) {
        drop_unlisted(node, n, routes, m);
    }
}
