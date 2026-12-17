"""Builds the release downloads in releases/VERSION/, as the Castle of Illusion port's:
bhb-port-windows.zip, and with --linux and --apk also bhb-port-linux.tar.gz and
bhb-port-android.apk. The version is BHB_VERSION in port/CMakeLists.txt.

The zip and the tar hold the program, the README, the licence and third-party notices, the hqx
shaders' source (LGPL) and a rom folder with a note. Never a ROM: the files are listed one by
one here.

Usage: python tools/package_release.py [--linux FILE] [--apk FILE]
  (builds Windows in build/release first; FILE: a Linux bhb built in the Steam Runtime, and a
  release-signed APK, see Building the port)
"""
import argparse
import io
import tarfile
import time
import re
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build" / "release"
HQX = ROOT / "third_party" / "glsl-shaders" / "hqx"

ROM_NOTE = """\
Put your own dump of the US/European Sega Genesis release of Bio-Hazard Battle
here: a .bin, .gen or .md file of 1,048,576 bytes (any name).

SHA-1  dca9d505302ce9ff1f98c4da95505139c7d3cafc
MD5    2d6764f7a96bb8b640a0d18102756ed2
CRC32  95B0EA2B

No game data comes with this port. Please do not ask for, or share, ROMs.
"""


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--linux", type=Path, help="the Linux program (bhb)")
    args.add_argument("--apk", type=Path, help="the release-signed Android package")
    args = args.parse_args()
    version = re.search(r'set\(BHB_VERSION "([^"]+)"\)', (ROOT / "port/CMakeLists.txt").read_text()).group(1)
    if (ROOT / "port/src/launch_log.h").exists():
        sys.exit("port/src/launch_log.h (the temporary launch recorder) is in the source: take it out first")
    subprocess.run(["cmake", "-S", str(ROOT / "port"), "-B", str(BUILD)], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["cmake", "--build", str(BUILD), "--config", "Release", "--target", "bhb"], check=True,
                   stdout=subprocess.DEVNULL)
    common = {
        "README.md": (ROOT / "README.md").read_bytes(),
        "LICENSE.txt": (ROOT / "LICENSE").read_bytes(),
        "THIRD_PARTY_NOTICES.txt": (ROOT / "THIRD_PARTY_NOTICES.txt").read_bytes(),
    }
    files = dict(common, **{"bhb.exe": (BUILD / "Release/bhb.exe").read_bytes(),
                            "rom/README.txt": ROM_NOTE.replace("\n", "\r\n").encode()})
    for name in ("resources/hq2x.png", "resources/hq3x.png", "resources/hq4x.png",
                 "shader-files/hqx-pass1.glsl", "shader-files/hqx-pass2.glsl"):
        common["licenses/hqx/" + Path(name).name] = files["licenses/hqx/" + Path(name).name] = \
            (HQX / name).read_bytes()
    out = ROOT / "releases" / version
    out.mkdir(parents=True, exist_ok=True)
    path = out / "bhb-port-windows.zip"
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr("bhb-port-windows/" + name, data)
    print("%s: %d bytes" % (path, path.stat().st_size))

    if args.linux:
        linux = dict(common, **{"bhb": args.linux.read_bytes(), "rom/README.txt": ROM_NOTE.encode()})
        path = out / "bhb-port-linux.tar.gz"
        now = int(time.time())
        with tarfile.open(path, "w:gz") as t:
            for name, data in linux.items():
                info = tarfile.TarInfo("bhb-port-linux/" + name)
                info.size, info.mtime = len(data), now
                info.mode = 0o755 if name == "bhb" else 0o644
                t.addfile(info, io.BytesIO(data))
        print("%s: %d bytes" % (path, path.stat().st_size))
    if args.apk:
        data = args.apk.read_bytes()
        if b"androiddebugkey" in data or b"Android Debug" in data:
            sys.exit("%s is signed with the debug key: build it with android/keystore.properties" % args.apk)
        path = out / "bhb-port-android.apk"
        path.write_bytes(data)
        print("%s: %d bytes" % (path, path.stat().st_size))


main()
