#!/usr/bin/env bash
# Build a NuVoxel Scan release into dist/: the Scan OTA image, a merged factory
# image for USB installs, the NFC coprocessor UF2, and a signed manifest.
#
#   tools/release.sh 2026.12.10.001
#
# Needs PlatformIO, and nv-release from github.com/nuvoxel/nv-update (set
# NV_RELEASE, default ../nv-update/tools/nv-release). Signs with
# ~/.nuvoxel/release-key/private.pem; the key never goes in this repository.
# Publish afterwards with:
#   gh release create v<version> dist/* --title <version> --notes-file NOTES.md
set -euo pipefail
VER=${1:?usage: tools/release.sh <date version, e.g. 2026.12.10.001>}
[[ $VER =~ ^20[0-9]{2}\.[0-9]{1,2}\.[0-9]{1,2}\.[0-9]{3}$ ]] || { echo "version must look like 2026.12.10.001" >&2; exit 1; }
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NV_RELEASE=${NV_RELEASE:-$ROOT/../nv-update/tools/nv-release}
KEY=${NV_KEY:-$HOME/.nuvoxel/release-key/private.pem}
ENV=scan_station_touch
cd "$ROOT"

rm -rf dist stage && mkdir -p dist stage
PLATFORMIO_BUILD_FLAGS="-DFW_VERSION=\\\"$VER\\\"" pio run -d scan -e $ENV
B=scan/.pio/build/$ENV
cp $B/firmware.bin stage/app.bin
BOOT_APP0=$(find ~/.platformio/packages/framework-arduinoespressif32/tools/partitions -name boot_app0.bin | head -1)
ESPTOOL=${ESPTOOL:-$(ls ~/.platformio/packages/tool-esptoolpy/esptool.py)}
"$HOME/.platformio/penv/bin/python" "$ESPTOOL" --chip esp32s3 merge_bin -o stage/factory.bin \
  --flash_mode keep --flash_freq keep --flash_size keep \
  0x0 $B/bootloader.bin 0x8000 $B/partitions.bin 0xe000 "$BOOT_APP0" 0x10000 $B/firmware.bin

pio run -d nfc-coprocessor
cp nfc-coprocessor/.pio/build/nfc_pico/firmware.uf2 dist/nuvoxel-scan-nfc-$VER.uf2

"$NV_RELEASE" make --out dist --name "NuVoxel Scan" --version "$VER" --repo nuvoxel/scan \
  --build image=nuvoxel-scan-touch,chip=ESP32-S3,ota=stage/app.bin,factory=stage/factory.bin
"$NV_RELEASE" sign --key "$KEY" dist
"$NV_RELEASE" verify --pubkey keys/official.pem --repo nuvoxel/scan dist
rm -rf stage
ls -l dist
