# platform/ax8052/ — the AX8052F143 platform

The bootloader and everything the AX8052F143 boards (an 8051 with the AX5043 sub-GHz radio)
share: the tag `jupiter/europa` and the hub `probes/galileo`. Each target references the shared
folders by relative path (`../../platform/ax8052/shared/…`, `../../platform/ax8052/sdk/…`) from its
own `sdcc-project.json`, so the repository holds
exactly one copy. Before this layout existed, the two firmware targets each carried an identical
142 MB copy of it (810 files each, verified byte-for-byte identical).

| Folder | Reached through | Contents |
|---|---|---|
| `bootloader/` | — | The serial + OTA bootloader at 0xD800 (its own README); the tag and hub are `../../jupiter/europa` and `../../probes/galileo` |
| `shared/` | `sources`/`includes` in `sdcc-project.json` | The Axsem-only modules: `axradio` (the AX5043 engine), `shelfhw` (board bring-up), `shelflink` (`shelflink.c`, the radio side of the link), `shelfota` (OTA staging) and `shelfid` (the label's identity). The frame format itself is in `../../common/shelflink` (from this folder) |
| `sdk/` | `includes` in `sdcc-project.json` | Full Axsem SDK source tree (759 files): `libmf`, `libaxdvk2`, `libax5042`, `libaxdsp`, `libmfcrypto`, each with its IAR/Keil/ARM/SDCC makefiles, headers and sources |
| `lib/` | `libraries` in `sdcc-project.json` | Prebuilt SDCC archives, linked as-is: `libmf.lib`, `libaxdvk2.lib`, `libaxdsp.lib`, `libmfcrypto.lib` |

Only `sdk/libmf/include` and `sdk/libaxdvk2/include` are actually on the compiler's include path.
The rest of the SDK is kept as the vendor reference the drivers were written from, and because
`lib/` is built from it.

## The board

`../../boards/axsem-8051.json` (id `axsem-8052f143` from `build.mcu`, 26 MHz, 256 B IRAM, 8 KB XRAM,
59389 B code, `--model-small`) is the one board definition all three targets name in their
`sdcc-project.json`. Change it there and every target follows.

## Changing the SDK

`lib/*.lib` are prebuilt; the build links them and does not recompile `sdk/`. To rebuild an
archive after patching the SDK sources, use the vendor makefiles, e.g.
`sdk/libmf/buildsdcc/Makefile`, and drop the result into `lib/`.
