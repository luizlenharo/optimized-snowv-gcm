# SNOW-V-GCM: aggregated GHASH and single-pass VPCLMULQDQ

Implementation and performance analysis of **SNOW-V-GCM**, the AEAD mode of the
SNOW-V stream cipher, on x86-64. Course project for MC938/MO422 — Cryptographic
Algorithms (Instituto de Computação, Unicamp).

SNOW-V is a 256-bit stream cipher designed for software implementations in 5G.
Its authors report that SNOW-V-GCM loses much of the cipher's speed to GHASH.
This project implements four versions of SNOW-V-GCM in C with intrinsics, from a
portable reference up to a single-pass version that fuses keystream generation
with an aggregated GHASH using 256-bit VPCLMULQDQ. Every version is checked
against known-answer vectors and against the reference, then benchmarked against
OpenSSL's AES-256-GCM and ChaCha20-Poly1305.

The full write-up (in Portuguese, with an English abstract) is in
[`report/relatorio.pdf`](report/relatorio.pdf).

## Versions

| Version | Description | Required CPU features |
|---|---|---|
| `v0` | Portable C reference, a direct translation of Appendix D of the SNOW-V paper. Correctness oracle for the other versions. Not constant time. | none |
| `v1` | Reproduces the paper: SNOW-V with AES-NI/AVX2 (Appendix E) plus a plain PCLMULQDQ GHASH, in two passes (encrypt everything, then authenticate). One multiply and one reduction per block. | AES-NI, PCLMUL, AVX2 |
| `v2` | `v1` with an aggregated GHASH: per-packet powers H¹..H⁸, Karatsuba (3 PCLMULQDQ per product), one reduction every 8 blocks. | AES-NI, PCLMUL, AVX2 |
| `v3` | Single pass: keystream and GHASH fused in groups of 8 blocks, 256-bit VPCLMULQDQ GHASH, software-pipelined (stitched) with keystream generation. | AES-NI, PCLMUL, AVX2, VPCLMULQDQ |

Baselines (through OpenSSL's libcrypto): `ossl-aes256gcm` and
`ossl-chacha20poly1305`.

The harnesses check the CPU at runtime and skip any implementation whose
required features are missing.

## Results

Intel Core Ultra 5 125H (P-core, locked at 2.5 GHz), gcc 16.2.1 `-O2`,
OpenSSL 3.6.5. Cycles per byte (cpb) for `seal` (encrypt + tag), measured with
the PMU core-cycle counter; median of 5 runs × 1001 samples. Lower is better.

| Implementation | 64 B | 256 B | 1024 B | 16384 B |
|---|---|---|---|---|
| v0 | 264.73 | 174.26 | 151.25 | 144.23 |
| v1 | 5.77 | 3.08 | 2.58 | 2.36 |
| v2 | 6.09 | 2.65 | 1.40 | 0.99 |
| v3 | **5.82** | 2.37 | 1.18 | 0.79 |
| AES-256-GCM (OpenSSL) | 6.19 | **1.96** | **0.99** | **0.64** |
| ChaCha20-Poly1305 (OpenSSL) | 15.17 | 5.87 | 2.43 | 1.72 |
| SNOW-V keystream only | 3.61 | 1.36 | 0.79 | 0.62 |

Key findings:

- `v3` is about 3× faster than the paper-style `v1` on 16 KB messages and
  keeps 78% of the raw SNOW-V keystream throughput (the paper's SNOW-V-GCM
  kept 67%).
- `v3` still trails AES-256-GCM above 64 B. On this CPU the SNOW-V keystream
  itself (0.62 cpb) is slower than OpenSSL's AES-256-CTR (0.50 cpb). The
  keystream is bound by vector execution ports. A per-packet fixed cost of
  about 400 cycles also hurts short messages.

Full tables (seal, open, keystream, Gbps, IPC, fixed cost, gcc `-O3` and
clang builds, `perf stat` port usage) are in
[`results/ANALISE.md`](results/ANALISE.md) and
[`results/campaign-20261121-160231/report/report.md`](results/campaign-20261121-160231/report/report.md).

## Requirements

- Linux on x86-64. `v3` needs a CPU with VPCLMULQDQ (e.g. Ice Lake, Alder Lake
  or newer, Zen 3+).
- gcc or clang with C11 (`-std=gnu11`) and GNU Make.
- OpenSSL development headers and libcrypto (baselines and test vectors).
- Optional:
  - Python 3 with matplotlib in `.venv/` for reports and figures.
  - `llvm-mca` and [uiCA](https://github.com/andreas-abel/uiCA) (cloned into
    `uiCA/`) for static analysis.
  - `perf` for hardware counters.
  - `latexmk` for the report.

## Building and testing

```sh
make              # build/libsnowv.a and all binaries
make test         # correctness tests for every registered version
make selftest     # prove the test harnesses reject every mutant
make clean
```

`make test` runs three suites:

| Target | What it checks |
|---|---|
| `make kat` | Known-answer vectors from Appendix C of the SNOW-V paper (`tests/vectors/snowv_appendix_c.txt`). |
| `make ghash` | The reference GHASH against OpenSSL and the paper's vectors; each version's GHASH hook against the reference. |
| `make diff` | Differential test of `v1`..`v3` against `v0` on random inputs. |

`make selftest` runs the harnesses against deliberately broken
implementations (`support/mutants.c`) and fails unless every mutant is caught.
A suite with nothing to test exits with status 77 and reports `SKIP`.

To build with another compiler: `make CC=clang`.

## Benchmarking

```sh
make bench        # scripts/run_bench.sh -> results/bench-<date>.csv
make breakdown    # per-packet fixed cost -> results/breakdown-<date>.csv
scripts/run_campaign.sh -R 5   # full campaign -> results/campaign-<date>/
```

The full campaign runs these steps:

1. Builds the project and runs the tests.
2. Builds alternative gcc `-O3` and clang `-O2` variants.
3. Benchmarks every implementation at 64 B to 16 KB for R runs.
4. Measures the per-packet fixed cost.
5. Collects `perf stat` port counters.
6. Generates tables and figures with `analysis/report.py`.

The benchmark pins itself to one CPU (`BENCH_CPU`, default 3). For stable
results, keep its SMT sibling idle.

`scripts/bench_env.sh` reports the frequency setup and changes nothing. It
prints the root commands to lock the frequency and to restore it. cpb values
are valid either way, because they come from core cycles. Gbps values depend
on the frequency.

## Static analysis and report

```sh
make mca-demo     # llvm-mca on the demo kernel (gcc and clang)
analysis/mca.sh -c gcc -x vaesenc,vpclmulqdq versions/v3/snowv_gcm_v3.c
make docs         # regenerate report/numeros.tex and figures, build the PDF
```

The hot loops carry `MCA_BEGIN`/`MCA_END` markers. They expand to nothing
unless built with `-DMCA_MARKERS`. See [`analysis/README.md`](analysis/README.md).

Every number in the report comes from `report/numeros.tex`, which
`analysis/texnums.py` generates from a campaign directory. None is typed by
hand.

## Repository layout

```
include/snowv_gcm.h   common API contract (aead_impl descriptor)
src/                  implementation registry, CPU feature detection, OpenSSL baselines
versions/v0..v3/      the four SNOW-V-GCM versions
versions/common/      shared AVX2 SNOW-V core and CLMUL GHASH pieces
support/              test utilities and mutant implementations
tests/                KAT, GHASH and differential tests, test vectors
bench/                cycle-accurate benchmark and fixed-cost breakdown
analysis/             llvm-mca/uiCA/perf wrappers, report and plot scripts
scripts/              benchmark and campaign drivers
results/              measurement campaigns and analysis
report/               LaTeX report (SBC template)
mk/                   per-component Makefile fragments
```

## API

Every implementation exposes the same `aead_impl` descriptor
(`include/snowv_gcm.h`): one call per packet, with no context. Keys are
32 bytes, IVs are 16 bytes and tags are 16 bytes. In-place operation is allowed
only with identical pointers. `decrypt` compares the tag in constant time. On
failure it zeroes the plaintext and returns -1.

To add a version:

1. Create `versions/vN/` exporting `const aead_impl impl_vN`.
2. Register it in `src/registry.c`.
3. List its sources and ISA flags in `mk/versions.mk`.

The tests and the benchmark pick it up automatically.

## Security note

This is research and teaching code. Only the tag comparison is constant
time. `v0` uses table S-boxes and data-dependent branches, as in the paper. Do
not use this code to protect real data.

## References

- P. Ekdahl, T. Johansson, A. Maximov, J. Yang. *A new SNOW stream cipher
  called SNOW-V*. IACR Transactions on Symmetric Cryptology, 2019(3).
- S. Gueron, M. Kounavis. *Intel Carry-Less Multiplication Instruction and its
  Usage for Computing the GCM Mode*. Intel white paper.
- NIST SP 800-38D. *Recommendation for Block Cipher Modes of Operation:
  Galois/Counter Mode (GCM) and GMAC*.

## Author

Luiz Felipe Lenharo — MC938/MO422, Prof. Julio López, Unicamp.
