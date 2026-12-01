/* Unpadded base64url encode and decode (RFC 4648 Section 5). */
#include "base64url.h"

static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

size_t base64url_encode(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0;
    size_t i = 0;
    for (; i + 2u < n; i += 3u) {
        uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1u] << 8 | in[i + 2u];
        out[o++] = chars[v >> 18 & 63u];
        out[o++] = chars[v >> 12 & 63u];
        out[o++] = chars[v >> 6 & 63u];
        out[o++] = chars[v & 63u];
    }
    if (n - i == 1u) {
        uint32_t v = (uint32_t)in[i] << 16;
        out[o++] = chars[v >> 18 & 63u];
        out[o++] = chars[v >> 12 & 63u];
    } else if (n - i == 2u) {
        uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1u] << 8;
        out[o++] = chars[v >> 18 & 63u];
        out[o++] = chars[v >> 12 & 63u];
        out[o++] = chars[v >> 6 & 63u];
    }
    return o;
}

static int value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '-') {
        return 62;
    }
    if (c == '_') {
        return 63;
    }
    return -1;
}

size_t base64url_decode(const char *in, size_t n, uint8_t *out, size_t max)
{
    if (n % 4u == 1u || n * 3u / 4u > max) {
        return 0;
    }
    uint32_t acc = 0;
    unsigned bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        int v = value(in[i]);
        if (v < 0) {
            return 0;
        }
        acc = acc << 6 | (uint32_t)v;
        bits += 6u;
        if (bits >= 8u) {
            bits -= 8u;
            out[o++] = (uint8_t)(acc >> bits);
        }
    }
    return (acc & ((1u << bits) - 1u)) == 0 ? o : 0;
}
