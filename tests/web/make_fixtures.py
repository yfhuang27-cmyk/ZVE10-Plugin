#!/usr/bin/env python3
"""Generate JPEG/ARW/MP4 fixtures plus a media index for the mock camera server.

    uv run --with pillow python tests/web/make_fixtures.py <out-dir>
"""
from __future__ import annotations

import json
import os
import sys

from PIL import Image, ImageDraw

DAYS = ["2026-12-24", "2026-12-25", "2026-12-26"]
PALETTE = [
    (214, 96, 44), (46, 110, 186), (56, 142, 90), (176, 64, 128),
    (210, 168, 48), (74, 74, 92), (36, 148, 160), (190, 86, 70),
]


def jpeg(path: str, label: str, color, size) -> int:
    img = Image.new("RGB", size, color)
    d = ImageDraw.Draw(img)
    d.rectangle([size[0] * 0.08, size[1] * 0.08, size[0] * 0.92, size[1] * 0.92],
                outline=(255, 255, 255), width=max(2, size[0] // 160))
    d.text((size[0] * 0.12, size[1] * 0.12), label, fill=(255, 255, 255))
    img.save(path, "JPEG", quality=82)
    return os.path.getsize(path)


def main() -> int:
    out = sys.argv[1] if len(sys.argv) > 1 else "fixtures"
    dcim = os.path.join(out, "DCIM", "100MSDCF")
    os.makedirs(dcim, exist_ok=True)

    items = []
    n = 0
    for di, day in enumerate(DAYS):
        for i in range(6):
            n += 1
            name = "DSC0%04d.JPG" % n
            color = PALETTE[(di * 6 + i) % len(PALETTE)]
            full = os.path.join(dcim, name)
            size = jpeg(full, name, color, (960, 640))
            thumb = os.path.join(dcim, "T_" + name)
            jpeg(thumb, name, color, (160, 160))
            items.append({
                "path": "A:/DCIM/100MSDCF/" + name,
                "name": name, "folder": "100MSDCF", "kind": "jpg",
                "size": size, "date": day, "time": "1%d:%02d:00" % (di, i * 7),
                "_file": full, "_thumb": thumb,
            })
        # one ARW and one MP4 per day so the kind filters have something to show
        for kind, ext in (("arw", "ARW"), ("mp4", "MP4")):
            n += 1
            name = "DSC0%04d.%s" % (n, ext)
            full = os.path.join(dcim, name)
            with open(full, "wb") as fh:
                fh.write(b"ZVPTEST\x00" * 512)
            thumb = os.path.join(dcim, "T_%s.JPG" % name)
            jpeg(thumb, name, PALETTE[(n) % len(PALETTE)], (160, 160))
            items.append({
                "path": "A:/DCIM/100MSDCF/" + name,
                "name": name, "folder": "100MSDCF", "kind": kind,
                "size": os.path.getsize(full), "date": day, "time": "19:0%d:00" % di,
                "_file": full, "_thumb": thumb,
            })

    items.sort(key=lambda it: (it["date"], it["time"], it["name"]), reverse=True)
    with open(os.path.join(out, "media.json"), "w", encoding="utf-8") as fh:
        json.dump({"items": items}, fh, ensure_ascii=False, indent=1)
    print("fixtures: %d items in %s" % (len(items), out))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
