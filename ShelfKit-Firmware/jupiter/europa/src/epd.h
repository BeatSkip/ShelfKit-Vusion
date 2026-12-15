/**
 * @file epd.h
 * @brief Minimal driver for the SES-Imagotag e-paper display
 *
 * Display: Good Display GDEW026Z39 (2.6", native 296x152, black/white/red)
 * with the IL0373 controller, driven **rotated** as 152 wide x 296 tall -
 * exactly how the stock imagotag firmware drives the tag.
 * (GDEW0213Z16 2.13" panels: change EPD_W/EPD_H and the epd_init() TRES
 * bytes accordingly.)
 *
 * Wiring (this board, see documentation/signal-list.md):
 *   PA0 = D/C      (0 = command, 1 = data)
 *   PA1 = CS       (active low)
 *   PB2 = BUSY     (input; LOW = busy on these tags - see epd.c)
 *   PB5 = RST      (active low; NOTE: shared with the UART RX function -
 *                   UART0 must be off while the panel is driven)
 *   SPI: PC1 = SCK, PC2 = MOSI (see spi.h)
 *
 * Framebuffer format (BWR, one bit per pixel per plane):
 *   black/white plane: 0 = black ink, 1 = white
 *   red plane:         0 = red ink,   1 = white
 *   one byte holds 8 horizontal pixels, MSB = leftmost pixel:
 *   byte index = (y * EPD_W + x) / 8, bit = 0x80 >> (x & 7)
 *
 * Sizes: 5624 bytes per plane. Both planes together (11.2 KB) exceed the
 * 8 KB XRAM, so stream the frame in two steps with epd_upload() (see
 * epd_display()); a static image can live in CODE (const) memory instead.
 */

#ifndef EPD_DRIVER_H
#define EPD_DRIVER_H

#include <ax8052f143.h>
#include <libmftypes.h>

/* ── Panel selection ──────────────────────────────────────────────────── */
#define EPD_W   152     /* portrait: 152 wide ...            */
#define EPD_H   296     /* ... x 296 tall (rotated 296x152)  */

/* Bytes per monochrome plane: round up (W*H/8). 32-bit math: W*H does
 * not fit SDCC's 16-bit int. */
#define EPD_PLANE_BYTES  ((uint16_t)(((uint32_t)EPD_W * EPD_H + 7u) / 8u))

/* ── API ──────────────────────────────────────────────────────────────── */
/* Reset the panel, run the full IL0373 init sequence (OTP LUT), clear to
 * white. Requires spi_init() to have been called first. */
void epd_init(void);

/* Everything epd_init() does except the final clear-to-white refresh. */
void epd_open(void);

/* Stream a plane in pieces: epd_stream_begin(0x10 or 0x13) selects the plane,
 * then any number of epd_stream_write() calls append bytes to it. */
void epd_stream_begin(uint8_t cmd);
void epd_stream_write(const uint8_t __xdata *data, uint8_t len);

/* Put the panel into deep sleep (minimal power). */
void epd_sleep(void);
void epd_boot_sleep(void);   /* deep sleep for a never-opened panel (boot) */

/* Fill the whole screen with constant plane values and refresh.
 * 0x00 = ink, 0xFF = white, so epd_clear(0xFF, 0xFF) = all white.
 * No framebuffer needed. */
void epd_clear(uint8_t bw_byte, uint8_t red_byte);

/* Send one data command (IL0373 0x10 = black/white plane, 0x13 = red
 * plane) followed by len image bytes. CS is handled internally. Use this
 * to stream a frame in two halves while reusing one buffer:
 *
 *   fill buf with black/white data;  epd_upload(0x10, buf, EPD_PLANE_BYTES);
 *   refill buf with red data;       epd_upload(0x13, buf, EPD_PLANE_BYTES);
 *   epd_refresh();
 */
void epd_upload(uint8_t cmd, const uint8_t *plane, uint16_t len);

/* ── BUSY result codes (see epd_cmd_wait in epd.c) ────────────────────── */
/* Whatever a command that makes the panel busy reported. A refresh that does
 * not reach EPD_BUSY_DONE did not happen, no matter what the panel was sent:
 * EPD_BUSY_NONE in particular means the IL0373 never reacted at all (no supply,
 * no reset, wrong pin) - that is a wiring/power fault, not a timing one. */
#define EPD_BUSY_NONE       0   /* BUSY never left idle: nothing happened */
#define EPD_BUSY_DONE       1   /* BUSY pulsed and came back: command ran  */
#define EPD_BUSY_TIMEOUT    2   /* still busy when the wait ran out         */

/* Start a screen refresh (IL0373 0x12) and wait for BUSY to clear. Returns an
 * EPD_BUSY_* code; only EPD_BUSY_DONE means the image is on the glass. */
uint8_t epd_refresh(void);

/* The same refresh without the wait: epd_refresh_begin() sends 0x12 and notes the idle
 * level of BUSY, epd_busy_active() then says whether the waveform is running. The caller
 * polls it from a timer, so the MCU can sleep for the 12-15 s instead of spinning. */
void epd_refresh_begin(void);
uint8_t epd_busy_active(void);

/* Convenience: upload both planes and refresh. Both buffers must exist
 * at the same time - on this panel use epd_upload() twice instead. */
void epd_display(const uint8_t *bw_plane, const uint8_t *red_plane);

/* ── Pixel helpers (operate on a plane buffer) ────────────────────────── */
/* Opt-in: define EPD_PIXEL_HELPERS before including this header. Even when
 * unused, every file that includes them gets 12 bytes of internal RAM for
 * their parameters, and the tag has none to spare. */
#ifdef EPD_PIXEL_HELPERS
/* Mark a pixel with ink (black in the BW plane, red in the red plane). */
static inline void epd_plane_ink(uint8_t *plane, uint16_t x, uint16_t y)
{
    plane[((uint16_t)y * EPD_W + x) >> 3] &= (uint8_t)~(0x80 >> (x & 7));
}

/* Clear a pixel to white. */
static inline void epd_plane_white(uint8_t *plane, uint16_t x, uint16_t y)
{
    plane[((uint16_t)y * EPD_W + x) >> 3] |= (uint8_t)(0x80 >> (x & 7));
}

/* Returns 1 if the pixel is ink, 0 if white. */
static inline uint8_t epd_plane_get(const uint8_t *plane, uint16_t x, uint16_t y)
{
    return (plane[((uint16_t)y * EPD_W + x) >> 3] & (uint8_t)(0x80 >> (x & 7))) ? 0 : 1;
}
#endif /* EPD_PIXEL_HELPERS */

#endif /* EPD_DRIVER_H */
