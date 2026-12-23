import argparse, json, struct, zipfile, zlib
from pathlib import Path

NAME = "LeviXray"
VERSION = "1.0.1"
ENTRY = "libLeviXray.so"

def make_icon(path):
    # ikon 64x64 sederhana, dibuat saat build supaya repo tidak perlu file biner
    w = h = 64
    rows = b""
    for y in range(h):
        row = b"\x00"
        for x in range(w):
            edge = x in (0, 1, w - 2, w - 1) or y in (0, 1, h - 2, h - 1)
            box = 16 <= x <= 47 and 16 <= y <= 47 and (x in (16, 17, 46, 47) or y in (16, 17, 46, 47))
            dia = abs(x - 32) + abs(y - 32) <= 6
            row += bytes((93, 236, 245, 255)) if (edge or box or dia) else bytes((20, 20, 26, 255))
        rows += row
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(png)

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--library", required=True)
    p.add_argument("--icon", required=True)
    p.add_argument("--output", required=True)
    a = p.parse_args()
    lib, icon, out = Path(a.library), Path(a.icon), Path(a.output)
    if not icon.exists():
        make_icon(icon)
    manifest = {
        "type": "preload-native",
        "name": NAME,
        "author": "LeviXray",
        "description": "Xray ore: outline ore tembus tembok, warna sesuai ore, netherite RGB.",
        "version": VERSION,
        "minecraft_versions": ["1.26.71*"],
        "entry": ENTRY,
        "icon": "icon.png",
        "overwrite_files": ["icon.png"],
        "overwrite_folders": [],
    }
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")
        z.write(lib, ENTRY)
        z.write(icon, "icon.png")
    with zipfile.ZipFile(out) as z:
        assert set(z.namelist()) == {"manifest.json", ENTRY, "icon.png"}
    print("OK", out)

main()
