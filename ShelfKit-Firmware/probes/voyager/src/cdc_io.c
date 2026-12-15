/**
 * @file cdc_io.c
 * @brief The two USB serial ports, see cdc_io.h
 */

#include <stdio.h>
#include <string.h>
#include "cdc_io.h"
#include "pico/bootrom.h"
#include "pico/time.h"
#include "tusb.h"

static bool dtr_was[CFG_TUD_CDC];
static bool opened[CFG_TUD_CDC];

void cdc_task(void)
{
    uint8_t i;

    tud_task();
    for (i = 0; i < CFG_TUD_CDC; i++) {
        bool d = tud_cdc_n_connected(i);

        opened[i] = d && !dtr_was[i];
        dtr_was[i] = d;
    }
}

bool cdc_connected(uint8_t itf)
{
    return tud_cdc_n_connected(itf);
}

bool cdc_opened(uint8_t itf)
{
    return opened[itf];
}

int cdc_getc(uint8_t itf)
{
    uint8_t c;

    if (!tud_cdc_n_available(itf))
        return -1;
    return tud_cdc_n_read(itf, &c, 1) == 1 ? c : -1;
}

void cdc_write(uint8_t itf, const char *s, unsigned n)
{
    absolute_time_t until = make_timeout_time_ms(100);

    while (n && tud_cdc_n_connected(itf)) {
        uint32_t room = tud_cdc_n_write_available(itf);

        if (room == 0) {
            /* the host is not reading: give up rather than stall the radios for good */
            if (time_reached(until))
                break;
            tud_cdc_n_write_flush(itf);
            tud_task();
            continue;
        }
        if (room > n)
            room = n;
        tud_cdc_n_write(itf, s, room);
        s += room;
        n -= room;
        until = make_timeout_time_ms(100);
    }
    tud_cdc_n_write_flush(itf);
}

void cdc_puts(uint8_t itf, const char *s)
{
    cdc_write(itf, s, (unsigned)strlen(s));
}

void cdc_printf(uint8_t itf, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if ((unsigned)n >= sizeof(buf))
        n = sizeof(buf) - 1;
    cdc_write(itf, buf, (unsigned)n);
}

/* 1200 bps touch: reboot into the RP2350 USB bootloader (drag-and-drop UF2 / picotool) */
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding)
{
    (void)itf;
    if (coding->bit_rate == 1200)
        rom_reset_usb_boot(0, 0);
}
