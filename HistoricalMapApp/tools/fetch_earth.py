# -*- coding: utf-8 -*-
"""
fetch_earth.py — high-resolution Earth textures for HistoricalMapApp.

Downloads three equirectangular (plate carree) maps and installs them:
    day    -> assets/textures/earth_terrain.jpg   (required)
    night  -> assets/textures/earth_night.jpg     (optional: city lights)
    clouds -> assets/textures/earth_clouds.jpg    (optional: cloud layer)

For each map it walks a list of stable sources from highest to lowest
resolution and keeps the first that downloads cleanly, so a dead link never
blocks the fallbacks. A true equirectangular projection is required so city
pins / borders register exactly. stb_image sniffs by content, so a PNG saved
under a .jpg name still loads.

Usage (from the HistoricalMapApp folder, needs internet):
    python tools/fetch_earth.py              # all three, highest res
    python tools/fetch_earth.py --max 5400   # cap resolution (skip 8K)
    python tools/fetch_earth.py --only day   # just the day map

Credits/licences:
  - Solar System Scope textures — CC BY 4.0 (attribute if you ship them).
  - NASA Blue Marble / Blue Marble Next Generation — public domain.
"""
import argparse, os, sys, urllib.request

SSS = "https://www.solarsystemscope.com/textures/download/"
NASA = "https://eoimages.gsfc.nasa.gov/images/imagerecords/"

# name -> (output file, required?, [(label, url, approx_width), ...])
MAPS = {
    "day": ("assets/textures/earth_terrain.jpg", True, [
        ("Solar System Scope 8K day",  SSS + "8k_earth_daymap.jpg", 8192),
        ("NASA BMNG 5400 topo+bathy",  NASA + "73000/73909/world.topo.bathy.200412.3x5400x2700.jpg", 5400),
        ("NASA BMNG 5400 land",        NASA + "74000/74218/world.200412.3x5400x2700.jpg", 5400),
        ("Solar System Scope 2K day",  SSS + "2k_earth_daymap.jpg", 2048),
        ("NASA land_shallow_topo 2048", NASA + "57000/57752/land_shallow_topo_2048.jpg", 2048),
    ]),
    "night": ("assets/textures/earth_night.jpg", False, [
        ("Solar System Scope 8K night", SSS + "8k_earth_nightmap.jpg", 8192),
        ("Solar System Scope 2K night", SSS + "2k_earth_nightmap.jpg", 2048),
    ]),
    "clouds": ("assets/textures/earth_clouds.jpg", False, [
        ("Solar System Scope 8K clouds", SSS + "8k_earth_clouds.jpg", 8192),
        ("Solar System Scope 2K clouds", SSS + "2k_earth_clouds.jpg", 2048),
    ]),
}

UA = ("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
      "(KHTML, like Gecko) Chrome/124.0 Safari/537.36")


def looks_like_image(data: bytes) -> bool:
    return len(data) > 100000 and (
        data[:2] == b"\xff\xd8"                # JPEG
        or data[:8] == b"\x89PNG\r\n\x1a\n"    # PNG
    )


def fetch_one(name, out, required, sources, max_w):
    print("\n=== %s -> %s ===" % (name, out))
    for label, url, width in sources:
        if width > max_w:
            continue
        print("trying:", label)
        print("  ", url)
        try:
            req = urllib.request.Request(url, headers={"User-Agent": UA})
            with urllib.request.urlopen(req, timeout=300) as r:
                data = r.read()
        except Exception as e:
            print("   -> failed:", e)
            continue
        if not looks_like_image(data):
            print("   -> not a valid image (%d bytes), skipping" % len(data))
            continue
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "wb") as f:
            f.write(data)
        print("   OK wrote %s (%.1f MB)" % (out, len(data) / 1e6))
        return True
    print("   (no source worked%s)" % ("" if required else " — optional, skipping"))
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max", type=int, default=100000,
                    help="skip sources wider than this (e.g. --max 5400)")
    ap.add_argument("--only", choices=list(MAPS.keys()), default=None,
                    help="fetch just one map")
    args = ap.parse_args()

    names = [args.only] if args.only else list(MAPS.keys())
    day_ok = True
    for name in names:
        out, required, sources = MAPS[name]
        ok = fetch_one(name, out, required, sources, args.max)
        if name == "day":
            day_ok = ok

    if not day_ok:
        sys.exit("\nDay map failed — download any 8K equirectangular Earth JPG "
                 "manually and save it as assets/textures/earth_terrain.jpg")
    print("\nDone. Restart the app — it picks up the new textures automatically.")


if __name__ == "__main__":
    main()
