"""Check the staged ADV source, ESP-IDF settings, partition table, image and linked features."""

import argparse
import hashlib
from pathlib import Path
from struct import unpack_from

from elftools.elf.elffile import ELFFile

HERE = Path(__file__).resolve().parent
FACTORY_TABLE = "2d98ab9fb604e2d8214a8f9c2b4326ba75c9d10dc2f7f5b4d3dbd0615e2e766c"
FACTORY_CLASSES = (
    "Launcher", "AppWifiScan", "AppRecord", "AppChat", "AppRemote", "AppREPL",
    "AppSetWiFi", "AppClock", "AppKeyboard", "AppImu", "AppSdcard",
    "AppStringIRToolKit", "AppLoraChat", "AppGPS",
)


def require(condition, reason):
    if not condition:
        raise SystemExit(reason)


def verify(root, variant):
    app = root / "main/apps/app_aamio"
    expected = {}
    for line in (HERE / "sources.sha256").read_text("ascii").splitlines():
        digest, name = line.split()
        expected[Path(name).relative_to("app_aamio")] = digest
    actual = {f.relative_to(app): hashlib.sha256(f.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
              for f in app.rglob("*") if f.is_file() and f.suffix in (".h", ".c", ".cpp", ".cc")}
    require(len(expected) == 44 and expected == actual, "Staged app sources differ from the overlay")
    keymap = (root / "main/hal/keyboard/keymap.h").read_bytes().replace(b"\r\n", b"\n")
    require(hashlib.sha256(keymap).hexdigest() == "afaf86ba04a65fa0eea31e597e08bc235e6a4a262bd20087d9e4ee46db3ade4e",
            "Wrong TinyUSB keyboard header")
    require(hashlib.sha256((root/"main/hal/hal.h").read_bytes().replace(b"\r\n", b"\n")).hexdigest() == "70ebc19909754034ae4911aa61ca3cab8e320d553b755b3e8022f40e97641f12", "Status bar guard")
    build = root / "build"
    cfg = set((build / "config/sdkconfig.h").read_text("utf-8").splitlines())
    for name in ("IDF_TARGET_ESP32S3", "MBEDTLS_CERTIFICATE_BUNDLE", "MBEDTLS_HAVE_TIME"):
        require(f"#define CONFIG_{name} 1" in cfg, f"Missing {name}")
    dated = "#define CONFIG_MBEDTLS_HAVE_TIME_DATE 1" in cfg
    require(dated == (variant == "02d-r11"), "Unexpected TLS certificate date setting")
    table = (build / "partition_table/partition-table.bin").read_bytes()
    require(hashlib.sha256(table).hexdigest() == FACTORY_TABLE, "Unexpected partition table")
    image = (build / "cardputer-adv.bin").read_bytes()
    require(208 < len(image) <= 0x400000, "Unexpected size for the factory slot")
    require(image[0] == 0xE9 and unpack_from("<H", image, 12)[0] == 9, "Expected an ESP32-S3 image")
    require(image[23] == 1 and hashlib.sha256(image[:-32]).digest() == image[-32:], "Image digest mismatch")
    if variant == "02d-r11":
        require(image[48:80].split(b"\0")[0] == b"02d-r11", "Incorrect application version")
    elf = build / "cardputer-adv.elf"
    require(hashlib.sha256(elf.read_bytes()).digest() == image[176:208], "ELF and app image do not match")
    with elf.open("rb") as binary:
        symbols = {s.name for s in ELFFile(binary).get_section_by_name(".symtab").iter_symbols()
                   if s["st_shndx"] != "SHN_UNDEF"}
    for name in (*FACTORY_CLASSES, "AppAamio"):
        require(f"_ZTV{len(name)}{name}" in symbols, f"Missing {name}")
    for name in ("ask", "board", "checkProof", "anchorProof", "soundContact", "inbox::send", "inbox::receive",
                 "device::unlock", "inbox::poll", "inbox::answer", "inbox::pairStep",
                 "radio::send", "radio::receive", "history::save", "history::load", "gps::position", "bt::start", "bt::tick", "request"):
        token = "3adv" + "".join(f"{len(p)}{p}" for p in name.split("::"))
        require(any(token in s for s in symbols), f"Missing {name}")
    require({"esp_crt_bundle_attach", "aamio_existing_ir_tx"} <= symbols, "Missing TLS roots or IR channel")
    require(any("6ircast4send" in s for s in symbols), "Missing IR Cast")
    require(b"IR SEND " not in image and b"IR READY" not in image, "Unexpected test command")
    print(f"Checked {variant}, launcher, 13 factory apps, aamio features, image and factory slot.")
    print(f"Application {len(image):,} bytes, {0x400000-len(image):,} bytes free.")
    print("SHA-256", hashlib.sha256(image).hexdigest())
    if not dated:
        print("Historical build. TLS certificate date checking is off.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--variant", choices=("02d-r11",), required=True)
    args = parser.parse_args()
    verify(args.checkout.resolve(), args.variant)
