# jupiter/io-probe — find the G1 4.4" pins on the board itself

> Fleet name: **Io (pin finder)**. Board card and which firmware goes where: [Documentation/fleet/io.md](../../../Documentation/fleet/io.md)

No public CC2510 pin map exists for the SES-imagotag G1 4.4". This firmware finds the five
pins of the display co-processor link (EN, CS, CLK, MOSI, BUSY) by trying them, and proves
the answer by drawing it on the panel. Background:
[Documentation/fleet/io.md](../../../Documentation/fleet/io.md).

1. **Hypotheses** (seconds): EN P0_0+P1_0, CS P0_1, BUSY P1_2, CLK/MOSI on the USART0 alt.1
   or USART1 alt.2 pins, EN active high then low.
2. **Census + EN search** (~30 s): which pins are driven, floating; which pin, driven low or
   high, makes new pins come alive.
3. **Brute force** with atc1441's full 300 ms wake, roughly 4-5 min per EN candidate
   (`-DG1_PASS_FIRST=0` adds a quicker 5 ms pass first; on the first board it found
   nothing): every (CS, CLK, MOSI) triple gets the start command; a pin that rises and
   falls again is BUSY.
4. **Proof**: a hit draws `SHELFKIT G1 PIN FINDER` and the pins in black inside a red frame.

## Use

1. Batteries in (the CC Debugger does not power the tag).
2. Flash — **this erases the stock firmware for good** (it is debug-locked, so it cannot be
   saved first):
   `SmartRFProgConsole S EPV F="Release\shelfkit-io-probe-latest.hex"`
3. Unplug the CC Debugger, connect a USB-serial adapter's RX to the header's **DC** pad
   (P2_2) and GND, 115200 8N1. Reset the tag (RESET pad to GND, or batteries out/in).
4. No serial adapter? The same results go to flash pages 30-31; with the CC Debugger
   attached, `python ShelfKit-Firmware/tooling/io-probe-read.py` reads and decodes them
   (this halts the chip). Otherwise read the log; the result line is `*** FOUND EN=... CS=... CLK=... MOSI=... BUSY=...`.
   Copy it into `jupiter/io/include/board.h`.

The log pin is `CC_LOG_SOFT_PIN` in `sdcc-project.json`.

## Risks

It drives pins whose function is unknown: only pins nothing else drives are used as
outputs, but the EN search briefly drives every pin both ways. Use a tag you can spare.
