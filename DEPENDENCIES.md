# Source and dependencies

The [MIT license](LICENSE) applies to the aamio sources and integration scripts by AI SENSE AS. This repository contains those sources, a component lock file and build instructions. The upstream demo, its art, its components, the ESP-IDF toolchain and compiled images are obtained or built separately.

## Included sources

- `app_aamio/` contains the ADV menu and its adapters. The launcher icon in `icons.h` is the aamio icon. The IR sender uses `cast.cpp`, `cast.h` and `wire.h`.
- `app_aamio/engine/` contains the Carry and Earshot code used by this build, including the segmented decoder buffers. Earshot is a port of the aamio Python audio codec, copyright (c) 2026 AI SENSE AS, MIT. The [license text](LICENSE) covers that code.
- `app_aamio/engine/test_vectors.h` supplies fixed, public protocol self-test data. These values are synthetic. Never use a test key for a real identity.
- `sources.sha256` hashes the 40 app source files using LF line endings. The staging script restores the original pilot line endings for `carry.cpp`.

## Upstream checkout

[M5Stack Cardputer UserDemo ADV-V0.3](https://github.com/m5stack/M5Cardputer-UserDemo/tree/452db44bbc692128cc3972963f00d3253e385b9f) is the required base. The upstream [fetch script](https://github.com/m5stack/M5Cardputer-UserDemo/blob/ADV-V0.3/fetch_repos.py) uses [repos.json](https://github.com/m5stack/M5Cardputer-UserDemo/blob/ADV-V0.3/repos.json). The integration script runs on a separate, disposable checkout. A new checkout is required to undo those changes.

| Dependency fetched by UserDemo | Tag | Revision used for staging checks |
| --- | --- | --- |
| [M5GFX](https://github.com/m5stack/M5GFX) | 0.2.15 | `c6f92dc03226cdc04d67c705a2020f62ad21ad01` |
| [M5Unified](https://github.com/m5stack/M5Unified) | 0.2.10 | `5580ff6923a868cc71d5b30c962186bde2c85b67` |
| [mooncake](https://github.com/Forairaaaaa/mooncake) | v2.2.0 | `c1ab2adeca1b996cecf41f69e4f22d874b97f6ba` |
| [mooncake_log](https://github.com/Forairaaaaa/mooncake_log) | v1.3.0 | `fe97aafe5432a9f22c1414b45b59fad37a4bf27e` |
| [smooth_ui_toolkit](https://github.com/Forairaaaaa/smooth_ui_toolkit) | v2.4.0 | `c0bd45116ab443b7ad29cdce6c36f9e954a513a4` |

The [ESP-IDF component lock](dependencies.lock) records ESP-IDF 5.4.2, esp-now 2.5.2, esp_tinyusb 1.7.6~1, tinyusb 0.18.0~4, cmake_utilities 0.5.3, libsodium 1.0.22~1 and RadioLib 7.2.1. ESP-IDF resolves these packages from the Espressif component registry.

## Keyboard and distribution

The original ADV-V0.3 tag is unchanged. M5Stack [confirmed its MIT grant for ADV-V0.3](https://github.com/m5stack/M5Cardputer-UserDemo/issues/49#issuecomment-7899950236) and [documented it here](https://github.com/m5stack/M5Cardputer-UserDemo/blob/008b7bd6fd45bbb576e223602b0324cf3c701c1d/README.md#license). This covers M5Stack’s own contributions and artwork. Third-party terms remain in effect. AI SENSE AS publishes this modification independently.

The [replacement keyboard header](keymap-compat.h) retains the 2019 Ha Thach MIT notice. It uses 57 keyboard usage IDs and three modifier masks from TinyUSB 0.18.0~4. The original factory keyboard header is replaced before compilation. Use a fresh tree to avoid stale objects.

The separately packaged `aamio-cardputer-adv-02d-r11-rebuild.zip` provides the staged firmware sources, license texts and instructions for rebuilding with your own changes. The kit includes TinyGPS++ by Mikal Hart, licensed under LGPL-2.1-or-later. For a combined firmware distribution, keep the notices and access to the matching materials with the exact version. The automatic repository source ZIP contains only this integration layer.
