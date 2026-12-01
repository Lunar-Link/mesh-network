/* Unpadded base64url, for radios whose payloads must be ASCII text (the REYAX modules and their on-air framing). */
#ifndef BASE64URL_H
#define BASE64URL_H

#include <stddef.h>
#include <stdint.h>

#define BASE64URL_LEN(n) (((n) * 4u + 2u) / 3u)

/* Writes BASE64URL_LEN(n) characters, no terminator; returns that count. */
size_t base64url_encode(const uint8_t *in, size_t n, char *out);
/* Returns the decoded length, or 0 if the text is not valid unpadded base64url or does not fit in max bytes. */
size_t base64url_decode(const char *in, size_t n, uint8_t *out, size_t max);

#endif
