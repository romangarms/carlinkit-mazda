#!/usr/bin/env python3
"""Area risk map for RADAR's AREA RISK, all of the US, from public data. Writes build/risk/<lat>_<lon>.rsk tiles.

Sources (all downloaded once into build/, see docs/radar.md):
  CCRS   CHP's California crash records (data.ca.gov): every California crash blamed on speed, with its position
  FARS   NHTSA's Fatality Analysis Reporting System: every fatal US crash; those where a driver was speeding
  HPMS   FHWA's Highway Performance Monitoring System 2024: traffic (AADT) on every road segment, all states
  Census 2022 Census of Governments finance (fines and forfeits per government) + Gazetteer (where each one is)

Score per cell, 0-100: a crash part plus a fines part, neither capped, then stretched (below):
  crash, California: the higher of two scores, both from speed crashes smoothed over a mile.
         count: 100 x sqrt(crashes / the state's busiest 1% of road cells). Many speed crashes is where CHP has
                reason to patrol; on its own it follows traffic, so city freeways top it.
         rate:  speed crashes per vehicle-mile against the state's rate, shrunk toward the state's rate where there is
                little traffic (as if every cell had seen PRIOR crashes at that rate): 50 x log2(rate), so the
                state's rate scores 0, twice it 50, four times it 100. Most roads are near 1 (90% under 1.7).
  crash, elsewhere: speeding fatal crashes smoothed over 3 miles (too few for a rate: dividing by traffic leaves
         noise), 100 x sqrt(heat / busiest 1% of road cells), as the old California map did.
  fines: a town's, township's or county's fines and forfeits per resident, 40 x log2($/person / 50): $50 a year scores
         0, $100 40, $200 80. Counties count 0.6 of that. Each government is a disc as large as its land area plus
         half a mile. The Census does not split parking fines from traffic fines, so: a government whose parking
         meters and garages (item A60) take in at least a quarter of its fines is left out (Beverly Hills 5x, Santa
         Monica 3x, beach towns; Morrison CO 0.16x and Bal Harbour FL 0.12x stay), and the score
         fades with population, whole up to 10,000 residents and gone at 100,000 (Chicago and Boston fine their own
         residents, mostly for parking; speed traps are small towns fining drivers passing through).
  corridors: tools/corridors.txt, hand-kept stretches with extra enforcement (Hwy 17, PCH in Malibu, Oregon's safety
         corridors), a floor under the final score.

Last, the joined score is stretched so that it means the same everywhere in terms of driving: over all vehicle-km
(HPMS), 70% of driving scores under 34, 20% 34-66 and the riskiest 10% 67-100, separately for California and for the
rest (their crash data differ fiftyfold in density). Times 0.9 in AREA RISK that is LOW / MEDIUM / HIGH 70/20/10.

Tiles: one per whole degree, named by its south-west corner (37_-122.rsk covers 37-38 N, 122-121 W). 360 x 360
cells of 1/360 degree (309 m north-south), row 0 at the south, one byte each (the score), run-length coded after a
4-byte "RSK1": pairs of (run 1-255, value). Tiles with nothing over 0 are not written. gauge loads the 3 x 3 around
the car from /mnt/UPAN/risk/.

    python3 tools/risk_map.py           # everything -> build/risk/ (first run downloads ~3 GB; later runs ~10 min)
    python3 tools/risk_map.py --check   # print the score at a few known places and stop

Needs numpy, pyogrio and shapely (pip install pyogrio shapely) for HPMS.
"""
import argparse, csv, glob, io, json, math, os, sys, time, urllib.parse, urllib.request, zipfile
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.join(ROOT, "build")
N = 360                 # cells per degree
MILE = 1609.0
PRIOR = 5               # California: crashes' worth of the state's rate added to every cell
SPOTS = {   # places to check a run against: state, signed route number (0: any road), roughly where; snapped onto that road
    "Hwy 17 summit": ("CA", 17, 37.1421, -121.9852), "Laurel Curve": ("CA", 17, 37.1218, -121.9787),
    "Hwy 1 at Soquel": ("CA", 1, 36.9862, -121.9566), "I-880 Oakland": ("CA", 880, 37.7930, -122.2770),
    "I-405 Sepulveda": ("CA", 405, 34.0830, -118.4730), "Big Sur": ("CA", 1, 36.2700, -121.8070),
    "I-5 Grapevine": ("CA", 5, 34.9400, -118.9150), "I-5 Coalinga": ("CA", 5, 36.2000, -120.2000),
    "PCH Malibu": ("CA", 1, 34.0360, -118.6900), "Beverly Hills": ("CA", 0, 34.0700, -118.4000),
    "I-75 Lenox GA": ("GA", 75, 31.2710, -83.4650), "Valley Brook OK": ("OK", 0, 35.4000, -97.4800),
    "I-95 Darien GA": ("GA", 95, 31.3700, -81.4300), "I-80 Wyoming": ("WY", 80, 41.7576, -107.5347),
    "Chicago Loop": ("IL", 90, 41.8800, -87.6300), "OR 140 L of Woods": ("OR", 140, 42.3870, -122.2190),
    "I-5 Seattle": ("WA", 5, 47.6200, -122.3290), "I-5 Portland": ("OR", 5, 45.5200, -122.6700)}
def spot_on_road(st, route, la, lo):
    """the nearest point of that route (or any road with traffic) within ~6 km, from HPMS"""
    import pyogrio, shapely, shapely.ops
    w = f"routenumber = {route}" if route else "aadt > 0"
    _, _, g, _ = pyogrio.raw.read(os.path.join(B, "hpms", "HPMS2024.gdb"), layer=f"HPMS_FULL_{st}_2024", columns=["routenumber", "aadt"],
                                  where=w, bbox=(lo - .08, la - .06, lo + .08, la + .06))
    if not len(g): return la, lo
    G = shapely.from_wkb(g); p = shapely.Point(lo, la); q = shapely.ops.nearest_points(G[int(np.argmin(shapely.distance(G, p)))], p)[0]
    return q.y, q.x

def say(*a): print(*a, file=sys.stderr, flush=True)
def fetch(url, fn):
    if os.path.exists(fn): return fn
    say(f"  downloading {url}")
    os.makedirs(os.path.dirname(fn), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "risk-map"})
    with urllib.request.urlopen(req, timeout=600) as r, open(fn + ".part", "wb") as f:
        while True:
            b = r.read(1 << 20)
            if not b: break
            f.write(b)
    os.replace(fn + ".part", fn); return fn

# ---------------------------------------------------------------- CCRS (California, every crash blamed on speed)
CCRS_API = "https://data.ca.gov/api/3/action/"
SPEED_VC = ["22350", "22349", "22348", "22356", "22406", "23103", "23104"]   # unsafe speed, over the limit, trucks, reckless
def ccrs_get(action, **q):
    url = CCRS_API + action + "?" + urllib.parse.urlencode(q)
    for tries in range(5):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "risk-map"}), timeout=120) as r: d = json.load(r)
            if not d.get("success"): raise RuntimeError(d.get("error"))
            return d["result"]
        except Exception as e:
            if tries == 4: raise
            say(f"  retrying ({e})"); time.sleep(3 * (tries + 1))
def ccrs(years):
    """positions of California speed crashes, cached per year in build/ccrs/speed-<year>.json"""
    cache = os.path.join(B, "ccrs"); os.makedirs(cache, exist_ok=True); rid = None; pts = []
    for y in years:
        fn = os.path.join(cache, f"speed-{y}.json")
        if not os.path.exists(fn):
            if rid is None:
                rid = {int(r["name"][8:]): r["id"] for r in ccrs_get("package_show", id="ccrs")["resources"]
                       if r.get("name", "").startswith("Crashes_") and r["name"][8:].isdigit() and r.get("datastore_active")}
            if y not in rid: continue
            like = " OR ".join(f"\"Primary Collision Factor Violation\" LIKE '%{v}%'" for v in SPEED_VC); rows, off = [], 0
            while True:
                sql = (f'SELECT "Latitude" la, "Longitude" lo, "County Code" county, "Crash Date Time" t, "Day Of Week" dow, '
                       f'"PrimaryCollisionFactorIsCited" cited, "Primary Collision Factor Violation" pcf, "PrimaryRoad" road, '
                       f'"IsFreeway" freeway, "NumberInjured" injured, "NumberKilled" killed FROM "{rid[y]}" '
                       f'WHERE "Latitude" IS NOT NULL AND ({like}) ORDER BY "_id" LIMIT 10000 OFFSET {off}')
                recs = ccrs_get("datastore_search_sql", sql=sql)["records"]
                rows += [[float(r["la"]), float(r["lo"]), r["county"], r["t"], r["dow"], r["cited"], r["pcf"], r["road"], r["freeway"],
                          r["injured"], r["killed"]] for r in recs if r["la"] and r["lo"]]
                say(f"  CCRS {y}: {len(rows)} so far")
                if len(recs) < 10000: break
                off += 10000
            with open(fn, "w") as f: json.dump(rows, f)
        with open(fn) as f: pts += [(r[0], r[1]) for r in json.load(f) if 32 < r[0] < 42.1 and -124.5 < r[1] < -114]
    say(f"CCRS: {len(pts)} California speed crashes")
    return np.array(pts)

# ---------------------------------------------------------------- FARS (every fatal US crash with a speeding driver)
def fars(y0):
    """[lat, lon, state FIPS] of fatal crashes where a driver was speeding (SPEEDREL 2-5), y0 to the newest year out"""
    cache = os.path.join(B, "fars"); out = []; y = y0
    while True:
        fn = os.path.join(cache, f"speed-{y}.json")
        if not os.path.exists(fn):
            try: z = zipfile.ZipFile(fetch(f"https://static.nhtsa.gov/nhtsa/downloads/FARS/{y}/National/FARS{y}NationalCSV.zip", os.path.join(cache, f"{y}.zip")))
            except Exception: break                                         # not published yet
            names = {n.lower().rsplit("/", 1)[-1]: n for n in z.namelist()}
            rd = lambda n: csv.DictReader(io.TextIOWrapper(z.open(names[n]), encoding="utf-8-sig", errors="replace"))
            sp = {r["ST_CASE"] for r in rd("vehicle.csv") if r.get("SPEEDREL", "") in ("2", "3", "4", "5")}
            rows = []
            for r in rd("accident.csv"):
                if r["ST_CASE"] not in sp: continue
                try: la, lo = float(r["LATITUDE"]), float(r["LONGITUD"])
                except ValueError: continue
                if 18 < la < 72 and -180 < lo < -60:
                    rows.append([round(la, 5), round(lo, 5), int(r["STATE"]), int(r["HOUR"]), int(r["DAY_WEEK"]), int(r.get("FUNC_SYS") or 99)])
            with open(fn, "w") as f: json.dump(rows, f)
        with open(fn) as f: out += json.load(f)
        y += 1
    say(f"FARS {y0}-{y - 1}: {len(out)} speeding fatal crashes")
    return np.array([r[:3] for r in out], dtype=float), y - 1

# ---------------------------------------------------------------- HPMS (traffic on every road)
HPMS_URL = "https://www.arcgis.com/sharing/rest/content/items/5e6a977c2d7c4ec1bdc82e684d3384f2/data"
def exposure():
    """vehicle-km per day in each cell: (iy, ix, w) with iy = floor(lat x 360), ix = floor(lon x 360); cached"""
    fn = os.path.join(B, "hpms", "exposure.npz")
    if os.path.exists(fn):
        d = np.load(fn); return d["iy"], d["ix"], d["w"]
    import pyogrio, shapely
    gdb = os.path.join(B, "hpms", "HPMS2024.gdb")
    if not os.path.exists(gdb):
        z = fetch(HPMS_URL, os.path.join(B, "hpms", "HPMS2024.zip")); say("  unpacking HPMS (5.6 GB)")
        zipfile.ZipFile(z).extractall(os.path.dirname(gdb)); os.remove(z)
    IY, IX, W = [], [], []
    for layer, _ in pyogrio.list_layers(gdb):
        t = time.time()
        _, _, g, f = pyogrio.raw.read(gdb, layer=layer, columns=["aadt"])
        aadt = np.nan_to_num(f[0].astype(float)); keep = aadt > 0
        parts, pi = shapely.get_parts(shapely.segmentize(shapely.from_wkb(g[keep]), 0.001), return_index=True)   # vertices <= ~100 m apart
        c, idx = shapely.get_coordinates(parts, return_index=True); s = idx[1:] == idx[:-1]
        x0, y0, x1, y1 = c[:-1, 0][s], c[:-1, 1][s], c[1:, 0][s], c[1:, 1][s]
        km = np.hypot((x1 - x0) * 111.32 * np.cos(np.radians(y0)), (y1 - y0) * 111.32)
        iy = np.floor((y0 + y1) / 2 * N).astype(np.int64); ix = np.floor((x0 + x1) / 2 * N).astype(np.int64)
        k, inv = np.unique(iy * 200000 + ix, return_inverse=True)            # sum per cell before keeping it
        w = np.bincount(inv, weights=km * aadt[keep][pi[idx[:-1][s]]])
        IY.append(np.floor_divide(k + 100000, 200000)); IX.append(k - IY[-1] * 200000); W.append(w)
        say(f"  HPMS {layer}: {keep.sum()} segments with traffic, {len(k)} cells ({time.time() - t:.0f} s)")
    iy, ix, w = np.concatenate(IY), np.concatenate(IX), np.concatenate(W)
    np.savez(fn, iy=iy, ix=ix, w=w)
    return iy, ix, w

# ---------------------------------------------------------------- Census: fines and forfeits per government
CENSUS = "https://www2.census.gov/"
def fines():
    """discs (lat, lon, radius m, score 0-100, name) for governments collecting a lot of fines per resident"""
    d = os.path.join(B, "govfin")
    unit = os.path.join(d, "2022_Individual_Unit_files")
    if not os.path.exists(unit):
        zipfile.ZipFile(fetch(CENSUS + "programs-surveys/gov-finances/tables/2022/2022_Individual_Unit_File.zip", os.path.join(d, "unit22.zip"))).extractall(d)
    gaz = {}
    for kind in ("place", "counties", "cousubs"):
        fn = os.path.join(d, f"2022_Gaz_{kind}_national.txt")
        if not os.path.exists(fn):
            zipfile.ZipFile(fetch(CENSUS + f"geo/docs/maps-data/data/gazetteer/2022_Gazetteer/2022_Gaz_{kind}_national.zip", os.path.join(d, f"gaz_{kind}.zip"))).extractall(d)
        with open(fn, encoding="latin-1") as f:
            for r in csv.DictReader(f, delimiter="\t"):
                r = {k.strip(): v for k, v in r.items()}
                gaz[(kind, r["GEOID"])] = (float(r["INTPTLAT"]), float(r["INTPTLONG"]), float(r["ALAND"]))
    cousub = {}                                                                # townships: state + county subdivision code
    for (kind, g), v in gaz.items():
        if kind == "cousubs": cousub.setdefault(g[:2] + g[5:], v)
    num = lambda s: int(s.strip()) if s.strip().isdigit() else 0
    with open(os.path.join(unit, "Fin_PID_2022.txt"), encoding="latin-1") as f:
        pid = {l[:12]: (l[12:76].strip(), l[111:116], num(l[116:125])) for l in f}
    fn = glob.glob(os.path.join(unit, "2022FinEstDAT_*.txt"))[0]
    fines_, parking = {}, {}
    with open(fn, encoding="latin-1") as f:
        for l in f:
            if l[12:15] == "U30": fines_[l[:12]] = num(l[15:27]) * 1000
            elif l[12:15] == "A60": parking[l[:12]] = num(l[15:27]) * 1000
    out = []; skipped = 0
    for k, amount in fines_.items():
            name, place, pop = pid.get(k, ("", "", 0))
            if k[2] not in "123" or pop < 100 or amount <= 0: continue
            if parking.get(k, 0) >= amount / 4:                                # a parking town: its fines are likely parking
                skipped += 1; continue
            s = 40 * math.log2(amount / pop / 50) * min(1.0, max(0.0, math.log10(100000 / pop)))   # 1 to 10,000 residents, 0 at 100,000
            if k[2] == "1": s *= 0.6; where = gaz.get(("counties", k[:2] + k[3:6]))
            elif k[2] == "2": where = gaz.get(("place", k[:2] + place))
            else: where = cousub.get(k[:2] + place)
            if s < 1 or not where: continue
            out.append((where[0], where[1], math.sqrt(where[2] / math.pi) + MILE / 2, s, name))
    say(f"Census: {len(out)} governments scoring on fines; {skipped} left out for running parking")
    return out

# ---------------------------------------------------------------- enforcement corridors (tools/corridors.txt)
def corridors():
    """(iy, ix, score, name) cells of each corridor in tools/corridors.txt, from HPMS's geometry of that route"""
    import pyogrio, shapely
    gdb = os.path.join(B, "hpms", "HPMS2024.gdb"); out = []
    with open(os.path.join(ROOT, "tools", "corridors.txt"), encoding="utf-8") as f:
        lines = [l.split("|")[0].split() for l in f if l.strip() and not l.startswith("#")]
    for w in lines:
        st, rid, a, b, score, name = w[0], w[1], float(w[2]), float(w[3]), int(w[4]), " ".join(w[5:])
        _, _, g, fl = pyogrio.raw.read(gdb, layer=f"HPMS_FULL_{st}_2024", columns=["route_id", "begin_point", "end_point"],
                                       where=f"route_id LIKE '{rid}%'")              # the filtered field must be read too
        k = (fl[2] > min(a, b)) & (fl[1] < max(a, b))
        if not k.any(): say(f"  corridor {name}: no HPMS segments on {rid} {a}-{b}"); continue
        c = shapely.get_coordinates(shapely.segmentize(shapely.from_wkb(g[k]), 0.001))
        iy, ix = np.floor(c[:, 1] * N).astype(np.int64), np.floor(c[:, 0] * N).astype(np.int64)
        out.append((iy, ix, score, name))
        say(f"  corridor {name}: {k.sum()} segments, {len(set(zip(iy.tolist(), ix.tolist())))} cells, at least {score}")
    return out

# ---------------------------------------------------------------- tiles
def kernel(miles, lat):
    """1 - distance / radius on this latitude's cells (309 m north-south, 309 m x cos(lat) east-west)"""
    h = 111320.0 / N; w = h * math.cos(math.radians(lat)); R = miles * MILE
    ry, rx = int(R / h) + 1, int(R / w) + 1
    y, x = np.mgrid[-ry:ry + 1, -rx:rx + 1]
    return np.clip(1 - np.hypot(y * h, x * w) / R, 0, None)
def smooth(a, k):
    sh = (a.shape[0] + k.shape[0], a.shape[1] + k.shape[1])
    r = np.fft.irfft2(np.fft.rfft2(a, sh) * np.fft.rfft2(k, sh), sh)
    ry, rx = k.shape[0] // 2, k.shape[1] // 2
    return np.clip(r[ry:ry + a.shape[0], rx:rx + a.shape[1]], 0, None)
class Points:
    """points or cells bucketed by tile, to pull out one tile plus a margin quickly"""
    def __init__(self, iy, ix, w=None):
        self.iy, self.ix = iy.astype(np.int64), ix.astype(np.int64); self.w = np.ones(len(iy)) if w is None else w
        t = np.floor_divide(self.iy, N) * 1000 + np.floor_divide(self.ix, N)
        o = np.argsort(t, kind="stable"); self.iy, self.ix, self.w, t = self.iy[o], self.ix[o], self.w[o], t[o]
        u, st = np.unique(t, return_index=True); self.at = dict(zip(u.tolist(), zip(st.tolist(), list(st[1:]) + [len(t)])))
    def grid(self, la, lo, M):
        """dense (N + 2M)^2 array of tile (la, lo) with M cells of margin"""
        a = np.zeros((N + 2 * M, N + 2 * M))
        for ty in range(la - 1, la + 2):
            for tx in range(lo - 1, lo + 2):
                s = self.at.get(ty * 1000 + tx)
                if not s: continue
                y = self.iy[s[0]:s[1]] - la * N + M; x = self.ix[s[0]:s[1]] - lo * N + M
                k = (y >= 0) & (y < N + 2 * M) & (x >= 0) & (x < N + 2 * M)
                np.add.at(a, (y[k], x[k]), self.w[s[0]:s[1]][k])
        return a
def rle(a):
    v = a.ravel(); out = bytearray(b"RSK1"); i = 0
    ends = np.flatnonzero(np.diff(v) != 0).tolist() + [len(v) - 1]
    for e in ends:
        n = e - i + 1; val = int(v[i])
        while n > 0: m = min(n, 255); out += bytes((m, val)); n -= m
        i = e + 1
    return bytes(out)
def in_ca(lat, lon):
    """California, roughly (CCRS covers it, FARS the rest): north of Mexico, south of Oregon, west of the 120th meridian
    down to Lake Tahoe, then the diagonal to the Colorado River. Works on numbers and on numpy arrays."""
    lat, lon = np.asarray(lat), np.asarray(lon)
    return (lat >= 32.5) & (lat <= 42.0) & (lon <= -114.1) & (lon <= -120.0 + np.clip(39.0 - lat, 0, None) * 1.35)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--ccrs-years", default="2019-2025"); ap.add_argument("--fars-from", type=int, default=2013)
    ap.add_argument("--out", default=os.path.join(B, "risk")); ap.add_argument("--check", action="store_true", help="only print the known places")
    a = ap.parse_args(); T = time.time()
    y0, y1 = (int(x) for x in a.ccrs_years.split("-"))
    cc = ccrs(range(y0, y1 + 1)); fa, fy1 = fars(a.fars_from); gov = fines(); ey, ex, ew = exposure(); cor = corridors()
    say(f"HPMS: {len(ew)} cells with traffic ({time.time() - T:.0f} s so far)")
    E = Points(ey, ex, ew)
    C = Points(np.floor(cc[:, 0] * N), np.floor(cc[:, 1] * N))
    fa = fa[~in_ca(fa[:, 0], fa[:, 1])]
    F = Points(np.floor(fa[:, 0] * N), np.floor(fa[:, 1] * N))
    # California's rate of speed crashes per vehicle-km, over cells inside the state
    r0 = len(cc) / E.w[in_ca((E.iy + .5) / N, (E.ix + .5) / N)].sum()
    say(f"California: {r0 * 1e6:.2f} speed crashes per million vehicle-km a day")
    t = np.unique(np.floor_divide(np.concatenate([E.iy, F.iy]), N) * 1000 + np.floor_divide(np.concatenate([E.ix, F.ix]), N))
    tiles = sorted({(int(np.floor_divide(v + 500, 1000)), int(v - np.floor_divide(v + 500, 1000) * 1000)) for v in t.tolist()})
    if a.check:
        want = {(math.floor(sp[2]), math.floor(sp[3])) for sp in SPOTS.values()}; tiles = [t for t in tiles if t in want]
    # pass 1: the crash part for every tile; FARS heat kept raw to scale by the busiest 1% of road cells nationally
    say(f"{len(tiles)} tiles"); raw = {}; road_heat = []; ca_heat = []
    for n, (la, lo) in enumerate(tiles):
        lat = la + .5; k1, k3 = kernel(1, lat), kernel(3, lat); M = max(k3.shape) // 2 + 1
        e = E.grid(la, lo, M); es1 = smooth(e, k1)[M:M + N, M:M + N]
        road = es1 > 100                                                         # ~a quiet road within a mile
        inside = in_ca(la + (np.arange(N)[:, None] + .5) / N, lo + (np.arange(N)[None, :] + .5) / N)
        if inside.any():
            cs = smooth(C.grid(la, lo, M), k1)[M:M + N, M:M + N]
            rate = (cs + PRIOR) / (es1 + PRIOR / r0) / r0
            crash = (cs, np.clip(50 * np.log2(np.maximum(rate, 1e-9)), 0, None))
            raw[(la, lo)] = ("mix", crash, smooth(F.grid(la, lo, M), k3)[M:M + N, M:M + N], road, inside)
            ca_heat.append(cs[road & inside])
            road_heat.append(raw[(la, lo)][2][road & ~inside])
        else:
            fh = smooth(F.grid(la, lo, M), k3)[M:M + N, M:M + N]
            raw[(la, lo)] = ("fars", None, fh, road, None); road_heat.append(fh[road])
        if n % 50 == 0: say(f"  pass 1: {n}/{len(tiles)} tiles ({time.time() - T:.0f} s)")
    rh = np.concatenate(road_heat); top = np.percentile(rh[rh > 0], 99) if (rh > 0).any() else 1
    say(f"FARS heat: busiest 1% of road cells at {top:.2f} (crashes, smoothed over 3 miles)")
    ch = np.concatenate(ca_heat) if ca_heat else np.ones(1); ctop = np.percentile(ch[ch > 0], 99)
    say(f"CCRS heat: busiest 1% of California road cells at {ctop:.0f} (crashes, smoothed over a mile)")
    # pass 2: FARS scaled, fines on top, written
    os.makedirs(a.out, exist_ok=True)
    for f_ in glob.glob(os.path.join(a.out, "*.rsk")):
        if not a.check: os.remove(f_)
    gov_by = {}
    for g in gov:
        r = g[2] / 111320 + 0.02
        for ty in range(math.floor(g[0] - r), math.floor(g[0] + r) + 1):
            for tx in range(math.floor(g[1] - r / math.cos(math.radians(g[0]))), math.floor(g[1] + r / math.cos(math.radians(g[0]))) + 1):
                gov_by.setdefault((ty, tx), []).append(g)
    yy, xx = np.mgrid[0:N, 0:N]; written = 0; size = 0; result = {}; at_road = {False: [], True: []}
    for (la, lo), (kind, crash, fh, road, inside) in raw.items():
        fscore = 100 * np.sqrt(fh / top)
        if kind == "fars": c = fscore
        else: c = np.where(inside, np.maximum(100 * np.sqrt(crash[0] / ctop), crash[1]), fscore)
        fn_ = np.zeros((N, N))
        for g in gov_by.get((la, lo), []):
            dy = ((yy + .5) / N + la - g[0]) * 111320; dx = ((xx + .5) / N + lo - g[1]) * 111320 * math.cos(math.radians(g[0]))
            fn_ = np.where(dy * dy + dx * dx <= g[2] ** 2, np.maximum(fn_, g[3]), fn_)
        s = c + fn_; result[(la, lo)] = (s, inside)
        g = E.at.get(la * 1000 + lo)                                                   # the driving in this tile, by region
        if g:
            y = E.iy[g[0]:g[1]] - la * N; x = E.ix[g[0]:g[1]] - lo * N; w = E.w[g[0]:g[1]]
            ins = inside[y, x] if inside is not None else np.zeros(len(y), bool)
            for reg in (False, True):
                if (ins == reg).any(): at_road[reg].append((s[y, x][ins == reg], w[ins == reg]))
    # the stretch: vehicle-km-weighted quantiles of the joined score -> 0 / 34 / 67 / 100 at 0 / 70% / 90% / 100%
    table = {}
    for reg, parts in at_road.items():
        if not parts: continue
        v = np.concatenate([p[0] for p in parts]); w = np.concatenate([p[1] for p in parts]); o = np.argsort(v)
        cw = np.cumsum(w[o]) / w.sum(); q = lambda f: float(v[o][min(np.searchsorted(cw, f), len(v) - 1)])
        table[reg] = ([0, q(.70), q(.90), max(q(.999), q(.90) + 1)], [0, 34, 67, 100])
        say(f"stretch, {'California' if reg else 'elsewhere'}: joined score {table[reg][0][1]:.0f} -> 34, {table[reg][0][2]:.0f} -> 67, {table[reg][0][3]:.0f} -> 100")
    for (la, lo), (s, inside) in result.items():
        out = np.interp(s, *table[False]) if False in table else s
        if inside is not None and True in table: out = np.where(inside, np.interp(s, *table[True]), out)
        for iy, ix, sc, _ in cor:                                                  # corridors: a floor, ~300 m either side
            k = (np.floor_divide(iy, N) == la) & (np.floor_divide(ix, N) == lo)
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    y = np.clip(iy[k] - la * N + dy, 0, N - 1); x = np.clip(ix[k] - lo * N + dx, 0, N - 1)
                    out[y, x] = np.maximum(out[y, x], sc)
        out = np.round(np.clip(out, 0, 100)).astype(np.uint8); out[out < 5] = 0; result[(la, lo)] = out
        if out.any() and not a.check:
            b = rle(out); size += len(b); written += 1
            with open(os.path.join(a.out, f"{la}_{lo}.rsk"), "wb") as f: f.write(b)
    for name, sp in SPOTS.items():
        la, lo = spot_on_road(*sp)
        t = result.get((math.floor(la), math.floor(lo)))
        v = int(t[int((la - math.floor(la)) * N), int((lo - math.floor(lo)) * N)]) if t is not None else 0
        say(f"  {name:18} {v:3}   ({la:.4f}, {lo:.4f})")
    if not a.check:
        say(f"{written} tiles, {size // 1024} KB in {a.out} (CCRS {y0}-{y1}, FARS {a.fars_from}-{fy1}); {time.time() - T:.0f} s")

if __name__ == "__main__":
    main()
