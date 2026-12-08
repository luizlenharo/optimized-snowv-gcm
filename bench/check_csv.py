#!/usr/bin/env python3
"""Checks a bench CSV: metadata, exact header and plausible numbers.

usage: check_csv.py FILE.csv   (exits != 0 and explains the first problem)
"""
import csv
import math
import sys

HEADER = ("impl,op,size,aadlen,samples,cycles_median,cycles_p10,cycles_p90,"
          "cpb_median,instr_median,ipc,ns_median,gbps_median,cycles_source")
META = ("date", "cpu_model", "pinned_cpu", "sibling_cpu", "governor", "no_turbo",
        "cur_freq_khz", "cycles_source", "counter_sanity_ratio", "kernel",
        "compiler", "openssl_version", "samples", "warmup_ms")
SOURCES = ("pmu-rdpmc", "pmu-read", "tsc")
OPS = ("seal", "open", "keystream")


def fail(msg):
    sys.exit(f"check_csv: {msg}")


def main(path):
    with open(path) as f:
        lines = f.read().splitlines()
    meta, i = {}, 0
    while i < len(lines) and lines[i].startswith("# "):
        k, sep, v = lines[i][2:].partition(": ")
        if not sep:
            fail(f"malformed metadata line: {lines[i]!r}")
        meta[k] = v
        i += 1
    missing = [k for k in META if k not in meta]
    if missing:
        fail(f"missing metadata: {missing}")
    if meta["cycles_source"] not in SOURCES:
        fail(f"invalid cycles_source: {meta['cycles_source']}")
    if i >= len(lines) or lines[i] != HEADER:
        fail(f"header differs from the expected one: {lines[i] if i < len(lines) else '(end)'}")
    rows = list(csv.DictReader(lines[i:]))
    if not rows:
        fail("no data rows")
    for r in rows:
        tag = f"{r['impl']}/{r['op']}/{r['size']}"
        if r["op"] not in OPS or r["cycles_source"] not in SOURCES:
            fail(f"{tag}: invalid op/cycles_source")
        size = int(r["size"])
        cyc, cpb, ns, gbps = (float(r[k]) for k in
                              ("cycles_median", "cpb_median", "ns_median", "gbps_median"))
        if not (cpb > 0 and gbps > 0 and cyc > 0 and ns > 0):
            fail(f"{tag}: non-positive numbers (cpb={cpb}, gbps={gbps})")
        if not math.isclose(cpb, cyc / size, rel_tol=1e-3, abs_tol=1e-3):
            fail(f"{tag}: cpb != cycles_median / size")
        if not math.isclose(gbps, size * 8 / ns, rel_tol=1e-2):
            fail(f"{tag}: gbps != size*8 / ns_median")
        if not float(r["cycles_p10"]) <= cyc <= float(r["cycles_p90"]):
            fail(f"{tag}: p10 <= median <= p90 violated")
        ghz = cyc / ns
        if not 0.2 < ghz < 7.0:
            fail(f"{tag}: implausible effective frequency ({ghz:.2f} GHz)")
    print(f"check_csv: {path}: {len(rows)} rows ok "
          f"(source {meta['cycles_source']}, ratio {meta['counter_sanity_ratio']})")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
