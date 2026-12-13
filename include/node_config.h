/* Node identity for bring-up, set per board with -D flags (see README). Flash provisioning replaces this later. */
#ifndef NODE_CONFIG_H
#define NODE_CONFIG_H

/* 1 to 254, unique within the network */
#ifndef NODE_ID
#define NODE_ID 1
#endif

#ifndef NETWORK_ID
#define NETWORK_ID 1
#endif

/* 16-byte AES-CMAC key shared by every node; authentication only, nothing is encrypted (Part 97). The network's own key
 * goes in include/network_key.h, which git ignores, as #define NETWORK_KEY {0x.., ...}. The key below is published with
 * the source, so it authenticates nothing: it serves CRC-32 builds, which do not use a key, and a CMAC build refuses it. */
#include "lmesh/lmesh_config.h"
#if !defined(NETWORK_KEY) && defined(__has_include)
#if __has_include("network_key.h")
#include "network_key.h"
#endif
#endif
#define NETWORK_KEY_PUBLISHED \
    {0x4c, 0x75, 0x6e, 0x61, 0x72, 0x2d, 0x4c, 0x69, 0x6e, 0x6b, 0x20, 0x62, 0x65, 0x6e, 0x63, 0x68}
#ifndef NETWORK_KEY
#if LMESH_TAG_CMAC
#error "A CMAC build needs its own network key: define NETWORK_KEY in include/network_key.h (see README)"
#endif
#define NETWORK_KEY NETWORK_KEY_PUBLISHED
#endif

/* Callsign sent in every status frame; required for Part 97 operation, at most 8 characters */
#ifndef STATION_ID
#define STATION_ID ""
#endif

#endif
