"""Cuts a loop for the demo out of a recording's card files.

    python cut_recording.py FOLDER S0063 [--out data] [--from 60] [--to 700]

The demo plays the cut over and over, so it is cut where every oar is at the same angle, moving the same
way, at both ends. Both ends lie in the recovery, so no stroke is cut in two. A part where a stick slipped on
its oar (the middle of its arc moves) is not used. The start is a whole second of
the recording, which keeps the rows of the seconds file as they are. Times are written from the cut's start.
"""
import argparse
import bisect
import csv
import datetime
import glob
import os

FILES = ("imu", "seconds", "oars", "oarlive", "strokes", "info")


def read(folder, session, name):
    paths = glob.glob(os.path.join(folder, f"{session}*_{name}.csv"))
    if len(paths) != 1:
        raise SystemExit(f"expected one {name} file of {session} in {folder}, found {len(paths)}")
    with open(paths[0], encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f))
    return rows


def write(path, rows):
    with open(path, "w", encoding="utf-8", newline="") as f:
        out = csv.DictWriter(f, rows[0].keys(), lineterminator="\n")
        out.writeheader()
        out.writerows(rows)


class Track:
    """One stick's angle against time."""

    def __init__(self, points):
        points.sort()
        self.t = [p[0] for p in points]
        self.a = [p[1] for p in points]

    def at(self, t):
        i = min(max(bisect.bisect_right(self.t, t), 1), len(self.t) - 1)
        t0, t1 = self.t[i - 1], self.t[i]
        w = (t - t0) / (t1 - t0) if t1 > t0 else 0
        return self.a[i - 1] + (self.a[i] - self.a[i - 1]) * w

    def speed(self, t):
        return (self.at(t + 0.06) - self.at(t - 0.06)) / 0.12


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder")
    ap.add_argument("session")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "data"))
    ap.add_argument("--from", dest="first", type=int, default=60)
    ap.add_argument("--to", dest="last", type=int, default=700)
    ap.add_argument("--min", type=float, default=55)
    ap.add_argument("--max", type=float, default=65)
    ap.add_argument("--drift", type=float, default=12, help="most the middle of an arc may move, degrees")
    a = ap.parse_args()

    card = {name: read(a.folder, a.session, name) for name in FILES}
    info = {r["key"]: r["value"] for r in card["info"]}
    zero = float(info["start_t_s"])
    if any(int(r["elapsed_s"]) != i for i, r in enumerate(card["seconds"])):
        raise SystemExit("the seconds file has a gap")

    points, strokes, middles = {}, {}, {}
    for r in card["oarlive"]:
        points.setdefault((r["seat"], r["side"]), []).append((float(r["t_s"]) - zero, float(r["angle_deg"])))
    for r in card["oars"]:
        strokes.setdefault((r["seat"], r["side"]), []).append((float(r["catch_t_s"]) - zero, float(r["finish_t_s"]) - zero))
        middles.setdefault((r["seat"], r["side"]), []).append(
            (float(r["catch_t_s"]) - zero, (float(r["catch_deg"]) + float(r["finish_deg"])) / 2))
    tracks = {k: Track(v) for k, v in points.items()}

    def rowing(t, margin=0.12):
        """True when an oar is in, or close to, its drive."""
        return any(c - margin <= t <= f + margin for v in strokes.values() for c, f in v if abs(c - t) < 5)

    def drift(start, end):
        """How far the middle of a stick's arc moves, for the stick where it moves most."""
        worst = 0
        for v in middles.values():
            m = [x for t, x in v if start <= t < end]
            worst = max(worst, max(m) - min(m))
        return worst

    best = None
    for start in range(a.first, a.last):
        if start + a.min > a.last or rowing(start) or drift(start, start + a.min) > a.drift:
            continue
        here = [(tr.at(start), tr.speed(start)) for tr in tracks.values()]
        for n in range(int(a.min * 100), int(min(a.max, a.last - start) * 100)):
            end = start + n / 100
            cost = 0
            for tr, (angle, speed) in zip(tracks.values(), here):
                cost += (tr.at(end) - angle) ** 2
                if best and cost >= best[0]:
                    break
            else:
                cost += sum((0.1 * (tr.speed(end) - s)) ** 2 for tr, (_, s) in zip(tracks.values(), here))
                if (not best or cost < best[0]) and not rowing(end) and drift(start, end) <= a.drift:
                    best = (cost, start, n)
    if not best:
        raise SystemExit("no place to cut")
    _, start, n = best
    length, end = n / 100, start + n / 100
    seam = {f"{seat}{side[0].upper()}": round(tr.at(end) - tr.at(start), 1) for (seat, side), tr in sorted(tracks.items())}
    print(f"{start} s to {end:.2f} s of the recording ({length:.2f} s); step at the seam, deg: {seam}; drift {drift(start, end):.1f} deg")
    jumps = sum(abs(q - p) > 60 for tr in tracks.values()
                for t, p, q in zip(tr.t[1:], tr.a, tr.a[1:]) if start <= t < end)
    if jumps:
        raise SystemExit("a stick changed its zero inside the cut")

    t0 = zero + start

    def cut(name, column, shift, also=(), lo=0.0, hi=length):
        rows = []
        for r in card[name]:
            t = float(r[column]) - shift
            if not lo <= t < hi:
                continue
            r = dict(r)
            for c in (column, *also):
                r[c] = f"{float(r[c]) - shift:.3f}"
            rows.append(r)
        return rows

    out = {
        "imu": cut("imu", "t_s", t0)[:n],
        "oarlive": cut("oarlive", "t_s", t0),
        "oars": cut("oars", "catch_t_s", t0, ("finish_t_s", "t_s")),
        "strokes": cut("strokes", "elapsed_s", start),
    }
    seconds = [dict(r) for r in card["seconds"][start:int(end) + 2]]
    d0 = float(seconds[0]["distance_m"])
    keep = ("elapsed_s", "utc", "lat", "lon", "speed_mps", "split_s", "distance_m", "rate_spm", "hdop", "sats", "hr_bpm",
            "oars_online")
    for i, r in enumerate(seconds):
        r["elapsed_s"] = i
        r["distance_m"] = f"{float(r['distance_m']) - d0:.1f}"
    out["seconds"] = [{k: r[k] for k in keep if k in r} for r in seconds]
    first = float(card["seconds"][start]["distance_m"])
    for i, r in enumerate(out["strokes"]):
        r["stroke"] = i + 1
        r["distance_m"] = f"{float(r['distance_m']) - first:.1f}"
        if "t_s" in r:
            r["t_s"] = f"{float(r['t_s']) - t0:.3f}"
    utc = datetime.datetime.strptime(info["start_utc"], "%Y-%m-%dT%H:%M:%SZ") + datetime.timedelta(seconds=start)
    changed = {"start_t_s": "0.000", "start_utc": utc.strftime("%Y-%m-%dT%H:%M:%SZ")}
    whole_race = {"kind", "segment", "course_m", "race_time_s", "race_distance_m"}
    out["info"] = [{"key": k, "value": changed.get(k, v)} for k, v in info.items() if k not in whole_race]

    if len(out["imu"]) != n:
        raise SystemExit(f"the IMU file has a gap: {len(out['imu'])} rows for {n}")
    os.makedirs(a.out, exist_ok=True)
    for name, rows in out.items():
        write(os.path.join(a.out, f"{a.session}_60s_{name}.csv"), rows)
        print(f"{name}: {len(rows)} rows")


if __name__ == "__main__":
    main()
