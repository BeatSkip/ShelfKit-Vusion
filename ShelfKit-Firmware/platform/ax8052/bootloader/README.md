# Bootloader — the AXSEM serial bootloader (V1.1)

> Fleet name: **Europa (bootloader)**. Board card and which firmware goes where: [Documentation/fleet/europa.md](../../../../Documentation/fleet/europa.md)

The flash-resident serial bootloader: it speaks the AX8052 bootloader protocol on UART0 (38400 8N1)
so an application can be uploaded as Intel HEX without a debug adapter, and it jumps to the
application at reset when one is installed.

**This is a 1-to-1 conversion** of Axsem's `ax8052_serialbootloader_v1.1` reference project (the
Code::Blocks + SDCC one parked in the repo-root `bootloader/` folder) into the SDCC-MDF workflow the
rest of this repository uses. The behaviour, the protocol, the strings and the layout are unchanged —
no functionality was added, removed or "improved".

## What it does

```
reset ─► 0x0000: ljmp 0xE438 ─► startup ─► bootloader()
                                            │
   SW5 not pressed and a valid app vector ──┴─► jump to the app at the vector in 0xE3FE
   otherwise: UART0 command loop at 38400 8N1
```

| Command | Effect |
|---|---|
| `?` | print the banner again (`AX8052 Bootloader V1.1 Checksum 0x…`) |
| `K` | erase the application area, then re-install the jump vector and verify it |
| `Z` | check that the application area is erased |
| `R` | run the application (refuses with `ERR-no Application` if the vector is `0xFFFF`) |
| `:` … | parse one Intel HEX record and program it (`ERR-…` lines on any failure) |
| `V` | measure and print VDD |

The banner's checksum is a CRC-16 over the bootloader's own flash pages, so it changes whenever this
image changes.

## Memory layout — the part that matters

The reference project's placement is reproduced with two project flags in `sdcc-project.json`:

```json
"flags": ["--code-size", "65536", "-Wl-bVECTOR=0x0000", "-Wl-bHOME=0xd800"]
```

| Symbol | Address | Why |
|---|---|---|
| `__interrupt_vect` | `0x0000` | the reset vector, `ljmp __sdcc_gsinit_startup` — three bytes of the VECTOR area |
| `__sdcc_gsinit_startup` | `0x0D838` | high byte **0xD8** is what the erase loop and the banner CRC calculate from |
| `_bootloader` | `0x0E37F` | entered from the startup, because `crtstart.asm` ends with `ljmp _bootloader` (there is no `main`) |
| `_jmp_vector` | `0x0D7FE` | the application's entry address (low byte first), in the two bytes just below the bootloader; written at run time, never baked into the image |
| code end | `0x0FA6F` | 8,819 bytes of code, 397 short of the top page; the CRC covers `0xD800 … 0xFBFF` (9 KiB) |

Verified after the conversion with the real toolchain: `--code-size 65536` wins over the board's
59389-byte app limit (the last `-C` wins), the image is 205 hex records from `0x0000` to `0xFB92`,
`_jmp_vector` is *absent* from the image (so the slot stays `0xFF` until an app is flashed), and the
first record is `:0300000002D838…` — the reset jump to the startup. 428 B of XRAM, and 397 B free in the region.
(The image sizes in this README are from the current build; `build-all.py` prints them.)

## Sources

| File | Contents |
|---|---|
| `src/main.c` | the reference `main.c`, unchanged: command loop, Intel HEX parser, flash page erase/write, VDD measurement, `_sdcc_external_startup` pin setup |
| `src/crtstart.asm` | the reference startup, unchanged: declares the `VECTOR`/`HOME`/`UART0S0…`/`WTCANSLP…`/`WTSTDBY…` areas libmf expects, sets the stack, calls `_sdcc_external_startup`, then `ljmp _bootloader` |
| `include/` | project-local headers (empty, on the include path) |

Both are compiled exactly as they were: the `.c` with `sdcc`, the `.asm` with `sdas8051 -plosgffw`
(the extension routes `.asm` there itself, so no special configuration is needed).

## What changed from the Code::Blocks project

| Reference (`.cbp`) | Here |
|---|---|
| `-mmcs51 --model-small --verbose` | `board` (`axsem-8052f143`) supplies the CPU, model, IRAM/XRAM sizes |
| `--xram-size 8192 --iram-size 256 --code-size 65536` | the board supplies the first two; `--code-size 65536` moved to `build.flags` |
| `-Wl-bVECTOR=0x0000 -Wl-bHOME=0xe400` (reference) | the same, but moved to `0xd800` to make room for the OTA path, in `build.flags` |
| `-llibmf` | `libraries: ["../lib"]` — the linker pulls only what is referenced |
| include paths from the Code::Blocks install | `include` + `../sdk/libmf/include` |
| output `bin/Release/bootloader.hex` | `build/bootloader.hex` (`build.output_name`) |
| manual compiler/assembler/linker steps | `tooling/build-all.py --targets bootloader` |

The `.sdcc/` board cache that came with the skeleton was removed; the board definition is
`ShelfKit-Firmware/boards/axsem-8051.json`, shared with the label and the hub.

## Installing the bootloader and the application at once

A tag that has neither has to be flashed once with a debug adapter. `build-all.py`
writes the HEX for that: one file with both images in it, so it is a single flash
operation instead of two.

```
python ShelfKit-Firmware/tooling/build-all.py          # Release/shelfkit-europa-full-latest.hex
```

```
=== one HEX for both ===
  bootloader 0xD800..0xFA6F  (8819 bytes)
  application 0x0003..0x9FF5  (40921 bytes, entry 0x021B)
  jump vector 0xD7FE = 1B 02
```

It is not a concatenation of the two files. Two things are done on the way:

- **Address 0x0000 keeps the bootloader's reset jump** (`ljmp 0xD838`). The
  application's own three bytes are dropped — flashing both as they come out of
  their linkers would leave the chip booting straight into the application, and the
  bootloader would never run.
- **The application's entry is installed at 0xD7FE**, the slot `run_application()`
  reads, exactly as `ota_program()` does after an over-the-air image. A freshly
  flashed tag therefore starts its application immediately, and OTA keeps working.

The merge refuses to produce a file when the two images overlap, when the
application reaches past `0xD800`, or when the jump-vector slot is already taken.

Two properties worth knowing:

- The file is **sparse**, like the linker output: only bytes the linker emitted are
  present, so unprogrammed gaps stay erased. Flash it onto an erased chip.
- It is **not an OTA image** — `ota-send.py` refuses it (it reaches `0xFA6F`, against
  the 43 KB window), which is the right answer: an OTA image must not carry a bootloader.

`--no-bundle` skips it, and it is only produced when both `europa` and `bootloader`
are in the built set (`--targets axsem,bootloader`).

## Building and flashing

`python ShelfKit-Firmware/tooling/build-all.py --targets bootloader` from the repo root (into
`Release/shelfkit-ax8052-bootloader-latest.hex`). Or by hand from here:

```powershell
$flags = @('-mmcs51','--model-small','--iram-size','256','--xram-size','8192','--code-size','65536',
           '-Wl-bVECTOR=0x0000','-Wl-bHOME=0xd800','-Iinclude','-I../sdk/libmf/include')
& 'C:\Program Files\SDCC\bin\sdcc.exe' @flags -c src/main.c -o build/main.rel
& 'C:\Program Files\SDCC\bin\sdas8051.exe' -plosgffw build/crtstart.rel src/crtstart.asm
& 'C:\Program Files\SDCC\bin\sdcc.exe' @flags build/crtstart.rel build/main.rel `
    ../lib/libmf.lib -o build/bootloader.hex
```

[`tooling/axsem-flasher.py`](../../../tooling/axsem-flasher.py) installs it; it talks to
the **mask-ROM** bootloader selected by the BOOT pin (DTR on the adapter) — that is the only thing that
can write the `0xD800` region, since a flash-resident bootloader cannot erase itself while it runs.
Once this image is in place, applications can be uploaded over UART0 without touching the BOOT pin.

## Wireless update (OTA)

This is the bootloader's other job now, and it is deliberately as small as it can
be: bit-banged SPI, one 32-byte buffer, no radio code. If the tag's SPI flash holds
the magic sequence the application stored there, the bootloader verifies the image
CRC, programs it over the application, clears the magic and starts it. The full
design — flash layout, header, CRC, ordering rules and why it is safe — is in
[Documentation/ota-update.md](../../../../Documentation/ota-update.md).

Serial flashing is untouched and still works when an OTA image is broken: a bad CRC
clears the magic and drops into the command loop instead of destroying anything.

## Wake from Sleep: the bootloader steps aside

The AX8052 restarts at 0x0000 when it wakes from Sleep, so the bootloader runs on
every wake. libmf's `enter_sleep_cont()` expects the application's own startup
there instead: that finds a marker at the top of IRAM (0xBE at 0xFF, 0x37 at
0xFE) and resumes the application where it went to sleep.

The normal boot path breaks that, in several ways:
- its variables and stack overwrite the application's IRAM
- `GPIOENABLE` stays 0 after Sleep, so every pin it drives is frozen
- it forces the XOSC on
- `run_application()` resets `CLKCON`/`WTCFGB`/`IE`
- an NFC tap (PB3 low) sends it into the command loop

So the first thing `__sdcc_gsinit_startup` (`src/crtstart.asm`) does is this:
if `PCON.WAKEUP` is set **and** the marker is present, it jumps through
`jmp_vector` without touching anything. That is what a chip without a
bootloader does.

The marker requirement protects OTA. The application's `cpu_reset()`
(`jupiter/europa/src/fw_rx.c`) clears the marker before `PCON.SWRESET`, so an update
reset always reaches the OTA check, even if `WAKEUP` still reads 1.

**`__sdcc_gsinit_startup` must stay at 0xD838.** Every installed tag has
`ljmp 0xD838` in page 0, and `erase_app()` and the OTA path rewrite it from this
label. Check the map after any change to `crtstart.asm`.

## Deliberately not done yet

- **The application region.** The erase loop steps 1 KB pages from `0x0400` up to the
  bootloader's page, so everything below the bootloader (including the page at `0x0400`) goes.
- **How an update is initiated over serial.** The reference needs SW5 (`PINB & 0x08`) held low at
  reset; the wireless path needs no button, but there is no software "enter the bootloader" command.
- **Whole-image verification on the serial path.** OTA images get a CRC; an Intel HEX file sent over
  the wire is still only checked record by record.
- **`run_application()` and the jump vector** need a hardware check: it reads the vector with `MOVX`
  while the vector is stored in flash (see the OTA document's open questions).

## Indications

No LED is lit on a normal boot. When an OTA image is committed in the SPI flash the
bootloader pulses **blue** (500 ms) as it starts programming, **green** when it has
finished and is about to boot the new app, and **red** if it had to give up (bad CRC,
bad entry vector or a failed erase), in which case the old application still runs.

The first 500 ms after power-on are deliberately dark: the LED latches are cleared
while the pins are still inputs, so a level left by the application cannot flash.

## How it gets installed

Flash **`Release/shelfkit-europa-full-*.hex`** for a tag. That image contains the bootloader,
the application, *and* the reset vector:

| address | contents |
|---|---|
| `0x0000` | `ljmp 0xD838` — the bootloader's entry |
| `0xD7FE` | the application's entry (read by `run_application()`) |
| `0xD800`+ | the bootloader |

Flashing `shelfkit-europa-*.hex` (the application alone) writes `ljmp 0x021B` at `0x0000`
instead: the chip then starts the application directly and the bootloader never
runs, so an OTA image can be written to the flash and still never be applied.
The build script now prints the full image as the command to use for a tag.

## What it logs

On every reset it checks sector 0 before it decides to boot, and says what it saw:

```
OTA jedec 1F4200
OTA hdr 534B 4657        <- "SKFW": a committed image, programming it
OTA image len=33345 crc=0x....
OTA ok, booting
```

```
OTA jedec 1F4200
OTA none                 <- no valid header: nothing to do, boot normally
```

If the first line is `OTA jedec FFFFFF` or `000000`, the bootloader cannot reach
the SPI flash (rail or bus), and no update can ever be seen.

Three things had to be right for that read, and each was wrong at first:

1. **The flash rail** (PA5/U4) must be driven on, and `ANALOGA` bit 5 cleared -
   the vendor startup configures PA5 as analog.
2. **The other chips on the shared bus must be deselected.** The vendor startup
   drives PB1 (NFC CS) low and leaves PA1 (EPD CS) floating, so their chips drive
   MISO while the flash is being read; both are parked high now.
3. **Survive a soft reset.** The application resets with `ljmp 0x0000`, which
   does not reset the peripherals: the SPI clock source and oscillator
   calibration are whatever the app left behind. The bootloader therefore clocks
   its SPI from SYSCLK (what the CPU itself runs on, so it cannot be stopped),
   bounds its SPI and FRC-calibration waits so it can never hang silently, and
   the application disables the SPI before the `ljmp`.
4. **Use the hardware SPI, not a bit-bang.** A bit-banged read returned
   `0x000000` on hardware while the application's hardware-SPI read of the same
   chip returns `0x1F4200`.

## Line rate

The bootloader stays at **38400 8N1**, because it cannot be replaced on a flashed board.
The applications moved to 115200, so the two rates differ on the same wire: the
bootloader's boot lines (`OTA jedec`, `OTA image`, `boot mode ...`) are only readable
with a 38400 terminal, and the server shows them as noise. Everything the application
prints is readable at 115200, and flashing is unaffected - `axsem-flasher.py` defaults
to 38400 because it talks to this bootloader, not to the application.
