#!/usr/bin/env python3
"""Tabelas e gráficos de uma campanha de medição (scripts/run_campaign.sh).

uso: analysis/report.py results/campaign-<data>/

Lê bench-*-r*.csv, breakdown-*.csv e perf-*.txt do diretório e grava em
<dir>/report/:
  report.md              tabelas em Markdown (números para o relatório)
  cpb-seal.{pdf,png}     cpb do seal vs tamanho, todas as implementações
  cpb-seal-fast.{pdf,png} idem sem a v0, eixo linear, com o keystream puro
  fixed-cost.{pdf,png}   custo fixo por pacote (seal de 0 B) e suas peças
  compilers.{pdf,png}    v1..v3 em gcc -O2, gcc -O3 e clang -O2

Agregação: para cada ponto (build, impl, op, tamanho), a mediana entre as
rodadas das medianas de cada rodada; a dispersão é (máx - mín) / mediana
entre rodadas. Custo fixo e cpb assintótico: ajuste cycles = a + b·n por
mínimos quadrados ponderados pelo erro relativo (pesos 1/cycles²), nos
tamanhos >= 128 B (a partir daí todas as 8 potências de H entram).
"""
import csv
import glob
import math
import os
import re
import statistics
import sys
from collections import defaultdict

# Paleta categórica de referência (skill dataviz, modo claro), ordem fixa;
# a cor segue a implementação, nunca o posto.
COLORS = {
    "v0": "#2a78d6", "v1": "#eb6834", "v2": "#1baf7a", "v3": "#eda100",
    "ossl-aes256gcm": "#e87ba4", "ossl-chacha20poly1305": "#008300",
    "snowv-ks": "#6250d6",
}
MARKERS = {"v0": "o", "v1": "s", "v2": "^", "v3": "D", "ossl-aes256gcm": "v",
           "ossl-chacha20poly1305": "P", "snowv-ks": "x"}
# Rótulos curtos (cabem na legenda dos slides); as legendas das figuras no
# relatório dizem que os baselines são do OpenSSL e que "só keystream" é o
# snowv_fill, sem ler o texto nem fazer XOR.
LABELS = {"ossl-aes256gcm": "AES-256-GCM",
          "ossl-chacha20poly1305": "ChaCha20-Poly1305",
          "snowv-ks": "SNOW-V, só keystream"}
IMPL_ORDER = ["v0", "v1", "v2", "v3", "ossl-aes256gcm", "ossl-chacha20poly1305"]
BUILDS = ["gcc-O2", "gcc-O3", "clang"]
INK, INK2, GRID = "#0b0b0b", "#52514e", "#e4e3df"

# Tabela 3 de [1] (i7-8650U), Gbps: tamanho -> (SNOW-V, SNOW-V-GCM, AES-256-GCM)
PAPER = {16384: (58.25, 38.91, 34.42), 2048: (50.70, 30.71, 30.49),
         1024: (45.28, 26.16, 27.22), 256: (26.37, 13.93, 17.32),
         64: (9.85, 5.16, 8.54)}


def lab(impl):
    return LABELS.get(impl, impl)


def load_bench(path):
    meta, rows = {}, []
    with open(path) as f:
        lines = [l for l in f if l.strip()]
    body = []
    for l in lines:
        if l.startswith("#"):
            k, _, v = l[1:].partition(":")
            meta[k.strip()] = v.strip()
        else:
            body.append(l)
    for r in csv.DictReader(body):
        rows.append(r)
    return meta, rows


GHZ = {}   # build -> frequências efetivas (ciclos ÷ ns) de cada ponto


def agg_bench(d):
    """{(build, impl, op, size): dict(cyc, cpb, gbps, ipc, spread, n)}, metas."""
    pts = defaultdict(list)
    metas = {}
    for p in sorted(glob.glob(os.path.join(d, "bench-*-r*.csv"))):
        m = re.match(r"bench-(.+)-r(\d+)\.csv", os.path.basename(p))
        build = m.group(1)
        meta, rows = load_bench(p)
        metas[os.path.basename(p)] = meta
        for r in rows:
            if int(r["aadlen"]) != 0:
                continue
            key = (build, r["impl"], r["op"], int(r["size"]))
            pts[key].append((float(r["cycles_median"]), float(r["gbps_median"]),
                             float(r["ipc"])))
            if float(r["ns_median"]) > 0:
                GHZ.setdefault(build, []).append(
                    float(r["cycles_median"]) / float(r["ns_median"]))
    out = {}
    for k, v in pts.items():
        cyc = [x[0] for x in v]
        med = statistics.median(cyc)
        out[k] = dict(cyc=med, cpb=med / k[3],
                      gbps=statistics.median([x[1] for x in v]),
                      ipc=statistics.median([x[2] for x in v]),
                      spread=(max(cyc) - min(cyc)) / med if med else 0.0, n=len(v))
    return out, metas


def load_breakdown(path):
    rows = []
    with open(path) as f:
        body = [l for l in f if l.strip() and not l.startswith("#")]
    for r in csv.DictReader(body):
        rows.append(r)
    return rows


def load_perf(path):
    ev = {}
    with open(path) as f:
        for l in f:
            m = re.match(r"\s*([\d,]+)\s+(?:cpu_core/)?([\w.]+)/?u?\b", l)
            if m:
                ev[m.group(2)] = float(m.group(1).replace(",", ""))
    return ev


def fit(points):
    """cycles = a + b·n, pesos 1/cycles² (erro relativo)."""
    sw = swx = swy = swxx = swxy = 0.0
    for n, c in points:
        w = 1.0 / (c * c)
        sw += w; swx += w * n; swy += w * c; swxx += w * n * n; swxy += w * n * c
    det = sw * swxx - swx * swx
    b = (sw * swxy - swx * swy) / det
    a = (swy - b * swx) / sw
    return a, b


def md_table(hdr, rows):
    s = "| " + " | ".join(hdr) + " |\n|" + "|".join(["---"] * len(hdr)) + "|\n"
    for r in rows:
        s += "| " + " | ".join(r) + " |\n"
    return s


def f(x, nd=2):
    return "—" if x is None or (isinstance(x, float) and math.isnan(x)) else f"{x:.{nd}f}"


# ---------------- gráficos ----------------

FS = 1.0          # escala das fontes (1,6 nas versões para slides)
PREFIX = ""       # prefixo dos arquivos ("slide-" nas versões para slides)


def setup_mpl():
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    plt.rcParams.update({
        "font.size": 9 * FS, "axes.edgecolor": INK2, "axes.labelcolor": INK,
        "xtick.color": INK2, "ytick.color": INK2, "axes.grid": True,
        "grid.color": GRID, "grid.linewidth": 0.6, "axes.spines.top": False,
        "axes.spines.right": False, "legend.frameon": False, "axes.axisbelow": True,
        "figure.dpi": 150, "savefig.bbox": "tight", "lines.linewidth": 2,
        "lines.markersize": 5,
    })
    return plt


def save(fig, outdir, name):
    for ext in ("pdf", "png"):
        fig.savefig(os.path.join(outdir, f"{PREFIX}{name}.{ext}"))


def size_axis(ax, sizes):
    ax.set_xscale("log", base=2)
    ax.set_xticks(sizes)
    # 1500 fica sem rótulo nas versões de slide (encosta em 1K e 2K com fonte grande)
    ax.set_xticklabels(["" if FS > 1 and s % 1024 and s > 1024 else
                        str(s) if s < 1024 else f"{s // 1024}K" if s % 1024 == 0 else str(s)
                        for s in sizes], fontsize=7 * FS)
    ax.minorticks_off()
    ax.set_xlabel("tamanho da mensagem (bytes)")


def plot_all(B, BD, outdir):
    plt = setup_mpl()
    sizes = sorted({k[3] for k in B if k[0] == "gcc-O2"})

    def series(build, impl, op):
        xs = [s for s in sizes if (build, impl, op, s) in B]
        return xs, [B[(build, impl, op, s)]["cpb"] for s in xs]

    # 1. todas, log
    fig, ax = plt.subplots(figsize=(6.2, 3.6))
    for impl in IMPL_ORDER:
        xs, ys = series("gcc-O2", impl, "seal")
        if xs:
            ax.plot(xs, ys, color=COLORS[impl], marker=MARKERS[impl], label=lab(impl))
    ax.set_yscale("log")
    size_axis(ax, sizes)
    ax.set_ylabel("ciclos por byte (seal)")
    ax.legend(fontsize=7 * FS, ncol=2)
    save(fig, outdir, "cpb-seal")
    plt.close(fig)

    # 2. sem v0, linear, com keystream puro
    fig, ax = plt.subplots(figsize=(6.2, 3.6))
    for impl in IMPL_ORDER[1:]:
        xs, ys = series("gcc-O2", impl, "seal")
        ax.plot(xs, ys, color=COLORS[impl], marker=MARKERS[impl], label=lab(impl))
    xs, ys = series("gcc-O2", "v1", "keystream")
    ax.plot(xs, ys, color=COLORS["snowv-ks"], marker=MARKERS["snowv-ks"], ls="--",
            label=lab("snowv-ks"))
    size_axis(ax, sizes)
    ax.set_ylim(bottom=0)
    ax.set_ylabel("ciclos por byte (seal)")
    # legenda à direita: à esquerda ela cobriria os pontos de 64 B
    ax.legend(fontsize=7 * FS, ncol=1 if FS > 1 else 2, loc="upper right")
    save(fig, outdir, "cpb-seal-fast")
    plt.close(fig)

    # 3. custo fixo
    if "gcc-O2" in BD:
        rows = BD["gcc-O2"]
        get = lambda it, var, mode="tp": next((float(r["cycles_median"]) for r in rows
                                               if r["item"] == it and r["variant"] == var
                                               and r["mode"] == mode), None)
        bars = [(lab(i), get("seal0", i), COLORS[i]) for i in IMPL_ORDER[1:]
                if get("seal0", i) is not None]
        bars += [("snowv_setup + z0 + z1", get("setup", "snowv_setup+z0+z1"), INK2),
                 (r"$H^1..H^8$ em série (v2)", get("powers-ser", "n=8"), COLORS["v2"]),
                 (r"$H^1..H^8$ em árvore (v3)", get("powers-tree", "n=8"), COLORS["v3"]),
                 ("AES-GCM: chave + IV", get("ossl-gcm-key", "aes256 key+iv"),
                  COLORS["ossl-aes256gcm"]),
                 ("AES-GCM: só IV", get("ossl-gcm-iv", "iv only"), COLORS["ossl-aes256gcm"])]
        bars = [b for b in bars if b[1] is not None]
        fig, ax = plt.subplots(figsize=(6.2, 4.4 if FS > 1 else 3.4))
        ys = list(range(len(bars)))[::-1]
        ax.barh(ys, [b[1] for b in bars], color=[b[2] for b in bars], height=0.6,
                edgecolor="white", linewidth=1)
        ax.set_yticks(ys)
        ax.set_yticklabels([("seal(0 B) " if i < len(IMPL_ORDER) - 1 else "") + b[0]
                            for i, b in enumerate(bars)], fontsize=7 * FS)
        for y, b in zip(ys, bars):
            ax.text(b[1] + 5, y, f"{b[1]:.0f}", va="center", fontsize=7 * FS, color=INK)
        ax.set_xlabel("ciclos por pacote (vazão, mediana)")
        ax.grid(axis="y", visible=False)
        save(fig, outdir, "fixed-cost")
        plt.close(fig)

    # 4. compiladores
    styles = {"gcc-O2": "-", "gcc-O3": "--", "clang": ":"}
    fig, ax = plt.subplots(figsize=(6.2, 3.6))
    for impl in ["v1", "v2", "v3"]:
        for b in BUILDS:
            xs, ys = series(b, impl, "seal")
            if xs:
                ax.plot(xs, ys, color=COLORS[impl], ls=styles[b], marker=MARKERS[impl],
                        label=f"{impl} {b}")
    size_axis(ax, sizes)
    ax.set_ylim(bottom=0)
    ax.set_ylabel("ciclos por byte (seal)")
    ax.legend(fontsize=6.5 * FS, ncol=3)
    save(fig, outdir, "compilers")
    plt.close(fig)


# ---------------- relatório ----------------

def main():
    if len(sys.argv) != 2:
        print(__doc__.split("\n")[2], file=sys.stderr)
        return 2
    d = sys.argv[1]
    outdir = os.path.join(d, "report")
    os.makedirs(outdir, exist_ok=True)
    B, metas = agg_bench(d)
    if not B:
        print("report: nenhum bench-*.csv", file=sys.stderr)
        return 1
    BD = {}
    for p in glob.glob(os.path.join(d, "breakdown-*.csv")):
        BD[os.path.basename(p)[10:-4]] = load_breakdown(p)

    sizes = sorted({k[3] for k in B if k[0] == "gcc-O2"})
    impls = [i for i in IMPL_ORDER if ("gcc-O2", i, "seal", sizes[0]) in B]
    md = [f"# Relatório da campanha `{os.path.basename(os.path.normpath(d))}`\n"]

    m0 = next(iter(v for k, v in metas.items() if k.startswith("bench-gcc-O2")))
    md.append("Ambiente (primeira rodada gcc -O2): "
              + ", ".join(f"{k} = {m0.get(k, 'n/a')}" for k in
                          ["cpu_model", "pinned_cpu", "governor", "epp", "no_turbo",
                           "cur_freq_khz", "cycles_source", "compiler", "cflags",
                           "openssl_version", "samples"]) + "\n")
    nr = max(v["n"] for k, v in B.items() if k[0] == "gcc-O2")
    md.append(f"Rodadas do bench principal: {nr}. Valores = mediana entre rodadas "
              "das medianas por rodada.\n")
    g = sorted(GHZ.get("gcc-O2", []))
    if g:
        q = lambda p: g[min(len(g) - 1, int(p * len(g)))]
        md.append(f"Frequência efetiva (ciclos ÷ ns por ponto, gcc -O2): mediana {q(0.5):.2f} GHz, "
                  f"p5 {q(0.05):.2f}, p95 {q(0.95):.2f}, mín {g[0]:.2f}, máx {g[-1]:.2f}.\n")
    if m0.get("governor") != "performance" or m0.get("no_turbo") != "1":
        md.append("**AVISO:** governor/turbo fora do padrão de publicação; confira a "
                  "frequência efetiva acima (estável = Gbps comparáveis entre si). "
                  "cpb (ciclos de núcleo pela PMU) vale de qualquer forma.\n")

    # cpb por op
    for op in ["seal", "open", "keystream"]:
        rows = []
        for impl in impls:
            if ("gcc-O2", impl, op, sizes[0]) not in B:
                continue
            rows.append([lab(impl)] + [f(B[("gcc-O2", impl, op, s)]["cpb"])
                                       for s in sizes])
        md.append(f"## cpb — {op} (gcc -O2)\n")
        md.append(md_table(["impl"] + [str(s) for s in sizes], rows))

    # Gbps seal
    rows = [[lab(i)] + [f(B[("gcc-O2", i, "seal", s)]["gbps"]) for s in sizes] for i in impls]
    md.append("## Gbps — seal (gcc -O2; depende da frequência)\n")
    md.append(md_table(["impl"] + [str(s) for s in sizes], rows))

    # IPC seal
    rows = [[lab(i)] + [f(B[("gcc-O2", i, "seal", s)]["ipc"]) for s in sizes] for i in impls]
    md.append("## IPC — seal (gcc -O2)\n")
    md.append(md_table(["impl"] + [str(s) for s in sizes], rows))

    # dispersão
    worst = max((v["spread"], k) for k, v in B.items() if k[0] == "gcc-O2" and v["n"] > 1) \
        if nr > 1 else None
    if worst:
        spreads = sorted(v["spread"] for k, v in B.items() if k[0] == "gcc-O2")
        md.append(f"Dispersão entre rodadas (máx−mín)/mediana: mediana "
                  f"{100 * statistics.median(spreads):.2f}%, pior {100 * worst[0]:.2f}% "
                  f"em {worst[1][1:]}.\n")

    # ajuste
    rows = []
    for b in BUILDS:
        for impl in impls:
            pts = [(s, B[(b, impl, "seal", s)]["cyc"]) for s in sizes
                   if s >= 128 and (b, impl, "seal", s) in B]
            if len(pts) < 3:
                continue
            a, sl = fit(pts)
            rows.append([b, lab(impl), f(a, 0), f(sl, 3)])
    md.append("## Ajuste cycles(n) = a + b·n do seal (n >= 128 B, erro relativo)\n")
    md.append("a = custo fixo por pacote (ciclos), b = cpb assintótico.\n\n")
    md.append(md_table(["build", "impl", "a (ciclos)", "b (cpb)"], rows))

    # razões vs artigo
    rows = []
    for s in sorted(PAPER):
        if ("gcc-O2", "v3", "seal", s) not in B:
            continue
        ks, gcm, aes = PAPER[s]
        c = lambda b, i, op: B[(b, i, op, s)]["cyc"]
        best = min(BUILDS, key=lambda b: B.get((b, "v3", "seal", s), {"cyc": 1e18})["cyc"])
        rows.append([str(s), f(gcm / ks), f(c("gcc-O2", "v1", "keystream") / c("gcc-O2", "v1", "seal")),
                     f(c("gcc-O2", "v1", "keystream") / c("gcc-O2", "v3", "seal")),
                     f(c("gcc-O2", "v1", "keystream") / c(best, "v3", "seal")),
                     f(gcm / aes), f(c("gcc-O2", "ossl-aes256gcm", "seal") / c("gcc-O2", "v1", "seal")),
                     f(c("gcc-O2", "ossl-aes256gcm", "seal") / c("gcc-O2", "v3", "seal")),
                     f(c("gcc-O2", "ossl-aes256gcm", "seal") / c(best, "v3", "seal")) + f" ({best})"])
    md.append("## Razões de vazão comparadas ao artigo (Tabela 3 de [1])\n")
    md.append("Vazão relativa = ciclos do denominador ÷ ciclos do numerador "
              "(> 1 = numerador mais rápido). 'artigo' usa os Gbps da Tabela 3.\n\n")
    md.append(md_table(["bytes", "GCM÷SNOW-V artigo", "v1÷SNOW-V", "v3÷SNOW-V",
                        "v3 melhor build÷SNOW-V", "GCM÷AES artigo", "v1÷AES",
                        "v3÷AES", "v3 melhor build÷AES"], rows))

    # compiladores
    rows = []
    for impl in ["v1", "v2", "v3"]:
        for b in BUILDS:
            if (b, impl, "seal", sizes[0]) in B:
                rows.append([impl, b] + [f(B[(b, impl, "seal", s)]["cpb"]) for s in sizes])
    md.append("## cpb do seal por build (mesmas fontes)\n")
    md.append(md_table(["impl", "build"] + [str(s) for s in sizes], rows))

    # breakdown
    for b in BUILDS:
        if b not in BD:
            continue
        rows = [[r["item"], r["variant"], r["mode"], r["cycles_median"], r["cycles_p10"],
                 r["cycles_p90"], r["instr_median"]] for r in BD[b]]
        md.append(f"## Custo fixo por pacote — build/breakdown ({b})\n")
        md.append(md_table(["item", "variante", "modo", "ciclos", "p10", "p90", "instr"], rows))

    # perf
    perf = sorted(glob.glob(os.path.join(d, "perf-*.txt")))
    if perf:
        ports = ["port_0", "port_1", "port_5_11", "port_6", "port_2_3_10", "port_4_9", "port_7_8"]
        rows = []
        corrected = False
        for p in perf:
            ev = load_perf(p)
            name = os.path.basename(p)[5:-4]
            # Linha de base: o mesmo bench com 11 amostras e sem aquecimento
            # (calibração, autoverificação do contador, conferência). Sem
            # subtraí-la, o laço cyc_sanity (~20% dos ciclos) dilui tudo.
            bp = os.path.join(d, f"perfbase-{name}.txt")
            if os.path.exists(bp):
                base = load_perf(bp)
                ev = {k: v - base.get(k, 0.0) for k, v in ev.items()}
                corrected = True
            cyc = ev.get("cycles")
            if not cyc or cyc <= 0:
                continue
            rows.append([name, f(ev.get("instructions", 0) / cyc),
                         f(ev.get("uops_issued.any", 0) / cyc)]
                        + [f(ev.get(f"uops_dispatched.{q}", float("nan")) / cyc) for q in ports])
        md.append("## perf stat — uops por ciclo (seal)\n")
        if corrected:
            md.append("Contagens menos a linha de base `perfbase-*.txt` (mesmo processo com "
                      "11 amostras e sem aquecimento): sobra o laço medido. ")
        else:
            md.append("**Processo inteiro do bench**, sem linha de base: a calibração "
                      "(cyc_sanity, ~20% dos ciclos) dilui as razões em ~10–16%. ")
        md.append("Eventos multiplexados (o perf escala as contagens). "
                  "`p5_11` = uops_dispatched.port_5_11 (portas 5 e 11 somadas).\n\n")
        md.append(md_table(["impl-tamanho", "IPC", "uops emitidas/c"] +
                           [q.replace("port_", "p") + "/c" for q in ports], rows))

    with open(os.path.join(outdir, "report.md"), "w") as fo:
        fo.write("\n".join(md))
    try:
        plot_all(B, BD, outdir)
        # versões para slides: mesmas figuras com fontes maiores
        global FS, PREFIX
        FS, PREFIX = 1.6, "slide-"
        plot_all(B, BD, outdir)
        FS, PREFIX = 1.0, ""
    except ImportError as e:
        print(f"report: sem matplotlib ({e}); só tabelas", file=sys.stderr)
    print(os.path.join(outdir, "report.md"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
