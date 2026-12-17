# ShelfKit

**Supermarket shelf labels, repurposed into little e-paper screens you own.** ShelfKit turns
SES-imagotag / Vusion price tags — both **Europa** (2.6" 152×296 BWR, AX8052F143 868 MHz, CR2450)
and **Ganymede** (7.4" 800×480 4-colour BWRY, EFR32FG22 2.4 GHz IEEE 802.15.4, 4× CR2450) — into a
fleet you drive from your own computer: custom firmware for the tags and USB hubs (**Galileo** and
**Juno**), and a local web app that pushes images and runs small apps on them.

No vendor cloud, no gateway subscription, nothing phoning home. Everything is built from source with
SDCC, Arm GNU Toolchain (`arm-none-eabi-gcc`), and Python's standard library.

![ShelfKit fleet view](Documentation/screenshots/fleet.png)

*The Fleet screen: every tag that checked in, at true panel size on its shelf, with its state,
battery and the exact frame it is showing.*

## What it can do

- **Push any image to any tag.** Pick a picture, choose fit and dither, see exactly what the glass
  will show, and send it. The image goes out at the tag's next check-in using multi-colour ECO
  chain-code compression (supporting 2 to 8 colours), so a 2.6" BWR label takes ~30 radio frames
  instead of 404, and an 800×480 4-colour BWRY label takes ~224 frames (~4.3 s over 802.15.4)
  instead of 3,432 — automatically falling back to plain chunks for heavily dithered photos.
- **Run apps on tags.** Small Python apps (*InkServices*) own a tag's screen: they draw it, update it
  on a timer and react when someone taps the tag with a phone. A pill tracker, weather with the moon
  phase, and a hello-world counter come with it.
- **Tap a tag, get its page.** Each tag's NFC chip holds a link to `/tag/<ID>` on your server. A
  phone tap opens that tag's app page with its buttons, and the tag shows the result.
- **Design screens as text.** *InkLayout* is a small XML layout language made for this panel:
  rows, grids, text that fits, icons, the three colours, and a renderer that tells you what
  overflowed. It is simple enough that a cheap AI model can write layouts from a skill file.
- **Build apps in the browser, with an AI agent.** The Develop screen has a code editor, a virtual
  tag and the phone page side by side. Describe a change and the agent (Claude, OpenAI, DeepSeek or
  Mistral, with your own key) proposes files you can diff, try on the virtual tag, then accept or
  reject. Every save keeps a checkpoint to go back to.
- **Look after the fleet.** Over-the-air firmware updates (16-bit for AX8052, 24-bit with CRC-32
  for >64 KB ARM boards), wireless ID assignment, flash read-back, factory reset, responsive
  planet-and-moon service labels tailored to each panel size, and per-tag battery history with a
  drain estimate.
- **Sip power.** Between polls the radio, the MCU and the panel rail are all asleep. The check-in
  interval adapts (30 s while busy, 5 min idle, up to a day with no hub in range), so a lost tag can't
  drain itself.

## Apps on your tags

<img src="Documentation/screenshots/tag-apps.png" alt="Pill tracker and weather screens as the tag shows them" width="560">

*Real renders at 2×, exactly the pixels the tags get: the pill tracker after the reminder time and
after a tap, and the weather app.*

An app is a folder in `ShelfKit-Server/inkapps/` with an `app.py` and, usually, a `layout.xml`. This
is the whole hello app:

```python
from shelfkit.inkservices import InkApp

app = InkApp("hello", title="Hello", description="A counter and a message, set from your phone",
             layout="layout.xml")
app.config_field("greeting", label="Greeting", default="Hello!")   # also: time, date, number, choice, toggle

@app.data
def data(tag):
    return {"greeting": tag.config.get("greeting", ""), "n": tag.data.get("n", 0)}

@app.button("Press me")
def press(tag):
    tag.data["n"] = tag.data.get("n", 0) + 1
```

```xml
<screen padding="6" gap="6">
  <row bg="black" padding="4 6"><text color="white" bold="true" size="16">{{ tag.alias }}</text></row>
  <text size="14" bold="true" fit="shrink">{{ data.greeting }}</text>
  <text size="64" bold="true" color="red" fit="shrink">{{ data.n }}</text>
</screen>
```

The host takes care of the rest:
- Each app gets its own SQLite file with per-tag settings and data.
- `@app.every(minutes=30)` runs on a scheduler.
- `@app.on_tap` fires when the tag is tapped. The tag reports the tap over the radio, so it
  reaches the app on that tag even when no phone page opens or the web address is down.
  `@app.on_open` fires when a phone opens the tag's page.
- A screen identical to the last one is never sent, which saves the battery.
- An app that crashes logs its error and leaves every other tag alone.

<table><tr>
<td width="72%"><img src="Documentation/screenshots/apps.png" alt="The Apps screen"></td>
<td width="28%"><img src="Documentation/screenshots/phone.png" alt="A tag's phone page"></td>
</tr><tr>
<td><em>The Apps screen: the installed apps on the left; for each one the tags it runs on, its
settings, what a phone tap does, its timers, and per tag the settings, the phone buttons to try,
stored data and the log.</em></td>
<td><em>What a phone sees after tapping the tag. Plain HTML, no script, so it works in any browser.</em></td>
</tr></table>

### Develop

![The Develop screen](Documentation/screenshots/develop.png)

*The Develop screen: the app's files with an outline and live layout checks, and the agent beside
them. Here it was asked to make the count bigger: it planned, changed `layout.xml`, checked the
result without running it, and shows the new screen before anything is saved.*

- **Code**: an editor with InkLayout and Python highlighting, an outline, go-to-definition, and a
  file explorer (right-click for new, duplicate and delete).
- **Virtual tag** and **Phone**: the app's screen and its phone page, live, with the buttons and an
  NFC tap to try. Pop the virtual tag out into its own window or hide it.
- **Settings**: the app's variables and secrets, kept in the server's database rather than the
  app's folder. Code reads them with `tag.var("name")` and `tag.secret("name")`; the agent sees
  the variables and only the *names* of secrets, and you type a secret's value when you accept.
- **Versions** and **Debug**: checkpoints to diff and restore, and the app's log and stored data.

AI keys go under **Settings › AI services**. They stay in the server's database and are only sent
to that service. Keys for the web services your apps call (weather, calendars) go there too, as
named API tokens an app reads with `tag.token("name")`.

The **layout playground** (`/inkapps.html`) renders InkLayout as you type, and
`GET /api/layout/skill` hands a model everything it needs to write layouts. See
[Documentation/InkServices.md](Documentation/InkServices.md) for the vision and
[Documentation/InkLayout.md](Documentation/InkLayout.md) for the language.

## The rest of the web app

| | |
|---|---|
| ![Inspector](Documentation/screenshots/inspector.png) | |
| **Inspector**: a tag's frame, alias, notes, shelf slot, battery history, and (folded away) ID, firmware update, flash read-back and reset. | |
| ![Queue](Documentation/screenshots/queue.png) | ![Hub](Documentation/screenshots/hub.png) |
| **Queue**: every command waits for its tag's next check-in, with live progress and **Cancel all**. | **Hubs**: every hub and debug port with its serial port, live log, handshake lines, a reset button, and the hub's own e-paper panel. |
| ![Flash](Documentation/screenshots/flash.png) | ![Settings](Documentation/screenshots/settings.png) |
| **Flash**: program a chip from the page, via the AXSDB debugger or the serial bootloader. | **Settings**: thresholds, fleet layout, the address phones use for tag pages, the USB debugger, CSV import/export and the AI services. |

Every screen comes in light and dark (Settings › General, or `?theme=light` / `?theme=dark` in the
address).

## How it works

```
 tag (battery)                                    hub (USB serial)              host
 ┌────────────────┐   POLL  ───────────────────►  ┌──────────────┐   hex lines  ┌──────────────┐
 │ AX8052F143     │   ◄─────── POLL_RSP (ACK)      │ AX8052F143   │  ◄────────── │ ShelfKit-    │
 │ + GDEW026Z39   │   ◄─────── DATA: CHUNKs ─────  │ + serial UART│  ──────────► │ Server       │
 └────────────────┘   ───────► ACK                 └──────────────┘   SENT …     └──────────────┘
```

- **Tags poll; the hub answers.** A tag wakes, sends a tiny `POLL`, and listens for a moment. If
  something is queued for it, the hub streams the image, and the tag writes the chunks straight into
  the panel controller, since there is no RAM for a frame buffer.
- **So everything is queued.** Nothing is fired at a tag when you click. Commands wait for that tag's
  next poll, and the server *pre-arms* the hub so the poll reply says "stay awake, data follows".
- **The link is reliable**: sequence numbers, jittered retries, duplicate filtering and a 3-byte
  on-air address. See [Documentation/wireless-link.md](Documentation/wireless-link.md).
- **NFC wakes a tag.** Hold a phone to it and the tag checks in within a second, then again shortly
  after, so whatever the tap did shows up quickly.
- **The server** is plain Python (`pyserial` and `pillow` are the only dependencies): web UI, image
  pipeline, app host and SQLite state, on one port.

## What works today

| Area | State |
|---|---|
| Tag firmware | **Europa (2.6" BWR)** and **Ganymede (7.4" BWRY)** working on hardware: adaptive polling with back-off, raw & multi-colour ECO images, persistent identity in SPI flash, wireless OTA, deep sleep (AX8052 sleep / EFR32FG22 EM2) |
| Hub firmware | **Galileo** (AX8052, 868 MHz) and **Juno** (CC2531 USB stick, 2.4 GHz IEEE 802.15.4 ch 25) working on hardware: relays polls, images, batches and flash read-backs over the same serial command channel |
| OTA updates | **Working on hardware for both Europa and Ganymede.** SPI-flash staging with CRC & `SKBD` board-ID verification, real chip reset, flashed by each board's bootloader ([design](Documentation/ota-update.md), [Ganymede bring-up](Documentation/ganymede-bringup.md)) |
| Server | Fleet, Queue, Logs, Diagnostics, Apps, Develop, Flash, Hubs and Settings screens; a tag inspector reachable from anywhere |
| InkServices | App SDK, per-app SQLite stores, timers, NFC-tap hooks, phone pages at `/tag/<ID>`, duplicate-push suppression; pill, weather and hello apps |
| InkLayout | Layout language, renderer with overflow warnings, playground, model skill file, CLI (`python -m shelfkit.inklayout render`) |
| Develop | In-browser editor, virtual tag and phone page, checkpoints, app variables and secrets, and an AI agent (Claude, OpenAI, DeepSeek, Mistral) that proposes changes you review |
| Storage | One SQLite file: tags, aliases, shelf positions, last frames, battery history, power measurements, settings and the event log |
| Tag power | Radio in deep sleep, MCU sleeping, panel rail off between polls. **The figures are datasheet models, not measurements.** See [power](ShelfKit-Firmware/jupiter/europa/README.md#power) and [the deep dive](Documentation/power-deepdive.md) |
| Honest gaps | The command queue is in memory, so a restart forgets pending pushes. There is no auth, so keep the admin page on localhost. Tag firmware doesn't yet put its own ID into the NFC link (below). Apps run in the server process. No partial refresh yet. Power still needs metering on a real tag |

## Getting started

### 0. Check your computer

```
setup.cmd               # Windows
sh setup.sh             # Linux / Raspberry Pi / macOS
```

This creates `.venv` with the server's packages (and makes it again when it no longer works, such as
after copying the folder from another computer), then lists which tools for building and flashing each
board are installed and how to get the rest. Add `--install` to also install the ones that can be
installed automatically. Only the part marked "needed" is required to run the server.

### 1. Firmware

You need [SDCC](https://sdcc.sourceforge.net/) (verified with 3.6.0) for the 8051 boards, and the
Arm GNU Toolchain (`arm-none-eabi-gcc`) for Ganymede. Every target builds with one script:

```
python ShelfKit-Firmware/tooling/build-all.py                                # Europa + Galileo + AX8052 bootloader
python ShelfKit-Firmware/tooling/build-all.py --targets ganymede,ganymede-boot  # Ganymede app + 16 KB EFR32FG22 bootloader
python ShelfKit-Firmware/tooling/build-all.py --targets juno                 # Juno CC2531 802.15.4 USB hub
```

For **Europa**, this writes `Release/shelfkit-europa-latest.hex` (app-only OTA), `shelfkit-galileo-latest.hex`,
`shelfkit-ax8052-bootloader-latest.hex`, and `shelfkit-europa-full-latest.hex` (first flash via
[axsem-flasher.py](ShelfKit-Firmware/tooling/axsem-flasher.py) or the server's Flash screen).
For **Ganymede**, it writes `Release/shelfkit-ganymede-full-latest.hex` (bootloader + app for first
SWD flash with pyOCD; see [ganymede-bringup.md](Documentation/ganymede-bringup.md)) and
`Release/shelfkit-ganymede-latest.hex` (app-only at `0x4000`, for wireless 24-bit OTA).
Details are in [tooling/README.md](ShelfKit-Firmware/tooling/README.md).

Two more label families have buildable skeletons, not working firmware yet:
[jupiter/io](ShelfKit-Firmware/jupiter/io/README.md) (TI CC2510, SDCC) and
[saturn/zbs243](ShelfKit-Firmware/saturn/zbs243/README.md) (SoluM ZBS243, SDCC). Build them with
`--targets io,saturn` (or `every`).

### 2. The server

The quickest way is the start script in the repo root. On first run it creates a `.venv`,
installs the requirements into it (again whenever `requirements.txt` changes), then starts the
server. Arguments are passed through:

```
start.cmd hub=COM4                 # Windows
./start.sh hub=/dev/ttyUSB0        # Linux / Raspberry Pi
```

Or by hand:

```
pip install -r ShelfKit-Server/requirements.txt        # pyserial, pillow
python ShelfKit-Server/shelfkit-server.py hub=COM4
```

It opens the page in your browser. **Fleet** shows tags as they check in
and **Apps** puts an app on a tag. State lives in `ShelfKit-Server/data/shelfkit.db`; `--db PATH`
puts it elsewhere.

### 3. Phones and NFC

Tag pages are served on the same port as everything else, at `/tag/<ID>`. To reach them from a
phone:

1. Put a reverse proxy in front and **forward only `/tag/`** (and the legacy `/t/`). The rest of
   the port is the admin page, which can flash chips and drive serial ports.
2. Enter the proxy's address under **Settings › Address phones use**. The Apps screen then shows
   each tag's exact link.
3. Write `https://<your-proxy>/tag/<ID>` to the tag with any NFC writer app.

> Today's tag firmware rewrites the NFC chip at boot. Build with `SHELF_NFC_NDEF_SYNC 0` until
> it learns to keep your link and fill in its own ID. That is the next firmware step, and it keeps
> one shared binary for every tag.

### 4. Scripting

Everything the page does is a JSON API on the same port. The endpoints are listed at the top of
[webapp.py](ShelfKit-Server/shelfkit/webapp.py) and
[inkservices/web.py](ShelfKit-Server/shelfkit/inkservices/web.py). Requests from a foreign `Origin`
are refused. For the shell, [hubhost.py](ShelfKit-Server/shelfkit/hubhost.py) can push an image
without the page.

### 5. Making a release

`Release/` is git-ignored build output, so a release is a git tag plus four HEX files:

```bash
python ShelfKit-Firmware/tooling/build-all.py --version 1.0.0   # names the files -1.0.0
git tag -a v1.0.0 -m "ShelfKit 1.0.0" && git push origin main --tags
```

Attach `shelfkit-europa-1.0.0.hex`, `shelfkit-galileo-1.0.0.hex`, `bootloader-1.0.0.hex` and
`shelfkit-europa-full-1.0.0.hex` to a GitHub release for that tag. The full bundle is the one to flash on a
tag, because the app-only hex skips the bootloader. The `.map` files stay out.

## Repository layout

| Path | What it is |
|---|---|
| `ShelfKit-Firmware/` | Firmware, one folder per board by fleet name: `jupiter/` (SES-imagotag tags: `europa/`, `io/`, `ganymede/`), `saturn/` (SoluM), `probes/` (hubs: `galileo/`, `juno/`, `voyager/`, `mariner/`), `telescopes/hubble/` (power meter), `platform/` (code per chip: AX8052 bootloader/SDK, EFR32xG22 OTA bootloader & RAIL, CC25xx drivers), `common/` (the protocol every board shares), `tooling/` (build, flash, OTA, ID scripts). See [Documentation/fleet](Documentation/fleet/README.md) |
| `ShelfKit-Server/` | The web app, image pipeline, `shelfkit/inkservices/` (app host), `shelfkit/inklayout/` (layout language) and `inkapps/` (the apps). See its [README](ShelfKit-Server/README.md) |
| `ShelfKit-Portable/` | Tags that also talk Bluetooth, and the Android app for them. New and not yet run on a tag. See its [README](ShelfKit-Portable/README.md) |
| `Mechanical/` | 3D-printed parts: a Raspberry Pi case with plug-in hubs. See its [README](Mechanical/README.md) |
| `Documentation/` | Protocol, power, NFC, OTA and panel notes, datasheets, plans, screenshots |
| `Resources/`, `Data/` | Sample images; captured flash dumps |

## Where this is going

- **More apps from the [InkServices idea list](Documentation/InkServices.md)**: waste collection,
  commute, calendar, chores, a message board.
- **Install apps from git**, each in its own process, with an advisory AI review before an app is
  enabled.
- **Firmware**: keep the NFC link and fill in the tag's ID, poll faster for a minute after a tap,
  partial refresh, and more panel sizes than 152×296.
- **Integrations**: Home Assistant over MQTT, webhooks, and a persistent job queue.

Deliberately out of scope: multi-user accounts, a drag-and-drop editor and a native mobile app. The
web pages are the app.

## Documentation

| Document | Contents |
|---|---|
| [AGENTS.md](AGENTS.md) | For AI agents: boards, rules, where things are, and the `shelfkit` MCP that controls the running server |
| [InkServices.md](Documentation/InkServices.md) | The apps vision: what InkServices are for, the app ideas |
| [InkLayout.md](Documentation/InkLayout.md) | The layout language, renderer, skill file and status |
| [plans/2026-11-11-inkservices.md](Documentation/plans/2026-11-11-inkservices.md) | The implementation plan, progress and roadmap |
| [wireless-link.md](Documentation/wireless-link.md) | Radio protocol, frame format, retries, image transfer |
| [ota-update.md](Documentation/ota-update.md) | How an over-the-air update is stored, verified and applied |
| [tag-identity.md](Documentation/tag-identity.md) | The identity record and flash sector map |
| [power-deepdive.md](Documentation/power-deepdive.md) | The CR2450 budget and power options |
| [nfc-field-detect.md](Documentation/nfc-field-detect.md) | NFC wake-on-field: pin, EEPROM config, findings |
| [fleet/README.md](Documentation/fleet/README.md) | **Every board by fleet name** (Europa, Io, Ganymede, Galileo, Juno, Voyager, Hubble...): which firmware, release file, programmer and hub each one needs; one page per board |
| [ganymede-bringup.md](Documentation/ganymede-bringup.md) | Ganymede 7.4" BWRY (EFR32FG22) bring-up, SWD unlock/flashing, RAIL, multi-colour ECO, EM2 sleep and 24-bit OTA guide |
| [ganymede-power-analysis.md](Documentation/ganymede-power-analysis.md) | Ganymede battery life: estimate, possible savings, what to measure first |
| [signal-list.md](Documentation/signal-list.md) | Pin map of the Vusion board |
| [ShelfKit-Server/README.md](ShelfKit-Server/README.md) | The web app in depth: screens, pipeline, API, compression |
| [tooling/README.md](ShelfKit-Firmware/tooling/README.md) | Building, flashing, OTA sending, ID assignment, flash read-back |

## Notes

- **License:** the code in each `src/` has no license declared yet. The Axsem SDK under
  `ShelfKit-Firmware/platform/ax8052/sdk/` and `platform/ax8052/lib/` keeps its original terms
  (compiler headers are GPL with a linking exception, the rest is vendor-licensed), and the
  Silicon Labs RAIL library under `ShelfKit-Firmware/platform/efr32xg22/rail/` keeps its Silicon
  Labs MSLA terms.
- The screenshots are the running app with simulated serial data and a stand-in AI service, since
  a screenshot can't include a physical tag. The tag screens in them are the real output of the
  apps.
