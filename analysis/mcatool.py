#!/usr/bin/env python3
"""mcatool.py — utilitário comum a mca.sh e uica.sh (só stdlib).

Subcomandos:
  list    ASM            nomes das regiões LLVM-MCA (na ordem, com repetição)
  keep    ASM NOME       .s inteiro, mas só com os marcadores da região NOME
                         (os outros viram comentário neutro); se NOME aparece
                         mais de uma vez, só a 1a ocorrência fica marcada
  extract ASM NOME       só o corpo da região NOME (1a ocorrência), limpo para
                         o `as`: sem diretivas, comentários, #APP; rótulos
                         locais referenciados mas não definidos na região são
                         definidos no fim (só para montar; o alvo é falso)
  summary REPORT         resumo do relatório do llvm-mca, por região
"""
import re
import sys
from collections import Counter

BEGIN_RE = re.compile(r"^\s*#\s*LLVM-MCA-BEGIN\s*(\S*)")
END_RE = re.compile(r"^\s*#\s*LLVM-MCA-END\s*(\S*)")


def read_lines(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def cmd_list(asm):
    for line in read_lines(asm):
        m = BEGIN_RE.match(line)
        if m:
            print(m.group(1) or "<sem-nome>")
    return 0


def cmd_keep(asm, name):
    out, state, found = [], "before", False
    # state: before -> inside (1a ocorrência de NOME) -> after
    for line in read_lines(asm):
        b, e = BEGIN_RE.match(line), END_RE.match(line)
        if b:
            if b.group(1) == name and state == "before":
                state, found = "inside", True
                out.append(line)
            else:
                out.append("\t# mca-region-skipped-begin " + b.group(1))
            continue
        if e:
            if e.group(1) == name and state == "inside":
                state = "after"
                out.append(line)
            else:
                out.append("\t# mca-region-skipped-end " + e.group(1))
            continue
        out.append(line)
    if not found:
        print(f"mcatool: região '{name}' não encontrada em {asm}", file=sys.stderr)
        return 1
    print("\n".join(out))
    return 0


LABEL_RE = re.compile(r"^\s*([A-Za-z_.$][\w.$]*):")
LOCAL_REF_RE = re.compile(r"(?<![\w.$])(\.L[\w.$]+)")


def cmd_extract(asm, name):
    body, inside, found = [], False, False
    for line in read_lines(asm):
        b, e = BEGIN_RE.match(line), END_RE.match(line)
        if b and b.group(1) == name and not found:
            inside = found = True
            continue
        if e and e.group(1) == name and inside:
            break
        if inside:
            body.append(line)
    if not found:
        print(f"mcatool: região '{name}' não encontrada em {asm}", file=sys.stderr)
        return 1

    out, defined, refs = [], set(), set()
    for raw in body:
        line = raw.split("#", 1)[0].rstrip()   # AT&T: '#' inicia comentário
        if not line.strip():
            continue
        m = LABEL_RE.match(line)
        if m:
            defined.add(m.group(1))
            out.append(m.group(1) + ":")
            line = line[m.end():]
            if not line.strip():
                continue
        if line.strip().startswith("."):      # diretiva (.loc, .p2align, ...)
            continue
        refs.update(LOCAL_REF_RE.findall(line))
        out.append("\t" + line.strip())
    ninstr = sum(1 for l in out if l.startswith("\t"))
    if ninstr == 0:
        print(f"mcatool: região '{name}' vazia após limpeza", file=sys.stderr)
        return 1
    print(f"# região '{name}' extraída de {asm}: {ninstr} instruções")
    print("\t.text")
    print("\n".join(out))
    stubs = sorted(refs - defined)
    if stubs:
        print("# alvos fora da região (stubs só para montar)")
        for s in stubs:
            print(s + ":")
    return 0


# ---------------------------------------------------------------- summary

REGION_HDR = re.compile(r"^\[(\d+)\] Code Region(?: - (.*))?$")


def split_regions(lines):
    regions, cur = [], None
    for line in lines:
        m = REGION_HDR.match(line.strip())
        if m:
            cur = {"name": (m.group(2) or "").strip() or f"#{m.group(1)}",
                   "lines": []}
            regions.append(cur)
        elif cur is not None:
            cur["lines"].append(line)
    if not regions:  # sem marcadores: o arquivo todo é uma região
        regions = [{"name": "<arquivo-inteiro>", "lines": lines}]
    return regions


def field(lines, key):
    for line in lines:
        if line.startswith(key + ":"):
            return line.split(":", 1)[1].strip()
    return None


def ports(lines):
    legend, pressure = {}, []
    for i, line in enumerate(lines):
        m = re.match(r"^\[(\d+)\]\s+-\s+(\S+)", line)
        if m:
            legend[int(m.group(1))] = m.group(2)
        if line.startswith("Resource pressure per iteration:"):
            hdr = lines[i + 1].split()
            vals = lines[i + 2].split()
            for h, v in zip(hdr, vals):
                idx = int(h.strip("[]"))
                pressure.append((legend.get(idx, h), 0.0 if v == "-" else float(v)))
    return sorted(pressure, key=lambda t: -t[1])


def mnemonics(lines):
    c = Counter()
    for i, line in enumerate(lines):
        if line.startswith("[1]") and "Instructions:" in line and "[6]" in line:
            col = line.index("Instructions:")
            for l in lines[i + 1:]:
                if not l.strip():
                    break
                ins = l[col:].split()
                if ins:
                    c[ins[0]] += 1
            break
    return c


def bottleneck(lines):
    out = []
    for line in lines:
        m = re.match(r"^\s+(Resource Pressure|Data Dependencies:?)\s+\[\s*([\d.]+)%\s*\]", line)
        if m:
            out.append(f"{m.group(1).rstrip(':')} {m.group(2)}%")
    return out


def cmd_summary(report):
    lines = read_lines(report)
    regions = split_regions(lines)
    names = Counter(r["name"] for r in regions)
    for r in regions:
        L = r["lines"]
        it, ninst = field(L, "Iterations"), field(L, "Instructions")
        uops, cyc = field(L, "Total uOps"), field(L, "Total Cycles")
        if not it:
            print(f"[{r['name']}] (sem estatísticas — região vazia?)")
            continue
        it = int(it)
        print(f"[{r['name']}]")
        print(f"  Block RThroughput : {field(L, 'Block RThroughput')} ciclos/iter")
        print(f"  ciclos/iter (sim) : {int(cyc) / it:.2f}")
        print(f"  IPC               : {field(L, 'IPC')}")
        print(f"  uOps/iter         : {int(uops) / it:.2f}   instr/iter: {int(ninst) // it}")
        top = [p for p in ports(L) if p[1] > 0][:3]
        print("  portas + pressão  : " + ", ".join(f"{n} {v:.2f}" for n, v in top))
        b = bottleneck(L)
        if b:
            print("  gargalos          : " + "; ".join(b))
        mn = mnemonics(L)
        print("  mnemônicos        : " + " ".join(f"{k}×{v}" for k, v in sorted(mn.items())))
    dup = [n for n, k in names.items() if k > 1]
    if dup:
        print("AVISO: região repetida (unroll/inline?): " + ", ".join(dup)
              + " — use -r NOME e confira o .s", file=sys.stderr)
    return 0


def main(argv):
    cmds = {"list": (cmd_list, 1), "keep": (cmd_keep, 2),
            "extract": (cmd_extract, 2), "summary": (cmd_summary, 1)}
    if len(argv) < 2 or argv[1] not in cmds or len(argv) - 2 != cmds[argv[1]][1]:
        print(__doc__, file=sys.stderr)
        return 64
    fn, _ = cmds[argv[1]]
    return fn(*argv[2:])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
