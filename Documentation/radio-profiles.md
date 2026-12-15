# Radio Profiles & Channel Migration (1.1.0-63+)

Axsem hubs and tags from build **1.1.0-63** support seven switchable radio profiles (`shelfradio.h`, `platform/ax8052/shared/axradio/config.c`). A hub and a tag must use the same profile to hear each other.

## Profiles

| Profile | Frequency | TX power | Coding & preamble | EU sub-band & duty-cycle budget | Notes |
|---:|---|---:|---|---|---|
| **0** | `868.300 MHz` | 15 dBm | Rate-1/2 FEC, 112-bit | 868.0–868.6 MHz · **1 %** (`36 s/h`) | Default / legacy profile. Compatible with all older tags and used as the automatic fallback. Shared with LoRaWAN uplinks. |
| **1** | `869.525 MHz` | 15 dBm | Rate-1/2 FEC, 112-bit | 869.4–869.65 MHz · **10 %** (`360 s/h`) | 10× the legal airtime with the same range. Shared with LoRaWAN downlinks (up to 27 dBm) and EU Meshtastic — check local spectrum first. |
| **2** | `869.850 MHz` | 6 dBm | Rate-1/2 FEC, 112-bit | 869.7–870.0 MHz · **no limit** (`≤ 5 mW`) | Unlimited indoor airtime, quiet band; shorter range (~half indoor range vs 15 dBm). |
| **3** | `869.525 MHz` | 15 dBm | **Uncoded (no FEC)**, 64-bit | 869.4–869.65 MHz · **10 %** (`360 s/h`) | Same channel as 1, ~2.5× less air time per frame; ~3–5 dB less link margin. |
| **4** | `869.850 MHz` | 6 dBm | **Uncoded (no FEC)**, 64-bit | 869.7–870.0 MHz · **no limit** (`≤ 5 mW`) | Same channel as 2, ~2.5× less air time; verify range on your furthest tag. |
| **5** | `868.100 MHz` | 15 dBm | Rate-1/2 FEC, 112-bit | 868.0–868.6 MHz · **1 %** (`36 s/h`) | Alternate channel in the original sub-band (for a second hub). |
| **6** | `868.500 MHz` | 15 dBm | Rate-1/2 FEC, 112-bit | 868.0–868.6 MHz · **1 %** (`36 s/h`) | Third channel in the original sub-band. |

The server tracks hub transmit air time against the active profile's hourly budget (`36 s`, `360 s`, or unlimited) and uses the active profile's coding/preamble to estimate each frame's duration.

## Migrating a Fleet with One Hub

1. **Flash the hub** to `1.1.0-63` or later (`Release/shelfkit-galileo-latest.hex`). Keep **Settings → Hub → Hub radio profile** on **0** so existing tags keep checking in.
2. **Update the tags** to `1.1.0-63` or later (`Release/shelfkit-europa-latest.hex`), either one by one or in batches.
   - Wait until each tag reports `1.1.0-63` (automatically on its post-OTA boot poll).
3. **Queue the new profile for the tags** *before* moving the hub:
   - Either per tag in **Tag inspector → Radio profile**, or for every 1.1.0-63 tag at once via **Settings → Hub → Queue this profile for every tag** (`POST /api/radio/move`).
   - Each tag receives `SM_OP_SET_RADIO` at its next check-in, stores the profile in its SPI flash config record, and restarts into the new profile.
   - Note: once a tag switches, it goes quiet on profile 0 until the hub moves too.
4. **Move the hub** to the new profile in **Settings → Hub → Hub radio profile** and save.
   - The server sends `F<nn>` to the hub (and re-sends it automatically whenever the port opens or the hub resets).
   - Tags already switched to the new profile begin checking in immediately.
5. **Collect any stragglers**:
   - Any tag that missed step 3 (asleep, out of range, or battery swapped) is still on profile 0.
   - Switch the hub back to **0** briefly to catch them, queue the new profile, then switch the hub back.

## Automatic Fallback (Why Tags Cannot Be Stranded)

If a tag stores a non-zero profile and misses **6 consecutive check-ins** (`SM_RADIO_FALLBACK_FAILS`), it switches its radio back to **profile 0** (keeping its stored profile in flash) and sets `SM_PF_FALLBACK` in its next poll. Every further 6 consecutive misses toggle between profile 0 and its stored profile.

- If you accidentally move a tag without moving the hub (or move the hub back to 0), the tag reappears on profile 0 on its own — even in **battery saver** mode where NFC tap wake is off.
- The inspector flags a tag currently running in fallback (`Lost the hub on its own profile: on profile 0 for now`).
- A **factory reset** (`SM_OP_WIPE`) clears the stored config record, returning the tag to profile 0.

## Fast Transfers & Multicast Firmware Updates (1.1.0-63+)

These work on **every** profile (including profile 0) as soon as both hub and tag run `1.1.0-63`:

- **128-byte chunks & windowed sends (`N` lines / `SL_T_WDATA`)**: Images and unicast firmware updates to 1.1.0-63+ tags automatically re-chunk from 28 B to 128 B and send up to 8 frames per ACK window (capped at 1,100 B per serial line). Older tags keep using 28 B `B` batches transparently.
- **Multicast OTA (`Update all tags at once`)**: In the Tag inspector's Firmware Update section, **Update all tags at once** (`POST /api/firmware/multicast`) schedules all 1.1.0-63+ tags onto a shared group address:
  1. As each tag checks in, it receives `SM_OP_MC_JOIN` (with a countdown to broadcast start and listening window), erases its SPI flash OTA area, and goes back to sleep until the rendezvous time.
  2. At the rendezvous time, the hub broadcasts the 128 B chunks once (`M` lines, unacknowledged) followed by `SM_OP_MC_DONE`.
  3. At each tag's next normal check-in, the hub sends `SM_OP_MC_STATUS`, the tag replies with a bitmap of any missing chunks (`SM_OP_MC_MISS`), and the server unicasts only the missing chunks plus `SM_OP_FW_END`.

## Hardware Checks Before Deploying a New Profile

- **869.525 MHz (profiles 1 & 3)**: Check with an SDR that no nearby LoRaWAN gateway or Meshtastic node dominates the channel, and verify occupied bandwidth fits cleanly inside 869.400–869.650 MHz (~150 kHz RX BW + crystal tolerance leaves ~25 kHz guard at each edge).
- **869.850 MHz (profiles 2 & 4)**: Test your furthest tag's RSSI and retry rate at 6 dBm (`TXPWRCOEFFB` reduced for ≤5 mW ERP).
- **Uncoded fast profiles (3 & 4)**: Verify retry counts (`att=`) at your worst-case location; without FEC, link margin drops ~3–5 dB.
