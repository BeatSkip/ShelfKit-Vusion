# tooling — firmware-side host scripts

Python 3 helpers that build and flash the boards over their serial link. The host-side *application*
— the browser UI and everything it imports — lives in
[`../../ShelfKit-Server/`](../../ShelfKit-Server/README.md), and the flash-dump captures live in
[`../../Data/`](../../Data/).

| File | What it does |
|---|---|
| `build-all.py` | Builds every firmware target and writes ready-to-flash Intel HEX files to `Release/` at the repository root |
| `check-setup.py` | Lists which build and flash tools this computer has, and how to get the rest. Run it through `setup.cmd` / `setup.sh` in the repository root |
| `axsem-flasher.py` | Programs an Intel HEX file over the AX8052 serial bootloader: `?` banner → `K` erase → hex lines → `R` run |
| `ota-send.py` | Sends a new application to a tag over the wireless link (OTA): converts the HEX, sends BEGIN/CHUNK/END, checks the image first with `--dry-run`. The server's Reflash button does the same through the same code (`ShelfKit-Server/shelfkit/firmware.py`) |
| `flash-read.py` | Reads a tag's SPI flash back over the radio (identity, OTA header, reserved sector, or any range) and writes a `.bin` plus a hexdump; `--from-log` reassembles a saved console log |
| `set-id.py` | Gives a tag its wireless id over the air (`current_id new_id`), which it stores in SPI flash and keeps across updates. The server's Fleet drawer does the same thing with a button |

## Building everything

```
python ShelfKit-Firmware/tooling/build-all.py
python ShelfKit-Firmware/tooling/build-all.py --version 1.2.0
python ShelfKit-Firmware/tooling/build-all.py --targets axsem,bootloader
python ShelfKit-Firmware/tooling/build-all.py --targets texas,silabs,solum   # CC2510 / EFR32FG22 / ZBS243 skeletons
python ShelfKit-Firmware/tooling/build-all.py --targets every            # all of them
python ShelfKit-Firmware/tooling/build-all.py --clean
```

```
=== one HEX for both ===
  Release/shelfkit-europa-full-latest.hex
  bootloader 0xD800..0xFA6F  (8819 bytes)
  application 0x0003..0x9FF5  (40921 bytes, entry 0x021B)
  jump vector 0xD7FE = 1B 02

=== ready to flash ===
  shelfkit-europa-latest.hex       115544 bytes  code 40950/59389, xram 6972/8192
  shelfkit-galileo-latest.hex    87016 bytes  code 30822/59389, xram 4949/8192
  shelfkit-ax8052-bootloader-latest.hex    24931 bytes  code 8819/65536, xram 428/8192
```

`shelfkit-europa-full-*.hex` holds the bootloader **and** the application, with the
application's entry installed in the bootloader's jump vector: one flash operation
for a tag that has neither yet. See
[platform/ax8052/bootloader/README.md](../platform/ax8052/bootloader/README.md#installing-the-bootloader-and-the-application-at-once).

It builds each target from its own `sdcc-project.json` (the SDCC-MDF project format) and the
board definition that file names:

- `build.flags` of the project (this is where the bootloader's `-Wl-bHOME=0xd800` and its 64 KB code
  space live),
- CPU, memory model and the IRAM/XRAM/code sizes from the board in [`../boards/`](../boards) whose
  `build.mcu` is the project's `board`,
- `sources` (directories are walked for `.c` and `.asm`, and every source directory's `inc/` is added
  to the include path), `includes`, `libraries` (every `*.lib`) and `defines`.

The compiler work happens in a temp directory, so a VS Code build and this script never fight over
object files. Each HEX lands in `Release/` with its `.map` next to it — the map is where you confirm
placement, and the `.mem` figures are printed in the summary.

**File names:** `<target>-latest.hex` by default, or `<target>-<version>.hex` when you
pass `--version`. The output folder is cleared of old `.hex`/`.map` files on every
run, but only the files of the targets being built (a `texas` build leaves the Axsem files alone). The targets are `axsem`, `axsem-hub`, `bootloader` (together `all`, the default), `texas`, `silabs` and `solum`, or their folder paths (`jupiter/europa`, `probes/galileo`, `platform/ax8052/bootloader`, `jupiter/io`, `jupiter/ganymede`, `saturn/zbs243`); `vusion` and `hub` still work as the old names. `silabs` needs `arm-none-eabi-gcc` and is skipped with a note when it is missing and other targets were asked for. The old wording was
`<target>-<date>-<git hash>[-dirty].hex`. The release name is fixed per folder in `RELEASE` in build-all.py
(`jupiter/europa` → `shelfkit-europa`, `probes/galileo` → `shelfkit-galileo`, `platform/ax8052/bootloader` → `bootloader`,
`jupiter/io` → `shelfkit-io`, `jupiter/ganymede` → `shelfkit-ganymede`, `saturn/zbs243` → `shelfkit-saturn`), not taken from `build.output_name`:
the label and the hub both call their build `firmware`, which would collide.

`Release/` is git-ignored: it is output, and re-running the script regenerates it.

## Reading a tag's flash back

```
python ShelfKit-Firmware/tooling/flash-read.py 0102                     # all metadata, 0x0000..0x2FFF
python ShelfKit-Firmware/tooling/flash-read.py 0102 --range 0:0x10000  # the whole chip
python ShelfKit-Firmware/tooling/flash-read.py --from-log console.txt  # reassemble a saved log
```

The host asks the tag for a 4 KB page (`SM_OP_FLASH_DUMP`), the tag answers with
`SM_OP_FLASH_DATA` frames that the hub prints as `flash=<hex>`, and the script puts
them back together. It needs nothing plugged into the tag — only the hub port — and
the tag has to be awake, so a dump waits for its next poll at worst.

The same read is available in the server (**Fleet** → tag → **Read flash**), which
shows the metadata inline and serves the `.bin` as a download; both share
`shelfkit/flashdump.py`, so the frames and the descriptions are identical.

Output goes to `Data/dumps/` as `flash-<id>-<timestamp>.bin` and a matching `.txt`
hexdump, and the script prints what the bytes mean:

```
  identity: id 0x0177 (assigned), version 1, CRC ok
  OTA header: blank (no pending update)
  reserved sector: blank
  internal reset jump: ljmp 0x021B
```

A page takes a few seconds, so a whole 128 KiB chip is a coffee break; the default
range is everything the firmware writes.

## Flashing a build

```
python ShelfKit-Firmware/tooling/axsem-flasher.py Release/shelfkit-europa-full-latest.hex -p COM7
```


The flasher talks to the **mask-ROM** bootloader, selected by holding the BOOT pin at reset (the
adapter's DTR line). That is the only thing that can write the top of the flash, so it is also how
`bootloader-*.hex` gets installed in the first place.

On Linux, `--gpio-reset PIN` and `--gpio-boot PIN` drive RESET and BOOT from GPIO pins (BCM numbers on
a Raspberry Pi; asserted = low, `PIN:high` for the opposite) instead of RTS and DTR. It uses the
server's `shelfkit/gpio_lines.py` and needs `python3-libgpiod`; see
[the server README](../../ShelfKit-Server/README.md#reset-and-boot-on-raspberry-pi-gpio-pins).

## Requirements

```
pip install pyserial
```

SDCC must be on `PATH` or in its default Windows install (`C:\Program Files\SDCC\bin`) for
`build-all.py`; the flasher needs only `pyserial`.

## What used to be here

`monitor.py` (a timestamped two-port log merge with a link summary on stdout) and `test_shelflink.py`
(62 simulator unit checks for the link layer) are gone. The first was superseded by the server's
Hub and Logs screens, which merge the logs, keep them across restarts and add the image push. The
second lost its test sources (`tooling/tests/*.c`) and could no longer run; if the protocol needs
regression tests again, they have to be restored from git history first.

## Versions and the build log

`build-all.py` stamps every build with the numbers in `ShelfKit-Firmware/version.json`
(`major.minor.patch` plus a build counter). Each run adds 1 to the build number;
`--bump` raises the patch number first (`--bump minor` / `--bump major` for the others,
which reset the lower parts). The numbers are compiled into the tag and the hub
(`SHELF_FW_*`, `common/shelflink/inc/shelfver.h`) and each run appends a line to
`ShelfKit-Firmware/build-log.md`: date, version, build, git commit (`dirty` when the tree had
uncommitted changes) and the SHA-256 of every image. A tag reports its version and power stats
when it is tapped with a phone (see `Documentation/nfc-field-detect.md`); look the build up in the log.
