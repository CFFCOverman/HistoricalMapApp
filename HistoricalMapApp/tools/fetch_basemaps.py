# -*- coding: utf-8 -*-
"""
fetch_basemaps.py — country-level world borders for HistoricalMapApp (M63).

Downloads time-sliced world political boundaries from the open
historical-basemaps dataset (github.com/aourednik/historical-basemaps),
simplifies the geometry, converts it to the app's regions schema, and
writes  assets/data/regions_world.geojson.  The app merges that file at
startup: every polity that existed in a given time slice appears on the
globe, while the hand-curated civilizations keep their rich summaries.

Usage (from the HistoricalMapApp folder, needs internet):
    python tools/fetch_basemaps.py             # EVERY available slice
    python tools/fetch_basemaps.py --subset    # quick 24-slice version
    python tools/fetch_basemaps.py --tolerance 0.5 --min-year -3000

NOTE ON LICENSING: historical-basemaps is a community dataset of
*approximate* borders. Check the repository's license/README before
shipping commercially (e.g. on Steam) and credit the source.
"""
import argparse, json, math, re, sys, time, urllib.request, urllib.error, io, os

RAW = "https://raw.githubusercontent.com/aourednik/historical-basemaps/master/geojson/world_{}.geojson"
API = "https://api.github.com/repos/aourednik/historical-basemaps/contents/geojson"

# Fallback slice labels if the directory listing fails (skips 404s anyway).
BC = [3000, 2000, 1500, 1000, 700, 500, 400, 323, 300, 200, 100, 1]
AD = [100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200, 1279,
      1300, 1400, 1492, 1500, 1530, 1600, 1650, 1700, 1715, 1783, 1800,
      1815, 1880, 1900, 1914, 1920, 1930, 1938, 1945, 1960, 1994, 2000, 2010]
DEFAULT_SUBSET = [-3000, -2000, -1000, -500, -200, -1, 200, 400, 600, 800,
                  1000, 1200, 1300, 1400, 1500, 1600, 1700, 1800, 1880,
                  1914, 1938, 1960, 1994, 2010]


def slice_label(year):
    return ("bc%d" % -year) if year < 0 else str(year)


def discover_slices():
    """Ask GitHub for the geojson folder listing → every world_*.geojson."""
    try:
        req = urllib.request.Request(API, headers={"User-Agent": "HistoricalMapApp"})
        with urllib.request.urlopen(req, timeout=60) as r:
            entries = json.load(r)
        years = []
        for e in entries:
            m = re.match(r"world_(bc)?(\d+)\.geojson$", e.get("name", ""))
            if m:
                y = int(m.group(2))
                years.append(-y if m.group(1) else y)
        if years:
            print("discovered %d slices from the repository listing" % len(years))
            return sorted(set(years))
    except Exception as ex:
        print("directory listing failed (%s) - using built-in list" % ex)
    return sorted(set([-y for y in BC] + AD))


def fetch(year):
    url = RAW.format(slice_label(year))
    try:
        with urllib.request.urlopen(url, timeout=60) as r:
            return json.load(io.TextIOWrapper(r, encoding="utf-8"))
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        raise


def rdp(points, tol):
    """Ramer–Douglas–Peucker simplification (degrees)."""
    if len(points) < 3:
        return points
    (x1, y1), (x2, y2) = points[0], points[-1]
    dx, dy = x2 - x1, y2 - y1
    norm = math.hypot(dx, dy) or 1e-12
    dmax, idx = 0.0, 0
    for i in range(1, len(points) - 1):
        x0, y0 = points[i]
        d = abs(dy * x0 - dx * y0 + x2 * y1 - y2 * x1) / norm
        if d > dmax:
            dmax, idx = d, i
    if dmax > tol:
        left = rdp(points[:idx + 1], tol)
        right = rdp(points[idx:], tol)
        return left[:-1] + right
    return [points[0], points[-1]]


def simplify_ring(ring, tol):
    pts = [(p[0], p[1]) for p in ring]
    closed = pts[0] == pts[-1]
    if closed:
        pts = pts[:-1]
    out = rdp(pts, tol) if len(pts) > 8 else pts
    if len(out) < 3:
        return None
    return [[round(x, 3), round(y, 3)] for x, y in out]


def outer_rings(geom):
    t, c = geom.get("type"), geom.get("coordinates")
    if t == "Polygon" and c:
        return [c[0]]
    if t == "MultiPolygon" and c:
        return [poly[0] for poly in c if poly]
    return []


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--subset", action="store_true",
                    help="quick mode: 24 curated slices instead of all")
    ap.add_argument("--tolerance", type=float, default=0.7,
                    help="simplification tolerance in degrees (default 0.7)")
    ap.add_argument("--min-year", type=int, default=-3000,
                    help="skip slices entirely before this year (app timeline)")
    ap.add_argument("--out", default="assets/data/regions_world.geojson")
    args = ap.parse_args()

    years = sorted(set(DEFAULT_SUBSET)) if args.subset else discover_slices()

    # Drop slices whose whole span ends before the app's timeline begins
    # (the dataset reaches back to 123,000 BC; the app starts at -3000).
    kept = []
    for i, year in enumerate(years):
        nxt = years[i + 1] if i + 1 < len(years) else None
        end = 2025 if nxt is None else nxt - 1
        if end >= args.min_year:
            kept.append(year)
    years = kept
    print("processing %d slices (>= year %d)" % (len(years), args.min_year))

    features, total_pts = [], 0
    got_years = []

    for i, year in enumerate(years):
        sys.stdout.write("fetching %s ... " % slice_label(year))
        sys.stdout.flush()
        doc = fetch(year)
        if doc is None:
            print("missing, skipped")
            continue
        got_years.append(year)
        # Span: this slice owns [year .. next_year-1]; last slice runs to 2025.
        nxt = next((y for y in years[i + 1:]), None)
        end = 2025 if nxt is None else nxt - 1
        count = 0
        for f in doc.get("features", []):
            props = f.get("properties", {}) or {}
            name = (props.get("NAME") or props.get("name") or "").strip()
            if not name or name.lower() in ("unclaimed", "antarctica"):
                continue
            rings = []
            for ring in outer_rings(f.get("geometry", {}) or {}):
                s = simplify_ring(ring, args.tolerance)
                if s:
                    rings.append(s)
                    total_pts += len(s)
            if not rings:
                continue
            features.append({
                "type": "Feature",
                "properties": {"name": name,
                               "startYear": max(year, args.min_year),
                               "endYear": end},
                "geometry": {"type": "MultiPolygon",
                             "coordinates": [[r] for r in rings]},
            })
            count += 1
        print("%d polities" % count)
        time.sleep(0.3)  # be polite to GitHub

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with io.open(args.out, "w", encoding="utf-8") as fp:
        json.dump({"type": "FeatureCollection", "features": features}, fp,
                  ensure_ascii=False, separators=(",", ":"))
    print("\nwrote %s: %d features across %d slices, %d points"
          % (args.out, len(features), len(got_years), total_pts))
    print("Restart HistoricalMapApp — it merges this file automatically.")


if __name__ == "__main__":
    main()
