# Saturn — SoluM / Solum labels (ZBS243)

No Solum model has been chosen yet, so no moon is assigned. Give the first model the moon
that matches its size: Mimas (smallest), Enceladus, Tethys, Dione, Rhea, Titan (largest).
Then split this page into `<moon>.md`.

| | |
|---|---|
| **Name** | Saturn (SoluM); moons not assigned yet |
| **Board ID** | `0x20` until a model is chosen; moons `0x21`–`0x26` reserved by size |
| **Kind** | tag family |
| **Model** | not chosen |
| **MCU** | Samsung ZBS243 (SEM9110): 8051 + 2.4 GHz 802.15.4 radio, 64 KB flash, 1 KB info page, 256 B IRAM + 8 KB RAM. No public datasheet; everything known comes from reverse engineering (Dmitry Grinberg, OpenEPaperLink) |
| **Radio** | IEEE 802.15.4; would use the Juno PHY (ch 25, PAN 0x535A) |
| **Panel** | depends on the model |
| **Power** | depends on the model |
| **Firmware** | `ShelfKit-Firmware/solum/label` (build-all `solum`, alias `saturn`) |
| **Release file** | `shelfkit-solum-latest.hex` |
| **Flash with** | to be decided (the OpenEPaperLink ZBS243 flasher is the usual route) |
| **Talks to** | Juno, once the firmware has a radio driver |
| **Status** | Skeleton: builds; no clock, radio, panel, flash or sleep driver; placeholder pins and SoC registers |
| **Units** | none |
| **Skill / deep docs** | `solum/label` README |
