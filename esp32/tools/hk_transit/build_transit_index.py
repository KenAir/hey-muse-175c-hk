#!/usr/bin/env python3
"""Build compact same-origin Hong Kong transit static index (web-flasher/transit-index.json).

Sources:
  1. Official KMB Open Data (data.etabus.gov.hk): routes, stops (WGS-84), route-stops.
  2. Official MTR Open Data CSV (opendata.mtr.com.hk): 10 lines, exact UT/DT station sequences.
  3. HK Bus Crawling open dataset (hkbus.github.io/hk-bus-crawling, derived from DATA.GOV.HK):
     Citybus (CTB) 6-digit stops + WGS-84 coordinates + route-stop lists, and MTR station WGS-84 coordinates.
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import io
import json
import sys
import urllib.request
from pathlib import Path

USER_AGENT = "HeyMuse-HK-Transit-IndexBuilder/1.0"

KMB_ROUTE_URL = "https://data.etabus.gov.hk/v1/transport/kmb/route/"
KMB_STOP_URL = "https://data.etabus.gov.hk/v1/transport/kmb/stop/"
KMB_ROUTE_STOP_URL = "https://data.etabus.gov.hk/v1/transport/kmb/route-stop/"
MTR_CSV_URL = "https://opendata.mtr.com.hk/data/mtr_lines_and_stations.csv"
HKBUS_URL = "https://hkbus.github.io/hk-bus-crawling/routeFareList.min.json"

MTR_LINE_META = [
    ("KTL", "觀塘綫", "#00A651"),
    ("TWL", "荃灣綫", "#E2231A"),
    ("ISL", "港島綫", "#007DC5"),
    ("TKL", "將軍澳綫", "#7D499D"),
    ("EAL", "東鐵綫", "#53B7E8"),
    ("TML", "屯馬綫", "#9A3B26"),
    ("TCL", "東涌綫", "#F7943E"),
    ("SIL", "南港島綫", "#CBD300"),
    ("AEL", "機場快綫", "#00888A"),
    ("DRL", "迪士尼綫", "#F173AC"),
]

# Fallback WGS-84 coordinates for any MTR station missing from stopList (if any).
MTR_FALLBACK_COORDS: dict[str, tuple[float, float]] = {
    "RAC": (22.3999, 114.2028),
    "LMC": (22.5145, 114.0656),
    "LOW": (22.5283, 114.1133),
}


def fetch_bytes(url: str, timeout: int = 30) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def fetch_json(url: str, timeout: int = 30) -> dict:
    return json.loads(fetch_bytes(url, timeout=timeout).decode("utf-8-sig"))


def round4(val: float) -> float:
    return round(float(val), 4)


def valid_hk_coord(lat: float, lng: float) -> bool:
    return 22.10 <= lat <= 22.60 and 113.80 <= lng <= 114.50


def build_kmb(stops_out: dict[str, list], routes_out: list[list]) -> int:
    print("Fetching KMB official open data...", flush=True)
    routes_raw = fetch_json(KMB_ROUTE_URL)["data"]
    stops_raw = fetch_json(KMB_STOP_URL)["data"]
    rs_raw = fetch_json(KMB_ROUTE_STOP_URL)["data"]

    stop_lookup: dict[str, tuple[str, float, float]] = {}
    for s in stops_raw:
        sid = str(s.get("stop", "")).strip()
        name_tc = str(s.get("name_tc", "")).strip()
        if not sid or not name_tc:
            continue
        try:
            lat = round4(float(s["lat"]))
            lng = round4(float(s["long"]))
        except (KeyError, TypeError, ValueError):
            continue
        if not valid_hk_coord(lat, lng):
            continue
        stop_lookup[sid] = (name_tc, lat, lng)

    rs_map: dict[tuple[str, str, str], list[tuple[int, str]]] = {}
    for item in rs_raw:
        r = str(item.get("route", "")).strip()
        b = str(item.get("bound", "")).strip().upper()
        svc = str(item.get("service_type", "")).strip()
        sid = str(item.get("stop", "")).strip()
        try:
            seq = int(item.get("seq", 0))
        except (TypeError, ValueError):
            continue
        if r and b in ("O", "I") and svc and sid in stop_lookup:
            rs_map.setdefault((r, b, svc), []).append((seq, sid))

    # Group by (route, bound); prefer service_type == "1", otherwise include lowest service_type
    # (and also include special variants only if they are the primary service for that route+bound).
    by_rb: dict[tuple[str, str], list[dict]] = {}
    for item in routes_raw:
        r = str(item.get("route", "")).strip()
        b = str(item.get("bound", "")).strip().upper()
        svc = str(item.get("service_type", "")).strip()
        if not r or b not in ("O", "I") or not svc:
            continue
        if (r, b, svc) not in rs_map:
            continue
        by_rb.setdefault((r, b), []).append(item)

    added = 0
    for (r, b), variants in sorted(by_rb.items()):
        variants.sort(key=lambda x: (0 if str(x.get("service_type")) == "1" else 1, int(str(x.get("service_type", "99"))) if str(x.get("service_type", "")).isdigit() else 99))
        pick = variants[0]
        svc = str(pick["service_type"]).strip()
        orig_tc = str(pick.get("orig_tc", "")).strip()
        dest_tc = str(pick.get("dest_tc", "")).strip()
        seq_stops = sorted(rs_map[(r, b, svc)], key=lambda x: x[0])
        sids = [sid for _, sid in seq_stops]
        if not sids:
            continue
        for sid in sids:
            if sid not in stops_out:
                name_tc, lat, lng = stop_lookup[sid]
                stops_out[sid] = [name_tc, lat, lng]
        routes_out.append(["K", r, b, svc, orig_tc, dest_tc, sids])
        added += 1
    return added


def build_ctb_and_coords(
    hkbus: dict, stops_out: dict[str, list], routes_out: list[list]
) -> tuple[int, dict[str, tuple[float, float]]]:
    stop_list = hkbus.get("stopList", {})
    route_list = hkbus.get("routeList", {})

    mtr_coords: dict[str, tuple[float, float]] = {}
    ctb_stop_lookup: dict[str, tuple[str, float, float]] = {}

    for sid, info in stop_list.items():
        loc = info.get("location") or {}
        name_zh = str((info.get("name") or {}).get("zh", "")).strip()
        try:
            lat = round4(float(loc["lat"]))
            lng = round4(float(loc["lng"]))
        except (KeyError, TypeError, ValueError):
            continue
        if not valid_hk_coord(lat, lng):
            continue
        if len(sid) == 3 and sid.isupper() and sid.isalpha():
            mtr_coords[sid] = (lat, lng)
        elif len(sid) == 6 and sid.isdigit() and name_zh:
            ctb_stop_lookup[sid] = (name_zh, lat, lng)

    # Deduplicate CTB (route, dir): prefer serviceType == 1, then longest stop sequence
    by_rb: dict[tuple[str, str], tuple[int, int, str, str, list[str]]] = {}
    for info in route_list.values():
        cos = info.get("co") or []
        if "ctb" not in cos:
            continue
        route = str(info.get("route", "")).strip()
        bound_map = info.get("bound") or {}
        b = str(bound_map.get("ctb", "")).strip().upper()
        if not route or b not in ("O", "I"):
            continue
        raw_stops = (info.get("stops") or {}).get("ctb") or []
        sids = [str(s).strip() for s in raw_stops if str(s).strip() in ctb_stop_lookup]
        if not sids:
            continue
        svc = int(info.get("serviceType", 99)) if str(info.get("serviceType", "")).isdigit() else 99
        orig_tc = str((info.get("orig") or {}).get("zh", "")).strip()
        dest_tc = str((info.get("dest") or {}).get("zh", "")).strip()
        key = (route, b)
        cand = (0 if svc == 1 else 1, -len(sids), orig_tc, dest_tc, sids)
        if key not in by_rb or cand[:2] < by_rb[key][:2]:
            by_rb[key] = cand

    added = 0
    for (route, b), (_, _, orig_tc, dest_tc, sids) in sorted(by_rb.items()):
        for sid in sids:
            if sid not in stops_out:
                name_tc, lat, lng = ctb_stop_lookup[sid]
                stops_out[sid] = [name_tc, lat, lng]
        routes_out.append(["C", route, b, "", orig_tc, dest_tc, sids])
        added += 1

    return added, mtr_coords


def build_mtr(mtr_coords: dict[str, tuple[float, float]]) -> list[dict]:
    print("Fetching official MTR lines and stations CSV...", flush=True)
    raw = fetch_bytes(MTR_CSV_URL).decode("utf-8-sig")
    rows = list(csv.DictReader(io.StringIO(raw)))

    # Collect ordered UT stations per line, plus branch stations (EAL LMC, TKL LHP)
    ut_map: dict[str, list[tuple[float, str, str]]] = {}
    branch_map: dict[str, list[tuple[float, str, str]]] = {}

    for r in rows:
        lc = r["Line Code"].strip()
        d = r["Direction"].strip()
        sc = r["Station Code"].strip()
        name_tc = r["Chinese Name"].strip()
        if not lc or not sc or not name_tc:
            continue
        try:
            seq = float(r["Sequence"])
        except (TypeError, ValueError):
            continue
        if d == "UT":
            ut_map.setdefault(lc, []).append((seq, sc, name_tc))
        elif d in ("LMC-UT", "TKS-UT"):
            branch_map.setdefault(lc, []).append((seq, sc, name_tc))

    mtr_out: list[dict] = []
    missing_coords: list[str] = []

    for code, line_name_tc, color in MTR_LINE_META:
        base = sorted(ut_map.get(code, []), key=lambda x: x[0])
        seen: set[str] = set()
        stations_ordered: list[tuple[str, str]] = []
        for _, sc, name_tc in base:
            if sc not in seen:
                seen.add(sc)
                stations_ordered.append((sc, name_tc))
        for _, sc, name_tc in sorted(branch_map.get(code, []), key=lambda x: x[0]):
            if sc not in seen:
                seen.add(sc)
                stations_ordered.append((sc, name_tc))

        sta_entries: list[list] = []
        for sc, name_tc in stations_ordered:
            coord = mtr_coords.get(sc) or MTR_FALLBACK_COORDS.get(sc)
            if not coord:
                missing_coords.append(f"{code}:{sc}({name_tc})")
                coord = (22.3193, 114.1694)
            sta_entries.append([sc, name_tc, round4(coord[0]), round4(coord[1])])

        mtr_out.append({
            "code": code,
            "name": line_name_tc,
            "color": color,
            "stations": sta_entries,
        })

    if missing_coords:
        print(f"WARNING: MTR stations using fallback coords: {missing_coords}", file=sys.stderr)
    return mtr_out


def print_demo_suggestions(stops_out: dict[str, list], routes_out: list[list]) -> None:
    print("\n=== Verified Demo Stop IDs for Firmware Out-of-Box Defaults ===")
    targets = [
        ("K", "1A", "O", "旺角"),
        ("K", "1A", "I", "尖沙咀"),
        ("C", "A21", "O", "旺角"),
        ("C", "A21", "I", "旺角"),
        ("C", "E23", "O", "紅磡"),
    ]
    for op, rt, d, kw in targets:
        for row in routes_out:
            if row[0] == op and row[1] == rt and row[2] == d:
                matches = [(sid, stops_out[sid][0]) for sid in row[6] if kw in stops_out[sid][0]]
                print(f"  {op} {rt} ({d}) {row[4]} -> {row[5]}: {matches[:3]}")
                break


def main() -> int:
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description="Build web-flasher/transit-index.json")
    ap.add_argument(
        "--out",
        type=Path,
        default=Path(__file__).resolve().parents[3] / "web-flasher" / "transit-index.json",
        help="Output JSON file path",
    )
    args = ap.parse_args()

    stops_out: dict[str, list] = {}
    routes_out: list[list] = []

    kmb_count = build_kmb(stops_out, routes_out)
    print("Fetching HK Bus Crawling dataset (CTB stops/routes + MTR coordinates)...", flush=True)
    hkbus = fetch_json(HKBUS_URL, timeout=45)
    ctb_count, mtr_coords = build_ctb_and_coords(hkbus, stops_out, routes_out)
    mtr_out = build_mtr(mtr_coords)

    payload = {
        "v": 1,
        "generated": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%d"),
        "stops": stops_out,
        "routes": routes_out,
        "mtr": mtr_out,
    }

    args.out.parent.mkdir(parents=True, exist_ok=True)
    raw = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    args.out.write_text(raw, encoding="utf-8")

    import gzip
    gz_len = len(gzip.compress(raw.encode("utf-8"), compresslevel=9))
    print(
        f"\nWrote {args.out}\n"
        f"  KMB routes: {kmb_count}\n"
        f"  CTB routes: {ctb_count}\n"
        f"  MTR lines:  {len(mtr_out)} ({sum(len(m['stations']) for m in mtr_out)} line-station entries)\n"
        f"  Bus stops:  {len(stops_out)}\n"
        f"  Raw size:   {len(raw.encode('utf-8')):,} bytes\n"
        f"  Gzip size:  {gz_len:,} bytes"
    )
    print_demo_suggestions(stops_out, routes_out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
