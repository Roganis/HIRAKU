// SPDX-License-Identifier: GPL-3.0-or-later
// The 16-segment ticker's text in the BI2A board's outputs (command 0152/0153, 0x30 bytes from the
// game): 9 characters at 0x17-0x1f, as the game gives them (docs/BIO2-BI2A.md, "Outputs"; the real
// board's own layout, the one host/bio2.cpp writes). bi2a.c puts them on the link's ticker, as the
// C02 cabinet's driver does (pc/ezusb_dev.c): the bytes as they are. Pure, so it's tested on the build
// machine (tests/pc/test_ticker.c).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { PC64_TICKER_AT = 0x17, PC64_TICKER_LEN = 9 };

// The ticker's 9 bytes out of the outputs `o` (`n` bytes long): 0 when the packet is too short to
// hold them (out left as it was)
static inline int pc64_ticker_from_outputs(const uint8_t *o, size_t n, char out[PC64_TICKER_LEN]) {
    if (!o || n < PC64_TICKER_AT + PC64_TICKER_LEN) return 0;
    memcpy(out, o + PC64_TICKER_AT, PC64_TICKER_LEN);
    return 1;
}

// The text for a log line: printable ASCII as it is, any other byte as \xNN (what the game sends
// beyond ASCII is seen); `said` holds 4 * 9 + 1 characters
static inline void pc64_ticker_said(const char t[PC64_TICKER_LEN], char said[4 * PC64_TICKER_LEN + 1]) {
    size_t k = 0;
    for (int i = 0; i < PC64_TICKER_LEN; i++) {
        const unsigned char c = (unsigned char)t[i];
        if (c >= 0x20 && c < 0x7f && c != '\\' && c != '"') said[k++] = (char)c;
        else k += (size_t)snprintf(said + k, 5, "\\x%02x", c);
    }
    said[k] = 0;
}
