#!/usr/bin/env python3
"""Watch the FMV replacement of a running game and report how frames landed.

    python fmv_hd_probe.py --pack DIR [--port 4370] [--seconds 60]

Polls TCP `fmv_hd` and prints one summary per movie: which pack frames were on
screen, how close their pictures matched (0 is exact), whether playback ever went
back a frame, and how many frames ahead of the picture the disc was reading.
Needs a build with the debug server, started with PSX_DEBUG_SERVER=1.
"""
import argparse
import bisect
import json
import socket
import struct
import time
from pathlib import Path


def load(pack):
    movies = []
    for name in (pack / "liste.txt").read_text().split():
        b = (pack / name / "index.bin").read_bytes()
        frames, sw, sh = struct.unpack_from("<3I", b, 8)
        lo, hi = struct.unpack_from("<2i", b, 56)
        lbas = list(struct.unpack_from(f"<{frames}i", b, 64 + frames * sw * sh))
        movies.append(dict(name=name, lo=lo, hi=hi, lbas=lbas, seen={}, worst=0, back=0, ahead=[],
                           last=-1, stream=None, unmatched=0, first=None))
    return movies


def ask(host, port, number):
    """One `fmv_hd` reply. The debug server closes the connection after each."""
    with socket.create_connection((host, port), timeout=10) as sock:
        sock.sendall((json.dumps({"id": number, "cmd": "fmv_hd"}) + "\n").encode())
        line = sock.makefile("r", encoding="utf-8").readline()
    if not line:
        raise ConnectionError("no reply")
    return json.loads(line)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pack", type=Path, required=True)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4370)
    ap.add_argument("--seconds", type=float, default=60)
    args = ap.parse_args()
    movies = load(args.pack)
    end, state, polls = time.time() + args.seconds, {}, 0
    try:
        while time.time() < end:
            polls += 1
            state = ask(args.host, args.port, polls)
            m = next((m for m in movies if m["lo"] <= state["stream_lba"] <= m["hi"]), None)
            if m and state["cur_src"] < 0:
                m["unmatched"] += 1
            elif m:
                src = state["cur_src"]
                if m["stream"] != state["stream_generation"]:
                    m["stream"], m["last"] = state["stream_generation"], -1
                m["first"] = src if m["first"] is None else m["first"]
                m["back"] += src < m["last"]
                m["last"] = src
                m["seen"][src] = m["seen"].get(src, 0) + 1
                m["worst"] = max(m["worst"], state["last_best_dist"])
                m["ahead"].append(bisect.bisect_right(m["lbas"], state["delivered_lba"]) - 1 - src)
            time.sleep(0.008)
    except OSError as error:
        print(f"stopped: {error}")
    print(f"{polls} polls; totals: " + json.dumps({k: state.get(k) for k in
          ("enabled", "movies", "queries", "hd_frames", "misses")}))
    for m in movies:
        if not m["seen"] and not m["unmatched"]:
            continue
        print(f"{m['name']}: {len(m['seen'])} of {len(m['lbas'])} frames seen, first {m['first']}, last {m['last']}, "
              f"worst distance {m['worst']}, went back {m['back']} times, polls with no match {m['unmatched']}")
        if m["ahead"]:
            a = sorted(m["ahead"])
            missing = [f for f in range(min(m["seen"]), max(m["seen"])) if f not in m["seen"]]
            print(f"    disc ahead of the picture by {a[0]} to {a[-1]} frames, median {a[len(a) // 2]}; "
                  f"frames in between never seen: {len(missing)} {missing[:20]}")


if __name__ == "__main__":
    main()
