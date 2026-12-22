#pragma once
/* The luminance signature of FMV replacement packs (gpu_fmv_hd.h), in one place:
 * the pack builder and the runtime must compute the same bytes. */
#include <stddef.h>
#include <stdint.h>

/* A 15-bit VRAM pixel as the 0xAARRGGBB value signatures are computed from. */
static inline uint32_t fmv_hd_expand15(uint16_t p, uint32_t alpha) {
    const uint32_t r = p & 31u, g = (p >> 5) & 31u, b = (p >> 10) & 31u;
    return alpha << 24 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

/* Mean luminance of each cell of an sw x sh grid over the w x h rectangle at
 * (x0, y0). With need_owned, a pixel whose alpha is 0 is not a movie pixel and
 * there is no signature: returns 0. */
static inline int fmv_hd_signature(const uint32_t *bgra, int src_w, int x0, int y0, int w, int h,
                                   int sw, int sh, int need_owned, uint8_t *out) {
    for (int gy = 0; gy < sh; ++gy) {
        const int ya = y0 + gy * h / sh, yb = y0 + (gy + 1) * h / sh;
        for (int gx = 0; gx < sw; ++gx) {
            const int xa = x0 + gx * w / sw, xb = x0 + (gx + 1) * w / sw;
            uint64_t sum = 0;
            uint32_t n = 0;
            for (int y = ya; y < yb; ++y)
                for (int x = xa; x < xb; ++x) {
                    const uint32_t p = bgra[(size_t)y * src_w + x];
                    if (need_owned && !(p >> 24)) return 0;
                    const uint32_t r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                    sum += (r * 77 + g * 150 + b * 29) >> 8;
                    ++n;
                }
            out[gy * sw + gx] = (uint8_t)(n ? sum / n : 0);
        }
    }
    return 1;
}
