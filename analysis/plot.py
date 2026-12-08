#!/usr/bin/env python3
"""plot.py — cpb and Gbps table/plot from the benchmark CSVs.

Usage:
  analysis/plot.py [--op OP] [--table | --markdown | --plot OUT.png|.pdf] CSV...

  --table      aligned text table (default)
  --markdown   markdown table
  --plot OUT   cpb x size (log2 x axis, 64..16384), one line per
               impl/op, p10–p90 band; and a 2nd Gbps plot in
               OUT-gbps.EXT. Needs matplotlib (the only non-stdlib module).
  --op OP      seal | open | keystream. Table: default seal. Plot: default
               all ops present.
  --aadlen N   only rows with this aadlen (default: all; if there is more than
               one value, it becomes part of the label)

CSV format (strictly validated):
  leading "# key: value" lines (date, cpu_model, pinned_cpu, governor,
  no_turbo, cycles_source, counter_sanity_ratio, ...), then the exact
  HEADER below and the data rows.
Warns (stderr) if governor != performance, no_turbo = 0 or cycles_source =
tsc: the measurements are not publication grade.
"""
import argparse
import math
import os
import sys

HEADER = ("impl,op,size,aadlen,samples,cycles_median,cycles_p10,cycles_p90,"
          "cpb_median,instr_median,ipc,ns_median,gbps_median,cycles_source")
COLS = HEADER.split(",")
OPS = ("seal", "open", "keystream")
INT_COLS = {"size", "aadlen", "samples"}
FLOAT_COLS = {"cycles_median", "cycles_p10", "cycles_p90", "cpb_median",
              "instr_median", "ipc", "ns_median", "gbps_median"}
OPTIONAL_COLS = {"instr_median", "ipc"}


class CsvError(Exception):
    pass


def parse_num(col, text, where):
    if col in OPTIONAL_COLS and text.lower() in ("", "-", "na", "n/a", "nan", "-nan"):
        return math.nan
    try:
        return int(text) if col in INT_COLS else float(text)
    except ValueError:
        raise CsvError(f"{where}: column {col}: '{text}' is not a number")


def load(path):
    meta, rows, header_seen = {}, [], False
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.rstrip("\r\n")
            where = f"{path}:{n}"
            if not header_seen:
                if line.startswith("#"):
                    body = line[1:].strip()
                    if ":" in body:
                        k, v = body.split(":", 1)
                        meta[k.strip()] = v.strip()
                    continue
                if not line.strip():
                    continue
                if line != HEADER:
                    raise CsvError(f"{where}: invalid header\n  expected: {HEADER}\n"
                                   f"  read:     {line}")
                header_seen = True
                continue
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split(",")
            if len(fields) != len(COLS):
                raise CsvError(f"{where}: {len(fields)} fields, expected {len(COLS)}")
            row = {}
            for col, val in zip(COLS, fields):
                val = val.strip()
                if col in INT_COLS or col in FLOAT_COLS:
                    row[col] = parse_num(col, val, where)
                else:
                    row[col] = val
            if row["op"] not in OPS:
                raise CsvError(f"{where}: op '{row['op']}' not in {OPS}")
            if not row["impl"]:
                raise CsvError(f"{where}: empty impl")
            rows.append(row)
    if not header_seen:
        raise CsvError(f"{path}: header not found")
    if not rows:
        raise CsvError(f"{path}: no data rows")
    return meta, rows


def warn_meta(path, meta, rows):
    w = []
    gov = meta.get("governor")
    if gov is None or gov.lower() != "performance":
        w.append(f"governor={gov or '?'} (expected performance)")
    nt = meta.get("no_turbo")
    if nt is None or nt.strip() != "1":
        w.append(f"no_turbo={nt or '?'} (turbo on or unknown: ns/Gbps vary "
                 "with frequency)")
    srcs = {meta.get("cycles_source", "").lower()} | {r["cycles_source"].lower() for r in rows}
    if "tsc" in srcs:
        w.append("cycles_source=tsc (reference cycles, not core cycles)")
    if meta.get("synthetic", "").lower() in ("1", "yes", "true"):
        w.append("SYNTHETIC DATA (fake numbers, for testing only)")
    for x in w:
        print(f"WARNING [{os.path.basename(path)}]: {x} — measurements are not publication grade",
              file=sys.stderr)


def collect(paths, aadlen):
    loaded = []
    for p in paths:
        meta, rows = load(p)
        warn_meta(p, meta, rows)
        if aadlen is not None:
            rows = [r for r in rows if r["aadlen"] == aadlen]
        loaded.append((p, rows))
    impl_files = {}
    aads = set()
    for p, rows in loaded:
        for r in rows:
            impl_files.setdefault(r["impl"], set()).add(p)
            aads.add(r["aadlen"])
    series = {}
    for p, rows in loaded:
        stem = os.path.splitext(os.path.basename(p))[0]
        for r in rows:
            lab = r["impl"]
            if len(impl_files[lab]) > 1:
                lab = f"{stem}:{lab}"
            if len(aads) > 1:
                lab += f" aad={r['aadlen']}"
            key = (lab, r["op"])
            if r["size"] in series.setdefault(key, {}):
                raise CsvError(f"{p}: duplicate row {lab} {r['op']} size={r['size']}")
            series[key][r["size"]] = r
    return [(lab, op, d) for (lab, op), d in series.items()]


def table(series, op, markdown):
    sel = [(lab, d) for lab, o, d in series if o == op]
    if not sel:
        ops = sorted({o for _, o, _ in series})
        print(f"plot.py: no row with op={op} (ops present: {', '.join(ops)})",
              file=sys.stderr)
        return 1
    sizes = sorted({s for _, d in sel for s in d})
    for title, col, fmt in (("cpb (median, cycles/byte)", "cpb_median", "{:.2f}"),
                            ("Gbps (median)", "gbps_median", "{:.2f}")):
        hdr = ["impl"] + [str(s) for s in sizes]
        body = [[lab] + [fmt.format(d[s][col]) if s in d else "-" for s in sizes]
                for lab, d in sel]
        print(f"\nop={op} — {title}")
        if markdown:
            print("| " + " | ".join(hdr) + " |")
            print("|" + "|".join(["---"] + ["---:"] * len(sizes)) + "|")
            for r in body:
                print("| " + " | ".join(r) + " |")
        else:
            w = [max(len(r[i]) for r in [hdr] + body) for i in range(len(hdr))]
            line = lambda r: "  ".join([r[0].ljust(w[0])] +
                                       [c.rjust(w[i]) for i, c in enumerate(r) if i])
            print(line(hdr))
            print("  ".join("-" * x for x in w))
            for r in body:
                print(line(r))
    return 0


def plot(series, ops, out):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("plot.py: matplotlib not installed. Install it in a venv (no sudo):\n"
              "    python -m venv .venv && .venv/bin/pip install matplotlib\n"
              "    .venv/bin/python analysis/plot.py --plot out.png CSV...\n"
              "Without matplotlib, use --table or --markdown.", file=sys.stderr)
        return 2
    sel = [(lab, op, d) for lab, op, d in series if op in ops]
    if not sel:
        print("plot.py: nothing to plot with these ops", file=sys.stderr)
        return 1
    stem, ext = os.path.splitext(out)
    ext = ext or ".png"
    ticks = [2 ** k for k in range(6, 15)]
    many_ops = len({op for _, op, _ in sel}) > 1
    for col, ylabel, fname, band in (
            ("cpb_median", "cycles/byte (median; p10–p90 band)", stem + ext, True),
            ("gbps_median", "Gbps (median)", stem + "-gbps" + ext, False)):
        fig, ax = plt.subplots(figsize=(7.5, 4.8))
        for lab, op, d in sorted(sel):
            xs = sorted(d)
            ys = [d[s][col] for s in xs]
            name = f"{lab} ({op})" if many_ops else lab
            (ln,) = ax.plot(xs, ys, marker="o", ms=3, lw=1.4, label=name)
            if band:
                lo = [d[s]["cpb_median"] * d[s]["cycles_p10"] / d[s]["cycles_median"]
                      if d[s]["cycles_median"] else math.nan for s in xs]
                hi = [d[s]["cpb_median"] * d[s]["cycles_p90"] / d[s]["cycles_median"]
                      if d[s]["cycles_median"] else math.nan for s in xs]
                ax.fill_between(xs, lo, hi, color=ln.get_color(), alpha=0.18, lw=0)
        ax.set_xscale("log", base=2)
        ax.set_xticks(ticks)
        ax.set_xticklabels([str(t) for t in ticks])
        ax.set_xlim(ticks[0] / 1.15, ticks[-1] * 1.15)
        ax.set_xlabel("message size (bytes)")
        ax.set_ylabel(ylabel)
        ax.grid(True, which="major", alpha=0.3)
        ax.legend(fontsize=8)
        fig.tight_layout()
        fig.savefig(fname)
        plt.close(fig)
        print(f"plot.py: wrote {fname}")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("csv", nargs="+")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--table", action="store_true")
    g.add_argument("--markdown", action="store_true")
    g.add_argument("--plot", metavar="OUT")
    ap.add_argument("--op", choices=OPS)
    ap.add_argument("--aadlen", type=int)
    a = ap.parse_args()
    try:
        series = collect(a.csv, a.aadlen)
    except (CsvError, OSError) as e:
        print(f"plot.py: {e}", file=sys.stderr)
        return 1
    if a.plot:
        return plot(series, (a.op,) if a.op else OPS, a.plot)
    return table(series, a.op or "seal", a.markdown)


if __name__ == "__main__":
    sys.exit(main())
