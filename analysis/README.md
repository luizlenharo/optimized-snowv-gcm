# analysis/ — microarchitecture analysis and plots

Tools to explain the gains and limits of each version (v0..v3): llvm-mca and
uiCA (static analysis of the hot loop), `perf stat` (hardware counters) and
`plot.py` (cpb and Gbps vs size). Nothing here depends on the library;
`demo_kernel.c` lets you test everything before any version exists.

```
make mca-demo           # llvm-mca on the demo loop (clang and gcc)
make analysis-selftest  # tests the pipeline (included in `make selftest`)
```

## Marking the hot loop

```c
#include "mca_markers.h"
for (...) {              /* steady-state loop */
    MCA_BEGIN("v3_main");
    ...                  /* body: 128/256 B per iteration */
    MCA_END("v3_main");
}
```

The markers only exist with `-DMCA_MARKERS` (mca.sh passes this flag); in
normal and benchmark builds they disappear. Put them around the **loop
body**, not around the whole function. They are not a barrier for ordinary
instructions: check the region in the `.s` (mca.sh lists the mnemonics;
`-x` fails if an expected mnemonic is missing).

## mca.sh — llvm-mca

```
analysis/mca.sh [-c gcc|clang] [-m CPU] [-r REGION] [-x MNEM,...] [-- CFLAGS...] FILE.c
analysis/mca.sh -c gcc -x vaesenc,vpclmulqdq versions/v3/snowv_gcm_v3.c
analysis/mca.sh -- -maes -mpclmul -mavx2 versions/v1/snowv_gcm_v1.c   # v1 flags
analysis/mca.sh -- versions/v0/snowv_gcm_v0.c                         # no ISA flags
```

The script compiles with `-O2 -DMCA_MARKERS` and the ISA flags. The default
is `-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq`; whatever comes after `--`
replaces this default. Then it runs `llvm-mca -timeline -bottleneck-analysis
-resource-pressure`. It writes `build/analysis/<file>-<cc>-<cpu>[-<region>].s`
(exactly what llvm-mca read) and `.txt` (report with a header). On screen,
it prints per region: Block RThroughput, simulated cycles per iteration,
IPC, uOps per iteration, the 3 most loaded ports, the bottlenecks and the
mnemonics. Both gcc and clang work. gcc output with `-g` contains
`.loc ... view`, which llvm-mca rejects, so the script removes `.loc` and
`.file N`.

## uica.sh — uiCA

```
analysis/uica.sh [-c gcc|clang] [-r REGION] [-a ARCH] [-E] [-- CFLAGS...] FILE.c|FILE.s
analysis/uica.sh analysis/demo_kernel.c   # uses uiCA/uiCA.py at the root, or $UICA
```

The script extracts the region body (same markers) and assembles it with
`as` into a `.o`, producing `build/analysis/*.uica.{s,o,dis}`. Then it runs
`uiCA.py file.o -arch TGL`. With `-E`, it only extracts and assembles.
Without `$UICA` (or `uiCA/uiCA.py` at the root), the script shows how to
install uiCA and exits with 2. The campaign's `static/uica-*.txt` files were
produced this way.

## perfstat.sh — perf stat

```
analysis/perfstat.sh [-C CPU] [-r N] [-e EVENTS] [-o FILE] -- CMD [ARGS...]
```

Pins the command to CPU 3 (a P-core) with `taskset`. SMT siblings on this
machine: (0,5) (1,2) (3,4) (6,7); keep the sibling idle. It measures cycles,
instructions, branch-misses, `uops_issued.any` and `uops_dispatched.port_*`,
as `cpu_core/EV/` on the hybrid kernel. The events carry `:u` because
`perf_event_paranoid` is 2. Each event is tested first and unknown ones are
dropped. The port names are Golden Cove's and have not been checked on
Redwood Cove. Without `perf`, the script exits with 2. The benchmark already
reads cycles and instructions by itself (`perf_event_open`), so cpb and IPC
do not depend on this script.

## plot.py — table and plot

```
analysis/plot.py [--op seal|open|keystream] [--aadlen N] [--table|--markdown|--plot OUT.png|OUT.pdf] CSV...
analysis/plot.py --markdown results/*.csv
.venv/bin/python analysis/plot.py --plot fig/cpb.pdf results/*.csv   # also produces fig/cpb-gbps.pdf
```

The script strictly validates the benchmark CSV header and warns if the
metadata point to a measurement unfit for publication: `governor` other than
performance, `no_turbo` equal to 0 or `cycles_source` equal to tsc. The
table uses only the stdlib. The plot needs matplotlib and shows cpb vs size
(log2 axis, from 64 to 16384) with a p10–p90 band, plus a second Gbps plot.
`testdata/synthetic_*.csv` contain **fake numbers**, for testing only.

## Caveats

- **No Redwood Cove model.** Neither llvm-mca nor uiCA models the P-core of
  the Core Ultra 5 125H. For llvm-mca, alderlake (Golden Cove) is used; for
  uiCA, which has no Golden Cove, TGL (Willow Cove) is used. In LLVM 23,
  `-mcpu=meteorlake` uses the same model as alderlake (the output is
  identical). Real differences between the cores do not show up, so the
  numbers are indicative. For real measurements, use perf and the benchmark.
- **Turbo and governor.** For publication-grade measurements, use
  `governor=performance` and `no_turbo=1`. Core cycles depend little on the
  frequency; ns and Gbps depend on it a lot.
- **Installing the tools:**
  - perf: `sudo pacman -S perf`
  - uiCA: `git clone https://github.com/andreas-abel/uiCA.git ~/src/uiCA && cd ~/src/uiCA && ./setup.sh`,
    then `export UICA=~/src/uiCA/uiCA.py`
  - matplotlib: `python -m venv .venv && .venv/bin/pip install matplotlib`
