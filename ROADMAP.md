English | [日本語](ROADMAP.ja.md)

# Roadmap

This is a personal, as-is project. The items below are **ideas and plans, not promises**: there are no dates, and some may never be built.
Status tags used in the README: **[Verified]** (checked on the real device), **[Testing]** (implemented, not yet checked under a night sky). This page adds **[Planned]** and **[Idea]**.

## [Testing] — implemented, waiting for a clear dark sky

- Track log and the star-map HTML (so far only indoors and with synthetic data).
- Direction shown for pushing the scope (does it match the real motion?).
- SkySafari GoTo as the target; the object list for the field of view.
- Automatic exposure thresholds (30 / 12 stars); solve rate under a dark sky.

## [Planned] — I intend to build these

- Setting for the camera's mounting orientation (rotation / flip) in the browser.
- Change the Wi-Fi password from the browser (stored on the unit), so the prebuilt image can be secured without rebuilding.
- Observing list (paste names, import SkySafari `.skylist`).
- Bookmarks (★) for GoTo targets and selected targets, also shown in the track-log star map.
- Abell catalog (the data is not in the database yet).
- Make the "stale position" timeout follow the exposure time.
- Focus indicator based on star size (estimated half-width) instead of the current gradient sum.
- Review which advanced settings are saved (developer-oriented ones should not be).
- Behaviour when the SD card is full (warn at boot, remove old logs).

## [Idea] — only if there is demand

- Standalone track log: record without a browser and tidy up in the daytime (needs the time from SkySafari's LX200 date command).
- An "observing view": circle of the eyepiece's real field over the live image, with names of objects inside; later perhaps a drawn star-map view.
- LED / buzzer for the push direction.
- Lens heater for dew (needs soldering, so not included in the no-solder build).
- A separate voice-command device.
- Checking other lenses and fields of view (`CUSTOM_LENS.md` is untested).
- Chip temperature in the summary log.
