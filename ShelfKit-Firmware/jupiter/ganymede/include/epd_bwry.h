/**
 * @file epd_bwry.h
 * @brief Pervasive Displays E2741QS0B3 7.4" BWRY Medium e-paper driver (Ganymede)
 *
 * Native scan is 480 x 800, 2 bits per pixel (MSB first):
 *   0 = black, 1 = white, 2 = yellow, 3 = red.
 * Total frame size: 480 * 800 / 4 = 96,000 bytes.
 */

#ifndef EPD_BWRY_H
#define EPD_BWRY_H

#include <stdint.h>
#include <stdbool.h>

#define EPD_COL_BLACK   0u
#define EPD_COL_WHITE   1u
#define EPD_COL_YELLOW  2u
#define EPD_COL_RED     3u

#define EPD_OTP_SIZE    112u

struct epd_info {
    uint16_t chip_id;                   /* expected 0x0D04 */
    uint8_t  otp_bank;                  /* 0 or 1, 0xFF = failed */
    uint8_t  otp_valid;                 /* 1 if OTP check byte 0xA5 matched */
    uint8_t  tres[4];                   /* otp[19..22]: panel resolution registers */
    uint32_t pon_ms;                    /* DC/DC power-on busy wait time */
    uint32_t refresh_ms;                /* full refresh busy wait time (~22000 ms) */
    uint8_t  refresh_ok;                /* 1 if PON + refresh both completed before timeout */
};

/* Callback that fills one 120-byte native scanline (480 pixels, 2bpp MSB first)
 * for row y in 0..799. */
typedef void (*epd_row_fn)(uint16_t y, uint8_t row[120]);

/* Powers on the panel, reads Chip ID and 112-byte OTP, then powers off cleanly.
 * No DC/DC high-voltage boost or refresh is performed. */
bool epd_probe_otp(struct epd_info *out);

/* Powers on, reads OTP (if not already cached), streams 800 scanlines from `gen_row`,
 * refreshes the display (~22 s), runs the DC/DC shutdown sequence, and cuts panel power. */
bool epd_refresh_stream(epd_row_fn gen_row, int8_t temp_c, struct epd_info *out);

/* Convenience hardware test pattern: 4-colour BWRY bars + border + checkerboard strip. */
bool epd_draw_test_pattern(int8_t temp_c, struct epd_info *out);

/* Streaming API for ShelfLink image reception (uncompressed 2bpp or ECO-decoded bands):
 *   epd_stream_begin()  powers on, reads OTP if needed, replays init, sends 0x10 with CS held low
 *   epd_stream_write()  pushes 2bpp bytes over USART0 (total 96,000 bytes)
 *   epd_stream_end()    releases CS, runs PON + 20 s refresh + DC/DC shutdown + power off
 *   epd_stream_abort()  releases CS and powers off safely without refreshing */
bool epd_stream_begin(int8_t temp_c, struct epd_info *out);
void epd_stream_write(const uint8_t *data, uint32_t len);
bool epd_stream_end(struct epd_info *out);
void epd_stream_abort(void);

#endif /* EPD_BWRY_H */
