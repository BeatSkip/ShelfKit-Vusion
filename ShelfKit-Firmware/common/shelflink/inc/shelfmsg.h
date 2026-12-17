/**
 * @file shelfmsg.h
 * @brief Application payloads carried by shelflink, shared by Hub and tag
 *
 * POLL (tag -> hub), SM_POLL_LEN bytes:
 *   [0..1] tag uptime in seconds, little endian (wraps after 18 h)
 *   [2]    attempts the previous poll needed (0 = none yet)
 *   [3]    RSSI in dBm (signed) of the hub's previous answer, 0 = none yet
 *   [4..5] supply voltage, volts*256
 *   [6..17] only on a poll started by an NFC tap (and the first after a reset): firmware
 *          version, build, power stats and how the last panel refresh went
 *
 * POLL_RSP (hub -> tag), SM_RSP_LEN bytes:
 *   [0]    command for the tag, SM_CMD_*
 *   [1]    RSSI in dBm (signed) the hub measured on this poll
 */

#ifndef SHELFMSG_H
#define SHELFMSG_H

#define SM_POLL_LEN         6
#define SM_POLL_UPTIME_LO   0
#define SM_POLL_UPTIME_HI   1
#define SM_POLL_ATTEMPTS    2
#define SM_POLL_RSSI        3
/* supply voltage in volts*256 (3.00 V -> 0x0300), measured by the tag at each poll */
#define SM_POLL_VDD_LO      4
#define SM_POLL_VDD_HI      5

/* Extended POLL, sent only for a poll the user started by tapping the tag with a phone
 * (len SM_POLL_EXT_LEN): which firmware this tag runs and its latest power figures. A
 * normal poll stays SM_POLL_LEN bytes - nothing extra goes over the air on the idle fleet. */
#define SM_POLL_EXT_LEN     15
#define SM_POLL_FW_MAJOR    6
#define SM_POLL_FW_MINOR    7
#define SM_POLL_FW_PATCH    8
#define SM_POLL_FW_BUILD_LO 9       /* build counter, little endian */
#define SM_POLL_FW_BUILD_HI 10
#define SM_POLL_AVG_UA_LO   11      /* average current since boot, microamps */
#define SM_POLL_AVG_UA_HI   12
#define SM_POLL_LIFE_D_LO   13      /* estimated battery life in days (CR2450), 0xFFFF = n/a */
#define SM_POLL_LIFE_D_HI   14
/* From 1.1.0-51 (len SM_POLL_EXT2_LEN): the last image refresh since boot. Older tags send
 * SM_POLL_EXT_LEN bytes and the hub prints these only when they are there. */
#define SM_POLL_EXT2_LEN    18
#define SM_POLL_IMG_ST      15      /* how the last image went: SM_IMG_ST_*; 0xFF = no image yet */
#define SM_IMG_ST_NONE      0       /* EPD_BUSY_*: the panel did not react */
#define SM_IMG_ST_DONE      1       /* ... refreshed */
#define SM_IMG_ST_TIMEOUT   2       /* ... did not finish in time */
#define SM_IMG_ST_SIZE      3       /* refused: made for another screen size (Ganymede, 1.1.1-72) */
#define SM_IMG_ST_BROKEN    4       /* dropped: chunks missing or damaged (Ganymede, 1.1.1-72) */
#define SM_POLL_IMG_DS_LO   16      /* how long that refresh took, in 0.1 s */
#define SM_POLL_IMG_DS_HI   17
/* From 1.1.0-63 (len SM_POLL_EXT3_LEN): the stored radio profile and settings. */
#define SM_POLL_EXT3_LEN    20
#define SM_POLL_RADIO       18      /* radio profile stored on the tag (shelfradio.h) */
#define SM_POLL_FLAGS       19      /* SM_PF_* */
#define SM_PF_RAIL_OFF      0x01    /* battery saver (SM_OP_SET_RAIL) */
#define SM_PF_FALLBACK      0x02    /* polling on profile 0 because the stored one lost the hub */
#define SM_PF_TAP           0x04    /* an NFC tap started this poll (else a reset or the hourly report) */
/* Also from 1.1.0-63 (len SM_POLL_EXT4_LEN): how the battery holds up under load.
 * The extended poll is sent after a reset, on a tap and once an hour. */
#define SM_POLL_EXT4_LEN    23
#define SM_POLL_SAG         20      /* rested VDD minus VDD with the receiver on (~10 mA), 1/256 V; FF = none */
#define SM_POLL_TEMP        21      /* die temperature, whole degrees C, signed; 0x80 = none */
#define SM_POLL_EPD_SAG     22      /* rested VDD minus VDD 5 s into the last panel refresh, 1/256 V; FF = none */
/* From 1.1.0-69 (len SM_POLL_EXT5_LEN): which board this is (shelfboard.h SHELF_BOARD_*), so
 * the server knows the tag type and sends it only firmware built for it. A tag without a
 * radio profile or load figures sends 0 / 0 / FF / 80 / FF in bytes 18..22. */
#define SM_POLL_EXT5_LEN    24
#define SM_POLL_BOARD       23

#define SM_RSP_LEN          3
#define SM_RSP_CMD          0
#define SM_RSP_RSSI         1
/* The hub may ask for a longer gap before the next check-in, in 10 s units
 * (0 = none). This is the "AP instruction" half of the adaptive backoff. */
#define SM_RSP_DELAY        2

#define SM_CMD_NONE         0
/* The hub has something for this tag: keep the receiver open. Without it the
 * tag closes its listening window after a short grace, which is most of the
 * power saving on an idle fleet. */
#define SM_CMD_DATA         0x01

/*
 * Image transfer (hub -> tag), carried in DATA frames. The tag streams the
 * chunks straight into the e-paper controller, so nothing is buffered and the
 * chunks must arrive in order (the hub waits for each ACK before the next).
 *
 *   [0]  opcode
 *   BEGIN  : (no more bytes)  wakes the panel, ready for plane 0
 *   CHUNK  : [1] plane (SM_PLANE_*), [2..3] offset in the plane (LE),
 *            [4..] data, 1..SM_IMG_CHUNK bytes
 *   END    : refreshes the panel if both planes arrived complete
 *
 * Planes are in the epd.h framebuffer format, plane 0 (black/white) first.
 */
#define SM_OP_IMG_BEGIN     1
#define SM_OP_IMG_CHUNK     2
#define SM_OP_IMG_END       3

#define SM_PLANE_BW         0
#define SM_PLANE_RED        1
#define SM_PLANE_YELLOW     2       /* 4-colour BWRY (Ganymede) and multi-colour ECO planes */
#define SM_PLANE_BLUE       3       /* future 6/7-colour panels (Spectra 6 / ACeP) */
#define SM_PLANE_GREEN      4
#define SM_PLANE_ORANGE     5
#define SM_PLANE_MAGENTA    6       /* 8-colour palette (ECO Table 3) */

#define SM_IMG_HDR          4
#define SM_IMG_CHUNK        28      /* SL_MAX_PAYLOAD - SM_IMG_HDR */

/*
 * Compressed planes (ECO chain coding, Documentation/ECO-ESL-ImageCompression.pdf;
 * encoder ShelfKit-Server/shelfkit/eco.py, decoder jupiter/europa/src/eco_rx.c). Either
 * plane may come compressed instead of as CHUNKs; the order stays BW, then RED.
 *
 *   ZCHUNK : [1] plane, [2..3] offset in the compressed file (LE), [4..] data
 *   ZEND   : [1] plane, [2..3] compressed length (LE) - the tag decodes the file
 *            straight into the panel (~0.5 s, it answers nothing meanwhile)
 *
 * A compressed plane may be at most SM_ECO_MAX bytes (the tag's buffer); the
 * server sends larger ones (dithered photos) as plain CHUNKs.
 */
#define SM_OP_IMG_ZCHUNK    11
#define SM_OP_IMG_ZEND      12
#define SM_ECO_MAX          2560

/*
 * Firmware update (hub -> tag), also carried in DATA frames, one frame per
 * chunk and in order (the hub waits for each ACK as it does for images).
 * The tag writes the chunks into its SPI flash and only commits them, with a
 * magic sequence the bootloader looks for, once the whole image and its CRC
 * have arrived.
 *
 *   [0]  opcode
 *   BEGIN : [1..2] image length (LE), [3..4] CRC-16 of the image (LE)
 *   CHUNK : [1..2] offset into the image (LE), [3..] data, 1..SM_FW_CHUNK bytes
 *   END   : (no more bytes) verify, commit the header and reset into the
 *           bootloader, which flashes the image and clears the magic
 *
 * Layout in the SPI flash and the CRC definition: shelfota.h.
 */
#define SM_OP_FW_BEGIN      4
#define SM_OP_FW_CHUNK      5
#define SM_OP_FW_END        6

#define SM_FW_HDR           3
#define SM_FW_CHUNK         28      /* SL_MAX_PAYLOAD - SM_FW_HDR */

/*
 * Extended 24-bit firmware update for 32-bit / >64 KB flash tags (e.g. Ganymede EFR32FG22,
 * 256 KB flash, app at 0x00004000, W25Q80 staging slot):
 *   BEGIN24 : [0] SM_OP_FW_BEGIN24, [1..3] image length (LE24), [4..7] IEEE CRC-32 (LE32)
 *   CHUNK24 : [0] SM_OP_FW_CHUNK24, [1..3] offset in image (LE24), [4..] data
 *   END     : [0] SM_OP_FW_END (shared with 16-bit OTA: verify length, CRC-32, SKBD, commit, reset)
 */
#define SM_OP_FW_BEGIN24    21
#define SM_OP_FW_CHUNK24    22
#define SM_FW_HDR24         4
#define SM_FW_CHUNK24       27      /* SL_MAX_PAYLOAD - SM_FW_HDR24 */

/*
 * Identity assignment (hub -> tag), one DATA frame:
 *   [0]  SM_OP_SET_ID, [1..2] node id (LE)
 *
 * The tag stores it, reads it back, then moves its radio address to it, so from
 * the next poll on the hub sees the new id. The net id is not on the wire: every
 * tag in a fleet shares the built-in one.
 */
#define SM_OP_SET_ID        7

/*
 * Factory reset (hub -> tag), one DATA frame: [0] SM_OP_WIPE.
 * Erases every flash sector the firmware owns and resets, so the tag comes back
 * with a fresh random id and no pending image. Nothing else is sent with it.
 */
#define SM_OP_WIPE          8

/*
 * SPI flash read-back (hub -> tag, tag -> hub), one request and a stream of
 * replies. Used to inspect a tag without opening it: the identity record, the
 * OTA header, whatever is actually on the chip.
 *
 *   request  [0] SM_OP_FLASH_DUMP, [1..3] address (LE 24), [4..5] length (LE)
 *   reply    [0] SM_OP_FLASH_DATA, [1..3] address (LE 24), [4] n, [5..] n bytes
 *
 * Replies are DATA frames sent back to the hub, which prints them as hex on its
 * UART; tooling/flash-read.py puts them back together. One request covers at
 * most SM_DUMP_MAX bytes - the host splits bigger reads.
 */
#define SM_OP_FLASH_DUMP    9
#define SM_OP_FLASH_DATA    10
#define SM_DUMP_HDR         5       /* opcode + 3 address + n */
#define SM_DUMP_CHUNK       26      /* SL_MAX_PAYLOAD - SM_DUMP_HDR */
#define SM_DUMP_MAX         4096

/*
 * Check-in interval (hub -> tag), one DATA frame:
 *   [0]  SM_OP_SET_POLL, [1..2] idle interval in seconds (LE), SM_POLL_S_MIN..65535
 *
 * How often the tag polls when nothing else is going on. The tag stores it in the
 * configuration sector of its SPI flash (shelf_id.h), so it survives resets and
 * firmware updates, and uses it from its next check-in on. The burst rate while data
 * is queued, the back-off after failed polls and the weak-link limit stay as they are.
 */
#define SM_OP_SET_POLL      13
#define SM_POLL_S_MIN       30

/*
 * NFC chip write (hub -> tag), one DATA frame:
 *   [0]  SM_OP_NFC_WRITE, [1..2] EEPROM address (LE), [3..] 4..SM_NFC_CHUNK bytes
 *
 * Writes whole 4-byte pages of the NFC chip (FM11NT081D, an NFC Forum Type 2 tag) over
 * its wired SPI side, then reads them back (logged as "nfc wr <addr> ok|FAILED"). The
 * address and the length must be multiples of 4 and stay inside SM_NFC_LO..SM_NFC_HI:
 * the capability container and the user area. The UID, the one-time lock bytes and the
 * configuration pages cannot be reached. This is how the server writes the link a
 * phone opens: a CC that says "writable, 888 bytes" (E1 10 6F 00 at 0x00C) and the
 * NDEF message from 0x010.
 *
 * Reading the chip back goes through SM_OP_FLASH_DUMP with SM_DUMP_NFC set in the top
 * address byte: the replies carry that address, flag included.
 */
#define SM_OP_NFC_WRITE     14
#define SM_NFC_HDR          3
#define SM_NFC_CHUNK        28      /* SL_MAX_PAYLOAD - SM_NFC_HDR, rounded down to pages */
#define SM_NFC_LO           0x00C   /* capability container */
#define SM_NFC_HI           0x388   /* end of the user area (dynamic lock bytes follow) */
#define SM_DUMP_NFC         0x80    /* in request byte [3]: read the NFC chip, not the flash */

/*
 * Rail policy (hub -> tag), one DATA frame:
 *   [0]  SM_OP_SET_RAIL, [1] SM_RAIL_HOLD or SM_RAIL_OFF
 *
 * HOLD ("NFC tap"): the switched rail that feeds the panel, flash and NFC chip stays up, so
 * a phone held to the label wakes the tag. OFF ("battery saver"): the rail is cut between
 * uses with every pin into those chips parked low, and the NFC wake is off; the tag is then
 * only reachable at its scheduled check-ins (a phone still reads the NFC link). The tag
 * stores it in its configuration record next to the check-in interval. A change makes the
 * tag restart into the new mode a moment after the ACK (its next poll carries the version,
 * as after every reset); a repeat of the current mode changes nothing. Axsem tags from
 * 1.1.0-62 on.
 */
#define SM_OP_SET_RAIL      15
#define SM_RAIL_HOLD        0
#define SM_RAIL_OFF         1

/*
 * Radio profile (hub -> tag), one DATA frame: [0] SM_OP_SET_RADIO, [1] profile (shelfradio.h)
 *
 * Stored in the configuration record next to the interval and the rail policy. A change makes
 * the tag restart into the new profile a moment after the ACK. A tag that then misses
 * SM_RADIO_FALLBACK_FAILS polls in a row switches to profile 0 (868.3 MHz, the original
 * format) until it hears a hub there, and back again after as many misses on profile 0, so
 * it can't be lost by a hub that didn't follow (or moved later). A factory reset forgets it.
 * Axsem tags from 1.1.0-63 on.
 */
#define SM_OP_SET_RADIO     16
#define SM_RADIO_FALLBACK_FAILS 6

/*
 * Multicast firmware update (Axsem tags from 1.1.0-63 on). One image goes out once to every
 * tag that joined, instead of once per tag:
 *
 * JOIN (hub -> tag, DATA): [0] SM_OP_MC_JOIN, [1] group, [2..3] start delay in 0.1 s (LE),
 *      [4] listening window in seconds, [5..6] image length (LE), [7..8] its CRC-16 (OTA, LE),
 *      [9] chunk size (64..SL_MAX_PAYLOAD-SM_FW_HDR-SL_W_HDR)
 *   The tag erases its update area now, sleeps, and at the start time answers to the group
 *   address SM_MC_ADDR(group) instead of its own for up to the window.
 * The hub then sends the image as SL_T_WDATA with SL_W_ANY to that address: ordinary
 *   SM_OP_FW_CHUNK payloads, which carry their offset, so a lost frame costs only itself.
 * DONE (hub -> group, WDATA): [0] SM_OP_MC_DONE. The tag goes back to its own address and
 *   to polling (the window running out does the same).
 * STATUS (hub -> tag, DATA): [0] SM_OP_MC_STATUS. The tag answers with one tag-initiated DATA:
 * MISS (tag -> hub): [0] SM_OP_MC_MISS, [1..2] chunk count (LE), [3] chunk size,
 *   [4..] one bit per chunk, LSB first, 1 = still missing. The server sends those chunks as
 *   ordinary SM_OP_FW_CHUNK frames, then SM_OP_FW_END: the tag checks the CRC over the
 *   whole image in flash and applies it like any update. A unicast SM_OP_FW_BEGIN cancels
 *   a multicast in progress.
 * Node ids SM_MC_ADDR(0) .. 0xFFFF are never given to a tag.
 */
#define SM_OP_MC_JOIN       17
#define SM_OP_MC_DONE       18
#define SM_OP_MC_STATUS     19
#define SM_OP_MC_MISS       20
#define SM_MC_ADDR(g)       (0xFF00u | (uint8_t)(g))
#define SM_MC_JOIN_LEN      10
#define SM_MC_MAX_CHUNKS    720     /* bitmap bits: OTA_MAX_IMAGE / 64, rounded up */

#endif /* SHELFMSG_H */
