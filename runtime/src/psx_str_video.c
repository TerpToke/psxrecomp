/* psx_str_video.c -- PS1 streamed video decoding for tools (see psx_str_video.h). */
#include "psx_str_video.h"
#include "mdec.h"

#include <string.h>

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

int psx_str_parse(const uint8_t *data, PsxStrSector *out) {
    if (le16(data) != 0x0160u || le16(data + 2) != 0x8001u) return 0;
    out->chunk = le16(data + 4);
    out->chunks = le16(data + 6);
    out->frame = le32(data + 8);
    out->bytes = le32(data + 12);
    out->w = le16(data + 16);
    out->h = le16(data + 18);
    return out->chunks != 0 && out->chunk < out->chunks &&
           out->w != 0 && out->w <= 1024 && out->h != 0 && out->h <= 512;
}

/* ---- BS bitstream -------------------------------------------------------- */

typedef struct Bits {
    const uint8_t *p;
    size_t bits, at;
} Bits;

/* The stream is 16-bit little-endian words, each read from its top bit down.
 * Past its end it reads as zeros, which no code accepts. */
static uint32_t peek(const Bits *b, unsigned n) {
    uint64_t v = 0;
    const size_t word = b->at >> 4;
    for (size_t i = 0; i < 3; ++i) {
        const size_t k = word + i;
        v = v << 16 | (k * 16 < b->bits ? le16(b->p + k * 2) : 0u);
    }
    return (uint32_t)(v >> (48 - (b->at & 15) - n)) & ((1u << n) - 1u);
}
static uint32_t take(Bits *b, unsigned n) {
    const uint32_t v = peek(b, n);
    b->at += n;
    return v;
}

/* MPEG-1 DCT coefficients (ISO/IEC 11172-2 table B.14, without the
 * first-coefficient form): code, its length without the sign bit, run, level. */
static const struct { uint16_t code; uint8_t len, run, level; } k_ac[] = {
    {0x3,2,0,1}, {0x4,4,0,2}, {0x5,5,0,3}, {0x6,7,0,4}, {0x26,8,0,5}, {0x21,8,0,6},
    {0xa,10,0,7}, {0x1d,12,0,8}, {0x18,12,0,9}, {0x13,12,0,10}, {0x10,12,0,11}, {0x1a,13,0,12},
    {0x19,13,0,13}, {0x18,13,0,14}, {0x17,13,0,15}, {0x1f,14,0,16}, {0x1e,14,0,17}, {0x1d,14,0,18},
    {0x1c,14,0,19}, {0x1b,14,0,20}, {0x1a,14,0,21}, {0x19,14,0,22}, {0x18,14,0,23}, {0x17,14,0,24},
    {0x16,14,0,25}, {0x15,14,0,26}, {0x14,14,0,27}, {0x13,14,0,28}, {0x12,14,0,29}, {0x11,14,0,30},
    {0x10,14,0,31}, {0x18,15,0,32}, {0x17,15,0,33}, {0x16,15,0,34}, {0x15,15,0,35}, {0x14,15,0,36},
    {0x13,15,0,37}, {0x12,15,0,38}, {0x11,15,0,39}, {0x10,15,0,40}, {0x3,3,1,1}, {0x6,6,1,2},
    {0x25,8,1,3}, {0xc,10,1,4}, {0x1b,12,1,5}, {0x16,13,1,6}, {0x15,13,1,7}, {0x1f,15,1,8},
    {0x1e,15,1,9}, {0x1d,15,1,10}, {0x1c,15,1,11}, {0x1b,15,1,12}, {0x1a,15,1,13}, {0x19,15,1,14},
    {0x13,16,1,15}, {0x12,16,1,16}, {0x11,16,1,17}, {0x10,16,1,18}, {0x5,4,2,1}, {0x4,7,2,2},
    {0xb,10,2,3}, {0x14,12,2,4}, {0x14,13,2,5}, {0x7,5,3,1}, {0x24,8,3,2}, {0x1c,12,3,3},
    {0x13,13,3,4}, {0x6,5,4,1}, {0xf,10,4,2}, {0x12,12,4,3}, {0x7,6,5,1}, {0x9,10,5,2},
    {0x12,13,5,3}, {0x5,6,6,1}, {0x1e,12,6,2}, {0x14,16,6,3}, {0x4,6,7,1}, {0x15,12,7,2},
    {0x7,7,8,1}, {0x11,12,8,2}, {0x5,7,9,1}, {0x11,13,9,2}, {0x27,8,10,1}, {0x10,13,10,2},
    {0x23,8,11,1}, {0x1a,16,11,2}, {0x22,8,12,1}, {0x19,16,12,2}, {0x20,8,13,1}, {0x18,16,13,2},
    {0xe,10,14,1}, {0x17,16,14,2}, {0xd,10,15,1}, {0x16,16,15,2}, {0x8,10,16,1}, {0x15,16,16,2},
    {0x1f,12,17,1}, {0x1a,12,18,1}, {0x19,12,19,1}, {0x17,12,20,1}, {0x16,12,21,1}, {0x1f,13,22,1},
    {0x1e,13,23,1}, {0x1d,13,24,1}, {0x1c,13,25,1}, {0x1b,13,26,1}, {0x1f,16,27,1}, {0x1e,16,28,1},
    {0x1d,16,29,1}, {0x1c,16,30,1}, {0x1b,16,31,1},
};

/* The code that starts each 16-bit window: index into k_ac + 1, 0 for none. */
static uint8_t s_ac_at[1u << 16];
static int s_ac_ready;
static void build_ac(void) {
    if (s_ac_ready) return;
    for (size_t i = 0; i < sizeof k_ac / sizeof k_ac[0]; ++i) {
        const unsigned spare = 16u - k_ac[i].len;
        memset(s_ac_at + ((uint32_t)k_ac[i].code << spare), (int)(i + 1), (size_t)1 << spare);
    }
    s_ac_ready = 1;
}

/* Version 3 codes each DC as a difference: the bit length of the difference
 * (tables B.12 luma, B.13 chroma), then its bits. */
static int dc_difference(Bits *b, int luma, int *diff) {
    unsigned size;
    if (luma) {
        const uint32_t v = peek(b, 3);
        if (v < 2)       { size = 1; b->at += 2; }
        else if (v < 4)  { size = 2; b->at += 2; }
        else if (v == 4) { size = 0; b->at += 3; }
        else if (v == 5) { size = 3; b->at += 3; }
        else if (v == 6) { size = 4; b->at += 3; }
        else {
            b->at += 3;
            for (size = 5; size < 9 && take(b, 1); ++size) {}
            if (size > 8) return 0;
        }
    } else {
        const uint32_t v = take(b, 2);
        size = v;
        if (v == 3) {
            for (size = 3; size < 9 && take(b, 1); ++size) {}
            if (size > 8) return 0;
        }
    }
    if (!size) { *diff = 0; return 1; }
    const int bits = (int)take(b, size);
    *diff = (bits >> (size - 1)) ? bits : bits - (1 << size) + 1;
    return 1;
}

size_t psx_bs_to_runlevel(const uint8_t *bs, size_t len, uint32_t w, uint32_t h,
                          uint16_t *out, size_t cap, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    *why = NULL;
    build_ac();
    if (len < 8) { *why = "bitstream too short"; return 0; }
    const uint32_t qscale = le16(bs + 4), version = le16(bs + 6);
    if (le16(bs + 2) != 0x3800u || qscale == 0 || qscale > 63) {
        *why = "not a BS bitstream"; return 0;
    }
    if (version < 1 || version > 3) { *why = "unknown BS version"; return 0; }
    Bits b = { bs + 8, (len - 8) / 2 * 16, 0 };
    const size_t blocks = (size_t)((w + 15) / 16) * ((h + 15) / 16) * 6;
    int last_dc[3] = { 0, 0, 0 };           /* Cr, Cb, Y */
    size_t n = 0;
    for (size_t i = 0; i < blocks; ++i) {
        const unsigned kind = i % 6 < 2 ? (unsigned)(i % 6) : 2u;
        uint32_t dc;
        if (version == 3) {
            int diff;
            if (!dc_difference(&b, kind == 2, &diff)) { *why = "bad DC code"; return 0; }
            last_dc[kind] += diff * 4;
            dc = (uint32_t)last_dc[kind] & 0x3FFu;
        } else {
            dc = take(&b, 10);
        }
        if (n + 65 > cap) { *why = "frame does not fit"; return 0; }
        out[n++] = (uint16_t)(qscale << 10 | dc);
        for (unsigned k = 0;;) {
            if (b.at >= b.bits) { *why = "bitstream ends early"; return 0; }
            if (peek(&b, 2) == 2) { b.at += 2; break; }        /* end of block */
            uint32_t run, level;
            if (peek(&b, 6) == 1) {                            /* escape */
                b.at += 6;
                run = take(&b, 6);
                level = take(&b, 10);
            } else {
                const unsigned at = s_ac_at[peek(&b, 16)];
                if (!at) { *why = "bad AC code"; return 0; }
                b.at += k_ac[at - 1].len;
                run = k_ac[at - 1].run;
                level = k_ac[at - 1].level;
                if (take(&b, 1)) level = (0u - level) & 0x3FFu;
            }
            k += run + 1;
            if (k > 63) { *why = "block overruns"; return 0; }
            out[n++] = (uint16_t)(run << 10 | level);
        }
        out[n++] = 0xFE00u;
    }
    while (n % 64) {
        if (n >= cap) { *why = "frame does not fit"; return 0; }
        out[n++] = 0xFE00u;
    }
    return n;
}

/* ---- MDEC ---------------------------------------------------------------- */

/* The standard quantisation table, in the zigzag order the MDEC loads. */
static const uint8_t k_quant[64] = {
     2, 16, 16, 19, 16, 19, 22, 22, 22, 22, 22, 22, 26, 24, 26, 27,
    27, 27, 26, 26, 26, 26, 27, 27, 27, 29, 29, 29, 34, 34, 34, 29,
    29, 29, 27, 27, 29, 29, 32, 32, 34, 34, 37, 38, 37, 35, 35, 34,
    35, 38, 38, 40, 40, 40, 48, 48, 46, 46, 56, 56, 58, 69, 69, 83 };

void psx_str_mdec_setup(void) {
    /* floor(32768 cos(k pi/16)); a negative term is floored too. */
    static const int k_cos[8] = { 32768, 32138, 30273, 27245, 23170, 18204, 12539, 6392 };
    uint32_t words[32];
    uint8_t quant[128];
    int16_t scale[64];
    mdec_init();
    mdec_write(0x1F801824u, 0x80000000u);
    mdec_write(0x1F801824u, 0x60000000u);
    memcpy(quant, k_quant, 64);
    memcpy(quant + 64, k_quant, 64);
    memcpy(words, quant, sizeof quant);
    mdec_dma_write_word(0x40000001u);
    mdec_dma_write_words(words, 32);
    for (int u = 0; u < 8; ++u)
        for (int x = 0; x < 8; ++x) {
            int k = u ? (2 * x + 1) * u % 32 : 4;
            if (k > 16) k = 32 - k;
            scale[u * 8 + x] = (int16_t)(k < 8 ? k_cos[k] : -k_cos[16 - k] - 1);
        }
    memcpy(words, scale, sizeof scale);
    mdec_dma_write_word(0x60000000u);
    mdec_dma_write_words(words, 32);
}

/* Decodes into tightly packed rows of `px` bytes per pixel (2 or 3). */
static int decode(uint32_t command, const uint16_t *runlevel, size_t halfwords,
                  uint32_t w, uint32_t h, uint32_t px, uint8_t *out) {
    if (w % 16 || h % 16 || halfwords % 2 || halfwords / 2 > 0xFFFFu) return 0;
    mdec_dma_write_word(command | (uint32_t)(halfwords / 2));
    for (size_t i = 0; i < halfwords; i += 2)
        mdec_dma_write_word((uint32_t)runlevel[i] | (uint32_t)runlevel[i + 1] << 16);
    /* Macroblocks run down each column of the picture, then across. */
    const uint32_t words = 64 * px;
    int ok = 1;
    for (uint32_t mx = 0; mx < w && ok; mx += 16)
        for (uint32_t my = 0; my < h; my += 16) {
            uint32_t mb[192];
            if (mdec_dma_read_words(mb, words) != words) { ok = 0; break; }
            for (uint32_t y = 0; y < 16; ++y)
                memcpy(out + ((size_t)(my + y) * w + mx) * px,
                       (const uint8_t *)mb + y * 16 * px, 16 * px);
        }
    uint32_t rest[64];
    while (mdec_dma_read_ready()) (void)mdec_dma_read_words(rest, 64);
    return ok;
}

/* Decode commands with bit 15 clear: what DecDCTin sends for modes 0 and 1. */
int psx_str_decode15(const uint16_t *runlevel, size_t halfwords,
                     uint32_t w, uint32_t h, uint16_t *rgb555) {
    return decode(0x38000000u, runlevel, halfwords, w, h, 2, (uint8_t *)rgb555);
}

int psx_str_decode24(const uint16_t *runlevel, size_t halfwords,
                     uint32_t w, uint32_t h, uint8_t *rgb) {
    return decode(0x30000000u, runlevel, halfwords, w, h, 3, rgb);
}
