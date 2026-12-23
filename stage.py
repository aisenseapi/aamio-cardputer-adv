"""Add the 02d aamio menu entry to a fresh M5Stack ADV-V0.3 source tree."""

import argparse
import hashlib
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
APP = Path("main/apps/app_aamio")

# SHA-256 with LF line endings for unmodified ADV-V0.3 integration points.
FACTORY = {
    "main/hal/keyboard/keymap.h": "1b17a44701b7d9fbe05214cae49d64eb66949ebc4f16c83f60d0cada77249112",
    "main/main.cpp": "4a956a6afb7baeeda7ed1fc1b9459de8bf60910588640237a29f57a59b444e21",
    "main/idf_component.yml": "4bd50669146d37bc1fe4daad984ffbafad8bc2793a0ef110e9722bbf1de42557",
    "main/hal/hal.cpp": "daa741b82b7c0afc02ee0deb22ea618164a6ebc7fdc084bcc270b1fb67431172",
    "main/hal/hal.h": "78304aa255667a2c66bd706a27a63d1913bcd7d8b4bf5eea0d5f34a09266f28f",
    "main/hal/utils/ir_nec/ir_helper.c": "b7f75f7f1d17cc14cc39d6d15afe5e408e02114feebacb9cb6a3e4b81b46c795",
    "main/apps/app_set_wifi/app_set_wifi.cpp": "649fac557c362a1ae4433804599c6ae1e8f1daa666b6719de2b6edc9bf5cd014",
    "sdkconfig.defaults": "fdbff9fd61a4f290ba349f0d7c21e9fd171882e81af2749a215e6f0ffc307d49",
    "dependencies.lock": "f0225a8d9ac5ca76e5b6706d66be45142ec2abb0c9192eeae399b500992684e5",
    "partitions.csv": "dab03132b82a022bae27c0d358ba55baeae18ebba44ccb8ca66286e59e0d5cb2",
    "main/CMakeLists.txt": "4ac5f9bc4832f0b645025df2986d05b658775514705d30779ece99329680dc96",
    "CMakeLists.txt": "0f102fe8deba02995451cf6bffd2cca29c0adfd18a6b7f10aa41c88d2506b76b",
}


def integrate(files):
    """Make the V0.3 edits in memory before writing to the new tree."""
    def replace(path, before, after):
        if files[path].count(before) != 1:
            raise SystemExit(f"Unexpected source in {path}")
        files[path] = files[path].replace(before, after)

    include = "#include <apps.h>"
    replace("main/main.cpp", include, include + '\n#include "apps/app_aamio/app_aamio.h"')
    gps = "    GetMooncake().installApp(std::make_unique<AppGPS>());"
    replace("main/main.cpp", gps, gps + "\n    GetMooncake().installApp(std::make_unique<AppAamio>());")

    deps = "main/idf_component.yml"
    for name, original, version in [
        ("espressif/esp-now", "^2.5.2", "2.5.2"),
        ("espressif/esp_tinyusb", "^1.1", "1.7.6~1"),
        ("jgromes/radiolib", "^7.2.1", "7.2.1"),
    ]:
        replace(deps, f"{name}: {original}", f'{name}: "{version}"')
    files[deps] = files[deps].rstrip() + """
  espressif/cmake_utilities: "0.5.3"
  espressif/tinyusb: "0.18.0~4"
  espressif/libsodium: "1.0.22~1"
"""
    files["dependencies.lock"] = (HERE / "dependencies.lock").read_text(encoding="utf-8")

    # IR Cast borrows the existing transmit channel when the remote owns it.
    channel = "static rmt_channel_handle_t tx_channel  = NULL;"
    replace("main/hal/utils/ir_nec/ir_helper.c", channel,
            channel + "\n\nrmt_channel_handle_t aamio_existing_ir_tx(void) { return tx_channel; }")

    config = files["sdkconfig.defaults"]
    for key, value in {
        "ESP_WIFI_STATIC_RX_BUFFER_NUM": "5", "ESP_WIFI_DYNAMIC_RX_BUFFER_NUM": "12",
        "ESP_WIFI_DYNAMIC_TX_BUFFER_NUM": "12", "ESP_MAIN_TASK_STACK_SIZE": "6144",
        "MBEDTLS_DYNAMIC_BUFFER": "y",
    }.items():
        pattern = rf"(?m)^(?:CONFIG_{key}=.*|# CONFIG_{key} is not set)$"
        config, count = re.subn(pattern, f"CONFIG_{key}={value}", config)
        if not count:
            config = config.rstrip() + f"\nCONFIG_{key}={value}\n"
    files["sdkconfig.defaults"] = config

    # Avoid forwarding private input if the factory keyboard handler is still attached.
    hal = "main/hal/hal.cpp"
    header = "main/hal/hal.h"
    method = "    inline void pushCanvasSystemBar()"
    replace(header, method, "    bool qrHeaderActive = false;\n" + method)
    method = "        canvasSystemBar.pushSprite(canvasKeyboardBar.width(), 0);"
    replace(header, method, "        if (qrHeaderActive) return;\n" + method)
    method = "    void feedTheDog();"
    replace(header, method, method + "\n    bool privateInput = false;")
    method = "    SdCardProbeResult_t sdCardProbe();"
    replace(header, method, method + "\n"
            "    bool mountAamioCard() { if (!_is_sd_card_mounted) sd_card_init(); return _is_sd_card_mounted; }")
    for kind in ("usb", "ble"):
        method = f"void Hal::handle_{kind}_keyboard_event(const Keyboard::KeyEvent_t& keyEvent)\n{{"
        replace(hal, method, method + "\n    if (privateInput) return;")
    for name in (hal, "main/apps/app_set_wifi/app_set_wifi.cpp"):
        files[name] = re.sub(r"(?m)^[ \t]*mclog::tag(?:Info|Debug)\([^\n]*(?:password|keyboard sent key)[^;]*;\n",
                             "", files[name], flags=re.IGNORECASE)

    replace(hal, "ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));\n"
            "    ESP_ERROR_CHECK(esp_wifi_connect());",
            "if (esp_wifi_set_config(WIFI_IF_STA, &wifi_config) != ESP_OK || esp_wifi_connect() != ESP_OK) return false;")
    replace(hal, "ESP_ERROR_CHECK(esp_wifi_disconnect());", "esp_wifi_disconnect();")


def stage(root, variant, dry_run):
    if any((root / path).exists() or (root / path).is_symlink()
           for path in (APP, "sdkconfig", "build", "version.txt")):
        raise SystemExit("Start with a fresh ADV-V0.3 tree and run stage.py before idf.py.")
    original = {}
    for path, digest in FACTORY.items():
        source = root / path
        if source.resolve() != source or not source.is_file():
            raise SystemExit(f"Expected regular file {path}")
        data = source.read_bytes().replace(b"\r\n", b"\n")
        if hashlib.sha256(data).hexdigest() != digest:
            raise SystemExit(f"Unexpected ADV-V0.3 source in {path}")
        original[path] = data.decode("utf-8")
    files = original.copy()
    integrate(files)
    # This build uses the MIT TinyUSB definitions, including the original notice.
    keys = (HERE / "keymap-compat.h").read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(keys).hexdigest() != "afaf86ba04a65fa0eea31e597e08bc235e6a4a262bd20087d9e4ee46db3ade4e":
        raise SystemExit("Wrong TinyUSB key definitions")
    files["main/hal/keyboard/keymap.h"] = keys.decode("utf-8")
    if variant == "02d-r11":
        files["sdkconfig.defaults"] += "\nCONFIG_MBEDTLS_HAVE_TIME=y\nCONFIG_MBEDTLS_HAVE_TIME_DATE=y\n"
        files["version.txt"] = "02d-r11\n"
    if (root / APP).resolve() != root / APP:
        raise SystemExit("Unexpected app destination")
    app = {}
    for line in (HERE / "sources.sha256").read_text("ascii").splitlines():
        expected, path = line.split()
        if not re.fullmatch(r"app_aamio/(engine/)?[a-z0-9_]+\.(cpp|h)", path):
            raise SystemExit(f"Unexpected file {path}")
        data = (HERE / path).read_bytes().replace(b"\r\n", b"\n")
        if hashlib.sha256(data).hexdigest() != expected:
            raise SystemExit(f"Source differs from 02d in {path}")
        # Match the line endings of the original pilot file in the linked tree.
        if path == "app_aamio/engine/carry.cpp":
            data = data.replace(b"\n", b"\r\n")
        app[Path(path).relative_to("app_aamio")] = data
    if len(app) != 44:
        raise SystemExit("Incomplete 02d source list")
    if dry_run:
        print("The ADV-V0.3 tree and overlay passed preflight. No files changed.")
        return
    (root / APP / "engine").mkdir(parents=True)
    for name, data in app.items():
        (root / APP / name).write_bytes(data)
    for path, content in files.items():
        if content != original.get(path):
            if path == "dependencies.lock":
                content = content.replace("\n", "\r\n")
            (root / path).write_bytes(content.encode("utf-8"))
    print(f"Added aamio {variant} after GPS. The partition table is unchanged.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--variant", choices=("02d-r11",), required=True)
    parser.add_argument("--dry-run", action="store_true", help="Check inputs without writing")
    args = parser.parse_args()
    stage(args.checkout.resolve(), args.variant, args.dry_run)
