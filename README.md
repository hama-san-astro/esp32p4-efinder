English | [日本語](README.ja.md)

# esp32p4-efinder — a plate-solving electronic finder (Push-To) on the ESP32-P4 (experimental)

Mounted on a manual telescope such as a Dobsonian, it takes a picture of the stars, solves the
current pointing direction (plate solving), and shows in a browser which way to push the scope
to reach a target. It also sends the position to SkySafari and similar apps over the LX200 protocol.

> **Status: experimental, published as-is, no support, non-commercial use only.**
> It has not been tested under a truly dark sky. Every number below is given with the conditions it was measured under.

**Assembly video (no soldering):** https://www.youtube.com/shorts/B0-vzrqFFVY

**What to expect:** it solves only when enough stars are visible. In my tests it solved reliably with 9 or more stars in view, was unstable at 7–8, and almost never solved with 6 or fewer. Under a light-polluted sky it ran at about 10 fps on a quiet night, but solved only 6% of frames under a full moon (details in "Measurements"). It does not replace a dark sky.

This is an independent personal project, unrelated to PiFinder or Hopper.
The repository name `esp32p4-efinder` is descriptive on purpose; it is not a brand.

## Verified configuration (this one only)

**This needs an ESP32-P4. It does not run on the classic ESP32** (no MIPI camera input, and far too little memory for the 9.7 MB star database).

| Part | Details |
|---|---|
| Board | Waveshare ESP32-P4-WIFI6 (P4 rev v3.2, 400 MHz, 32 MB PSRAM, 32 MB flash) |
| Wi-Fi | On-board ESP32-C6 (esp-hosted over SDIO). The device is the access point "efinder" |
| Camera | OV9281 monochrome global-shutter MIPI-CSI module (1280×720 RAW8) |
| Lens | M12 16 mm F1.2 (about 14° horizontal field of view) |
| Star database | `fov14.bin` (made for a 14° horizontal FOV only, about 9.7 MB) |
| Toolchain | ESP-IDF 5.5.6 |

A different lens needs a rebuilt database ([CUSTOM_LENS.md](CUSTOM_LENS.md)). The author has not tried any other configuration.
Parts list with rough prices: [BOM.md](BOM.md).

## Features

Status tags: **[Verified]** = checked on the real device (see the measurements below for the conditions); **[Testing]** = implemented, not yet checked under a night sky. Ideas that are not built yet are in [ROADMAP.md](ROADMAP.md) (plans, not promises).

- **[Verified]** Captures star images (2×2 binning to 640×360) and plate-solves them on CPU1.
- **[Verified]** Serves the solved position over LX200 (SkySafari: 192.168.4.1, port 4030).
- **[Verified]** Browser UI at http://192.168.4.1/ for image check, focusing, settings and daytime alignment. The UI is in English and Japanese (switch with the EN/JA button).
- **[Testing]** Target selection by name or number from M / NGC / IC / Caldwell (13,435 objects).
  It shows the push direction (up/down/left/right and angle) in real time. A SkySafari GoTo also becomes the target.
- **[Testing]** List of objects in the field of view (brightest first, with magnitude; tap to make one the target).
- **[Verified]** If no solution arrives within a set time (default 0.4 s), it invalidates the position instead of sending a stale one.
- **[Testing]** Automatic exposure (shortens it according to the star count) or a fixed exposure.
- **[Verified]** Logging to an SD card for debugging (the whole log from boot).
- **[Verified]** A summary log every minute (star count, solve rate, exposure).
- **[Testing]** Track log: while solving, the aimed position is recorded every 10 seconds, together with boot, time and target changes (stored in a dedicated 256 KB flash area, about 32,700 records, oldest overwritten first; it survives power-off). The browser copies it automatically while the page is open; save it as a CSV or as a self-contained star map (HTML: heat map of where you pointed, replay, objects you stayed on). Open the star map in a web browser such as Chrome or Safari; text viewers and file previews cannot show it. Erasing the log (on the unit and in the browser's copy) is in the advanced settings.

Once mounted on the telescope at night, no PC can be connected, so everything you may need to
decide in the dark can be chosen from the browser.

## Photo of the prototype

![Prototype: board, camera and lens on a 3D-printed bracket (ruler in cm)](docs/images/photo-skeleton.jpg)

The author's current prototype, an **open skeleton**: the board and the camera module with the 16 mm lens are held by a 3D-printed bracket. There is no case and no light-proofing yet. The board's power LED and the lamp of the USB cable are lit, so cover them at a dark site. The data for the bracket is not published yet (see [ROADMAP.md](ROADMAP.md)).

## Screenshot

![Browser UI (English)](docs/images/ui-main-en.png)

The browser UI on a tablet (Android Chrome). Taken indoors in "View only" mode, so it shows no stars and no push direction. Screens taken under a night sky will be added later. The UI switches between English and Japanese with the JA / EN button.

## Connect SkySafari (LX200)

Telescope control needs SkySafari Plus or Pro. The position display is **[Verified]**; sending a GoTo target is **[Testing]** (not yet checked under a night sky), and the Sync button has not been verified either.

1. Join the Wi-Fi network **efinder** on your phone or tablet (default password `efinder123`; the phone has no internet while connected).
2. In SkySafari: Settings → Telescope → Presets → add a new preset (+).
3. Telescope type **Other**, mount type **Alt-Az. GoTo**, scope type **Meade LX200 Classic**. (GoTo is chosen so that SkySafari can send an object to the finder; this is the same setup other LX200-style finders use.)
4. Connection: Wi-Fi, IP address **192.168.4.1**, port **4030**. Check the connection, save the preset, and tap the telescope icon to connect.

The browser page (http://192.168.4.1/) keeps working at the same time, so you can use both.

## How to use (the flow)

1. Power the board from a 5 V USB source and wait about 4 seconds. Join the Wi-Fi network **efinder** and open http://192.168.4.1/.
2. **Focus** (mode "View only"): point at a distant landmark or a star and turn the focus until the "Focus metric" is highest.
3. **Daytime alignment**: aim the telescope at a landmark 500 m or more away, then tap the same landmark in the camera image ("Tap to aim"). This records where the telescope really points.
4. At night, tap **Start solving**. The state changes to "Solved" when enough stars are matched.
5. Choose a **target** by name or number (M / NGC / IC / Caldwell), or send a GoTo from SkySafari. The page shows which way to push (up / down / left / right and the angle) and the distance in degrees. Push until the distance reaches zero.

Settings you may want at night (exposure, gain, solve stages) are under "Advanced settings" in the same page. Not everything here has been checked under a night sky; see "Not verified / known issues".

## Hardware notes

- **Camera orientation:** there is no software setting yet. After mounting the camera, check in daytime: set a target, then push the telescope the way the page says. The distance should shrink. If it grows, the directions are reversed, so rotate the camera module until they agree. This check has not been done on a real telescope yet.
- **Power:** the board runs from 5 V USB and draws about 0.75 W (peak 186 mA in my measurement). Some power banks switch off when the current is very low; if yours does, use one with a "low-current mode" or add a small load.
- **microSD card:** it is optional. The unit runs without a card (confirmed, but not over a long session). With a card inserted, the unit writes an operation log (separate from the track log), because I thought it could be useful for your own customization. The log is fairly large, about 5 MB per hour while solving. What happens when the card gets full is not defined. When it fills up, delete the log files on a PC.

## Track log (where you pointed)

**[Testing]** While solving, the unit writes down where the telescope points every 10 seconds, together with boot, clock and target changes. It is meant for looking back at a night ("what did I see, and where did I stay?"), not for the live display.

- **Where it is kept:** in a dedicated flash area on the unit (256 KB, about 32,700 records, roughly 90 hours; the oldest are overwritten first). It survives power-off. Records are written to flash every 30 seconds, so a sudden power cut can lose up to the last 30 seconds.
- **In the browser:** while the page is open, the browser copies the log automatically (the page shows "efinder N records, synced …"). Your phone or tablet keeps its own copy, so a log you did not save is still there next time.
- **Save it:** under "Advanced settings" → "Track log" you can press **Save star map (HTML)** (heat map of where you pointed, replay, objects you stayed on; open the file in Chrome or Safari, not in a text viewer or file preview) or **Save CSV**.
- **Erase it:** **Erase the track log**, also under "Advanced settings". It erases the unit and the copy in this browser, and it warns you if there are position records you have not saved yet. It cannot be done while solving; switch to "View only" first. Other phones' copies are not touched.

Only tested indoors and with synthetic data so far; no real observing night yet.

## Measurements (with conditions)

| Category | Sub-item | Detail | Stars / direction | Settings (exposure, gain, σ) | Result | Status |
|---|---|---|---|---|---|---|
| Boot | Power on → Wi-Fi AP up | | | | about 3.5 s | from log timestamps |
| Current draw | | | | dark box, solving, σ5 pass | peak 186 mA, typically 140–160 mA (5.19 V, about 0.75 W) | read by eye from a USB meter |
| Solve speed | Bench (dark box) | synthetic stars | | 100 ms exposure, σ8 pass only | 7.4–7.5 fps | synthetic stars in a dark box |
| Solve speed | Night sky (light-polluted site, first-quarter moonlight) | high in the sky | 14–24 stars | 100 ms exposure | **stable at about 10 fps**, solve time 12–60 ms | one night (2026-12-17) |
| | | low southern sky | 1–8 stars | 100 ms exposure | **almost never solves** (solves with 8+ stars, unstable with 7, almost always fails with 6 or fewer) | same night |
| | | low southern sky | | 200 ms exposure | about 5 fps (limited by the exposure). Felt like it mostly solves | same night. No log survived (communication error) |
| Solve speed | Full-moon night (light-polluted site, moon near the zenith) | near Leo (from the solver result) | 5.0 stars on average (0–10) | 200 ms exposure, gain 64, σ8 pass only | **solved 6% of frames** (12 of 195, first 62 s) | 2026-12-23, log LOG0013. About 64% at 8 stars, 100% at 9+, never at 7 or fewer. No stars until focus was corrected |
| | | view-only (live view) | about 9–10 stars | 500 ms exposure (about 2 fps) | not usable as a Push-To | same night, by eye |
| Solve speed | Dark sky | | | | **not tested** | — |

The frame rate follows the exposure time (5–10 fps). Where few stars are visible the exposure has to
be longer and the frame rate drops. These are data from one site on one night; other sites and other
optics may behave differently.

## Not verified / known issues

- Solve rate under a dark sky, and the thresholds of the automatic exposure (30 / 12 stars).
- Whether the displayed push direction matches the real motion of the telescope (not yet checked on the scope).
- SkySafari GoTo and the in-field object list (not yet checked under a night sky).
- The track log and star map with real observing data (only tested indoors and with synthetic data so far).
- At boot the esp-hosted log shows a red `major version mismatch` line (the C6 firmware is old). Wi-Fi, camera and solving work.
- Rarely, the Wi-Fi AP does not appear at boot (cause not investigated).
- There is no setting yet for the camera's mounting orientation; a wrong orientation reverses the push direction.
- Daytime alignment assumes a landmark 500 m or more away (closer ones show parallax).
- Whether the Sync correction is applied twice needs checking under a real sky.

## Troubleshooting

There is no support, but these are the common cases.

| Symptom | Things to check |
|---|---|
| The Wi-Fi network "efinder" does not appear | Wait about 5 seconds after power-on. Rarely the access point does not come up at boot (cause not investigated): power-cycle the board. |
| The page does not open / "Connection error" | The phone must be joined to "efinder" (default password `efinder123`). "efinder" has no internet, so the phone may switch back to another network that has it (seen on an iPhone near a home router). In the field there is usually no other network, so this mostly happens at home: move away from the other network, or turn off its auto-join in the phone's Wi-Fi settings. Open http://192.168.4.1/ |
| No stars in the image | Focus (watch the "Focus metric" in View only mode; in one test no stars appeared until the focus was corrected). Remove the lens cap. At night, raise the exposure or gain. A daytime or indoor image will show no stars. |
| Stars are visible but it never says "Solved" | It needs about 8 or more stars (my tests: 9+ solved reliably, 7–8 unstable, 6 or fewer almost never). Point at a richer part of the sky, or use a longer exposure. Bright moonlight and low southern skies in a light-polluted site make it harder. |
| It says "No database" | The star database was not written. Flash the full image again (see Quick start) and do not skip the database. |
| The position disappears for a moment | By design: if no new solution arrives within 0.4 s, the old position is dropped instead of being shown as current. |
| The push direction is reversed | The camera orientation is not set in software yet. Rotate the camera module until the displayed distance shrinks when you push the way the page says. |
| SkySafari does not connect | The phone must be on the "efinder" Wi-Fi. IP address 192.168.4.1, port 4030. See "Connect SkySafari". |
| "Cannot erase while solving" | Switch to "View only" first, then erase the track log. |
| A red `major version mismatch` line in the boot log | Harmless: the C6 firmware is old. Wi-Fi, camera and solving still work. |
| Flashing fails on Windows | Use Flash Download Tool 3.9.11 or newer. Close any serial monitor (the COM port cannot be shared). Do not press ERASE. See Quick start. |

## Quick start: flash the prebuilt image (no build needed)

`efinder_full.bin` on the Releases page holds everything in one file: bootloader, partition table, firmware and the star database (`fov14.bin`, for the 14° lens only). It is for the board and lens in "Verified configuration" above.

1. Download `efinder_full.bin` and check that its SHA-256 matches the one in the release notes.
2. **Windows:** use Espressif's *Flash Download Tool*, **version 3.9.11 or later** (older versions do not support ESP32-P4 rev 3.2). Unzip it and run the `.exe`.
   - In the first window choose ChipType **ESP32-P4**, WorkMode **Develop**, LoadMode **UART**, then OK.
   - Choose `efinder_full.bin`, set the address to **`0x0`**, and tick the check box on the left. Keep the file in a short path such as `C:\efinder\`.
   - COM: the board's port (in Device Manager it appears as "USB-Enhanced-SERIAL CH343"). BAUD: `460800`. Close any serial monitor first; the port cannot be shared.
   - Press **START**. It writes and then verifies; wait for **FINISH** (a few minutes for about 15 MB). **Do not press ERASE**: it would also delete your saved settings and track log.
3. **Mac / Linux:** `python -m esptool --chip esp32p4 -p <PORT> -b 460800 write_flash 0x0 efinder_full.bin`
4. Power-cycle the board. The Wi-Fi network "efinder" appears. The prebuilt image uses the **public default password** (`efinder123`); it can only be changed by rebuilding (see Wi-Fi below).

This image does not touch the settings area or the track-log area, so a normal re-flash keeps both.

## Build

Install ESP-IDF 5.5.6 first.

```
idf.py set-target esp32p4
idf.py build flash monitor
```

`sdkconfig` is not tracked by git; `sdkconfig.defaults` is the source of the settings.
After changing `sdkconfig.defaults`, run `rm sdkconfig && idf.py reconfigure`.

### Star database

The database is written separately to the flash `dict` partition (it is not part of the firmware).
How to build and flash it is in [CUSTOM_LENS.md](CUSTOM_LENS.md). The author's `fov14.bin` is
byte-for-byte identical to the database made with
`tetra3-gen-db --max-fov 14 hip_main.dat t_default.npz`.

```
python -m esptool --chip esp32p4 -p <PORT> -b 460800 write_flash 0x510000 fov14.bin
```

### Wi-Fi

The default access point is "efinder". **The default password (`efinder123`) is public, and the prebuilt image uses it.**
Anyone within Wi-Fi range who knows it can join, see the camera image and change settings. The unit has no internet
connection and holds no personal data, but keep this in mind. To set your own password, change `EF_AP_PASS` with
`idf.py menuconfig` and rebuild. (Changing it from the browser is on the [roadmap](ROADMAP.md).)

## Safety

- If you use a lithium-ion battery (a power bank), handle it at your own risk. Mind the reduced capacity in the cold.
- On a ladder in the dark, a delayed or interrupted position display can be dangerous. The device is designed to invalidate the position instead of sending a stale one, but this is not perfect.
- Not waterproof: the board and camera are bare electronics with no protection against dew, rain or splashes. Keep it dry, and do not use it in rain or heavy dew without your own protection.
- Heat: power draw is about 0.75 W, so heat should not be a problem on a winter night, but **the temperature inside the case has not been measured**. In summer or in direct sunlight the case may get hot.
- There is no warranty of any kind for accidents, failures or damage.

## License and credits

**Published for non-commercial use only. Selling it or using it commercially is not allowed.**

The code written by the author is under the [PolyForm Noncommercial License 1.0.0](LICENSE)
(source-available, not OSI-approved open source). Copyright (c) 2026 hama-san.

This project is based on Cedar Solve, Cedar Detect and Cedar Server by Steven Rosenthal, and is
published non-commercially and as-is with the author's permission. It includes a C port of Cedar
Detect, so **commercial use is not possible unless Cedar Detect is replaced by something else**
(Cedar Detect and Cedar Server are under FSL-1.1-MIT, which forbids competing commercial use).

This is an unofficial, independent project. The author is not affiliated with Cedar or Hopper.
If you want a ready-made, supported finder rather than a DIY project, Hopper (which also uses Cedar)
is the way to go.

See [NOTICE.md](NOTICE.md) and `licenses/` for the list of sources and the full license texts.

## Acknowledgments

Thanks to Steven Rosenthal for publishing his excellent plate-solving and star-detection work,
to the ESA team behind tetra3, and to Mattia Verga, who maintains OpenNGC.
