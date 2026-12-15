/**
 * @file shelfboard.h
 * @brief One byte per board type: which hardware a firmware image is built for and which
 *        hardware a tag is. The names are the fleet names (Documentation/fleet/README.md).
 *
 * A board id is a firmware target: one moon = one id. A new PCB revision that runs the same
 * firmware keeps its id; a different MCU or radio gets a new moon and a new id.
 * High nibble = planet (manufacturer), probes (hubs) or telescopes (tools); low nibble = the
 * moon, so a planet holds up to 15 models. 0x00 and 0xFF are never a board.
 *
 * The id travels three ways:
 *   1. In every image, as the marker shelf_board_info[] = 'S' 'K' 'B' 'D', id, id ^ 0xFF,
 *      found by its magic like the version stamp (shelfver.h). build-all.py checks it
 *      against the target, ShelfKit-Server reads it before an update.
 *   2. In the tag's extended poll (shelfmsg.h SM_POLL_BOARD), logged by the hub as board=hh,
 *      stored by the server.
 *   3. In hub banners as board=hh.
 * An OTA update goes only to a tag whose board id equals the image's: the server checks it
 * before sending, and the tag checks the marker in the bytes it receives before it commits
 * the image (jupiter/europa/src/fw_rx.c).
 *
 * Keep in step with ShelfKit-Server/shelfkit/firmware.py BOARDS and Documentation/fleet.
 */

#ifndef SHELFBOARD_H
#define SHELFBOARD_H

#define SHELF_BOARD_UNKNOWN     0x00    /* not reported: Axsem tags before 1.1.0-69 */
#define SHELF_BOARD_NONE        0xFF

/* Jupiter = SES-imagotag */
#define SHELF_BOARD_EUROPA      0x11    /* Vusion 2.6" BWR, AX8052F143 (jupiter/europa) */
#define SHELF_BOARD_IO          0x12    /* G1 4.4" BWR, CC2510 + LPC1114 (jupiter/io, jupiter/io-probe) */
#define SHELF_BOARD_GANYMEDE    0x13    /* V300 7.4" BWRY, EFR32FG22 (jupiter/ganymede) */
#define SHELF_BOARD_CALLISTO    0x14    /* reserved: the next SES-imagotag model */

/* Saturn = SoluM. 0x20 = a ZBS243 label whose model has no moon yet (saturn/zbs243);
 * moons by size: Mimas 0x21, Enceladus 0x22, Tethys 0x23, Dione 0x24, Rhea 0x25, Titan 0x26 */
#define SHELF_BOARD_SATURN      0x20

/* 0x3x Uranus = Hanshow, 0x4x Neptune = Pricer, 0x5x Mars = our own boards: reserved */

/* Probes = hubs */
#define SHELF_BOARD_GALILEO     0xA1    /* AX8052 hub (probes/galileo) */
#define SHELF_BOARD_JUNO        0xA2    /* CC2531 USB stick hub (probes/juno) */
#define SHELF_BOARD_VOYAGER     0xA3    /* RP2350 + CC2500 + CC1101 (probes/voyager) */
#define SHELF_BOARD_PIONEER     0xA4    /* reserved: ESP32-S3 Wi-Fi hub */
#define SHELF_BOARD_MARINER     0xA5    /* CC2510 USB-serial adapter hub (probes/mariner), no hardware */

/* Telescopes = tools */
#define SHELF_BOARD_HUBBLE      0xE1    /* CH552T + INA219 power meter (telescopes/hubble) */

#define SHELF_BOARD_INFO_LEN    6

/* Each firmware target sets SHELF_BOARD_ID in its project "defines" and defines the marker
 * once, next to shelf_fw_info[]:  SHELF_BOARD_INFO_DEFINE;  */
#ifndef SHELF_BOARD_ID
#error "SHELF_BOARD_ID is not set: add SHELF_BOARD_ID=SHELF_BOARD_<NAME> to the project defines"
#endif

#define SHELF_BOARD_INFO_DEFINE \
    const __code unsigned char shelf_board_info[SHELF_BOARD_INFO_LEN] = { \
        'S', 'K', 'B', 'D', (SHELF_BOARD_ID), (unsigned char)((SHELF_BOARD_ID) ^ 0xFF) }

extern const __code unsigned char shelf_board_info[SHELF_BOARD_INFO_LEN];

#endif /* SHELFBOARD_H */
