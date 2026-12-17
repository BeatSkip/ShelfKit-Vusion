# ShelfKit-Portable

A ShelfKit tag you can take with you: the tag also talks Bluetooth, and a phone app changes its
picture directly, without a hub or server. At your desk the tag keeps checking in with its hub as
usual.

![The app sending a sign, and with a photo](img/app.png)

| Folder | What it is |
|---|---|
| [`android/`](android/README.md) | The phone app (Kotlin, Android 9 and newer) |
| [`firmware/`](firmware/README.md) | Tag firmware with Bluetooth. Boards so far: **Ganymede** (7.4" four-colour) |
| [`PROTOCOL.md`](PROTOCOL.md) | What the app and the tag say to each other |
| `tools/` | `fake_tag.py`, a pretend tag for the emulator; `make_vectors.py`, test data for the app |

## Status (2026-12-17)

| | |
|---|---|
| App | Works in the Android emulator against `fake_tag.py`: finding the tag, signs, photos, errors. **Not yet tried on a real phone.** |
| Firmware | Builds, and its Bluetooth stack passes tests with a simulated radio and phone. **Never run on a tag.** |
| The main unknown | Silicon Labs offers no Bluetooth for this chip (EFR32FG22). Its radio library does contain the Bluetooth mode and nothing in it checks the part number, so it should work, but only a real tag can prove it. |
| Battery | The tag now transmits once a second, so it uses more than the normal firmware. Not measured. |

**Anyone nearby can change the picture.** There is no pairing or password. The tag accepts only
pictures over Bluetooth: no firmware, ID, settings or erase commands.

## Trying it on a tag

1. Build: `python ShelfKit-Firmware/tooling/build-all.py --targets portable-ganymede`
2. Install `Release/shelfkit-portable-ganymede-latest.hex` from the server's tag page like any
   Ganymede update. It has the same board ID (`0x13`) and bootloader, so either firmware can
   replace the other over the air. Have the SWD probe ready for the first try.
3. Build the app and install it on the phone: see [android/README.md](android/README.md).
4. Before blaming the app, look for `Ganymede-XXXX` in a Bluetooth scanner such as nRF Connect. If
   it is not there, the radio question above is the first suspect.

## If this becomes its own project

Three things point outside this folder:

- `firmware/ganymede/gcc-project.json` compiles `ShelfKit-Firmware/jupiter/ganymede/src` and parts
  of `common/` and `platform/efr32xg22/`. The Bluetooth hooks there are inside `#if SHELF_PORTABLE`;
  the normal Ganymede image is the same, byte for byte, with or without them.
- `build-all.py` has the `portable-ganymede` target.
- `tools/*.py` use the server's image code (`shelfkit/eco.py`, `png2epd.py`).
