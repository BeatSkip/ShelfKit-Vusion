/**
 * @file eco_rx.h
 * @brief Multi-colour ECO (chain code) decoder for Ganymede 480x800 BWRY
 *
 * Implements the full multi-colour ECO scheme of Kim, Kim & Cho, "Image Compression
 * Using Chain Coding for Electronic Shelf Labels (ESL) Systems", IEEE Access 9 (2021)
 * 8497-8508 (Documentation/ECO-ESL-ImageCompression.pdf), matching
 * ShelfKit-Server/shelfkit/eco.py and jupiter/europa/src/eco_rx.c.
 *
 * Supports BOTH:
 *   1. Native multi-colour ECO file (Fig. 6, ColorPaletteSize = N >= 1, up to
 *      ECO_MAX_COLOURS = 7 non-white colours, white implicit default) carried on
 *      plane 0 (SM_PLANE_BW). For Ganymede 4-colour BWRY, N = 3 with palette
 *      order [0=Black, 1=Red, 2=Yellow] (matching Table 3 and SM_PLANE_*).
 *   2. Per-plane monochrome ECO files (ColorPaletteSize = 1) sent separately on
 *      SM_PLANE_BW (0), SM_PLANE_RED (1), SM_PLANE_YELLOW (2), for compatibility
 *      with Europa's per-plane framing.
 */

#ifndef ECO_RX_H
#define ECO_RX_H

#include <stdint.h>
#include <stdbool.h>

#define ECO_MAX_COLOURS     7u          /* up to 8-colour palette (white + 7 inks) */
#define ECO_POOL_SIZE       16384u      /* compressed bitstream buffer in RAM */

/* Resets the shared pool and colour descriptors (call on SM_OP_IMG_BEGIN). */
void eco_reset(void);

/* Appends a ZCHUNK payload at `offset` for `plane` (0..ECO_MAX_COLOURS-1).
 * Chunks for a stream must arrive in order, one stream at a time. */
bool eco_chunk(uint8_t plane, uint16_t offset, const uint8_t *data, uint8_t len);

/* Marks `plane` complete at `total_len` bytes and validates its 480x800 ECO header.
 * When plane == 0 carries a native multi-colour ECO file (ColorPaletteSize = N > 1),
 * all N colour descriptors are parsed out of that single file. */
bool eco_end_plane(uint8_t plane, uint16_t total_len);

/* Returns true if at least one valid ECO colour stream has been accepted. */
bool eco_has_planes(void);

/** Whether a plane since eco_reset() was refused because it is not 480 x 800. */
bool eco_wrong_size(void);

/* Decodes all received ECO colour channels in 16-row bands into 2bpp BWRY and
 * streams all 96,000 bytes via epd_stream_write(). Caller must have already
 * called epd_stream_begin(). */
bool eco_decode_bwry(void);

#endif /* ECO_RX_H */
