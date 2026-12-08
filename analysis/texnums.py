#!/usr/bin/env python3
import glob
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import report as R

PAPER_CTR = {16384: 35.06, 2048: 32.94, 1024: 30.95, 256: 22.67, 64: 11.32}


def dec(x, nd=2):
    return f"{x:.{nd}f}"


def main():
    d = sys.argv[1]
    B, metas = R.agg_bench(d)
    out = {}
    sizes = sorted({k[3] for k in B})

    for (build, impl, op, s), v in B.items():
        nd = 1 if impl == "v0" else 2
        pre = "cpb" if build == "gcc-O2" else f"cpb@{build}"
        out[f"{pre}:{impl}:{op}:{s}"] = dec(v["cpb"], nd)
        if build == "gcc-O2":
            out[f"cyc:{impl}:{op}:{s}"] = f"{v['cyc']:.0f}"
            if op == "seal":
                out[f"gbps:{impl}:{s}"] = dec(v["gbps"], 2)

    for build in R.BUILDS:
        for impl in R.IMPL_ORDER:
            pts = [(s, B[(build, impl, "seal", s)]["cyc"]) for s in sizes
                   if s >= 128 and (build, impl, "seal", s) in B]
            if len(pts) >= 3:
                a, b = R.fit(pts)
                out[f"fita:{build}:{impl}"] = f"{a:.0f}"
                out[f"fitb:{build}:{impl}"] = dec(b, 3)

    alias = {"aes": "ossl-aes256gcm", "chacha": "ossl-chacha20poly1305"}
    for s in sizes:
        c = lambda i, op="seal": B[("gcc-O2", alias.get(i, i), op, s)]["cyc"]
        if ("gcc-O2", "v3", "seal", s) not in B:
            continue
        ks = c("v1", "keystream")
        for i in ["v1", "v2", "v3"]:
            out[f"rat:{i}/aes:{s}"] = dec(c("aes") / c(i))
            out[f"rat:{i}/ks:{s}"] = dec(ks / c(i))
            out[f"rat:{i}/chacha:{s}"] = dec(c("chacha") / c(i))
        out[f"rat:v1/v3:{s}"] = dec(c("v1") / c("v3"))
        out[f"rat:ks/aesctr:{s}"] = dec(c("aes", "keystream") / ks)
        if s in PAPER_CTR:
            out[f"paper:ks/aesctr:{s}"] = dec(R.PAPER[s][0] / PAPER_CTR[s])
            out[f"paper:aesctr:{s}"] = dec(PAPER_CTR[s])
        if s in R.PAPER:
            k, g, a = R.PAPER[s]
            out[f"paper:gcm/ks:{s}"] = dec(g / k)
            out[f"paper:gcm/aes:{s}"] = dec(g / a)
            out[f"paper:ks:{s}"] = dec(k)
            out[f"paper:gcm:{s}"] = dec(g)
            out[f"paper:aes:{s}"] = dec(a)

    for p in glob.glob(os.path.join(d, "breakdown-*.csv")):
        build = os.path.basename(p)[10:-4]
        for r in R.load_breakdown(p):
            out[f"bd:{build}:{r['item']}:{r['variant']}:{r['mode']}"] = \
                f"{float(r['cycles_median']):.0f}"

    for p in glob.glob(os.path.join(d, "perf-*.txt")):
        name = os.path.basename(p)[5:-4]
        ev = R.load_perf(p)
        bp = os.path.join(d, f"perfbase-{name}.txt")
        if os.path.exists(bp):
            base = R.load_perf(bp)
            ev = {k: v - base.get(k, 0.0) for k, v in ev.items()}
        cyc = ev.get("cycles")
        if not cyc:
            continue
        out[f"perf:{name}:ipc"] = dec(ev["instructions"] / cyc)
        for q, k in [("port_0", "p0"), ("port_1", "p1"), ("port_5_11", "p5")]:
            out[f"perf:{name}:{k}"] = dec(ev[f"uops_dispatched.{q}"] / cyc)

    for p in glob.glob(os.path.join(d, "static", "mca-*.txt")):
        reg = os.path.basename(p)[4:-4]
        t = open(p).read()
        it = int(re.search(r"Iterations:\s+(\d+)", t).group(1))
        tc = int(re.search(r"Total Cycles:\s+(\d+)", t).group(1))
        out[f"mca:{reg}:cyc"] = dec(tc / it, 1)
        out[f"mca:{reg}:rtp"] = dec(float(re.search(r"Block RThroughput:\s+([\d.]+)", t).group(1)), 1)
    for p in glob.glob(os.path.join(d, "static", "uica-*.txt")):
        reg = os.path.basename(p)[5:-4]
        t = open(p).read()
        out[f"uica:{reg}:tp"] = dec(float(re.search(r"per iteration\):\s+([\d.]+)", t).group(1)), 1)
        out[f"uica:{reg}:ports"] = dec(float(re.search(r"- Ports:\s+([\d.]+)", t).group(1)), 1)
        out[f"uica:{reg}:deps"] = dec(float(re.search(r"- Dependencies:\s+([\d.]+)", t).group(1)), 1)

    big = max(sizes)
    ks = B[("gcc-O2", "v1", "keystream", big)]["cpb"]
    for i in ["v1", "v2", "v3"]:
        out[f"inc:{i}"] = dec(B[("gcc-O2", i, "seal", big)]["cpb"] - ks)
    out["inc:aes"] = dec(B[("gcc-O2", "ossl-aes256gcm", "seal", big)]["cpb"]
                         - B[("gcc-O2", "ossl-aes256gcm", "keystream", big)]["cpb"])
    out["need:ghash"] = dec(B[("gcc-O2", "ossl-aes256gcm", "seal", big)]["cpb"] - ks)

    nbytes = {"snowv_fill": 16, "snowv_xor": 16, "v1_ghash": 16, "ghash_agg8": 128,
              "v3_enc": 128, "v3_dec": 128}
    for reg, nb in nbytes.items():
        p = os.path.join(d, "static", f"mca-{reg}.txt")
        if os.path.exists(p):
            t = open(p).read()
            tc = int(re.search(r"Total Cycles:\s+(\d+)", t).group(1))
            it = int(re.search(r"Iterations:\s+(\d+)", t).group(1))
            out[f"mcacpb:{reg}"] = dec(tc / it / nb)
        p = os.path.join(d, "static", f"uica-{reg}.txt")
        if os.path.exists(p):
            t = open(p).read()
            out[f"uicacpb:{reg}:ports"] = dec(float(re.search(r"- Ports:\s+([\d.]+)", t).group(1)) / nb)

    bd = lambda k: float(out[f"bd:gcc-O2:{k}"])
    fa = lambda i: float(out[f"fita:gcc-O2:{i}"])
    fb = lambda i: float(out[f"fitb:gcc-O2:{i}"])
    out["sum:setup+tree"] = f"{bd('setup:snowv_setup+z0+z1:tp') + bd('powers-tree:n=8:tp'):.0f}"
    out["diff:fita:v3-aes"] = f"{fa('v3') - fa('ossl-aes256gcm'):.0f}"
    out["diff:slope256:v3-aes"] = f"{(fb('v3') - fb('ossl-aes256gcm')) * 256:.0f}"
    out["diff:aes:a-seal0"] = f"{fa('ossl-aes256gcm') - bd('seal0:ossl-aes256gcm:tp'):.0f}"
    ser, tree = bd("powers-ser:n=8:tp"), bd("powers-tree:n=8:tp")
    out["pct:tree-gain"] = f"{100 * (ser - tree) / ser:.0f}"
    serl, treel = bd("powers-ser:n=8:lat"), bd("powers-tree:n=8:lat")
    out["pct:tree-gain-lat"] = f"{100 * (serl - treel) / serl:.0f}"
    big = max(sizes)
    meas = {"snowv_fill": B[("gcc-O2", "v1", "keystream", big)]["cpb"],
            "v3_enc": B[("gcc-O2", "v3", "seal", big)]["cpb"]}
    for reg, m in meas.items():
        t = open(os.path.join(d, "static", f"mca-{reg}.txt")).read()
        it = int(re.search(r"Iterations:\s+(\d+)", t).group(1))
        tc = int(re.search(r"Total Cycles:\s+(\d+)", t).group(1))
        nb = 16 if reg == "snowv_fill" else 128
        out[f"gap:{reg}"] = f"{100 * (m / (tc / it / nb) - 1):.0f}"
    t = open(os.path.join(d, "static", "mca-snowv_fill.txt")).read()
    it = int(re.search(r"Iterations:\s+(\d+)", t).group(1))
    tc = int(re.search(r"Total Cycles:\s+(\d+)", t).group(1))
    out["mca:snowv_fill:uops"] = f"{int(re.search(r'Total uOps:\s+(\d+)', t).group(1)) / it:.0f}"
    names = dict(re.findall(r"^\[(\d+)\]\s+-\s+(\S+)", t, re.M))
    vals = re.search(r"Resource pressure per iteration:\n.*\n(.*)\n", t).group(1).split()
    pres = [float(vals[int(k)]) for k, n in names.items() if n.endswith(("Port00", "Port01", "Port05"))]
    out["mca:snowv_fill:p015pct"] = f"{100 * sum(pres) / len(pres) / (tc / it):.0f}"

    g = sorted(R.GHZ.get("gcc-O2", []))
    out["env:ghz"] = dec(statistics.median(g))
    out["env:runs"] = str(max(v["n"] for k, v in B.items() if k[0] == "gcc-O2"))
    sp = [v["spread"] for k, v in B.items() if k[0] == "gcc-O2"]
    out["env:spread"] = dec(100 * statistics.median(sp))

    print(f"% Generated by analysis/texnums.py from {os.path.normpath(d)}. DO NOT EDIT.")
    print(r"\makeatletter")
    print(r"\newcommand{\N}[1]{\@ifundefined{snum@#1}"
          r"{\PackageError{numbers}{unknown number: #1}{}\textbf{??}}"
          r"{\@nameuse{snum@#1}}}")
    for k in sorted(out):
        print(rf"\@namedef{{snum@{k}}}{{{out[k]}}}")
    print(r"\makeatother")
    return 0


if __name__ == "__main__":
    sys.exit(main())
