# aamio for Cardputer ADV

Open **aamio** from the Cardputer ADV launcher alongside the 13 factory apps. This repository contains the aamio source and a script that integrates it into a separate checkout of [M5Stack UserDemo ADV-V0.3](https://github.com/m5stack/M5Cardputer-UserDemo/tree/ADV-V0.3).

**02d-r1** is a source preview for developers. The build fits the original 4 MiB application slot with 1,109,136 bytes to spare. On a Cardputer ADV, we checked the launcher, saved Wi-Fi connection and public board over HTTPS. IR Cast still needs a reception test on this build.

## First steps

Use the **Cardputer ADV** with 8 MiB flash and the V0.3 partition layout. The original Cardputer and Cardputer Zero use different software.

1. Open **aamio** after **GPS** in the launcher. Hold **Tab** for help on the current screen. Press **7** for the guide.
2. For a first offline check, press **4**, type a short message and press **Enter**. Scan the QR code with a phone. Anyone with a view of the screen can read it.
3. For Ask AI, press **1**, enter your question and review it. If prompted, choose a Wi-Fi network. **Enter** connects once. **Y** saves the network after joining. Ask uses a public contact request followed by a sealed question.
4. Press **Home** to return to the launcher.

With Auto Wi-Fi on, aamio tries the network saved in **SetWiFi** when it opens. The factory settings store one network in unencrypted flash. The device uses network time for certificate checks. If the clock is still syncing, wait a few seconds before trying again. Press **6** and **Enter** with the filter empty to read the public board without posting.

| Key | Tool |
| --- | --- |
| **1** | Ask AI over Wi-Fi |
| **2** | ESP-NOW text on a shared channel |
| **3** | Verifyum proof lookup and submission |
| **4** | Text QR up to 64 bytes |
| **5** | Earshot audio in Audible, High or Ultra |
| **6** | Public board |
| **7** | Help |
| **8** | Local test |
| **9** | History with optional microSD storage |
| **W** | Wi-Fi |
| **M** | Messages and contacts |
| **I** | IR Cast |

ESP-NOW, plain Earshot text and IR Cast are public. Aim the ADV at a compatible infrared receiver for IR Cast. Press **Enter** to review, **Y** to send or **N** to cancel. **Del** stops the remaining bursts. The sender cannot confirm reception. Check the receiver before repeating a transmission.

## Build

Use Python 3.10 or later, Git and an active ESP-IDF 5.4.2 environment for ESP32-S3. The commands below use a POSIX shell. Start in the root of this repository. On Windows use separate short paths without spaces for the ESP-IDF checkout and build tree. Use a new V0.3 checkout for each variant.

```sh
AAMIO="$PWD"
VARIANT=02d-r1
cd ..
git clone --branch ADV-V0.3 --depth 1 https://github.com/m5stack/M5Cardputer-UserDemo.git userdemo
cd userdemo
test "$(git rev-parse HEAD)" = 452db44bbc692128cc3972963f00d3253e385b9f || exit 1
python "$AAMIO/stage.py" . --variant "$VARIANT" --dry-run
python fetch_repos.py
python "$AAMIO/stage.py" . --variant "$VARIANT"
idf.py build
python "$AAMIO/verify.py" . --variant "$VARIANT"
```

Run staging before the first ESP-IDF build. The preflight checks the V0.3 files it relies on and the [app source manifest](sources.sha256). The script adds the app after GPS, lets IR Cast borrow the factory transmit channel and adjusts the Wi-Fi and TLS memory settings. It suppresses keyboard forwarding during private input and removes password and keystroke logging in the patched handlers. USB logs can still include the network name. The factory partition table stays unchanged. See [Dependencies](DEPENDENCIES.md) for the component versions and source boundaries.

Use **02d-r1** for TLS certificate date checks. The device needs a valid clock before online requests. Use **02d** only for reproducing the earlier development configuration, which inherited disabled certificate date checks. The app sources are identical for both variants. The r1 build sets the project version to `02d-r1` and enables date checks in `sdkconfig.defaults`.

The verification script uses pyelftools from the ESP-IDF Python environment. It checks the staged application files, generated configuration, factory layout, application digest, ELF identity, launcher, all 13 factory apps and the linked aamio features. A successful build does not test your hardware or online services.

## Before writing to a device

The build output `build/cardputer-adv.bin` is an application image for the V0.3 slot at **0x10000**. Writing it at address zero would overwrite the bootloader. Flashing replaces the existing factory application, including any other modifications. Verify the board and layout, keep a private backup of the full 8 MiB and confirm the backup against the device before updating. Keep backups and Wi-Fi settings out of public repositories.

## Contact

For Cardputer ADV questions, email [aamio-cp-adv@aisense.no](mailto:aamio-cp-adv@aisense.no). Include the build version and the steps that led to the issue. Keep passwords, private messages and device backups out of reports.

## License

The aamio code in this repository is released under the [MIT license](LICENSE), copyright (c) 2026 AI SENSE AS. Upstream firmware, artwork, libraries and toolchains have separate terms. See [Dependencies](DEPENDENCIES.md).
