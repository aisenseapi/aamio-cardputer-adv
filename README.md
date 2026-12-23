# aamio for Cardputer ADV

Open **aamio** from the Cardputer ADV launcher alongside the 13 factory apps. This repository contains the aamio source and a script that integrates it into a separate checkout of [M5Stack UserDemo ADV-V0.3](https://github.com/m5stack/M5Cardputer-UserDemo/tree/ADV-V0.3).

**02d-r11** starts in Auto, keeps an explicit Custom preference, and adds offline contact sharing, a separate switch for listening and three in-memory sealed drafts. It keeps the MIT-licensed TinyUSB keyboard definitions and certificate time checks of 02d-r2. Use the matching rebuild kit when changing the complete firmware or relinking TinyGPS++. This repository is the smaller source overlay. See [dependencies and licensing](DEPENDENCIES.md).

## Wi-Fi and exit

Press **W** from the main menu, the tour, Settings or Pokes. If you are offline and have no saved network, the scan starts immediately. Select a 2.4 GHz network or enter a hidden network by hand. At **Remember this network?**, press **Enter** for one connection or **Y** to save the credentials in unencrypted flash.

Press **G0 (Home)** on the top edge to see **Exit aamio?**. Press **N**, **Del** or **G0** to keep your draft. After 20 seconds without a choice, the app returns to your previous screen. Press **Y** to leave and clear your drafts and session history. Opening the exit prompt stops BT Cast. A request already in progress may finish.

## BT Cast

Press **J** in aamio on each device. Select **Find nearby** on one and **Share nearby** on the other. Press **Y** to broadcast your public key for up to one minute. Anyone nearby can copy it. On the receiver, select the result and press **Enter**. Check all 11 groups in person before saving. Press **N** if they differ.

The key stays visible after sharing ends. Press **Del** on ADV or **Esc** on Zero to go back. Wi-Fi and an open inbox are optional for this exchange. Use ADV 02d-r11 with Zero 0.1.6-10. The older eight-part format is incompatible.

## Live alerts

Choose **Enter** to enable live checks or **N** to keep them off when prompted. Change the saved choice with **S**, then **A**. Keep aamio open, unlocked and connected to Wi-Fi. **W** opens Wi-Fi setup. Exiting stops checks.

- A poke is a public invitation. The board sees the prefix of your public key. Live checks can find invitations with your inbox closed.
- To receive sealed messages, press **M**, choose **Open inbox** and confirm with **Y**. The app never opens an inbox just to check for alerts. Up to four messages wait in memory. Read them before leaving the app. With live checks off, use **Check inbox**.
- Press **N** from the main menu to read a notification. While typing, use **Ctrl+N**. **Del** returns to what you were doing. The screen saver shows counts only.
- A poke plays two rising notes. A message plays two falling notes. Two equal notes mean your inbox expired. Sounds stay off while you read or type in chat. When the screen saver covers a chat, alerts can sound again. Press **S**, then **M** to mute or restore sounds without changing live checks.

If you see **Inbox expired**, press **N** on the main menu, then **Enter** to review. Press **Y** to open a new inbox. Share the new address with your contacts.

ADV remembers its position on the invitation board for the current session. It waits for new posts instead of repeatedly asking for the same ones. ADV uses one HTTPS request at a time. With an inbox open it checks invitations between message requests. The server can hold a request for up to 20 seconds. Other activities, including BT Cast and ESP-NOW, can delay updates.

## First steps

Use the **Cardputer ADV** with 8 MiB flash and the V0.3 partition layout. The original Cardputer and Cardputer Zero use different software.

1. Open **aamio** after **GPS** in the launcher. Enter four digits, **Enter**, repeat, **Enter**. To start without a lock, press **O** on the empty first screen, read the warning and confirm with **Y**. Anyone with the device can then access your key and contacts. Hold **Tab** for help. Press **7** for the guide.
2. For a first offline check, press **4**, type a short message and press **Enter**. Scan the QR code with a phone. Anyone with a view of the screen can read it.
3. For Ask AI, press **1**, enter your question and review it. If prompted, choose a Wi-Fi network. **Enter** connects once. **Y** saves the network after joining. Ask uses a public contact request followed by a sealed question.
4. Press **G0 (Home)** then **Y** to return to the launcher.

Opening aamio and changing views never request a network connection. With Auto Wi-Fi on, an explicit online action can try the network saved in **SetWiFi**. Press **W** to connect manually. The factory settings store one network in unencrypted flash. The device uses network time for certificate checks. If the clock is still syncing, wait a few seconds before trying again. Press **6** and **Enter** with the filter empty to read the public board without posting.

| Key | Tool |
| --- | --- |
| **1** | Ask AI over Wi-Fi |
| **2** | ESP-NOW text on a shared channel |
| **3** | Verifyum proof lookup and submission |
| **4** | Text QR up to 78 bytes |
| **5** | Earshot audio in Audible, High or Ultra |
| **6** | Public board |
| **7** | Help |
| **8** | Local test |
| **9** | History with optional microSD storage |
| **W** | Wi-Fi |
| **M** | Messages and contacts |
| **I** | IR Cast |
| **P** | Share a poke link and pair with a PC |
| **T** | Switch between Auto and Custom on the menu or contact screens |
| **S** | Settings including lock, reset and the separate Auto Wi-Fi preference |

ESP-NOW, plain Earshot text and IR Cast are public. Aim the ADV at a compatible infrared receiver for IR Cast. Press **Enter** to review, **Y** to send or **N** to cancel. **Del** stops the remaining bursts. The sender cannot confirm reception. Check the receiver before repeating a transmission.

## Choose a view

Auto puts your contact, sealed messages and Wi-Fi alongside the selected tool. Press comma or slash to browse tools, Enter to open one. Custom shows the full carousel. In Messages it also exposes manual address entry, the audio band and your whole write address and key. Press **T** again to change back. This setting is saved locally. It does not change your device key, saved contacts, selected recipient or open session. If the setting fails to save, check the view after reopening.

- **P → Q** shows the permanent public link offline. **L** in Pokes toggles the saved live checks preference. The link alone does not mean the device is online.
- **M → Enter** reviews opening a temporary inbox. **Y** confirms. **Q** shows its local QR while connected. It carries a write address, a space and a full public key (64 bytes, no signed expiry). The countdown is local. Offline, expired or replaced addresses lose their active QR. Reopening an inbox takes a new choice.
- In Messages, select **Play my contact** or **Hear contact** and confirm. Both devices need the same band. CZ01 is a signed 124-byte packet with a limited lifetime. Check the displayed full key over a trusted channel and confirm before composing. The ADV has no camera. Its QR codes are drawn on the device.
- **Ctrl+T** switches views in a sealed editor. **Ctrl+B** keeps that draft in RAM for its exact address and full key. **M → D** lists up to three drafts. Select one with comma or slash. **Enter** reviews the recipient again. **D** inside this list deletes the selected draft. If a signed card expires, get a fresh one. **G0 (Home)** then **Y** clears all drafts.
- **Enter** reviews a sealed message, **Y** sends once. The editor is locked during transmission. An uncertain outcome keeps your draft. Check with the recipient before retrying. Service acceptance does not confirm delivery. **Check inbox** fetches one message on request. Live checks can also gather incoming messages while the inbox is open.

## Local lock

This protects the **aamio app** on the ADV. The launcher, factory apps, Wi-Fi settings, microSD files, other stored material and backups have their own boundaries. The four digits here are separate from the six digits used when pairing.

- **PIN** is the initial choice. Use exactly four ASCII digits. Leading zeros work. It is a convenience lock. There are only 10,000 possible values. A copied flash image is poorly protected by a PIN.
- **Strong** accepts 16 to 63 printable ASCII characters. Use a unique, high-entropy phrase. Spaces alone are rejected. A saved 02d-r2 phrase remains valid after an app-only upgrade with the original storage intact.
- **Off** stores the seed and contacts in plaintext. A checksum detects accidental corruption. Anyone with the device can use your identity and read the contacts. Re-enabling a lock preserves the same identity. Older copies of unprotected data can remain in flash or backups.
- **S → L** opens **Lock & reset**. Choose Strong or PIN with comma or slash and Enter. Enter the current code if one is set. Enter and repeat the new code, pressing Enter after each. **S → O** asks for the current code and shows a warning. **Y** confirms Off. **N** cancels it. You can also use **Ctrl+L** for PIN or **Ctrl+O** for Off on the strong unlock screen, entering the existing phrase once.
- **G0 (Home)** then **Y** closes the app and clears the in-memory identity and drafts. Reopening prompts again unless Off is set. The idle screen does not lock the app. Wrong entries delay the next attempt by 2, 4, 8, 16 and then 30 seconds. This delay is in RAM and can be cleared by a reboot.
- **Forgotten code**. Press **Ctrl+R** at unlock or **S → R** inside aamio. Read both warnings. **Y**, then **D**, then set and repeat a new PIN. **N** cancels at either warning. This replaces your local key and removes your contact list. It does not recover the previous key, erase external copies, revoke the old public link elsewhere or wipe Wi-Fi. Share the new link and pair again. A storage read error does not start a fresh identity.

PIN and Strong encrypt the signing seed and eight contact slots together in one NVS record. The previous Argon2id settings (32 KiB, operations limit 64) remain for compatibility. The app checks the current record when changing protection, writes one replacement and reads it back. A write failure can leave the result uncertain. Reopen and check the lock setting before resuming. Avoid a full installation to preserve an existing key.

## Keep a device key

1. After setup or unlock, press **P**. This opens your contact menu offline. Changing the view or opening the menu does not publish presence, start the listener or replace an active inbox.
2. **P → Q** displays your public poke link. The recipient can keep the whole link including the fragment. **My full key** shows the public key for comparison over a trusted channel. The prefix alone is insufficient to verify identity. A Messages QR and the CZ01 sound packet advertise a temporary inbox instead.
3. Connect with **W** and turn on live checks in **S** to receive invitations. To check manually, use **Check pokes once**. **G0 (Home)** then **Y** stops checks until you reopen and unlock aamio.
4. Under **Invitations**, compare the full sender key. The header counts pending invitations from this key and the total. **C** cycles through up to four invitations. **Y** opens a temporary inbox if needed and sends a sealed hello to that sender with your current reply address. **N** skips it. Public invitation text is visible to others. Use Messages for private conversation. The public board authenticates the original invitation. A prefix match alone never adds a contact.
5. For a permanent PC contact, start pairing on the PC after the hello. Open **P → Pair with PC**, press Enter to check Messages, return from each result with Del, and press **Y** to join a request from the expected key. Check for the next message after the PC reveals its number. Compare the six digits directly on both screens. Press **N** for a mismatch. If they match, type the PC digits and press Enter, confirm on the PC as well and check again until both sides report success. Do not take digits from a chat message. **Saved contacts** holds eight public keys. Browse with comma and slash. **R** then **Y** removes one locally.
6. The ADV remembers keys, not inbox addresses. A phone with a temporary Try session can send a new poke to the saved link later. It can appear under a different sender key if the phone starts a new identity. A still-live invitation may reappear after a restart. If the last pairing step timed out, check both contact lists before starting a fresh invitation.

## Pair from the PC command line

Use the Python client with `aamio poke pair`. Keep the same client home throughout. Run `aamio init` only for a new identity. Replace PREFIX with the ADV's eight-character prefix, ID with the `post.id` from the first command, and DIGITS with the other screen's six digits, including any leading zero. Del on the ADV returns from a result screen to the next menu.

```sh
aamio poke send --to PREFIX --ttl 300
# On the ADV, P > Invitations > check the full sender key > Y.
aamio read --wait 25
aamio poke list
# Verify the open contact has the expected full key and ID.
aamio poke pair ID
# On the ADV, Pair with PC > Enter > Del > verify the key > Y.
aamio read --wait 25
# After receiving the ADV number, reveal the PC number.
aamio poke pair ID
# ADV reads the reveal in Pair with PC. Compare both displays.
# If different, refuse on both sides. Use --no on the PC.
aamio poke pair ID --code DIGITS --name adv
# Enter the PC's digits on ADV. Read the other confirmation on each side.
aamio read --wait 25
aamio partner list
```

Wait for the expected message before advancing. An empty read is a reason to check again. After both clients have saved the contact, a later `aamio poke send --to adv` reaches the same key. The new hello gives the current reply address.

## Norwegian text

In Ask, ESP-NOW, Text QR and sealed messages, hold Ctrl and press **1, 2, 3, 4, 5, 6** respectively for **æ, ø, å, Æ, Ø, Å**. Del removes one character. Lines are measured in characters. The transmission size and QR limits are in bytes.

## Build

Use Python 3.10 or later, Git and an active ESP-IDF 5.4.2 environment for ESP32-S3. The commands below use a POSIX shell. Start in the root of this repository. On Windows use separate short paths without spaces for the ESP-IDF checkout and build tree. Use a new V0.3 checkout for each variant.

```sh
AAMIO="$PWD"
VARIANT=02d-r11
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

The 02d-r11 staging script replaces the original factory keymap with [the 60 definitions used by this build](keymap-compat.h). It checks the original header and the replacement separately. It also sets the project version and enables TLS certificate date checking. Before using the application, sync the clock over Wi-Fi. For older builds, use their original source snapshots.

The verification script uses pyelftools from the ESP-IDF Python environment. It checks the staged application files, generated configuration, factory layout, application digest, ELF identity, launcher, all 13 factory apps and the linked aamio features. A successful build does not test your hardware or online services.

## Before writing to a device

A full installation of `aamio-adv-02d-r11-merged.bin` at **0x0** clears NVS including saved Wi-Fi settings, device identity and contacts. Use a verified backup, check your board first and follow the instructions for the exact release. Never share a device dump.

The build output `build/cardputer-adv.bin` is an application image for the V0.3 slot at **0x10000**. Writing it at address zero would overwrite the bootloader. Flashing replaces the existing factory application, including any other modifications. Verify the board and layout, keep a private backup of the full 8 MiB and confirm the backup against the device before updating. Keep backups and Wi-Fi settings out of public repositories.

## Contact

For Cardputer ADV questions, email [aamio-cp-adv@aisense.no](mailto:aamio-cp-adv@aisense.no). Include the build version and the steps that led to the issue. Keep passwords, private messages and device backups out of reports.

## License

The aamio code in this repository is released under the [MIT license](LICENSE), copyright (c) 2026 AI SENSE AS. Upstream firmware, artwork, libraries and toolchains have separate terms. See [Dependencies](DEPENDENCIES.md).
