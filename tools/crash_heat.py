#!/usr/bin/env python3
"""Speed-crash heat for RADAR's AREA RISK, from CHP's California Crash Reporting System (CCRS) on data.ca.gov.

CCRS is public domain: every reported crash with latitude, longitude and the primary collision factor as a Vehicle
Code section. A crash blamed on speed (unsafe speed 22350, over the limit 22349/22348/22356, trucks 22406, reckless
23103/23104) marks a place where people speed and where CHP has reason to patrol. This counts them on a 300 m grid,
smooths each point over a mile (nearer counting more, as AREA RISK does with our own places) and scores it on a
square-root scale: 100 x sqrt(heat / the busiest 1%'s heat). Linear, city freeways (traffic) swamp everything: the
Hwy 17 summit scored 16 against 100 for I-405; square root gives 17 about 45 and quiet rural roads 15-20. Weighting
crashes by injuries and deaths changed almost nothing (2026-12-11). Points scoring under 20 are left out.

Output, one point a line (docs/radar.md):  risk <lat> <lon> <score 0-100> <speed crashes within a mile>
It goes on the stick as risk.txt (stick/make_stick.sh copies build/risk.txt); gauge reads it at start.

    python3 tools/crash_heat.py                    # all of California, 2019-2025 -> build/risk.txt
    python3 tools/crash_heat.py --counties 44,43   # only Santa Cruz and Santa Clara (CCRS county codes: alphabetical, 1-58)

The speed crashes are downloaded once per year for the whole state into build/ccrs/speed-<year>.json, with the
columns that may matter later (time, road, cited, injured, killed); the county filter is applied here, so changing it
needs no download. About a minute per year the first time.
"""
import argparse, json, math, os, sys, time, urllib.parse, urllib.request

API = "https://data.ca.gov/api/3/action/"
# CCRS county codes are the counties in alphabetical order, 1-58
SPEED = ["22350", "22349", "22348", "22356", "22406", "23103", "23104"]
CELL = 300.0          # grid spacing, metres
MILE = 1609.0
KEEP = 20             # leave out points scoring under this
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def get(action, **q):
    url = API + action + "?" + urllib.parse.urlencode(q)
    for tries in range(5):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "crash-heat"}), timeout=120) as r:
                d = json.load(r)
            if not d.get("success"): raise RuntimeError(d.get("error"))
            return d["result"]
        except Exception as e:
            if tries == 4: raise
            print(f"  retrying ({e})", file=sys.stderr); time.sleep(3 * (tries + 1))

def resources():
    """year -> resource id of that year's Crashes file"""
    out = {}
    for r in get("package_show", id="ccrs")["resources"]:
        n = r.get("name", "")
        if n.startswith("Crashes_") and n[8:].isdigit() and r.get("datastore_active"): out[int(n[8:])] = r["id"]
    return out

COLS = ["la", "lo", "county", "t", "dow", "cited", "pcf", "road", "freeway", "injured", "killed"]
def crashes(rid, year, cache):
    """the year's speed crashes with a position, statewide, cached as JSON: rows of COLS"""
    fn = os.path.join(cache, f"speed-{year}.json")
    if os.path.exists(fn):
        with open(fn) as f: return json.load(f)
    like = " OR ".join(f"\"Primary Collision Factor Violation\" LIKE '%{v}%'" for v in SPEED)
    rows, off = [], 0
    while True:
        sql = (f'SELECT "Latitude" la, "Longitude" lo, "County Code" county, "Crash Date Time" t, "Day Of Week" dow, '
               f'"PrimaryCollisionFactorIsCited" cited, "Primary Collision Factor Violation" pcf, "PrimaryRoad" road, '
               f'"IsFreeway" freeway, "NumberInjured" injured, "NumberKilled" killed FROM "{rid}" '
               f'WHERE "Latitude" IS NOT NULL AND ({like}) ORDER BY "_id" LIMIT 10000 OFFSET {off}')
        recs = get("datastore_search_sql", sql=sql)["records"]
        rows += [[float(r["la"]), float(r["lo"])] + [r[c] for c in COLS[2:]] for r in recs if r["la"] and r["lo"]]
        print(f"  {year}: {len(rows)} so far", file=sys.stderr)
        if len(recs) < 10000: break
        off += 10000
    with open(fn, "w") as f: json.dump(rows, f)
    return rows

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--years", default="2019-2025", help="first-last, e.g. 2019-2025")
    ap.add_argument("--counties", default="all", help="CCRS county codes, comma separated, or all")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "risk.txt"))
    a = ap.parse_args()
    y0, y1 = (int(x) for x in a.years.split("-")); counties = None if a.counties == "all" else {int(c) for c in a.counties.split(",")}
    cache = os.path.join(ROOT, "build", "ccrs"); os.makedirs(cache, exist_ok=True)
    rid = resources()
    pts = []
    for y in range(y0, y1 + 1):
        if y not in rid: print(f"{y}: no Crashes file on data.ca.gov", file=sys.stderr); continue
        rows = [r for r in crashes(rid[y], y, cache) if 32 < r[0] < 42.1 and -124.5 < r[1] < -114 and (counties is None or r[2] in counties)]   # inside California
        print(f"{y}: {len(rows)} speed crashes", file=sys.stderr); pts += rows
    if not pts: sys.exit("no crashes found")
    # a flat grid around the mean latitude: x, y in metres
    lat0 = sum(p[0] for p in pts) / len(pts); ky = 111320.0; kx = ky * math.cos(math.radians(lat0))
    count = {}
    for p in pts:
        k = (round(p[1] * kx / CELL), round(p[0] * ky / CELL)); count[k] = count.get(k, 0) + 1
    # every grid point within a mile of a crash cell, smoothed: sum of crashes x (1 - distance / mile)
    R = int(MILE / CELL)
    heat, near = {}, {}
    for (cx, cy), n in count.items():
        for dx in range(-R, R + 1):
            for dy in range(-R, R + 1):
                d = math.hypot(dx, dy) * CELL
                if d >= MILE: continue
                k = (cx + dx, cy + dy); heat[k] = heat.get(k, 0.0) + n * (1 - d / MILE); near[k] = near.get(k, 0) + n
    vals = sorted(heat.values()); top = vals[int(len(vals) * 0.99)] or 1
    out = []
    for k, h in heat.items():
        s = min(100, round(100 * math.sqrt(h / top)))
        if s >= KEEP: out.append((k[1] * CELL / ky, k[0] * CELL / kx, s, near[k]))
    out.sort()
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, "w", newline="\n") as f:
        f.write(f"# speed-crash heat for RADAR's AREA RISK (tools/crash_heat.py): CCRS {y0}-{y1}, counties {a.counties}\n")
        f.write(f"# {len(pts)} speed crashes; {CELL:.0f} m grid, smoothed over a mile, score 100 x sqrt(heat / busiest 1%)\n")
        f.write("# risk <lat> <lon> <score> <speed crashes within a mile>\n")
        for la, lo, s, n in out: f.write(f"risk {la:.5f} {lo:.5f} {s} {n}\n")
    print(f"{len(pts)} speed crashes -> {len(out)} points scoring {KEEP}+ in {a.out} ({os.path.getsize(a.out)//1024} KB)", file=sys.stderr)

if __name__ == "__main__":
    main()
