#!/usr/bin/env python3
"""Package the LSPosed module APK.

Android's linker can load an uncompressed .so directly from the APK, but the
entry's payload must be aligned.  We store the native library and pad its ZIP
extra field so the data starts on a 16 KiB boundary.
"""

import argparse
import struct
import zipfile
from pathlib import Path


def writestr(zf, name, data, compress):
    info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED if compress else zipfile.ZIP_STORED
    zf.writestr(info, data)


def write_aligned_stored(zf, name, data, alignment=16384):
    info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_STORED
    pos = zf.fp.tell()
    name_len = len(name.encode("utf-8"))
    extra_len = (-(pos + 30 + name_len)) % alignment
    if extra_len < 4:
        extra_len += alignment
    # Android's zipalign extra-field id, followed by zero padding.
    info.extra = struct.pack("<HH", 0xD935, extra_len - 4) + b"\0" * (extra_len - 4)
    with zf.open(info, "w") as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True, help="APK produced by aapt with a binary AndroidManifest.xml")
    ap.add_argument("--dex", required=True)
    ap.add_argument("--meta", required=True, help="Directory containing META-INF/xposed metadata files")
    ap.add_argument("--lib", required=True, help="arm64 libdockhide.so")
    ap.add_argument("--lib-arcname", default="lib/arm64-v8a/libdockhide.so")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    with zipfile.ZipFile(args.base) as base:
        manifest = base.read("AndroidManifest.xml")
        other_entries = [(i.filename, base.read(i.filename)) for i in base.infolist()
                         if i.filename != "AndroidManifest.xml"]

    meta = Path(args.meta)
    with zipfile.ZipFile(args.out, "w", zipfile.ZIP_DEFLATED) as zf:
        writestr(zf, "AndroidManifest.xml", manifest, True)
        writestr(zf, "classes.dex", Path(args.dex).read_bytes(), True)
        for name, data in other_entries:
            writestr(zf, name, data, True)
        for path in sorted(meta.iterdir()):
            if path.is_file():
                writestr(zf, "META-INF/xposed/" + path.name, path.read_bytes(), True)
        write_aligned_stored(zf, args.lib_arcname, Path(args.lib).read_bytes())

    print("packaged", args.out)


if __name__ == "__main__":
    main()
