#ifndef RAIL_H
#define RAIL_H

#include <libmftypes.h>
#include "shelf_config.h"

/*
 * The rail policy, set at run time from the server (SM_OP_SET_RAIL, kept in the tag's
 * configuration record, see shelf_id.h). The compile-time defines stay the ceiling and the
 * default: a tag that was never told anything runs as SHELF_NFC_POLL / SHELF_NFC_RAIL_HOLD
 * say.
 *
 *   shelf_rail_off = 0   "NFC tap" (build A): the switched rail (PA5) is held up so the NFC
 *                        chip can drive its field-detect line; a phone wakes the tag.
 *   shelf_rail_off = 1   "battery saver" (build C): the rail is off between uses, every pin
 *                        into the panel, flash and NFC chip is parked low first, and the NFC
 *                        wake is off. The tag is only reachable at its scheduled polls.
 *
 * Read once at boot (shelf_cfg_boot); a change makes the tag restart, so the boot sequence
 * is always the one for the mode it runs in.
 */
extern uint8_t __xdata shelf_rail_off;

#define RAIL_HOLD()     (SHELF_NFC_RAIL_HOLD && !shelf_rail_off)
#define NFC_ON()        (SHELF_NFC_POLL && !shelf_rail_off)

#endif /* RAIL_H */
