/**
 * @file fw_rx.c
 * @brief Firmware receiver, see fw_rx.h and Documentation/ota-update.md
 *
 * The tag is the only part that knows the SPI flash layout (shelfota.h) and the
 * CRC; the bootloader merely re-checks them before it programs the application.
 *
 * BEGIN erases the header sector (dropping any previous, unconsumed update) and
 * every sector the image will need, so no chunk ever has to erase. That erase
 * happens inside BEGIN, i.e. right after the link layer acknowledged that frame,
 * which is why the host waits a moment before the first chunk.
 *
 * END commits only if every byte arrived and the CRC matches: the header - magic
 * included - is written last, in one 16-byte page program. A transfer that is
 * interrupted anywhere leaves no magic behind, so the bootloader keeps booting
 * the application that is still in flash.
 *
 * There is no data buffer: chunks are written straight through to the flash and
 * folded into the CRC as they arrive.
 *
 * END also commits only an image built for this board: its bytes must contain the board
 * marker of shelfboard.h ('S' 'K' 'B' 'D', id, id ^ 0xFF) with this tag's SHELF_BOARD_ID.
 * The marker is matched in the bytes themselves, as they arrive (a multicast image when
 * END re-reads it from flash for the CRC), so a server that picked the wrong file cannot
 * talk the tag into it. Images built before 1.1.0-69 have no marker and are refused too.
 */

#include <libmf.h>
#include <libmfwtimer.h>

#include "flash.h"
#include "fw_rx.h"
#include "nfc_cfg.h"
#include "shelfhw.h"
#include "shelf_id.h"
#include "shelflink.h"
#include "shelfmsg.h"
#include "shelfboard.h"
#include "shelfota.h"
#include "spi.h"
#include "shelf_config.h"

#define FW_TIMEOUT_TICKS   (10u * SHELFHW_TICKS_PER_S)

static uint8_t __xdata active;
static uint16_t __xdata total;      /* image length the host announced */
static uint16_t __xdata got;        /* bytes written so far */
static uint16_t __xdata crc_calc;
static uint16_t __xdata crc_want;
static uint16_t __xdata last_rx;
static uint16_t __xdata id;

/* ── multicast update (SM_OP_MC_*, see shelfmsg.h) ─────────────────────────
 * 0 = none, 1 = joined (area erased, waiting for the start), 2 = listening on the group
 * address, 3 = collected (waiting for STATUS / repair chunks / END). */
static uint8_t __xdata mc;
static uint8_t __xdata mc_group;
static uint8_t __xdata mc_win_s;
static uint8_t __xdata mc_csize;
static uint16_t __xdata mc_chunks;
static uint16_t __xdata mc_own;         /* own node id, while the group address is in use */
static uint16_t __xdata mc_left_ds;     /* what is left of the wait, in 0.1 s */
static uint16_t __xdata mc_k;
static uint8_t __xdata mc_report;       /* 1 = a MISS report is due, 2 = in flight */
static uint8_t __xdata mc_rfail;
static uint8_t __xdata mc_map[(SM_MC_MAX_CHUNKS + 7) / 8];  /* 1 = chunk is in flash */
static uint8_t __xdata mc_frame[4 + (SM_MC_MAX_CHUNKS + 7) / 8];
static struct wtimer_desc __xdata mc_timer;

/* flash read-back state: address, how much is left, 0 = idle, 1 = ready to send,
 * 2 = a frame is in flight, 3 = give up after repeated failures */
static uint32_t __xdata dump_addr;
static uint16_t __xdata dump_left;
static uint8_t __xdata dump_active;
static uint8_t __xdata dump_fail;
static uint8_t __xdata dump_frame[SM_DUMP_HDR + SM_DUMP_CHUNK];

static const uint8_t __xdata * __xdata msg;
static uint8_t __xdata msg_len;

/* A real chip reset through PCON.SWRESET, not a jump: the bootloader has to
 * start from the same state as a power-on or it can hang on its first flash
 * read. */
static void cpu_reset(void)
{
    /* PCON.SWRESET (bit 4) is the chip's own software reset: the core and the
     * peripherals restart exactly as after power-on (AND9349/D, PCON bit 4 -
     * "writing 1 resets the chip"). `ljmp 0x0000` only jumped, so the bootloader
     * inherited the application's SPI/oscillator state and hung on its first
     * flash read: the tag wrote the OTA image and then needed a manual reset
     * before the bootloader would program it.
     *
     * Clear libmf's sleep-resume marker first (IRAM 0xFF/0xFE, written by
     * enter_sleep_cont()). The bootloader only skips itself on a wake when that
     * marker is present, so with it gone this reset always reaches the OTA
     * check, even if PCON.WAKEUP still reads 1 from an earlier Sleep. */
    *(__idata volatile uint8_t *)0xFF = 0;
    *(__idata volatile uint8_t *)0xFE = 0;
    /* The flash may be in deep power-down (extflash_power_down). The bootloader
     * keeps the rail up and only reads the JEDEC id and the header, never 0xAB,
     * so a sleeping flash would read 0xFF and a staged update would be skipped. */
    spi_init();
    extflash_release_powerdown();
    PCON |= 0x10;
    for (;;)
        ;                       /* the reset takes effect here */
}

/* The board marker, matched across chunk boundaries: bd_state 0..3 = that many magic bytes
 * seen, 4 = id next, 5 = check byte next, 6 = this board's marker found. The magic is
 * compared XORed with 0x20, so this code does not hold the plain bytes 'SKBD' itself. */
static uint8_t __xdata bd_state;
static uint8_t __xdata bd_id;

static void board_scan(const uint8_t __xdata *p, uint8_t len)
{
    uint8_t c, want;

    while (len--) {
        c = *p++;
        if (bd_state >= 6)
            return;
        if (bd_state == 4) {
            bd_id = c;
            bd_state = 5;
            continue;
        }
        if (bd_state == 5) {
            bd_state = (c == (uint8_t)~bd_id && bd_id == SHELF_BOARD_ID) ? 6 : 0;
            continue;
        }
        switch (bd_state) {
        case 0:  want = 's'; break;         /* 'S' ^ 0x20 */
        case 1:  want = 'k'; break;
        case 2:  want = 'b'; break;
        default: want = 'd'; break;
        }
        if ((uint8_t)(c ^ 0x20) == want)
            bd_state++;
        else
            bd_state = ((uint8_t)(c ^ 0x20) == 's') ? 1 : 0;
    }
}

static void abort_transfer(void)
{
    active = 0;
    extflash_power_down();
}

static uint16_t __xdata sectors;
static uint16_t __xdata sector_i;
static uint8_t __xdata header[OTA_HDR_BYTES];
static uint16_t __xdata off;
static uint8_t __xdata n;

/* Power the flash and erase the header sector, then every sector `total` bytes need.
 * 1 = done; on 0 the flash is left powered, the caller's abort powers it down. */
static uint8_t erase_area(void)
{
    extflash_power_up();
    spi_init();
    extflash_release_powerdown();
    /* the old update (if any) goes first: from here on there is no magic, so a
     * crash mid-transfer can never make the bootloader flash half an image */
    if (!extflash_erase(OTA_HDR_ADDR, (uint16_t)OTA_SECTOR))
        return 0;
    sectors = ota_sectors_for(total);
    for (sector_i = 0; sector_i < sectors; sector_i++)
        if (!extflash_erase(OTA_IMAGE_ADDR + (uint32_t)sector_i * OTA_SECTOR, (uint16_t)OTA_SECTOR))
            return 0;
    return 1;
}

static uint16_t __xdata mc_ds;

static void mc_arm(void)
{
    /* one wake-up-timer arm reaches ~100 s, so a longer wait is taken in steps */
    mc_ds = (mc_left_ds > 1000u) ? 1000u : mc_left_ds;
    if (!mc_ds)
        mc_ds = 1;
    mc_left_ds -= mc_ds;
    wtimer0_remove(&mc_timer);
    mc_timer.time = (uint32_t)mc_ds * SHELFHW_TICKS_PER_S / 10u;
    if (!mc_timer.time)
        mc_timer.time = 1;
    wtimer0_addrelative(&mc_timer);
}

/* Listening is over (DONE, or the window ran out): own address back, radio parked. */
static void mc_stop(void)
{
    wtimer0_remove(&mc_timer);
    sl_set_local(mc_own, SHELF_NET_ID);
    extflash_power_down();
    mc = 3;
    tag_mc_radio(0);
    sectors = 0;
    for (mc_k = 0; mc_k < mc_chunks; mc_k++)
        if (mc_map[mc_k >> 3] & (uint8_t)(1u << (mc_k & 7)))
            sectors++;
    log_puts("mc done ");
    log_dec(sectors);
    log_puts("/");
    log_dec(mc_chunks);
    log_nl();
}

/* Drop any multicast in progress (a unicast BEGIN, a new JOIN, a bad image). */
static void mc_cancel(void)
{
    wtimer0_remove(&mc_timer);
    if (mc == 2) {
        sl_set_local(mc_own, SHELF_NET_ID);
        tag_mc_radio(0);
    }
    mc = 0;
    mc_report = 0;
}

static void mc_timer_cb(struct wtimer_desc __xdata *desc)
{
    (void)desc;
    if (mc_left_ds) {
        mc_arm();
        return;
    }
    if (mc == 1) {
        if (sl_busy()) {            /* a poll is in flight: start just after it */
            mc_left_ds = 2;
            mc_arm();
            return;
        }
        mc_own = sl_local();
        extflash_power_up();
        spi_init();
        extflash_release_powerdown();
        tag_mc_radio(1);
        sl_set_local(SM_MC_ADDR(mc_group), SHELF_NET_ID);
        mc = 2;
        mc_left_ds = (uint16_t)mc_win_s * 10u;
        mc_arm();
        log_puts("mc listen\r\n");
    } else if (mc == 2) {
        mc_stop();
    }
}

static void on_join(void)
{
    mc_cancel();
    active = 0;
    mc_group = msg[1];
    mc_left_ds = (uint16_t)msg[2] | ((uint16_t)msg[3] << 8);
    mc_win_s = msg[4];
    total = (uint16_t)msg[5] | ((uint16_t)msg[6] << 8);
    crc_want = (uint16_t)msg[7] | ((uint16_t)msg[8] << 8);
    mc_csize = msg[9];
    if (total < 4 || total > OTA_MAX_IMAGE || mc_csize < 64
        || mc_csize > SL_MAX_PAYLOAD - SL_W_HDR - SM_FW_HDR || !mc_win_s) {
        log_puts("mc bad join\r\n");
        return;
    }
    mc_chunks = (uint16_t)((total + mc_csize - 1u) / mc_csize);
    if (mc_chunks > SM_MC_MAX_CHUNKS) {
        log_puts("mc bad join\r\n");
        return;
    }
    if (!erase_area()) {
        log_puts("fw erase FAILED, flash busy\r\n");
        extflash_power_down();
        return;
    }
    extflash_power_down();
    for (mc_k = 0; mc_k < sizeof(mc_map); mc_k++)
        mc_map[mc_k] = 0;
    mc = 1;
    mc_timer.handler = mc_timer_cb;
    log_puts("mc join g=");
    log_hex8(mc_group);
    log_puts(" in ");
    log_dec(mc_left_ds);
    log_puts(" ds len=");
    log_dec(total);
    log_nl();
    mc_arm();
}

/* A chunk while a multicast image is being collected or repaired: written where its offset
 * says, once. */
static void mc_chunk(void)
{
    if (off % mc_csize)
        return;
    mc_k = off / mc_csize;
    if (mc_k >= mc_chunks || (mc_map[mc_k >> 3] & (uint8_t)(1u << (mc_k & 7)))
        || (uint16_t)(off + n) > total)
        return;
    if (mc == 3 && !active)
        return;                     /* repair chunks come after STATUS, which powers the flash */
    if (!extflash_write(OTA_IMAGE_ADDR + off, msg + SM_FW_HDR, n)) {
        log_puts("fw write FAILED, flash busy\r\n");
        return;
    }
    mc_map[mc_k >> 3] |= (uint8_t)(1u << (mc_k & 7));
}

/* END after a multicast: every chunk there, and the CRC over the whole image in flash. */
static uint8_t mc_verify(void)
{
    for (mc_k = 0; mc_k < mc_chunks; mc_k++)
        if (!(mc_map[mc_k >> 3] & (uint8_t)(1u << (mc_k & 7)))) {
            log_puts("mc end, chunks missing\r\n");
            return 0;
        }
    extflash_power_up();
    spi_init();
    extflash_release_powerdown();
    crc_calc = OTA_CRC_INIT;
    bd_state = 0;
    for (off = 0; off < total; off = (uint16_t)(off + n)) {
        n = (uint8_t)((total - off > 64u) ? 64u : (total - off));
        extflash_read(OTA_IMAGE_ADDR + off, mc_frame, n);
        crc_calc = ota_crc16(mc_frame, n, crc_calc);
        board_scan(mc_frame, n);
    }
    mc = 0;
    active = 1;
    got = total;                    /* on_end checks the CRC and writes the header */
    return 1;
}

static void on_begin(void)
{
    mc_cancel();

    total = (uint16_t)msg[1] | ((uint16_t)msg[2] << 8);
    crc_want = (uint16_t)msg[3] | ((uint16_t)msg[4] << 8);
    if (total < 4 || total > OTA_MAX_IMAGE) {
        log_puts("fw bad len\r\n");
        abort_transfer();
        return;
    }

    extflash_power_up();
    log_puts("fw begin len=");
    log_dec(total);
    log_puts(" crc=");
    log_hex16(crc_want);
    log_nl();

    if (!erase_area()) {
        log_puts("fw erase FAILED, flash busy\r\n");
        abort_transfer();
        return;
    }

    crc_calc = OTA_CRC_INIT;
    got = 0;
    bd_state = 0;
    active = 1;
}

static void on_chunk(void)
{
    off = (uint16_t)msg[1] | ((uint16_t)msg[2] << 8);
    n = (uint8_t)(msg_len - SM_FW_HDR);

    if (n == 0)
        return;
    if (mc >= 2) {
        mc_chunk();
        return;
    }
    if (!active)
        return;
    if (off != got || (uint16_t)(got + n) > total) {
        /* a repeat of an earlier chunk (lost ACK) or a gap: the CRC at END
         * decides, so just ignore it */
        return;
    }
    if (!extflash_write(OTA_IMAGE_ADDR + got, msg + SM_FW_HDR, n)) {
        log_puts("fw write FAILED, flash busy\r\n");
        abort_transfer();
        return;
    }
    crc_calc = ota_crc16(msg + SM_FW_HDR, n, crc_calc);
    board_scan(msg + SM_FW_HDR, n);
    got += n;
}

static void on_end(void)
{
    if (mc >= 2 && !mc_verify())
        return;                     /* the server asks for STATUS again and repairs */
    if (!active) {
        log_puts("fw end, not active\r\n");
        return;
    }
    if (got != total) {
        log_puts("fw short got=");
        log_dec(got);
        log_puts("/");
        log_dec(total);
        log_nl();
        abort_transfer();
        return;
    }
    if (crc_calc != crc_want) {
        log_puts("fw crc bad ");
        log_hex16(crc_calc);
        log_puts("/");
        log_hex16(crc_want);
        log_nl();
        abort_transfer();
        return;
    }

    if (bd_state != 6) {
        log_puts("fw wrong board\r\n");     /* no marker for this board in the image */
        abort_transfer();
        return;
    }

    ota_header_build(header, total, crc_want);
    if (!extflash_write(OTA_HDR_ADDR, header, OTA_HDR_BYTES)) {
        /* without the header the bootloader has nothing to find: say so and let
         * the tag keep the firmware it already runs instead of resetting into a
         * boot that will do nothing */
        log_puts("fw header FAILED, flash busy\r\n");
        abort_transfer();
        return;
    }
    log_puts("fw stored, resetting\r\n");
    /* the radio/flash are done: reset into the bootloader, which finds the magic */
    cpu_reset();
}

uint8_t fw_rx_data(const uint8_t __xdata *payload, uint8_t len)
{
    if (len < 1)
        return 0;
    msg = payload;
    msg_len = len;

    switch (payload[0]) {
    case SM_OP_FW_BEGIN:
        if (len < 5)
            return 1;
        on_begin();
        break;
    case SM_OP_FW_CHUNK:
        if (len <= SM_FW_HDR)
            return 1;
        on_chunk();
        break;
    case SM_OP_FW_END:
        on_end();
        break;
    case SM_OP_FLASH_DUMP:
        if (len < 6)
            return 1;
        if (dump_active == 1 || dump_active == 2) {
            /* a page is still streaming: a second request would overwrite the
             * address of the one in flight and lose the rest of it */
            log_puts("dump busy\r\n");
            break;
        }
        dump_addr = (uint32_t)msg[1] | ((uint32_t)msg[2] << 8) | ((uint32_t)msg[3] << 16);
        dump_left = (uint16_t)msg[4] | ((uint16_t)msg[5] << 8);
        if (!dump_left || dump_left > SM_DUMP_MAX) {
            log_puts("dump bad len\r\n");
            break;
        }
        if (!(msg[3] & SM_DUMP_NFC)) {  /* nfc_read() takes the NFC chip itself */
            extflash_power_up();
            spi_init();
            extflash_release_powerdown();
        }
        dump_fail = 0;
        dump_active = 1;
        log_puts("dump ");
        log_hex16((uint16_t)dump_addr);
        log_puts(" len=");
        log_dec(dump_left);
        log_nl();
        break;
    case SM_OP_WIPE:
        log_puts("factory reset\r\n");
        (void)shelf_id_factory_reset();
        cpu_reset();
        break;
    case SM_OP_SET_ID:
        if (len < 3)
            return 1;
        id = (uint16_t)msg[1] | ((uint16_t)msg[2] << 8);
        if (shelf_id_assign(id)) {
            log_puts("id set ");
            log_hex16(id);
            log_nl();
        } else {
            log_puts("id set FAILED\r\n");
        }
        break;
    case SM_OP_SET_POLL:
        if (len < 3)
            return 1;
        id = (uint16_t)msg[1] | ((uint16_t)msg[2] << 8);
        /* stored, read back and in use from the next check-in on: next_interval() in
         * main.c asks shelf_cfg_poll_s() every time it arms the poll timer */
        log_puts(shelf_cfg_set_poll(id) ? "poll set " : "poll set FAILED ");
        log_dec(id);
        log_nl();
        break;
    case SM_OP_SET_RAIL:
        if (len < 2)
            return 1;
        nfc_len = shelf_cfg_set_rail(msg[1]);
        log_puts(nfc_len == 0 ? "rail set FAILED " : "rail set ");
        log_puts(msg[1] ? "off\r\n" : "hold\r\n");
        if (nfc_len == 2) {
            /* The ACK went out before this handler ran (shelflink answers a DATA frame
             * first); give the radio a moment to finish sending it, then restart: the
             * boot sequence differs between the two modes. */
            for (nfc_len = 0; nfc_len < 50; nfc_len++)
                delay(1000);
            cpu_reset();
        }
        break;
    case SM_OP_SET_RADIO:
        if (len < 2)
            return 1;
        nfc_len = shelf_cfg_set_radio(msg[1]);
        log_puts(nfc_len == 0 ? "radio set FAILED " : "radio set ");
        log_dec(msg[1]);
        log_nl();
        if (nfc_len == 2) {
            for (nfc_len = 0; nfc_len < 50; nfc_len++)
                delay(1000);        /* let the ACK go out first, as for SM_OP_SET_RAIL */
            cpu_reset();
        }
        break;
    case SM_OP_MC_JOIN:
        if (len < SM_MC_JOIN_LEN)
            return 1;
        on_join();
        break;
    case SM_OP_MC_DONE:
        if (mc == 2)
            mc_stop();
        break;
    case SM_OP_MC_STATUS:
        if (mc == 3) {
            /* repair chunks follow: keep the flash up and the receiver on until they stop */
            extflash_power_up();
            spi_init();
            extflash_release_powerdown();
            active = 1;
        }
        mc_report = 1;
        mc_rfail = 0;
        break;
    case SM_OP_NFC_WRITE:
        /* whole pages inside the CC + user area only: a stray write to the one-time
         * lock bytes would make the chip read-only for good */
        id = (uint16_t)msg[1] | ((uint16_t)msg[2] << 8);
        nfc_len = (uint8_t)(len - SM_NFC_HDR);
        if (len <= SM_NFC_HDR || (nfc_len & 3) || (id & 3)
            || id < SM_NFC_LO || id + nfc_len > SM_NFC_HI) {
            log_puts("nfc wr bad\r\n");
            break;
        }
        nfc_addr = id;
        nfc_wsrc = msg + SM_NFC_HDR;
        log_puts("nfc wr ");
        log_hex16(id);
        log_puts(nfc_write() ? " ok\r\n" : " FAILED\r\n");
        break;
    default:
        return 0;
    }
    last_rx = (uint16_t)wtimer0_curtime();
    return 1;
}

uint8_t fw_dump_active(void)
{
    return (dump_active && dump_active != 3) || mc_report;
}

/* The MISS report after a STATUS: one tag-initiated DATA, retried a few times. */
static uint8_t __xdata bytes;

void fw_mc_step(void)
{
    if (mc_report != 1 || sl_busy())
        return;
    mc_frame[0] = SM_OP_MC_MISS;
    if (mc < 2) {
        mc_frame[1] = mc_frame[2] = mc_frame[3] = 0;     /* nothing collected here */
        bytes = 0;
    } else {
        mc_frame[1] = (uint8_t)mc_chunks;
        mc_frame[2] = (uint8_t)(mc_chunks >> 8);
        mc_frame[3] = mc_csize;
        bytes = (uint8_t)((mc_chunks + 7u) / 8u);
        for (mc_k = 0; mc_k < bytes; mc_k++)
            mc_frame[4 + mc_k] = (uint8_t)~mc_map[mc_k];
        if (mc_chunks & 7)          /* bits past the last chunk are not missing */
            mc_frame[3 + bytes] &= (uint8_t)((1u << (mc_chunks & 7)) - 1u);
    }
    if (sl_send(SL_NODE_HUB, SL_T_DATA, mc_frame, (uint8_t)(4 + bytes)) == SL_OK)
        mc_report = 2;
}

void fw_dump_step(void)
{
    uint8_t n, i;

    if (dump_active != 1 || sl_busy())
        return;
    n = (dump_left > SM_DUMP_CHUNK) ? SM_DUMP_CHUNK : (uint8_t)dump_left;
    dump_frame[0] = SM_OP_FLASH_DATA;
    dump_frame[1] = (uint8_t)dump_addr;
    dump_frame[2] = (uint8_t)(dump_addr >> 8);
    dump_frame[3] = (uint8_t)(dump_addr >> 16);
    dump_frame[4] = n;
    if ((uint8_t)(dump_addr >> 16) & SM_DUMP_NFC) {
        nfc_addr = (uint16_t)dump_addr;
        nfc_len = n;
        nfc_read();
        for (i = 0; i < n; i++)
            dump_frame[SM_DUMP_HDR + i] = nfc_buf[i];
    } else {
        extflash_read(dump_addr, dump_frame + SM_DUMP_HDR, n);
    }

    dump_active = 2;
    if (sl_send(SL_NODE_HUB, SL_T_DATA, dump_frame, (uint8_t)(SM_DUMP_HDR + n)) != SL_OK) {
        dump_active = 1;            /* still busy: try again next loop */
    }
}

uint8_t fw_dump_done(uint8_t result)
{
    if (mc_report == 2) {
        if (result == SL_OK || ++mc_rfail >= 3)
            mc_report = 0;
        else
            mc_report = 1;
        return 1;
    }
    if (dump_active != 2)
        return 0;                   /* not a dump frame */
    if (result != SL_OK) {
        if (++dump_fail >= 3) {
            dump_active = 3;
            extflash_power_down();
            log_puts("dump aborted\r\n");
            return 1;
        }
        dump_active = 1;
        return 1;
    }
    dump_fail = 0;
    dump_addr += dump_frame[4];
    dump_left -= dump_frame[4];
    if (!dump_left) {
        dump_active = 0;
        extflash_power_down();
        log_puts("dump done\r\n");
    } else {
        dump_active = 1;
    }
    return 1;
}

uint8_t fw_rx_active(void)
{
    if (mc == 2)
        return 1;                   /* listening for the multicast: the window ends it */
    if (active && (uint16_t)((uint16_t)wtimer0_curtime() - last_rx) > FW_TIMEOUT_TICKS)
        abort_transfer();
    return active;
}
