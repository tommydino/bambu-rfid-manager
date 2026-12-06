# Bambu RFID Manager for Flipper Zero

Standalone `.fap` app for **official Flipper Zero firmware**. It scans Bambu spool tags directly, saves complete scans to a local filament library, shows filament details, and includes a guarded experimental data-block writer for a tag you own. It can also import scans saved by the stock NFC app.

The scanner currently supports **MIFARE Classic 1K with a 4-byte UID**. The details screen and writing preview show the protocol and subtype read from the tag or saved NFC dump, plus the actual UID length. They do not measure radio frequency or identify other RFID technologies. Other RFID types, including 125 kHz tags, are not supported.

## Status

| Function | Status |
| --- | --- |
| Scan a Bambu MIFARE Classic 1K tag directly | Physically tested by user |
| Save a successful scan as `.nfc` and reopen it | Physically tested by user |
| Show scrollable material details and Bambu color name | Physically tested by user |
| Show named saved scans and choose a writing source | Physically tested by user |
| Delete a saved scan after confirmation | Compiled and installed; physical operation untested |
| Preview a source before placing a writing target | Compiled and installed; physical operation untested |
| Write and read back data blocks 1–62 on a same-UID, writable target | Compiled; **physical operation untested** |
| Program target UID or sector trailers | Not implemented |
| Authenticate Bambu digital signature or create new signed filament metadata | Not implemented |
| AMS 2 Pro / AMS HT recognition | **Not tested** |

The app performs a *format plausibility check*, not cryptographic signature verification. Bambu's signature binds the tag data to its UID. Changing filament type, color, or other signed fields cannot be assumed to produce a valid Bambu tag. A clone requires a compatible target with the **same UID**, identical signed data, and compatible sector keys/access bits. This app will refuse to write to a target with a different UID and never writes block 0 or sector trailers. The writer's success message means individual written blocks read back, **not** that an AMS accepts the tag.

## Install

1. Update Flipper Zero to the official release firmware compatible with the build. The included binary was built against **1.5.1, API 88.2**.
2. Download `dist/bambu_rfid_manager.fap` from this project, or from a release asset once published.
3. In qFlipper's file manager, copy the file to `/ext/apps/NFC/` on the microSD card.
4. Open **Apps → NFC → Bambu RFID Manager**.

App and firmware API versions must match. If Flipper reports an incompatible app, rebuild against your installed firmware release.

## Scan and library

The main menu contains **Read RFID Tag**, **Write RFID Tag**, **Clone RFID Tag**, **Filament Library**, **Saved Tags**, and **Settings**.

1. Choose **Read RFID Tag**. Hold your own Bambu spool tag near the Flipper until the read completes. Back cancels a scan.
2. A recognized scan opens a scrollable information screen with material, Bambu color name and hex code. Use Up/Down to read every field and Back to return to the menu.
3. With Auto save enabled (default), the scan is saved under `/ext/apps_data/bambu_rfid_manager/<material>_<color>_<UID>.nfc`, for example `PLA_Basic_Red_F58120A3.nfc`. **Filament Library** and **Saved Tags** show descriptive labels even for older UID-only files. Select an entry in **Saved Tags** to view its details, use it as a writing source, or delete its saved copy. Deletion asks for confirmation and does not change the physical tag. Two spools with the same material and color remain distinct through the UID suffix.
4. **Settings** toggles Auto save, saves the current scan manually, and imports older `.nfc` scans from Flipper's built-in NFC app.

The direct scanner derives Bambu sector A keys from the detected 4-byte UID and reads all 16 sectors. The app rejects an incomplete scan or an unrecognized format. The writer additionally needs all data blocks and sector A keys. Do not publish `.nfc` dumps without checking their UID, keys, and identifying data.

## Experimental writing

**Write RFID Tag** opens the Filament Library: choose a saved scan, check its material, color and UID, place your target tag against Flipper, then select **Place target** and confirm **Write**. **Clone RFID Tag** reads a source spool directly and shows the same preview before writing. Both require an owned, writable MIFARE Classic 1K target already configured with the same 4-byte UID and sector A keys. The app rejects a UID mismatch, missing sectors or write-protected data blocks **before writing**. It skips identical blocks, writes changed non-trailer data blocks, and reads each written block back. A later failure can still leave a partially written target. It does not provision the UID or modify sector trailers. A blank magic tag with factory keys is not yet a supported target. A successful data write **does not mean a complete clone or AMS acceptance**: target sector settings may differ from the source. Re-scan the entire target in the built-in NFC app and compare it before trying it in an AMS.

## Build

Install Python 3.12+ and [`ufbt`](https://github.com/flipperdevices/flipperzero-ufbt), then run:

```sh
python -m pip install ufbt==0.2.6
ufbt update --channel=release
ufbt
```

The result is `dist/bambu_rfid_manager.fap`. GitHub Actions builds on pushes and pull requests, uploads the `.fap` as a workflow artifact, and attaches it to a **published** GitHub Release. A release is not created automatically; create a GitHub Release with a version tag to publish the asset.

## Prior work and licensing

This app is licensed under **GPL-3.0**. Its `bambu_keys.c` key derivation and `bambu_filaments.h` color-name table are adapted from [`uzyn/flipper-bambu`](https://github.com/uzyn/flipper-bambu), copyright U-Zyn Chua, also GPL-3.0. The filament data credits [`queengooborg/Bambu-Lab-RFID-Library`](https://github.com/queengooborg/Bambu-Lab-RFID-Library). The app uses publicly documented Bambu block positions from the community's [`RFID Tag Guide`](https://github.com/Bambu-Research-Group/RFID-Tag-Guide) and the official [Flipper NFC SDK](https://github.com/flipperdevices/flipperzero-firmware/tree/dev/lib/nfc). The existing parser plugin is distributed as `.fal` and remains a useful companion for viewing scans inside Flipper's built-in NFC app.

## Test record

- `ufbt update --channel=release`: SDK 1.5.1 downloaded on 2026-12-06.
- `ufbt`: direct scanner, saving and writer compiled and linked, with `APPCHK Target: 7, API: 88.2`.
- A Flipper Zero was connected, but launch over USB could not take the serial port while qFlipper had it open. The app's screen, physical scanning, tag writing, AMS 2 Pro and AMS HT remain untested on hardware.
