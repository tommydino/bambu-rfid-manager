# Bambu RFID Manager for Flipper Zero

Standalone `.fap` app for **official Flipper Zero firmware**. It imports complete Bambu spool scans saved by the stock NFC app, shows filament details, keeps a local library, and includes a guarded experimental data-block writer for a tag you own.

## Status

| Function | Status |
| --- | --- |
| Open a saved Bambu MIFARE Classic 1K `.nfc` scan | Compiled; physical scanning untested |
| Show type, variant, color, weight, temperature and production date | Compiled; physical data accuracy untested |
| Save a scan to a UID-named local filament library | Compiled; device storage untested |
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

1. Use Flipper's built-in **NFC → Read** on your own Bambu spool tag. Allow the MIFARE Classic read to finish, then **Save** it under `/ext/nfc/`.
2. Open Bambu RFID Manager and choose **Import NFC scan**. Select the saved `.nfc` file.
3. The app stores a copy under `/ext/apps_data/bambu_rfid_manager/<UID>.nfc`. Importing another scan with the same UID replaces that library entry.
4. **Filament library** opens saved entries; **Tag information** shows the current selection.

The current version needs all relevant sectors in the saved scan. If reading does not recover the required blocks and sector A keys, the import or writer rejects it. Do not publish `.nfc` dumps without checking their UID, keys, and identifying data.

## Experimental writing

This is intended only for an owned, writable MIFARE Classic 1K target already configured with the same 4-byte UID and suitable sector authentication/access settings. Choose a library item, then **Write/clone (EXP)**. The app confirms the operation, reads the target, rejects a UID mismatch, writes non-trailer data blocks, and reads each block back. A failure can leave a partially written target. It does not provision the UID, modify sector trailers, or prove AMS compatibility. Re-scan the entire target in the built-in NFC app and compare it before trying it in an AMS.

## Build

Install Python 3.12+ and [`ufbt`](https://github.com/flipperdevices/flipperzero-ufbt), then run:

```sh
python -m pip install ufbt==0.2.6
ufbt update --channel=release
ufbt
```

The result is `dist/bambu_rfid_manager.fap`. GitHub Actions builds on pushes and pull requests, uploads the `.fap` as a workflow artifact, and attaches it to a **published** GitHub Release. A release is not created automatically; create a GitHub Release with a version tag to publish the asset.

## Prior work and licensing

This app is original code under MIT. It does **not** copy code or filament tables from [`uzyn/flipper-bambu`](https://github.com/uzyn/flipper-bambu), whose excellent stock-firmware NFC parser plugin is GPL-3.0 and distributed as `.fal`. The app uses publicly documented Bambu block positions from the community's [`RFID Tag Guide`](https://github.com/Bambu-Research-Group/RFID-Tag-Guide) and the official [Flipper NFC SDK](https://github.com/flipperdevices/flipperzero-firmware/tree/dev/lib/nfc). The parser plugin is a useful companion when viewing scans inside Flipper's built-in NFC app.

## Test record

- `ufbt update --channel=release`: SDK 1.5.1 downloaded on 2026-12-06.
- `ufbt`: compiled and linked, with `APPCHK Target: 7, API: 88.2`.
- No Flipper Zero, Bambu tag, writable target, AMS 2 Pro, or AMS HT was physically tested in this development session.
