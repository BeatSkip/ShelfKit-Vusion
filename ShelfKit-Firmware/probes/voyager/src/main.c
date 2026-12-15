/**
 * @file main.c
 * @brief ShelfKit hub on an RP2350: PC -> USB -> RP2350 -> CC2500 (2.4 GHz) + CC1101 (sub-GHz)
 *
 * One USB device with two serial ports (see cdc_io.h):
 *   port 0  a full ShelfKit hub on the CC2500 for the CC2510 tags (SES-imagotag G1): the host
 *           protocol of probes/galileo and probes/mariner, so ShelfKit-Server adds it as a hub pane
 *   port 1  a receive-only CC1101 sniffer for the Axsem fleet, to prove the CC1101 can hear
 *           the AX5043 before it gets a hub of its own (sniff.c)
 * Both run from one cooperative main loop; neither blocks for longer than one radio frame
 * (~2 ms), well inside the tags' 60 ms reply window.
 *
 * Wiring and every pin: include/hub_config.h. Debug text: UART0 (GP0 TX), 115200.
 */

#include <stdio.h>
#include "cdc_io.h"
#include "hardware/gpio.h"
#include "hub.h"
#include "hub_config.h"
#include "pico/stdlib.h"
#include "radio.h"
#include "sniff.h"
#include "tusb.h"

static struct radio cc2500;
static struct hub hub24;

static void led_set(bool on)
{
#if LED_PIN >= 0
    gpio_put(LED_PIN, LED_ACTIVE_HIGH ? on : !on);
#else
    (void)on;
#endif
}

int main(void)
{
    bool ok24, oksub;

    stdio_init_all();
#if LED_PIN >= 0
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
#endif
    led_set(true);                          /* lit while booting */
    tusb_init();

    cc2500_radio(&cc2500);
    ok24 = hub_init(&hub24, CDC_HUB24, &cc2500);
    oksub = sniff_init();
    printf("ShelfKit RP2350 hub: cc2500 %s, cc1101 %s\n", ok24 ? "ok" : "MISSING",
           oksub ? "ok" : "MISSING");
    led_set(false);

    for (;;) {
        uint32_t now;

        cdc_task();
        hub_task(&hub24);
        sniff_task();

        /* LED: short flash per tag poll; slow blink when the CC2500 did not answer */
        now = to_ms_since_boot(get_absolute_time());
        if (!ok24)
            led_set((now >> 9) & 1);
        else
            led_set(hub24.led_on && hub24.last_poll_ms &&
                    now - hub24.last_poll_ms < LED_PULSE_MS);
    }
}
