# Sticky Dragon releases and updates

## Installing

Each [release](https://github.com/sanzharid/maatje-sticky/releases) has:

| File | What it is |
|---|---|
| `sticky-dragon-full.bin` | Bootloader, partition table and app in one image: flash it at `0x0` over USB |
| `firmware.bin` | The app alone: this is what the pet downloads for an online update |
| `SHA256SUMS.txt` | Checksums of both |

First install (or from any other firmware), over USB-C:

```bash
python -m esptool --chip esp32s3 --port COM12 --baud 921600 write-flash 0x0 sticky-dragon-full.bin
```

or use a web flasher such as https://espressif.github.io/esptool-js/ (add the file at `0x0`).
The pet, its progress, the Gemini key and the Wi-Fi networks live on the SD card, so they survive
a reflash.

## Updating over Wi-Fi

From version 1.0.0 on, open the parents' screen (hold the AI button and Up for 5 seconds) and tap
**Online bijwerken**. The pet joins a saved Wi-Fi network, asks GitHub for the latest release of
this repository and shows **Installeer vX.Y.Z** when there is a newer one. Tap it, wait for the
progress to reach 100%, then tap again to restart into the new version.

Both the release lookup and the download check GitHub's TLS certificate (ESP-IDF certificate
bundle), and the image is validated before it becomes bootable. If the download fails or is
interrupted, the device keeps running the old version.

The repository the pet updates from is set by `PET_OTA_REPO` in `platformio.ini`
(`[env:sticky-maatje]`). Forks should change it to their own `owner/repo`.

## Making a release

1. Add a section `## vX.Y.Z` to `docs/CHANGELOG-pet.md`.
2. Set `custom_firmware_version = X.Y.Z` in `[env:sticky-maatje]` of `platformio.ini`.
3. Merge to `main`, then tag and push:

   ```bash
   git tag vX.Y.Z
   git push origin vX.Y.Z
   ```

The `Pet release` workflow checks that the tag matches `custom_firmware_version`, builds
`sticky-maatje`, and publishes the release with the files above and the changelog section as
notes. Pets on an older version then see the update on their parents' screen.

Every push and pull request also runs the `Pet firmware` workflow: a secret scan (gitleaks),
the pet's host tests and a firmware build, whose images are kept as a workflow artifact.
