/* Build-time check of the network key. A CMAC build stops if the key is the one published with the source, which
 * authenticates nothing, or does not have 16 bytes, where C would fill the rest with zeros. CRC-32 builds do not use a key. */
#ifndef KEY_CHECK_H
#define KEY_CHECK_H

#include <stdint.h>

#include "node_config.h"

#if LMESH_TAG_CMAC
#ifndef __OPTIMIZE__
#error "A CMAC build needs optimization (-Og or higher): the check for the published key relies on it"
#endif

_Static_assert(sizeof((const uint8_t[])NETWORK_KEY) == 16, "NETWORK_KEY must have 16 bytes");

/* Never defined: the call below disappears when the compiler sees that the keys differ, and is an error when it stays. */
void network_key_is_published(void) __attribute__((error("NETWORK_KEY is the key published with the source")));
#endif

static inline void check_network_key(void)
{
#if LMESH_TAG_CMAC
    static const uint8_t key[] = NETWORK_KEY;
    static const uint8_t pub[] = NETWORK_KEY_PUBLISHED;
#define SAME4(i) (key[i] == pub[i] && key[(i) + 1] == pub[(i) + 1] && key[(i) + 2] == pub[(i) + 2] && key[(i) + 3] == pub[(i) + 3])
    if (SAME4(0) && SAME4(4) && SAME4(8) && SAME4(12)) {
        network_key_is_published();
    }
#undef SAME4
#endif
}

#endif
