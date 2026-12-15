# Galileo — the AX8052 hub (868 MHz)

| | |
|---|---|
| **Name** | Galileo (probe) |
| **Board ID** | `0xA1` |
| **Kind** | hub |
| **Model** | a Europa board (Vusion 2.6" UU340) running hub firmware, on a USB-serial adapter |
| **MCU** | AX8052F143 (see [europa.md](europa.md)) |
| **Radio** | AX5043, 868/869 MHz, radio profiles 0-6, switched by the server (`F<hh>`) |
| **Panel** | present but off (`HUB_DISPLAY 0` since 1.1.0-62) |
| **Power** | USB, through the adapter |
| **Firmware** | `ShelfKit-Firmware/axsem/hub` (build-all `axsem-hub`, alias `galileo`) |
| **Release file** | `shelfkit-axsem-hub-latest.hex` (application only) |
| **Flash with** | `python ShelfKit-Firmware/tooling/axsem-flasher.py Release/shelfkit-axsem-hub-latest.hex -p COM4`, or the server's Flash button / MCP `shelfkit_flash_serial` |
| **Talks to** | Europa |
| **Status** | **In service** on COM4: 1.1.0-66, 460800 baud negotiated by the server (DMA0 UART RX) |
| **Units** | Galileo (one) |
| **Skill / deep docs** | `axsem-expert` skill; [`axsem/hub/README.md`](../../ShelfKit-Firmware/axsem/hub/README.md) (host protocol, banner flags, memory) |

The host protocol in full: windows (`N`), multicast (`M`), un-arm (`U`), one-shot wait (`W`),
radio profiles (`F`) and fast UART (`H4`/`H1`). The other hubs implement the base set
(`P V Q L G S B`) and say what they support in their banner.
