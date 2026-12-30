# NuVoxel Scan

> [!IMPORTANT]
> **New work is in [nuvoxel/panel](https://github.com/nuvoxel/panel)**, one firmware for the Panel, the Shelf
> and what comes after the Scan: see its [docs/SCAN.md](https://github.com/nuvoxel/panel/blob/main/docs/SCAN.md).
> This repository is archived. A Scan you already have keeps working: its firmware and releases stay here.

A scanning station for a workshop's filament and parts. Put a spool or a part on
it and it reads the NFC tag, weighs it, measures its color, and records it in your
NuVoxel workshop at [nuvoxel.com](https://nuvoxel.com). It can print a label on
the spot.

This repository holds two firmwares:

| Folder | Runs on | What it does |
|---|---|---|
| [`scan/`](scan) | ESP32-S3 with a 2.8" touch screen | Screen, scale (NAU7802 or HX711), color sensor, label printer, Wi-Fi, pairing, MQTT, updates |
| [`nfc-coprocessor/`](nfc-coprocessor) | Raspberry Pi Pico (RP2040) with a PN5180 | Reads NFC tags (MIFARE Classic, NTAG, ISO 15693) and hands the data to the Scan over I2C |

The Scan firmware is Apache-2.0. The coprocessor is MIT, with its PN5180 library
under LGPL-2.1-or-later (see [NOTICE](NOTICE)).

## Hardware

The Scan runs on the two off-the-shelf boards above and does not use a NuVoxel board.

NuVoxel's own controller board, the
[PoE backbox](https://github.com/nuvoxel/poe-backbox), is for the 4.3" ESP32-P4 display
and runs the [NuVoxel Panel](https://github.com/nuvoxel/panel). This firmware does not run
on it. The [board](https://shop.nuvoxel.com/products/nuvoxel-poe-panel-board) and the
[display](https://shop.nuvoxel.com/products/waveshare-esp32-p4-wifi6-touch-lcd-4-3) are in the NuVoxel shop.

## Building

Both are [PlatformIO](https://platformio.org) projects:

```sh
pio run -d scan                          # Scan firmware
pio run -d scan -t upload                # flash it over USB
pio run -d nfc-coprocessor               # coprocessor firmware
pio run -d nfc-coprocessor -t upload     # or hold BOOTSEL and copy the .uf2
```

## Pairing

On first start the Scan opens a Wi-Fi access point named `NuVoxel-Scan-XXXXXX`
(password `nuvoxel1`) for setup. Once it is online it shows a pairing code and a
QR code: scan it, or enter the code at
[nuvoxel.com/hardware](https://nuvoxel.com/hardware).

## Tag keys

Some spool tags (Bambu Lab's, Creality's, Snapmaker's) are MIFARE Classic tags
whose sector keys are derived from the tag's UID. No key is in this repository or in any firmware
image. When the coprocessor finds such a tag it asks the Scan, the Scan asks the
NuVoxel server for that one tag's keys (`POST /api/v1/tags/keys`, paired Scans
only) and passes them back, one maker's set at a time until one opens the tag. Offline or unpaired, the Scan reads what the default
key opens. The protocol is in
[nfc-coprocessor/README.md](nfc-coprocessor/README.md#sector-keys-for-mifare-classic-tags).

## Updates

The Scan updates itself with [nv_update](https://github.com/nuvoxel/nv-update)
from this repository's [GitHub releases](https://github.com/nuvoxel/scan/releases):
**Settings > Check for update**, or `ota` on the serial console. Each release has
a signed manifest; the Scan says who signed it (NuVoxel, a community maker, or
unsigned) and rolls back if a new version never comes back online.

A new Scan, or one coming from an older firmware, gets its first build over USB:
flash `nuvoxel-scan-touch-<version>-factory.bin` at offset 0 (for example with
[ESP Web Tools](https://esphome.github.io/esp-web-tools/) or `esptool.py`), and
copy `nuvoxel-scan-nfc-<version>.uf2` to the Pico in BOOTSEL mode.

## Releasing

```sh
tools/release.sh 2026.12.10.001   # builds both, makes and signs the manifest in dist/
gh release create v2026.12.10.001 dist/* --title 2026.12.10.001 --notes-file NOTES.md
```

The signing key stays on the maintainer's machine; [keys/official.pem](keys/official.pem)
is its public half. See nv-update's
[RELEASING.md](https://github.com/nuvoxel/nv-update/blob/main/docs/RELEASING.md).

## Secret scanning

[gitleaks](https://github.com/gitleaks/gitleaks) and
[detect-secrets](https://github.com/Yelp/detect-secrets) run before each commit
(`pre-commit install` once per checkout) and in CI, with
[trivy](https://github.com/aquasecurity/trivy) for known vulnerabilities.
Known false positives go in `.gitleaksignore` and `.secrets.baseline`.
