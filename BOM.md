English | [日本語](BOM.ja.md)

# Parts list (the author's build)

This is what the author used, bought on AliExpress in November–December 2026 (shipped to Japan). Nothing needs soldering.
Listings come and go and have no reliable part numbers, so this list gives the specifications that matter, not shop links.
Prices are rough, include discounts at the time, and will differ for you. Prices and availability describe the author's purchase in December 2026; listings change, so check before you buy. The total below excludes the microSD card and the power source.

| Part | Specification | Qty | Rough price (JPY) |
|---|---|---|---|
| Board | Waveshare-type **ESP32-P4-WIFI6** development board (P4 rev v3.2; Wi-Fi by an on-board ESP32-C6). It comes with pin headers; they are not needed | 1 | 2,800 |
| Camera | **OV9281** monochrome global-shutter module (Raspberry Pi type, MIPI-CSI). The original 110° lens and its holder are replaced (see below). It came with two ribbon cables | 1 | 2,600 |
| Lens | **16 mm, F1.2, 1/2.5", M12 (P0.5), no IR filter** | 1 | 1,700 |
| Lens holder | **M12 lens holder, 18 mm hole spacing** (sold in sets of 5) | 1 set | 200 |
| Ribbon cable | **FPC, 8 cm, Raspberry Pi camera type, adapter cable: 15 pin (1.0 mm pitch, camera module side) → 22 pin (0.5 mm pitch, board side)** | 2 | 650 |
| microSD card (optional) | Any card (used only for the operation log, about 5 MB per hour while solving; the unit runs without it). Not fixed yet | 1 | — |
| Power | 5 V from a USB-C power source (mobile battery). About 0.75 W when solving (typically 140–160 mA at 5.19 V). Not fixed yet | 1 | — |
| **Total (without microSD and power)** | | | **about 8,000** |

## Notes

- **How to find them:** search for `ESP32-P4-WIFI6`, `OV9281 global shutter Raspberry Pi`, `M12 16mm F1.2 no IR filter`, `M12 lens holder 18mm`, and `FPC 15pin 22pin 1.0mm 0.5mm`. Shop links go stale, so none are given.
- **Check before you buy:** (1) the board is an **ESP32-P4** (not the classic ESP32), and the **WIFI6** type: ESP32-P4 boards also come without Wi-Fi, or as larger boards with a wired LAN port, so do not mix them up; (2) the camera module has a **15-pin** connector; (3) the board's camera connector is **22-pin**, so you need the 15 → 22 pin cable, in the right length and direction.
- **Lens and holder:** the lens mount standard is **M12**. For the holder, the author recommends a height of **12 mm**. The author's lens was sold under the **TREEYE** brand; a search for the brand plus the specification above should find it.
- **Other shops:** the board and the OV9281 module also appear in some non-AliExpress shops (for example Waveshare's own site) at a higher price. The author has not checked that they are the same shape, so this is only a lead. The lens, holder and cable were not found elsewhere.

- **Lens swap:** take off the camera module's original lens and holder, and fit the M12 holder and the 16 mm F1.2 lens. The field of view is about 14° horizontally. A different lens needs a rebuilt star database ([CUSTOM_LENS.md](CUSTOM_LENS.md)).
- **Connection:** camera module (15 pin, 1.0 mm) → FPC cable → the board's camera connector (22 pin, 0.5 mm). Check the connector size on both your camera module and your board before you buy.
- **No IR filter** on the lens is the author's choice for sensitivity; its effect on solving has not been compared.
- **Case, light-proofing and the battery are not decided yet.** The author's unit is still an open prototype. A case (3D data) is planned; see [ROADMAP.md](ROADMAP.md). At a dark site, cover the board's power LED and the mobile battery's lamp.
- Only this combination has been tried. Other boards, cameras and lenses may work, but they are untested.
