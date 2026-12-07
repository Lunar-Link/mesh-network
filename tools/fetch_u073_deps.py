"""Fetches what the u073 environments need and PlatformIO does not publish, at pinned versions: ST's STM32U0 HAL, device
headers and CMSIS core into .cube/framework-stm32cubeu0 (laid out like PlatformIO's framework-stm32cube<series>), and
TinyUSB and ChaN's FatFs into .cube/lib as PlatformIO libraries."""
import hashlib
import io
import json
import urllib.request
import zipfile
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEST = ROOT / ".cube" / "framework-stm32cubeu0"
VERSION = "1.3.0"
REPOS = {
    "hal": ("https://github.com/STMicroelectronics/stm32u0xx-hal-driver.git", "v1.3.0"),
    "device": ("https://github.com/STMicroelectronics/cmsis-device-u0.git", "v1.3.0"),
    "core": ("https://github.com/STMicroelectronics/cmsis_core.git", "v5.9.0_20250520"),
    "tinyusb": ("https://github.com/hathach/tinyusb.git", "0.21.0"),
}
LIBS = ROOT / ".cube" / "lib"
FATFS_URL = "https://elm-chan.org/fsw/ff/arc/ff16.zip"
FATFS_SHA256 = "99f7dc1f7e095356e4a9e3dbe29959090d8b948afe2bbc5441e52fdf4b85449e"
TINYUSB_SOURCES = ["+<tusb.c>", "+<common/>", "+<device/>", "+<class/cdc/cdc_device.c>",
                   "+<portable/st/stm32_fsdev/dcd_stm32_fsdev.c>",
                   "+<portable/st/stm32_fsdev/fsdev_common.c>"]


def clone(url, tag, into, sparse=None):
    subprocess.run(["git", "-c", "advice.detachedHead=false", "clone", "-q", "--depth", "1", "--branch", tag, "--filter=blob:none",
                    *(["--sparse"] if sparse else []), url, str(into)], check=True)
    if sparse:
        subprocess.run(["git", "-C", str(into), "sparse-checkout", "set", *sparse], check=True)


def library(path, name, version, url, build):
    (path / "library.json").write_text(json.dumps({
        "name": name, "version": version, "repository": {"type": "git", "url": url}, "build": build,
    }, indent=2) + "\n")


def fetch_tinyusb(tmp):
    dest = LIBS / "tinyusb"
    shutil.rmtree(dest, ignore_errors=True)
    clone(*REPOS["tinyusb"], tmp / "tinyusb", sparse=["src"])
    shutil.copytree(tmp / "tinyusb" / "src", dest / "src")
    shutil.copy(tmp / "tinyusb" / "LICENSE", dest / "LICENSE")
    library(dest, "tinyusb", REPOS["tinyusb"][1], REPOS["tinyusb"][0],
            {"srcDir": "src", "includeDir": "src", "srcFilter": ["-<*>", *TINYUSB_SOURCES]})


# ffconf.h is left out: the project's include/ffconf.h is the configuration.
def fetch_fatfs():
    dest = LIBS / "fatfs"
    shutil.rmtree(dest, ignore_errors=True)
    data = urllib.request.urlopen(FATFS_URL, timeout=60).read()
    if hashlib.sha256(data).hexdigest() != FATFS_SHA256:
        sys.exit(f"{FATFS_URL} does not match the pinned SHA-256")
    (dest / "src").mkdir(parents=True)
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name in ("source/ff.c", "source/ff.h", "source/diskio.h", "LICENSE.txt"):
            target = dest / ("src" if name.startswith("source/") else "") / Path(name).name
            target.write_bytes(z.read(name))
    library(dest, "fatfs", "0.16.0", "https://elm-chan.org/fsw/ff/", {"srcDir": "src", "includeDir": "src"})


def main():
    force = "--force" in sys.argv
    with tempfile.TemporaryDirectory() as tmp:
        if force or not (LIBS / "tinyusb" / "library.json").is_file():
            fetch_tinyusb(Path(tmp))
        if force or not (LIBS / "fatfs" / "library.json").is_file():
            fetch_fatfs()
    if (DEST / "package.json").is_file() and not force:
        print(f"{DEST} exists; pass --force to fetch again")
        return
    shutil.rmtree(DEST, ignore_errors=True)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        clone(*REPOS["hal"], tmp / "hal")
        clone(*REPOS["device"], tmp / "device")
        clone(*REPOS["core"], tmp / "core", sparse=["Include"])
        drivers = DEST / "Drivers"
        shutil.copytree(tmp / "hal" / "Inc", drivers / "STM32U0xx_HAL_Driver" / "Inc")
        shutil.copytree(tmp / "hal" / "Src", drivers / "STM32U0xx_HAL_Driver" / "Src")
        dev = drivers / "CMSIS" / "Device" / "ST" / "STM32U0xx"
        shutil.copytree(tmp / "device" / "Include", dev / "Include")
        shutil.copytree(tmp / "device" / "Source", dev / "Source")
        shutil.copytree(tmp / "core" / "Include", drivers / "CMSIS" / "Include")
    gcc = dev / "Source" / "Templates" / "gcc"
    for s in gcc.glob("*.s"):
        s.rename(s.with_suffix(".S"))
    (DEST / "package.json").write_text(json.dumps({
        "name": "framework-stm32cubeu0",
        "title": "STM32CubeU0",
        "description": "STM32U0 HAL driver, CMSIS device and CMSIS core from ST's repositories",
        "version": VERSION,
        "repository": {"type": "git", "url": "https://github.com/STMicroelectronics/STM32CubeU0"},
    }, indent=2) + "\n")
    print(f"fetched into {DEST}")


if __name__ == "__main__":
    main()
