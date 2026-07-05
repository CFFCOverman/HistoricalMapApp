# -*- coding: utf-8 -*-
"""
fetch_earth.py — accurate terrain base layer for HistoricalMapApp (M64).

Downloads NASA's Blue Marble "land_shallow_topo" earth image — a TRUE
equirectangular (plate carree) projection, public domain — and installs it
as assets/textures/earth_terrain.jpg. Because the projection is exact,
city pins, borders, and coastlines register precisely on the terrain
(the previous bundled map was not a true equirectangular, which made
pins look slightly off).

Usage (from the HistoricalMapApp folder, needs internet):
    python tools/fetch_earth.py            # 2048x1024 (~0.5 MB)
    python tools/fetch_earth.py --size 8192   # 8192x4096 (~30 MB, crisp zoom)

The app prefers earth_terrain.jpg over the generated .png automatically.
Credit: NASA Earth Observatory / Blue Marble (public domain).
"""
import argparse, os, sys, urllib.request

NASA = "https://eoimages.gsfc.nasa.gov/images/imagerecords/57000/57752/land_shallow_topo_{}.jpg"
SIZES = ("2048", "8192")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", choices=SIZES, default="2048")
    ap.add_argument("--out", default="assets/textures/earth_terrain.jpg")
    args = ap.parse_args()

    url = NASA.format(args.size)
    print("downloading", url)
    req = urllib.request.Request(url, headers={"User-Agent": "HistoricalMapApp"})
    with urllib.request.urlopen(req, timeout=180) as r:
        data = r.read()
    if len(data) < 100000 or data[:2] != b"\xff\xd8":
        sys.exit("download did not look like a JPEG - aborting, nothing written")

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(data)
    print("wrote %s (%.1f MB). Restart the app - it prefers this file."
          % (args.out, len(data) / 1e6))


if __name__ == "__main__":
    main()
