#!/usr/bin/env python3
"""plot.py — tabela/gráfico de cpb e Gbps a partir dos CSVs do benchmark.

Uso:
  analysis/plot.py [--op OP] [--table | --markdown | --plot SAIDA.png|.pdf] CSV...

  --table      tabela de texto alinhada (padrão)
  --markdown   tabela em markdown
  --plot OUT   cpb x tamanho (eixo x log2, 64..16384), uma linha por
               impl/op, faixa p10–p90; e um 2o gráfico de Gbps em
               OUT-gbps.EXT. Precisa de matplotlib (único módulo fora da stdlib).
  --op OP      seal | open | keystream. Tabela: padrão seal. Gráfico: padrão
               todas as ops presentes.
  --aadlen N   só linhas com esse aadlen (padrão: todas; se houver mais de um
               valor, vira parte do rótulo)

Formato do CSV (validado estritamente):
  linhas iniciais "# chave: valor" (date, cpu_model, pinned_cpu, governor,
  no_turbo, cycles_source, counter_sanity_ratio, ...), depois o cabeçalho
  exato HEADER abaixo e as linhas de dados.
Avisa (stderr) se governor != performance, no_turbo = 0 ou cycles_source =
tsc: medidas não servem para publicação.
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
    # com cycles_source=tsc o bench grava instr/ipc como "nan": aceitar
    if col in OPTIONAL_COLS and text.lower() in ("", "-", "na", "n/a", "nan", "-nan"):
        return math.nan
    try:
        return int(text) if col in INT_COLS else float(text)
    except ValueError:
        raise CsvError(f"{where}: coluna {col}: '{text}' não é número")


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
                    raise CsvError(f"{where}: cabeçalho inválido\n  esperado: {HEADER}\n"
                                   f"  lido:     {line}")
                header_seen = True
                continue
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split(",")
            if len(fields) != len(COLS):
                raise CsvError(f"{where}: {len(fields)} campos, esperado {len(COLS)}")
            row = {}
            for col, val in zip(COLS, fields):
                val = val.strip()
                if col in INT_COLS or col in FLOAT_COLS:
                    row[col] = parse_num(col, val, where)
                else:
                    row[col] = val
            if row["op"] not in OPS:
                raise CsvError(f"{where}: op '{row['op']}' fora de {OPS}")
            if not row["impl"]:
                raise CsvError(f"{where}: impl vazio")
            rows.append(row)
    if not header_seen:
        raise CsvError(f"{path}: cabeçalho não encontrado")
    if not rows:
        raise CsvError(f"{path}: nenhuma linha de dados")
    return meta, rows


def warn_meta(path, meta, rows):
    w = []
    gov = meta.get("governor")
    if gov is None or gov.lower() != "performance":
        w.append(f"governor={gov or '?'} (esperado performance)")
    nt = meta.get("no_turbo")
    if nt is None or nt.strip() != "1":   # "0" = turbo ligado; "n/a" = desconhecido
        w.append(f"no_turbo={nt or '?'} (turbo ligado ou desconhecido: ns/Gbps variam "
                 "com a frequência)")
    srcs = {meta.get("cycles_source", "").lower()} | {r["cycles_source"].lower() for r in rows}
    if "tsc" in srcs:
        w.append("cycles_source=tsc (ciclos de referência, não ciclos de núcleo)")
    if meta.get("synthetic", "").lower() in ("1", "yes", "true", "sim"):
        w.append("DADOS SINTÉTICOS (números falsos, só para teste)")
    for x in w:
        print(f"AVISO [{os.path.basename(path)}]: {x} — medidas não servem para publicação",
              file=sys.stderr)


def collect(paths, aadlen):
    """-> lista de (rótulo_série, op, {size: row})"""
    loaded = []
    for p in paths:
        meta, rows = load(p)
        warn_meta(p, meta, rows)
        if aadlen is not None:
            rows = [r for r in rows if r["aadlen"] == aadlen]
        loaded.append((p, rows))
    # rótulo: impl; prefixa com o arquivo se o mesmo impl vier de >1 CSV;
    # acrescenta aad=N se houver mais de um aadlen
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
                raise CsvError(f"{p}: linha duplicada {lab} {r['op']} size={r['size']}")
            series[key][r["size"]] = r
    return [(lab, op, d) for (lab, op), d in series.items()]


def table(series, op, markdown):
    sel = [(lab, d) for lab, o, d in series if o == op]
    if not sel:
        ops = sorted({o for _, o, _ in series})
        print(f"plot.py: nenhuma linha com op={op} (ops presentes: {', '.join(ops)})",
              file=sys.stderr)
        return 1
    sizes = sorted({s for _, d in sel for s in d})
    for title, col, fmt in (("cpb (mediana, ciclos/byte)", "cpb_median", "{:.2f}"),
                            ("Gbps (mediana)", "gbps_median", "{:.2f}")):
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
        print("plot.py: matplotlib não instalado. Instale num venv (sem sudo):\n"
              "    python -m venv .venv && .venv/bin/pip install matplotlib\n"
              "    .venv/bin/python analysis/plot.py --plot out.png CSV...\n"
              "Sem matplotlib, use --table ou --markdown.", file=sys.stderr)
        return 2
    sel = [(lab, op, d) for lab, op, d in series if op in ops]
    if not sel:
        print("plot.py: nada para plotar com essas ops", file=sys.stderr)
        return 1
    stem, ext = os.path.splitext(out)
    ext = ext or ".png"
    ticks = [2 ** k for k in range(6, 15)]          # 64..16384
    many_ops = len({op for _, op, _ in sel}) > 1
    for col, ylabel, fname, band in (
            ("cpb_median", "ciclos/byte (mediana; faixa p10–p90)", stem + ext, True),
            ("gbps_median", "Gbps (mediana)", stem + "-gbps" + ext, False)):
        fig, ax = plt.subplots(figsize=(7.5, 4.8))
        for lab, op, d in sorted(sel):
            xs = sorted(d)
            ys = [d[s][col] for s in xs]
            name = f"{lab} ({op})" if many_ops else lab
            (ln,) = ax.plot(xs, ys, marker="o", ms=3, lw=1.4, label=name)
            if band:
                # cpb_p = cpb_mediana * ciclos_p / ciclos_mediana: mesmo
                # denominador (bytes) que o benchmark usou para cpb_median
                lo = [d[s]["cpb_median"] * d[s]["cycles_p10"] / d[s]["cycles_median"]
                      if d[s]["cycles_median"] else math.nan for s in xs]
                hi = [d[s]["cpb_median"] * d[s]["cycles_p90"] / d[s]["cycles_median"]
                      if d[s]["cycles_median"] else math.nan for s in xs]
                ax.fill_between(xs, lo, hi, color=ln.get_color(), alpha=0.18, lw=0)
        ax.set_xscale("log", base=2)
        ax.set_xticks(ticks)
        ax.set_xticklabels([str(t) for t in ticks])
        ax.set_xlim(ticks[0] / 1.15, ticks[-1] * 1.15)
        ax.set_xlabel("tamanho da mensagem (bytes)")
        ax.set_ylabel(ylabel)
        ax.grid(True, which="major", alpha=0.3)
        ax.legend(fontsize=8)
        fig.tight_layout()
        fig.savefig(fname)
        plt.close(fig)
        print(f"plot.py: gravado {fname}")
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
