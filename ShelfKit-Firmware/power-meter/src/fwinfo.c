/**
 * @file fwinfo.c
 * @brief Build version stamp in code space, verified by tooling/build-all.py
 *
 * Layout (common/shelflink/inc/shelfver.h):
 *   'S' 'K' 'F' 'W', major, minor, patch, build (LE16), checksum (sum mod 256 == 0).
 */

#include <stdint.h>
#include "shelfver.h"
#include "shelfboard.h"

#define FWI_SUM (0x53 + 0x4B + 0x46 + 0x57 + SHELF_FW_MAJOR + SHELF_FW_MINOR + SHELF_FW_PATCH \
                 + (SHELF_FW_BUILD & 0xFF) + ((SHELF_FW_BUILD >> 8) & 0xFF))

const __code unsigned char shelf_fw_info[SHELF_FW_INFO_LEN] = {
    'S', 'K', 'F', 'W',
    SHELF_FW_MAJOR, SHELF_FW_MINOR, SHELF_FW_PATCH,
    (SHELF_FW_BUILD & 0xFF), ((SHELF_FW_BUILD >> 8) & 0xFF),
    (0x100 - (FWI_SUM & 0xFF)) & 0xFF
};

/* which board this image is for (shelfboard.h): build-all.py, the server and the tag check it */
SHELF_BOARD_INFO_DEFINE;
