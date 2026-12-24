#pragma once
/* psx_str_video -- PS1 streamed video (.STR) outside the running game: the
 * sector headers Sony's streaming library uses, and the BS bitstream (versions
 * 1, 2 and 3) as the run-level words the guest's own DecDCTvlc hands to the
 * MDEC. The MDEC itself is the runtime's (mdec.c), so a frame decoded here has
 * exactly the pixels the game uploads. Layouts: psx-spx, "CDROM File Video
 * Streaming" and "MDEC Decompression". */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSX_STR_HEADER_BYTES  32
#define PSX_STR_PAYLOAD_BYTES 2016   /* bitstream bytes per 2048-byte sector */

typedef struct PsxStrSector {
    uint32_t chunk, chunks;     /* this sector's place in its frame */
    uint32_t frame;             /* frame number in the stream */
    uint32_t bytes;             /* bitstream bytes of the whole frame */
    uint32_t w, h;
} PsxStrSector;

/* Reads a sector's 2048 data bytes; 0 when it is not a video sector. */
int psx_str_parse(const uint8_t *data, PsxStrSector *out);

/* Decodes one frame's bitstream into MDEC run-level halfwords for the w x h
 * picture (rounded up to whole macroblocks), padded with 0xFE00 to whole
 * 32-word blocks. Returns the halfword count, or 0 with *why set. */
size_t psx_bs_to_runlevel(const uint8_t *bs, size_t len, uint32_t w, uint32_t h,
                          uint16_t *out, size_t cap, const char **why);

/* Loads the MDEC with the standard quantisation and IDCT tables. */
void psx_str_mdec_setup(void);

/* Runs the run-level words through the MDEC in 15-bit mode into rgb555, a
 * w x h picture (both rounded up to 16 by the caller). Returns 1 on success. */
int psx_str_decode15(const uint16_t *runlevel, size_t halfwords,
                     uint32_t w, uint32_t h, uint16_t *rgb555);
/* The same picture in the MDEC's 24-bit mode, as R, G, B bytes. */
int psx_str_decode24(const uint16_t *runlevel, size_t halfwords,
                     uint32_t w, uint32_t h, uint8_t *rgb);

#ifdef __cplusplus
}
#endif
