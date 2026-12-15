# Parallel Image & Firmware Push Investigation

Read-only investigation of `ShelfKit-Server` (`app.py`, `hubhost.py`, `hub_display.py`, `firmware.py`), `ShelfKit-Firmware` (`probes/galileo`, `jupiter/europa`, `platform/ax8052/shared`, `common/shelflink`), and `Documentation/`. All timings, charge figures, and duty-cycle capacities derived from register values, baud rates, and datasheet currents are explicitly marked **(estimate)**; measured hardware values cited from repo comments/docs are labeled as such.

## Status (2026-12-13)

Phases 1, 2, 3 (switchable radio profiles with automatic fallback on one hub) and 4 (128-byte chunks, windowed ACKs, multicast OTA, uncoded fast profiles) are implemented. The server suite passes **172/172** tests in `ShelfKit-Server/tests/smoke.py`, and the firmware is build **1.1.0-63** (`Release/shelfkit-europa-latest.hex`, `Release/shelfkit-galileo-latest.hex`). None of the new radio/multicast paths have been tested on hardware yet. See [radio-profiles.md](radio-profiles.md) for the channel table and migration procedure.

| Item | Where | State |
|---|---|---|
| P8 extra pre-arm removed | `app.py` `_send_worker` | done (build 56) |
| Panel timeout 720 s, plus a 2.2× poll-interval floor per tag | `hub_display.py` | done |
| `END_SETTLE_S` sleep dropped from the CLI | `hubhost.py` | done |
| OTA in `B` batches of 16 (and `N` 128 B windows for 1.1.0-63+) | `app.py` `_flash_worker` | done; flash-write latency still to be checked on one tag |
| Session scheduler, replacing the interloper | `app.py` | done: up to 3 ECO sessions (`MAX_SESSIONS`); a raw or OTA transfer (≥100 frames) runs alone and un-arms every other tag; each session finishes with its own decode settle, `tag_push` and `record_push` |
| Air-time tracker | `app.py` `airtime()`, `/api/state`, hub detail row | done; profile-aware budget (`36 s` / `360 s` / `3600 s`) and frame durations |
| Predictive pre-arm | `app.py` `_rearm_pending` | done: arms the tags expected to poll soonest, up to `PREARM_SLOTS`; drops arms older than 2 h |
| Non-blocking hub panel refresh | hub `img_rx.c`, `epd.c` | done (`HUB_DISPLAY 0` by default since build 62 until PB5–RST trace is cut) |
| `U` un-arm and `W` per-tag delay | hub `main.c` | done; banner flags `unarm=1 wait=1 bgshow=0|1`; the server staggers tags that poll within 2 s of each other, at most once an hour per tag |
| P11: clear pre-arm only after `sl_reply` succeeds | hub `main.c` | done |
| `SL_PEERS` 8 → 32 on the hub | `sdcc-project.json` define | done (the tag stays at 8) |
| Hub UART baud increase | `shelfhw.{h,c}`, hub `main.c`, `serial_link.py`, `app.py` | **done (build 66)**: hardware `DMA0` 256-slot circular UART0 RX ring (immune to `libmf` `EA=0` FIFO locks) + `H1`/`H4` command (`fastbaud=460800` banner) + 3 s auto-revert; server auto-negotiates 460,800 baud (4×) in place without touching the 38,400 bootloader |
| Phase 3: switchable radio profiles 0–6 + fallback | `shelfradio.h`, `config.c`, hub `F<nn>`, tag `SM_OP_SET_RADIO`, `app.py`, UI | **done (build 63)**: 868.3 / 869.525 / 869.85 / 868.1 / 868.5 MHz, FEC & fast uncoded, 6-miss fallback to profile 0, Settings → Hub radio + move-all, per-tag inspector control |
| Phase 3: multi-hub `HubController` refactor | `app.py` | **deferred**: single hub with `F<nn>` switch + tag fallback covers migration first |
| Phase 4: 128 B chunks + windowed `SL_T_WDATA` | `shelflink.{h,c}`, `sl_proto.c`, hub `N` lines, `img_rx.c`, `fw_rx.c`, `app.py` | **done (build 63)**: `SL_MAX_PAYLOAD=136` on Axsem, up to 8 frames / 1100 B per window, automatic fallback to 28 B `B` batches for older tags |
| Phase 4: scheduled multicast OTA | `shelfmsg.h`, `fw_rx.c`, hub `M` lines, `app.py`, UI | **done (build 63)**: `JOIN` → single group broadcast → `DONE` → per-tag `STATUS`/`MISS` bitmap repair (`Update all tags at once`) |
| Phase 4: uncoded fast PHY (FEC off + 64-bit preamble) | `shelfradio.h`, `config.c` (profiles 3 & 4) | **done (build 63)**: selectable per profile without breaking profile 0 compatibility |

The server gates `U`, `W`, `bgshow`, `win`, `mc`, and `radio` on the hub's startup banner and gates 128 B windows, multicast, and `SM_OP_SET_RADIO` on tag firmware `1.1.0-63+`, so older hubs and tags keep working unchanged.

---

## 1. How a Push Works Today (End-to-End, Timings, and Serialization)

### 1.1 Over-the-air PHY and frame timings

The AX5043 radio is configured in `ShelfKit-Firmware/platform/ax8052/shared/axradio/config.c:9-17,92-94,702-737`:

- **Channel**: single channel at **868.300 MHz** (`axradio_phy_chanfreq[0] = 0x21656a57` with `axradio_fxtal = 26 MHz`, `config.c:702-703,775`).
- **Modulation & rate**: FSK, `dev = 25 kHz`, `RX bw = 150 kHz`, `TXRATE = 0x00FC10` → **100.0 kbit/s on-air coded symbol rate** (`10 µs/bit`), `15 dBm` conducted (`config.c:9-10,88-96`).
- **Framing & FEC**: HDLC + hardware CRC-16 (`FRAMING = 0x24`, `config.c:16`) and **Rate-1/2 convolutional FEC + 4×4 interleaver** (`FEC = 0x13`, `config.c:17`). Because Rate-1/2 FEC emits 2 coded bits per uncoded bit, the effective uncoded rate is **50.0 kbit/s** (`160 µs/uncoded byte`; confirmed by AX5043 datasheet sensitivity entry "FSK, h=0.5, 50 kbps with FEC").
- **Preamble**: `SHELF_PREAMBLE_BITS = 112` uncoded bits = 14 bytes of HDLC `0x7E` flags (`config.c:726-731`, `easyax5043.c:592-598`) → 224 coded bits = **2.24 ms** on air (estimate).
- **Per-packet framing**: 4 B engine MAC header (`len` + 3 B dest addr `{dst_lo, dst_hi, net_id}`, `config.c:736-738`) + 5 B ShelfLink header (`ver|type, flags, src_lo, src_hi, seq`, `shelflink.h:46`) + `L` B payload (`0..32`, `SL_MAX_PAYLOAD = 32`, `shelflink.h:47`) + 2 B hardware CRC-16 + ~2 B HDLC flag/interleaver flush + ~1.6% HDLC bit-stuffing.

Using `T_air ≈ (16 + 1.016 × (11 + L)) × 0.160 ms` **(estimates)**:

| Frame type | Payload `L` | Uncoded pkt | On-air TX time (est.) | Direction |
|---|---:|---:|---:|---|
| `SL_T_POLL` (normal) | 6 B (`shelfmsg.h:21`) | 17 B | **~5.3 ms** | Tag → Hub |
| `SL_T_POLL` (extended/tap) | 18 B (`shelfmsg.h:45`) | 29 B | **~7.3 ms** | Tag → Hub |
| `SL_T_POLL_RSP` | 3 B (`shelfmsg.h:50`) | 14 B | **~4.8 ms** | Hub → Tag |
| `SL_T_ACK` | 0 B (`shelflink.c:244`) | 11 B | **~4.35 ms** | Tag → Hub |
| `IMG_BEGIN` / `IMG_END` | 1 B (`shelfmsg.h:76-78`) | 12 B | **~4.5 ms** | Hub → Tag |
| `IMG_ZEND` | 4 B (`shelfmsg.h:99`) | 15 B | **~5.0 ms** | Hub → Tag |
| `IMG_CHUNK` / `IMG_ZCHUNK` (full) | 32 B (`shelfmsg.h:83-84`) | 43 B | **~9.6 ms** | Hub → Tag |
| `FW_CHUNK` (full) | 31 B (`shelfmsg.h:121-122`) | 42 B | **~9.4 ms** | Hub → Tag |

*Cross-check*: `POLL` (~5.3 ms) + turnaround (~1 ms) + `POLL_RSP` (~4.8 ms) = **~11.1 ms RTT**, matching `Documentation/power-audit-2026-12-12.md:36` ("hub RTT ~10–12 ms"). (Note: comments in `hub/src/main.c:152` and `label/include/shelf_config.h:160` informally quote "~3 ms", which omits the 2× Rate-1/2 FEC expansion.)

### 1.2 End-to-end lifecycle and time breakdown per push

1. **Queue & pre-arm**: `App.enqueue()` (`app.py:2406-2480`) pre-renders the image into ECO (`ZCHUNK`/`ZEND`) or raw (`CHUNK`) frames (`_stage()`, `app.py:2391-2404`, `hubhost.py:117-143`) and writes `Q<addr>` to the hub (`_prearm()`, `app.py:2477,2520-2537`). The hub stores `addr` in `prearmed[32]` (`hub/src/main.c:36-37,399-425`).
2. **Wait for natural poll**: Tags sleep (MCU Sleep + AX5043 Deep Sleep) for `SHELF_POLL_IDLE_S = 300 s` by default (`label/include/shelf_config.h:126`), so average wait before transfer starts is **~150 s** (0–300 s). When the tag polls, the hub's `on_rx()` (`hub/src/main.c:519-561`) matches `prearmed[]`, clears the slot, replies `POLL_RSP` with `SM_CMD_DATA = 0x01`, and prints `POLL src=<addr> ...` over UART0 at 115,200 baud. Receiving `cmd=01`, the tag opens a `SHELF_LISTEN_WINDOW_S = 2 s` receive window (`label/include/shelf_config.h:56`, `label/src/main.c:382-396`) and switches to `SHELF_POLL_ACTIVE_S = 30 s` burst polling for subsequent cycles (`label/src/main.c:131-133,342-346`).
3. **Transfer kickoff (`_pump_queue` → `_run_job` → `_send_worker`)**:
   - `App.note()` sees `POLL src=...`, calls `_pump_queue(addr)` (`app.py:838-840`), which claims the single transfer slot (`self.sending = True`, `app.py:2820`) and starts `_send_worker()` (`app.py:2843`).
   - `_send_worker()` skips `_ping_hub()` (hub just spoke, `app.py:2239`), sends a **redundant** `_prearm(addr)` (`app.py:2886` — power audit P8: poisons the tag's *next* idle poll with a stale `cmd=01`), then sleeps `PUSH_SETTLE_S = 80 ms` (`hubhost.py:97`, `app.py:2896`).
4. **Frame 1 (`IMG_BEGIN`) + `BEGIN_SETTLE_S`**:
   - Sent alone via `S` line (`app.py:2904-2916`): ~10 ms RF + ~15 ms serial ≈ **~25 ms** (est.).
   - Tag ACKs *before* executing `on_begin()` (`shelflink.c:242-249`), then runs 50 ms green LED pulse + `panel_power_on()` (100 ms ramp) + `epd_open()` (200 ms RST + ~500 ms PON booster) ≈ **~0.85–0.9 s** measured (`hubhost.py:69`).
   - Server sleeps `BEGIN_SETTLE_S = 2.0 s` (`hubhost.py:68`, `app.py:2916`) → **~1.1 s of pure dead air** while the tag sits in FULLRX + CPU active (`shelfhw_poll_awake()`, `label/src/main.c:637-638`).
5. **Batched payload (`B` lines of up to 16 frames)**:
   - Each `B` line holds up to `BATCH_FRAMES = 16` frames (`hubhost.py:91`, `hub/src/main.c:138`), hex-encoded (~1,066 chars = **~93 ms** at 115,200 baud, est.).
   - Inside the hub, `batch_step()` (`hub/src/main.c:231-251`) sends each frame via `sl_send()` and waits for `SL_T_ACK` before sending the next (strict stop-and-wait: `9.6 ms DATA + ~1 ms tag RX→TX + 4.35 ms ACK + ~1 ms hub RX→TX ≈ 16 ms/frame`, est.).
   - One full 16-frame batch takes **~355–370 ms** (~93 ms serial TX + ~256 ms RF + ~5–20 ms `SENT` serial/USB latency, est.).
   - Batches are split at `OP_ZEND` (`_cut_at_zend()`, `app.py:2990-2996`), after which the server sleeps `decode_settle(zend) = 0.5 + 0.0008 × len_bytes` (`hubhost.py:59-65`, `app.py:2940-2941`) while the tag runs 8-pass `eco_decode()` (`eco_rx.c:243-266`) with radio still in FULLRX.
6. **Completion (`OP_END`) and the ~15 s panel refresh**:
   - Tag ACKs `OP_END`, starts non-blocking `epd_refresh_begin()` + 100 ms `refresh_timer` (`label/src/img_rx.c:262-274`), parks its radio 100 ms later (`tag_radio_park()`, `img_rx.c:237-242`), and sleeps the MCU between 100 ms ticks for **~14.6–15 s**.
   - **Server (`app.py:2958-2963`) does NOT wait** for this 15 s refresh: `_send_worker()` clears `self.sending = False` as soon as `OP_END` is ACKed.
   - **Standalone CLI (`hubhost.py:266`) DOES wait** `END_SETTLE_S = 20.0 s` (`hubhost.py:72`) and does not batch (`send_data()` uses `S` lines, `hubhost.py:208`).

#### Where the hub-owned time and tag charge go (estimates)

Assuming tag active-transfer draw = `9.5 mA (FULLRX) + 3.0 mA (CPU) = 12.5 mA`, extra TX delta over RX = `45.1 mA × 4.35 ms ≈ 196 µAs/ACK`, panel refresh = `8 mA × 15 s = 120 mAs` (`label/include/shelf_config.h:156-163`, `radio-ax5043.md:33`):

| Workload | Frames | Active RF + turn. | Serial TX/RX | Hard sleeps (settle) | **Hub-owned total** | Tag transfer charge | + Panel refresh | **Tag total** |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **Typical ECO label** (600 B BW + 200 B RED) | 34 (`B`×16) | ~0.52 s | ~0.22 s | **3.72 s (83%)** | **~4.5 s** | ~63 mAs | ~120 mAs | **~183 mAs** |
| **Heavy ECO label** (1,400 B BW + 600 B RED) | 76 (`B`×16) | ~1.20 s | ~0.48 s | **4.68 s (74%)** | **~6.4 s** | ~95 mAs | ~120 mAs | **~215 mAs** |
| **Raw dithered photo** (2×5,624 B) | 404 (`B`×16) | ~6.45 s | ~2.75 s | 2.08 s (18%) | **~11.3 s** | ~220 mAs | ~120 mAs | **~340 mAs** |
| **OTA firmware** (40.9 KB, unbatched `S`!) | 1,464 (`S`×1) | ~23.2 s | ~31–41 s | 0.60 s (1%) | **~55–65 s** | ~975 mAs | (flash ~65 mAs) | **~1,040 mAs** |

*Key finding*: For typical ECO labels, **~74–83% of hub-owned wall time is pure `cancel.wait()` dead air** (`PUSH_SETTLE_S` + `BEGIN_SETTLE_S` + 2× `decode_settle`), while the radio is completely idle! For OTA firmware, `_flash_worker()` (`app.py:1648`) still uses unbatched `S` lines instead of `B` lines, spending more than half the 55–65 s on per-frame serial/USB round trips.

### 1.3 Why multiple tags currently serialize (or collide)

1. **Single global transfer lock (`app.py:2679,2791,2820`)**: `_pump_queue()` returns immediately if `self.sending` is `True`. Only one `_send_worker` / `_flash_worker` / `_dump_worker` runs at a time.
2. **Existing interloper (`app.py:2259-2315,2945-2957`) is capped at 1 extra tag and rarely triggers on ECO images**:
   - Hard-coded to a single `inter` dict (max 2 concurrent tags) and only for `kind in ("image", "service")` with `staged` (`app.py:2268-2270`). `_flash_worker()` has no interloper hook at all (`app.py:1620-1677`).
   - **Almost never runs for ECO labels**: gated on `elif sent < len(frames) - step:` (`app.py:2948`). For a 34-frame ECO image with `step = 16`, after `BEGIN` (`sent=1`) and batch 1 (`sent=17`), `17 < 18` is barely true once; for ≤33 frames it is **always false**, so interloping is completely dead on typical labels!
   - **Checked only after `BEGIN_SETTLE_S` (2.0 s) and after `decode_settle()` (~1.0–1.6 s)**: any second tag polling during those sleeps misses `YIELD_WINDOW_S = 1.5 s` (`app.py:2259`) or its own 2 s listen window (`shelf_config.h:56`) before `_interloper_start()` is even called.
   - **Blocks the primary tag for 2.0 s**: `_interloper_start()` calls `cancel.wait(BEGIN_SETTLE_S)` (`app.py:2287`), stalling Tag A in FULLRX (~25 mAs wasted!) instead of sending Tag A's batches while Tag B resets its panel.
   - **Bugs in current interloper**: `_interloper_step()` (`app.py:2297-2315`) never waits `decode_settle()` after an interloper `OP_ZEND` (risking retries into `eco_decode()`), never records `self.tag_push` / `store.record_push()` on completion, and is abandoned permanently in `state="running"` if the primary transfer fails and returns early at `app.py:2938`.
3. **Single-radio, single-transaction hub (`hub/src/main.c:158`, `shelflink.c:24-31`)**:
   - One AX5043 radio, one `shelflink.c` request state (`state`, `req_dst`, `seq`), and one `blk_active` batch buffer targeting a single `blk_dst`.
   - While a batch is running, a `POLL` from another tag arriving during a hub TX burst is lost (tag retries). Worse, if a `POLL` arrives while the hub is in RX waiting for Tag A's ACK, `hub/src/main.c:542` transmits `POLL_RSP` immediately — colliding with Tag A's ACK! And if `sl_reply()` fails with `SL_ERR_RADIO`, `prearmed[i]` was already zeroed at `hub/src/main.c:530` (power audit P11).
4. **Fleet-size ceilings in hub firmware**:
   - `PREARM_SLOTS = 32` (`hub/src/main.c:36`, `app.py:2576`): queueing >32 tags returns `ERR full` (`hub/src/main.c:418`), so tags #33+ get `cmd=00` and sleep another 300 s.
   - `SL_PEERS = 8` duplicate table (`common/shelflink/sl_proto.c:3`): round-robin evicts after 8 distinct sources.
5. **Single-hub server architecture (`app.py:163-176,922-937`)**: `App` assumes 2 serial panes (`hub` + optional `tag` debug), one `hub_key()`, and one 115,200-baud hex-ASCII link (~5.7 KB/s payload ceiling).
6. **Hub's own panel refresh freezes the radio for ~15 s (P7)**: `hub/src/img_rx.c:133` calls blocking `epd_refresh()`, deafening the hub and holding `app.display_busy = True` (`hub_display.py:265`) for ~15 s (up to 60 s cold). Because `hub_display.py:46` defaults `timeout_s = 300` equal to `SHELF_POLL_IDLE_S = 300`, minor jitter drops tags off the display, triggering redraws that cause other tags' polls to fail (7.8 mAs each) and cascade into more redraws.

---

## 2. Options for Parallelism

### Comparison Summary (all throughput & charge figures are estimates)

| Option | Throughput gain | Tag battery impact (per image / idle) | Changes needed | Protocol compat | Risk |
|---|---|---|---|---|---|
| **1. Dead-time pipelining + N-tag scheduler** (generalize interloper, batch OTA, fix P8) | **2.5–3.5×** for ECO labels (~3–4 concurrent in settle holes); **2×** for OTA (`B` lines) | **0 to −25 mAs/image** (saves missed-window 2 s RX); **−350 mAs/OTA**; warns against N-way interleaving raw/OTA | Server only (`app.py`, `hubhost.py`) | **100% compatible** | Low |
| **2. Non-blocking hub panel refresh + fix P7** (use tag's & hub's 15 s refresh) | Eliminates **15 s hub blackouts** (and 20 s CLI `END_SETTLE_S`) | **−0.1 to −15 µA idle** (stops failed-poll cascades at 7.8 mAs/miss) | Hub firmware (`hub/src/img_rx.c`) + `hub_display.py` + `hubhost.py` | **100% compatible** | Low (needs `HUB_EPD_SOFT_RESET=1` / PB5 cut for concurrent serial) |
| **3. Poll-time scheduling & per-tag `SM_RSP_DELAY` staggering** | Eliminates ALOHA poll collisions & 32-slot `PREARM_SLOTS` cap; smooths bursts | **Saves battery**: **−25 mAs** per avoided futile `cmd=01`, **−7.8 mAs** per avoided poll collision; slight idle win | C1: Server only. C2: Hub firmware (`W<addr><hh>`) + server | **100% compatible** with deployed tags! (`SM_RSP_DELAY` already parsed in `label/src/main.c:335`) | Low |
| **4. Larger OTA payloads (`128 B`) + Windowed / Go-Back-N SACK** | **2.2–2.7×** raw photo & OTA speed; **−40% hub duty cycle** (from 128 B payload) | **−105 to −180 mAs/raw photo**; **−450 to −650 mAs/OTA** (fewer ACKs + shorter RX) | Hub + **all tags** (`shelflink`, `shelfmsg`, `img_rx`, `fw_rx`) + server | **Breaks wire protocol** (reflash hub + tags) | Medium (check 8051 IRAM/XRAM + PER on weak links) |
| **5. PHY upgrade: disable FEC + 32-bit preamble (P12) / 125 kbps** | **2.3–2.8×** air speed & **−60% hub duty cycle** | **−40 to −55% radio TX/RX charge** on both polls and transfers | Hub + **all tags** (`config.c` via AX-RadioLAB) | **Breaks PHY** (cannot talk to old tags) | Medium (−5 to −6 dB sensitivity; still −105/−106 dBm) |
| **6. Scheduled Broadcast / Multicast** (identical images & fleet-wide OTA) | **K×** for K identical tags (e.g., **50×** for 50-tag OTA; 1× hub airtime + tiny repair) | **Lower than unicast**: **0 ACKs** during bulk (−287 mAs/OTA, −79 mAs/raw photo) + ~40% shorter RX | Hub + **all tags** + server (`SL_T_MCAST`, temp addr switch `0xFFFF`, chunk bitmask) | **Breaks protocol** for multicast (old tags still work unicast) | Medium-High (clock sync, repair round, ~200–300 B tag XRAM) |
| **7. Multiple hubs on separate channels / sub-bands** | **N× linear** throughput & **10×–100×** legal duty cycle (moving to 869.525 / 869.85 MHz) | **0 µAs extra** (or **−30% TX** if 5 mW @ 869.85 MHz + P6) | Server multi-hub manager + channel config in hub & tags (`axradio_set_channel`, `SKCF` byte 7) | Legacy hub stays on `868.3` for old tags; new sub-band needs tag+hub channel support | Medium (server refactor from 2 panes; RF spacing ≥0.5 m) |

---

### Detailed Analysis of Each Option

#### Option 1: Dead-time pipelining + generalized N-tag scheduler (and why naive N-way interleaving hurts battery)

- **Critical battery trap with naive N-way interleaving**: On the tag, `label/src/main.c:637-638` runs `shelfhw_poll_awake()` with FULLRX on (**~12.5 mA = 12.5 mAs/s**) from `POLL` until `IMG_END`/`FW_END`. If the hub interleaves `N = 4` raw photos (each 9.2 s of solid transfer), every tag stays awake ~37 s instead of 11.3 s — adding **+25.7 s × 12.5 mA = +321 mAs per tag** (nearly **3×** the normal battery cost!), and risks hitting `IMG_TIMEOUT_TICKS` (30 s, `label/src/img_rx.c:30`) or `FW_TIMEOUT_TICKS` (10 s, `label/src/fw_rx.c:35`).
- **The battery-free way — Event-driven Dead-Time Pipelining**:
  - Replace `_send_worker()`'s single `inter` slot (`app.py:2899,2945-2957`) with a small transfer-session scheduler holding a dict of active sessions, each with `{addr, frames, sent, ready_at, kind}`.
  - Whenever Tag A enters a settle wait (`BEGIN_SETTLE_S`, `decode_settle`, `FLASH_ERASE_SETTLE_S`), set `session[A].ready_at = now + settle` and **immediately yield the hub** instead of sleeping in `cancel.wait()`.
  - During that window, the scheduler serves any newly-polled tag (sending its `BEGIN` so it catches its 2 s window and starts its own 2 s panel reset in parallel!) or sends a batch to another session whose `ready_at <= now`.
  - **Concurrency cap to protect tag battery**: Admit up to **3–4 concurrent ECO sessions** (because 34-frame ECO transfers are ~80% settle time, 3 tags finish in **~4.9 s total** instead of 13.5 s — **~2.7× throughput with ~0–5 mAs extra charge!**). For heavy raw photos or OTA, cap at **1 heavy transfer at a time** (opportunistically admitting an ECO tag only if its `BEGIN` + batches fit inside `BEGIN_SETTLE_S` / `FLASH_ERASE_SETTLE_S`, or deferring other tags via Option 3).
  - **Quick wins bundled here**:
    1. **Batch OTA firmware in `_flash_worker()`** (`app.py:1648`) using `_send_batch()` (`B` lines of 16): `shelflink.c:244` transmits the 4.35 ms `SL_T_ACK` *before* `fw_rx.c:148` runs `extflash_write()`, and AT25XE011 writes 28 bytes in ~1–2 ms (`flash.c:109,120-142`), completing before the ACK finishes! Cuts 41 KB OTA from **~55–65 s → ~25–30 s** and saves **~350 mAs per tag** (verify worst-case 3 ms page program on hardware).
    2. **Remove stale `_prearm(addr)` at `app.py:2886`** (P8) and lower `BEGIN_SETTLE_S` from 2.0 s toward 1.1–1.2 s after cold-panel testing (measured ~0.9 s, `hubhost.py:69`, saving ~11 mAs/image).
    3. Fix the 3 existing interloper bugs (`app.py:2287,2297-2315,2938`).

#### Option 2: Using the ~15 s panel-refresh window (tag side + hub display P7)

- **Tag's 15 s refresh**: Already overlapped in `app.py:2958-2963` (tag parks radio 100 ms after `OP_END` via `img_rx.c:237-242` and sleeps between 100 ms ticks; server immediately frees `self.sending`).
  - Remaining server gaps: (a) `hubhost.py:266` CLI still sleeps `END_SETTLE_S = 20.0 s`; drop it once `OP_END` is ACKed. (b) When `_send_worker()` clears `self.sending = False`, immediately check if any queued tag polled within the last `YIELD_WINDOW_S` instead of waiting for its next poll.
- **Hub's own 15 s panel refresh (P7)**:
  - `hub/src/img_rx.c:133` calls blocking `epd_refresh()`, stalling the hub's radio + serial loop (`hub/src/main.c:592-602`) for ~15 s (up to 60 s cold).
  - Port the tag's non-blocking `epd_refresh_begin()` + 100 ms `refresh_cb()` timer (`label/src/img_rx.c:235-274`) to `hub/src/img_rx.c`!
  - Even on an unmodified hub where PB5 shares UART RX and EPD RST (`hubhost.py:25-26`, keeping `app.display_busy = True` so host stays silent on serial), a non-blocking hub refresh lets `main()` keep calling `shelfhw_poll_awake()` so the hub **continues answering tag `POLL`s over the radio during the entire 15 s refresh** — eliminating failed-poll bursts (~7.8 mAs each)!
  - On hubs with the PB5-RST trace cut (`HUB_EPD_SOFT_RESET 1`, already default in `hub/include/shelf_config.h:31`), the host can even continue sending `S`/`B`/`Q` commands during the hub's 15 s refresh (removing `display_busy` blocking after `D` chunks are sent!).
  - Raise `hub_display.py:46` default `timeout_s` from `300` to `>= 720` (or `max(2.2 × tag.poll_s, 660)` per tag) to stop tags flapping off the hub screen.

#### Option 3: Poll-time scheduling & per-tag staggering (zero RX wait, zero battery penalty)

- **C1 — Predictive gated pre-arming (server-only, 100% compatible)**:
  - Each tag runs on a 32.768 kHz LPXOSC (`SHELF_WAKE_LPXOSC=1`, ±20–50 ppm → ±6–15 ms drift per 300 s). From `self.tag_seen[addr]` (`app.py:274`) and `poll_s` (`app.py:965-966`), the server can predict every tag's next check-in time to within <1 s.
  - Replace "pre-arm every enqueued tag immediately" (`app.py:2477`) with a **rolling pre-arm horizon** (e.g., send `Q<addr>` 10–15 s before a tag's predicted poll, and only admit as many tags per ~10 s slot as the hub can serve without stalling).
  - Tags that would collide with an active OTA or saturated window are simply **not pre-armed** on that cycle: they receive `cmd=00`, park their radio immediately (`SHELF_LISTEN_QUIET_MS = 0`, 0 ms wasted RX!), and get pre-armed on the next cycle. Also completely bypasses the `PREARM_SLOTS = 32` limit (`hub/src/main.c:36`) for fleets of 100+ tags!
  - Adding a hub `U<addr>` (un-arm) command (tiny hub-only change) lets the server cancel a pre-arm if a job is cancelled or preempted (also solving P8 cleanly).
- **C2 — Per-tag `SM_RSP_DELAY` phase staggering (hub + server only, 100% compatible with deployed tags!)**:
  - Every deployed tag ALREADY parses `RSP->payload[SM_RSP_DELAY]` (in 10 s units) in `label/src/main.c:335` and applies `if (ap_delay_s > interval) interval = ap_delay_s;` (`label/src/main.c:150-151`).
  - Today the hub only has one global `delay_hint` (`L<hh>`, `hub/src/main.c:32,426-436`). Adding a small per-tag delay table in the hub (`W<addr:4><hh>`, e.g., 32 slots × 3 B = 96 B XRAM, consumed once on that tag's next poll) lets the server **spread synchronized tags evenly across the 300 s cycle** (e.g., telling colliding tags on a 300 s cycle `delay = 31` [310 s], `32` [320 s], `33` [330 s] once).
  - For a 60-tag fleet at 300 s idle poll, staggering puts **1 tag every 5 s**: zero ALOHA poll collisions, zero queuing bursts, zero extra tag battery (actually saves a tiny amount of energy on the stretched interval!).
  - *Hub concurrency fix (P11)*: In `hub/src/main.c:528-542`, only clear `prearmed[i]` if `sl_reply()` returns `SL_OK`, and increase `SL_PEERS` in `sl_proto.c:3` from `8` to `32` (costs 96 B XRAM on hub; keep `8` on tag via `#ifndef SL_PEERS`).

#### Option 4: Larger OTA frames (`128 B`) + Windowed / Go-Back-N ACKs

- **Larger payloads (`SL_MAX_PAYLOAD`: 32 → 132 B, carrying 128 B chunks)**:
  - The hardware ALREADY allows it: `AX5043_REG_PKTMAXLEN = 0xC8` (200 B, `config.c:104`) and `PKTDATA_BUFLEN = 260` (`easyax5043.h:52`).
  - Cuts frame count by **4.6×** (raw photo: 404 → 90 frames; 41 KB OTA: 1,464 → 322 frames; 800 B ECO: 34 → 11 frames).
  - Cuts hub TX airtime (duty cycle) by **~36–41%** (amortizes the 2.24 ms preamble + 11 B MAC/SL/CRC header over 128 B instead of 28 B) and cuts tag ACK TX bursts by **~78%** (**−107 mAs/raw photo, −388 mAs/OTA**, est.).
  - RAM cost: `req_frame`/`rsp_frame` in `shelflink.c:31-32` grow by ~200 B XRAM total (on the tag, pairing with P10 `SHELFHW_HOST_RX_RING` shrink frees ~2 KB XRAM, `shelfhw.c:231-237`).
- **Windowed / Go-Back-N Block ACKs (1 ACK per 8–16 frames)**:
  - Currently each DATA frame pays ~4.35 ms `SL_T_ACK` + ~2 ms RX/TX turnaround = **~6.4 ms** (40% of a 28 B frame, 20% of a 128 B frame).
  - Because raw `IMG_CHUNK` streams directly into the IL0373 without a framebuffer (`label/src/img_rx.c:206`), **Go-Back-N** (hub sends `W = 8` frames back-to-back with ~0.5 ms inter-frame gap, last frame sets a `SL_F_ACKREQ` flag; tag replies once with the highest contiguous `seq` received and hub resumes from `seq + 1`) requires **zero extra RAM** on the tag and works uniformly for raw images, ECO `ZCHUNK`s, and OTA `FW_CHUNK`s! (For `ZCHUNK`s into `eco_buf[2560]` and `FW_CHUNK`s into erased SPI flash, a 16-bit selective-ACK bitmap is also feasible with ~20 B extra RAM.)
  - **Combined 128 B payload + 8-frame Go-Back-N**: `1 KB` transfers in **~214 ms** (~4.7 KB/s net vs ~1.75 KB/s today — **2.7× faster**), eliminating 87.5% of tag ACKs on top of the 4.6× frame reduction (**~97% fewer tag TX bursts**, saving **~160–180 mAs/raw photo** and **~550–650 mAs/OTA**, est.).
  - *Note on hub serial bottleneck*: With faster air transfers, 115,200-baud hex-ASCII (~5.7 KB/s) becomes the bottleneck; upgrading hub serial to **230,400 or 460,800 baud** or compact binary/base64 `B` lines keeps the radio fed.

#### Option 5: PHY speedup — disable FEC + shorten preamble (P12) / 125 kbps

- Current PHY: 100 kbps symbol rate with Rate-1/2 FEC (`50 kbps` net) and 112-bit preamble (`2.24 ms`).
- Switching to **100 kbps FSK without FEC** (raw pattern-match framing, 32-bit preamble + 32-bit sync = 0.64 ms) doubles net bit rate to 100 kbps and cuts preamble by 71%:
  - 32 B DATA frame drops from **9.6 ms → 4.1 ms** (**2.3× faster**, **−57% hub duty cycle**).
  - Combined with 128 B payload: **12.1 ms per 128 B** (**3.6× less hub duty cycle** than today!).
  - AX5043 datasheet (`AX5043-datasheet-onsemi.txt:782,800-813`) rates sensitivity at **−106 dBm** @ 100 kbps FSK (vs −111 dBm @ 50 kbps with FEC — only **5 dB** cost, or **−105 dBm** @ 125 kbps max bitrate with 187.5 kHz RXBW).
  - **Protocol impact**: Breaks PHY compatibility — requires regenerating `config.c` in AX-RadioLAB and flashing hub + all tags together (or running a second hub on a new channel with the new PHY during migration).

#### Option 6: Scheduled Broadcast / Multicast (identical images & fleet-wide OTA)

- **Highest-leverage use case**: **Fleet-wide OTA firmware** (every tag runs the exact same binary, `label/include/shelf_config.h:6`) and **shared promotional/status images**. Unicast OTA for 50 tags takes `50 × 13.8 s = 690 s` of hub TX (~19 hours at EU 1% duty cycle!); multicast sends the 41 KB binary **once** (~13.8 s, or ~3.9 s with Options 4+5) to all 50 tags simultaneously!
- **Hardware constraint & clean workaround**: AX5043 has only **one** `PKTADDR`/`PKTADDRMASK` comparator (`easyax5043.c:1037-1045`, `AND9347` Table 158) — no separate hardware broadcast address. To avoid waking tags on every neighbor packet (which wildcarding `PKTADDRMASK` permanently would do):
  1. **Rendezvous via `POLL_RSP`**: Server picks `T_start = now + 310 s` (one idle poll period ahead). As each target tag naturally polls, `POLL_RSP` returns a new command (`SM_CMD_MCAST` + 16-bit seconds-until-start + 8-bit group/session id, extending `SM_RSP_LEN` or using a 1-frame unicast `SM_OP_MCAST_SCHED`).
  2. **Zero-wait sleep until `T_start`**: Each tag sleeps normally until `T_start − 0.1 s` (LPXOSC ±50 ppm drifts only ±15 ms over 300 s, so a 100 ms guard costs only ~1.25 mAs!).
  3. **Temporary broadcast filter**: At `T_start`, each participating tag calls `sl_set_local(0xFFFF, SHELF_NET_ID)` (`shelflink.c:149`), receives the unacknowledged stream (`IMG_BEGIN/ZCHUNK/ZEND/END` or `FW_BEGIN/FW_CHUNK/FW_END`), records received chunks in an XRAM bitmask (1,462 OTA chunks = **183 B**; 2,560 B ECO plane = **12 B**), and writes chunks directly to `eco_buf[off]` or erased SPI flash (`OTA_IMAGE_ADDR + off`). (Note: raw uncompressed images cannot use random-access repair without a framebuffer; multicast images should use ECO planes or a single-pass full retransmit.)
  4. **Staggered unicast repair**: After `END`, each tag restores `sl_set_local(node_id, SHELF_NET_ID)`. Tags with 0 missing chunks immediately refresh / reboot! Tags with missing chunks poll after a staggered delay (random `0.1–2.0 s`) to fetch only their missing chunks via unicast.
- **Tag battery impact**: **Beats unicast!** Zero per-frame ACKs during the bulk transfer saves **~287 mAs/OTA** (and ~79 mAs/raw photo) plus ~40% less RX-on time (no per-frame ACK turnaround waits).
- **Code/RAM headroom check**: `Documentation/ota-update.md:183-186` notes ~2 KB headroom at 40.9 KB, though `AXRADIO_ALL_MODES 0` (`easyax5043.c:85`, build 45 in `build-log.md:50`) reduced the label `.hex` from 121 KB to 106.6 KB (~36–38 KB binary, ~5–7 KB free in the 43,006 B OTA window). IRAM is completely full (`label/build/firmware.mem:22`: 0 spare internal RAM, 154 B stack), so all multicast state must live in `__xdata` (plenty of room once P10 trims `host_rx_buf` on the label, `shelfhw.c:231-237`).

#### Option 7: Multiple hubs on different channels (and better EU sub-bands)

- **Why it matters**: A single hub has one half-duplex radio and one legal TX duty-cycle budget. Adding `M` hubs on `M` non-overlapping channels scales BOTH wall-clock throughput AND legal airtime linearly by **`M×`** with **0 µAs extra tag battery**!
- **Frequency plan (AX5043 150 kHz RX BW → ≥200 kHz channel spacing)**:
  - **868.000–868.600 MHz** (EU Band h1.4, **1% DC**, 25 mW / +14 dBm ERP): up to **3 channels** (`868.100`, `868.300` [legacy], `868.500 MHz`). Each separate physical hub gets its own 1% (36 s/h).
  - **869.400–869.650 MHz** (EU Band h1.6, **10% DC**, 500 mW / +27 dBm ERP): **1 channel** (`869.525 MHz`) — **10× the legal airtime of 868.3 MHz** (360 s/h) with zero range loss! Only +1.225 MHz above 868.3 MHz, well inside the AX5043's 5 MHz VCO range (`radio-ax5043.md:57`) and the PCB antenna's match.
  - **869.700–870.000 MHz** (EU Band h1.7/P, **no DC limit / 100%**, ≤5 mW / +7 dBm ERP; or 1% at 25 mW): **1 channel** (`869.850 MHz`) — **unlimited legal duty cycle** for indoor ranges! Dropping conducted TX power to ~7–9 dBm (≤5 mW ERP) still gives ~113–118 dB link budget at −111 dBm (with FEC) and cuts tag TX current from 54.6 mA to ~16–21 mA!
  - *Avoid* `868.700–869.200 MHz` (0.1% DC = 3.6 s/h — too tight for image pushes).
- **Hardware / firmware / server changes**:
  - **Radio engine**: `easyax5043.c:2171` ALREADY has `axradio_set_channel(chnum)`! Define a multi-channel `axradio_phy_chanfreq[]` table in `config.c` (`axradio_phy_nrchannels = 5`: `868.300`, `868.100`, `868.500`, `869.525`, `869.850 MHz`).
  - **Tag channel assignment**: Store `channel` in the currently-unused byte `rec[7]` of the tag's existing CRC-protected `SKCF` flash record at `0x002000` (`label/src/shelf_id.c:174-188,229`) and add a `SM_OP_SET_CHAN` opcode (default 0 = `868.300 MHz` for backwards compatibility and factory-reset fallback!).
  - **Hub**: Add a serial command `C<ch>` (or compile-time channel) and optional `TXPWR` selection for `869.850 MHz` (≤5 mW ERP). Keep co-located hub antennas ≥0.5–1 m apart (and prefer different sub-bands ≥325 kHz apart) to avoid TX→RX front-end blocking (AX5043 adjacent-channel rejection is up to 47 dB, `AX5043-datasheet-onsemi.txt:65`).
  - **Server (`app.py`)**: Refactor `App` from 2 hardcoded panes (`hub_key()` / `tag_key()`, `app.py:163-176,922-937`) to a list of `HubController` instances, each with its own serial port, transfer scheduler, `prearmed` tracker, and channel/duty-cycle budget; map each tag to its assigned hub/channel (or auto-bind to whichever hub hears its `POLL`).

---

## 3. EU 868 MHz Duty-Cycle Math

Under **CEPT ERC Recommendation 70-03 (Annex 1) / ETSI EN 300 220-2**, duty cycle is the ratio of cumulative transmitter on-time in any **1-hour observation window** (`3,600 s`). Because **the hub transmits >90% of downlink airtime** for the entire fleet while each individual tag only sends ~64 ms/hr of idle polls (~0.0018%) plus ACKs, **the hub is always the duty-cycle limit**.

### 3.1 Hub TX airtime per operation (estimates, 0% retries)

| Operation | Current PHY (100 kbps, FEC 1/2, 112-bit pre., 28 B chunks) | Optimized PHY+Frame (100 kbps, no FEC, 32-bit pre., 128 B chunks) |
|---|---:|---:|
| Idle `POLL_RSP` (1 tag @ 300 s = 12/hr) | 4.8 ms (`57.6 ms/hr/tag`) | ~1.5 ms (`18.0 ms/hr/tag`) |
| **Typical ECO label** (600 B BW + 200 B RED) | **~301 ms** (34 frames) | **~95 ms** (11 frames) |
| **Heavy ECO label** (1,400 B BW + 600 B RED) | **~705 ms** (76 frames) | **~200 ms** (20 frames) |
| **Raw dithered photo** (11,248 B) | **~3.87 s** (404 frames) | **~1.07 s** (90 frames) |
| **Unicast OTA firmware** (40,921 B) | **~13.8 s** (1,464 frames) | **~3.88 s** (322 frames) |

*Idle polling tax (current PHY)*: 50 tags = **2.88 s/hr** (8% of 1% budget); 100 tags = **5.76 s/hr** (16%); 500 tags = **28.8 s/hr** (80% — polling alone nearly exhausts 1% at 300 s!).

### 3.2 Legal pushes per hour per hub by EU sub-band (estimates, 0% retries)

| EU Sub-band (ERC 70-03 Annex 1) | Center freq(s) (150 kHz BW) | Max ERP | Duty cycle (TX s/hr) | Typical ECO (800 B) | Heavy ECO (2 KB) | Raw photo (11.2 KB) | Unicast OTA (41 KB) |
|---|---|---:|---:|---:|---:|---:|---:|
| **868.0–868.6 MHz** *(current)* | `868.300` (+ `.100`, `.500`) | 25 mW (+14 dBm) | **1.0%** (`36.0 s/hr`) | **~120/hr** *(~110 w/ 50 tags)* | **~51/hr** *(~47)* | **~9.3/hr** *(~8.5)* | **~2.6/hr** *(~2.4)* |
| **868.0–868.6 MHz** + **Opt 4+5** | `868.300 MHz` | 25 mW (+14 dBm) | **1.0%** (`36.0 s/hr`) | **~379/hr** *(~369)* | **~180/hr** *(~175)* | **~33/hr** *(~32)* | **~9.3/hr** *(~9.0)* |
| **869.4–869.65 MHz** *(current PHY)* | **`869.525 MHz`** | **500 mW** (+27 dBm) | **10.0%** (`360.0 s/hr`) | **~1,200/hr** *(~1,190)* | **~510/hr** *(~506)* | **~93/hr** *(~92)* | **~26/hr** *(50-tag mcast = 4% of 1 hr!)* |
| **869.4–869.65 MHz** + **Opt 4+5** | **`869.525 MHz`** | **500 mW** (+27 dBm) | **10.0%** (`360.0 s/hr`) | **~3,780/hr*** | **~1,800/hr*** | **~336/hr** | **~93/hr** |
| **869.7–870.0 MHz** *(≤5 mW)* | **`869.850 MHz`** | **5 mW** (+7 dBm) | **No limit** (`3,600 s/hr`) | *Wall-time limited (~2,200/hr pipelined)* | *Wall-time limited* | *Wall-time limited (~318/hr)* | *Wall-time limited (~138/hr batched)* |
| **868.7–869.2 MHz** *(avoid)* | `868.950 MHz` | 25 mW (+14 dBm) | **0.1%** (`3.6 s/hr`) | ~12/hr | ~5/hr | <1/hr | 0.26/hr |

*\*At >1,000 ECO pushes/hr, wall-clock settle times & serial throughput become the limit before duty cycle.*
*Note on LBT + AFA*: ETSI EN 300 220 also allows replacing the 1% fixed duty cycle in `868.0–868.6 MHz` with compliant Listen-Before-Talk + Adaptive Frequency Agility (up to ~100 s/hr per 200 kHz channel ≈ 2.8%), though moving to **`869.525 MHz` (10%, 360 s/hr)** or **`869.850 MHz` (100% @ 5 mW)** is far simpler and yields 3.6×–36× more budget than LBT+AFA.
*Note on TX power compliance*: `config.c:9,95-96` sets **15.0 dBm conducted** (`TXPWRCOEFFB = 0x0FFF`). On `868.3 MHz` (14 dBm / 25 mW ERP limit), compliance relies on ≥1 dB PCB/antenna loss; on `869.525 MHz` (+27 dBm ERP limit) there is >12 dB of regulatory margin; on `869.850 MHz` (+7 dBm ERP limit for 100% DC), `TXPWRCOEFFB` must be lowered to ≤7–9 dBm conducted.
*Practical note*: The server should also track a sliding 1-hour hub TX airtime meter (easy to compute from sent frame lengths + `att=N`!) so bulk jobs automatically pace themselves within the sub-band's legal cap.

---

## 4. Recommended Ordered Plan (Smallest Change First)

### Phase 1 — Server-only (`ShelfKit-Server`), **keeps current OTA format & existing hub/tag firmware**

1. **Fix P8 & clean up immediate wins (`app.py`, `hubhost.py`, `hub_display.py`)**:
   - Remove the redundant `self._prearm(addr)` at `app.py:2886`.
   - Raise `hub_display.py:46` default `timeout_s` from `300` to `720` (stops P7 flapping redraws).
   - Drop `time.sleep(END_SETTLE_S)` in `hubhost.py:266`.
   - Switch `_flash_worker()` (`app.py:1648`) from `_send_frame()` to `_send_batch()` (`B` lines of 16) — **~2× faster OTA and ~350 mAs saved per tag** (verify worst-case flash program latency on one test tag).
2. **Event-driven dead-time pipelining + N-tag scheduler (`app.py`)**:
   - Replace the single `inter` variable (`app.py:2259-2315,2945-2957`) with a multi-session scheduler tracking per-session `ready_at` (covering `BEGIN_SETTLE_S`, `decode_settle`, `FLASH_ERASE_SETTLE_S`).
   - Fix the 3 interloper bugs (missing `decode_settle`, missing `tag_push`/`store.record_push`, abandoned `inter` on primary error).
   - Cap concurrency to **3–4 ECO transfers** or **1 heavy raw/OTA transfer** so tag RX time never balloons.
   - Add a **sliding 1-hour hub TX airtime tracker** in `app.py` for EU duty-cycle visibility/pacing.
3. **Predictive rolling pre-arming (`app.py`)**:
   - Predict each tag's next poll from `tag_seen` + `poll_s`, and send `Q<addr>` only for tags polling soon that fit in the hub's capacity window (solves both the 32-slot `PREARM_SLOTS` cap and simultaneous `cmd=01` battery burn).

### Phase 2 — Hub-only firmware + Server, **keeps current OTA format & deployed tags untouched**

4. **Non-blocking hub panel refresh (`probes/galileo/src/img_rx.c`)**:
   - Port `label/src/img_rx.c`'s 100 ms `refresh_cb()` timer to the hub so the hub keeps answering tag `POLL`s during its 15 s display refresh (fixes P7 failed-poll cascades; with PB5-RST cut / `HUB_EPD_SOFT_RESET=1`, host commands work during refresh too).
5. **Hub fleet-scaling commands (`probes/galileo/src/main.c`, `common/shelflink/sl_proto.c`)**:
   - Add `U<addr>` (un-arm) and `W<addr><hh>` (per-tag one-shot `SM_RSP_DELAY` staggering) — uses `SM_RSP_DELAY` already deployed in every tag to permanently spread synchronized fleets evenly across the 300 s cycle with **zero tag battery cost**!
   - Fix P11 in `hub/src/main.c:528-542` (only clear `prearmed[i]` when `sl_reply()` succeeds).
   - Bump hub `SL_PEERS` (`sl_proto.c:3`) from `8` → `32` and optionally raise hub UART baud (`115200` → `230400`/`460800`).

### Phase 3 — Multi-Hub + High-Duty-Cycle Sub-Band, **needs hub + tags reflashed (staged migration possible)**

6. **Multi-channel table & `869.525 MHz` (10% DC) / `869.850 MHz` (100% @ 5 mW) (`config.c`, `shelf_id.c`, `app.py`)**:
   - Add multi-channel `axradio_phy_chanfreq[]` (`868.300`, `868.100`, `868.500`, `869.525`, `869.850 MHz`) and persist tag channel in unused `SKCF` byte `rec[7]` (`shelf_id.c:229`, default 0 = `868.300 MHz`).
   - Refactor `App` (`app.py`) from 2 fixed panes to `N` `HubController` instances.
   - **Migration without bricking**: Keep one hub on `868.300 MHz` for legacy/factory-reset tags; OTA-upgrade tags to channel-aware firmware, then send `SM_OP_SET_CHAN` to migrate them onto a `869.525 MHz` (10× legal airtime!) or `869.850 MHz` (unlimited indoor airtime!) hub.

### Phase 4 — Wire Protocol & PHY Overhaul, **breaks compatibility — reflash hub + all tags together** (or migrate via a Phase-3 second hub)

7. **128 B payloads + Go-Back-N windowed ACKs (`shelflink`, `shelfmsg`, `img_rx`, `fw_rx`)**:
   - Raise `SL_MAX_PAYLOAD` from 32 → 132 B (128 B chunks; already fits `PKTMAXLEN = 200`, pair with P10 `SHELFHW_HOST_RX_RING` trim on label for XRAM headroom) + 8-frame Go-Back-N SACK.
   - Cuts hub TX airtime ~40%, boosts raw/OTA speed ~2.7×, and saves ~160–180 mAs/raw photo and ~550–650 mAs/OTA.
8. **Scheduled Multicast for fleet OTA & shared images (`shelflink`, `fw_rx`, `img_rx`, `hub`, `app.py`)**:
   - Rendezvous via `POLL_RSP` (`T_start`), temporary `sl_set_local(0xFFFF, net_id)`, unacked bulk stream + XRAM chunk bitmask + staggered unicast repair. Turns a 50-tag OTA from hours into a ~1-minute single broadcast with *less* tag battery than unicast.
9. **PHY speedup (P12: disable Rate-1/2 FEC + 32-bit preamble at 100/125 kbps in AX-RadioLAB `config.c`)**:
   - Bundles cleanly with Step 7/8 as a single breaking radio-format bump (v2), cutting air time and hub duty cycle by another **2.3–2.8×** (combined **~3.6×** with 128 B chunks) and cutting tag radio energy nearly in half.
