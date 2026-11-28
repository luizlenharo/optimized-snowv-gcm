# Ferramentas de análise (analysis/): llvm-mca, uiCA, perf stat, gráficos.
# Não depende da biblioteca nem de outros componentes: roda mesmo sem
# nenhuma versão compilada.
#
#   make mca-demo           llvm-mca no laço de demonstração (clang e gcc)
#   make analysis-selftest  testa o pipeline (também roda em `make selftest`)

ANALYSIS_DIR   := analysis
ANALYSIS_OUT   := $(BUILD)/analysis
ANALYSIS_DEMO  := $(ANALYSIS_DIR)/demo_kernel.c
ANALYSIS_EXPECT := vaesenc,vpclmulqdq,vmovdqu

.PHONY: mca-demo analysis-selftest
SELFTEST_TARGETS += analysis-selftest

mca-demo:
	$(ANALYSIS_DIR)/mca.sh -c clang -x $(ANALYSIS_EXPECT) $(ANALYSIS_DEMO)
	$(ANALYSIS_DIR)/mca.sh -c gcc   -x $(ANALYSIS_EXPECT) $(ANALYSIS_DEMO)

# Ferramenta ausente => exit 2 é o esperado; se instalada, aceita 0.
analysis-selftest: mca-demo
	@set -e; for cc in clang gcc; do \
	  r=$(ANALYSIS_OUT)/demo_kernel-$$cc-alderlake.txt; \
	  test -s $$r || { echo "FALHA: $$r ausente"; exit 1; }; \
	  grep -q '^Block RThroughput:' $$r || { echo "FALHA: sem throughput em $$r"; exit 1; }; \
	  grep -q 'RESSALVA' $$r || { echo "FALHA: sem ressalva em $$r"; exit 1; }; \
	done; echo "ok: relatórios llvm-mca (clang, gcc)"
	@set -e; $(ANALYSIS_DIR)/mca.sh -c gcc -r mul -x imul -- $(ANALYSIS_DIR)/testdata/two_regions.c >/dev/null; \
	  n=$$(grep -c '^\[[0-9]*\] Code Region' $(ANALYSIS_OUT)/two_regions-gcc-alderlake-mul.txt); \
	  test "$$n" -eq 1 || { echo "FALHA: -r mul deu $$n regiões"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/mca.sh -r mix -x vaesenc -- $(ANALYSIS_DIR)/testdata/two_regions.c >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -ne 0 || { echo "FALHA: -x não detectou mnemônico ausente"; exit 1; }; \
	  echo "ok: mca.sh -r (1 região de 2) e -x negativo"
	@set -e; $(ANALYSIS_DIR)/plot.py --table $(ANALYSIS_DIR)/testdata/synthetic_bench.csv; \
	  $(ANALYSIS_DIR)/plot.py --markdown --op keystream $(ANALYSIS_DIR)/testdata/synthetic_bench.csv 2>/dev/null | grep -q '^| v3 |'; \
	  w=$$($(ANALYSIS_DIR)/plot.py $(ANALYSIS_DIR)/testdata/synthetic_tsc.csv 2>&1 >/dev/null | grep -c AVISO); \
	  test "$$w" -ge 3 || { echo "FALHA: avisos de metadados ($$w)"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/plot.py $(ANALYSIS_DIR)/testdata/bad_header.csv >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -eq 1 || { echo "FALHA: cabeçalho inválido aceito (rc=$$rc)"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/plot.py --plot $(ANALYSIS_OUT)/selftest.png $(ANALYSIS_DIR)/testdata/synthetic_bench.csv >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -eq 0 -o $$rc -eq 2 || { echo "FALHA: plot.py --plot rc=$$rc"; exit 1; }; \
	  echo "ok: plot.py (tabela, markdown, avisos, cabeçalho inválido, --plot rc=$$rc)"
	@set -e; $(ANALYSIS_DIR)/uica.sh -E $(ANALYSIS_DEMO); \
	  o=$(ANALYSIS_OUT)/demo_kernel-clang-demo.uica; \
	  test -s $$o.o && grep -q vaesenc $$o.dis && grep -q vpclmul $$o.dis \
	    || { echo "FALHA: extração/montagem da região"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/uica.sh $(ANALYSIS_DEMO) >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -eq 2 -o $$rc -eq 0 || { echo "FALHA: uica.sh rc=$$rc"; exit 1; }; \
	  echo "ok: uica.sh extração+montagem; uiCA rc=$$rc (2 = não instalado)"
	@set -e; rc=0; $(ANALYSIS_DIR)/perfstat.sh -r 1 -- true >/dev/null 2>&1 || rc=$$?; \
	  if command -v perf >/dev/null; then want=0; else want=2; fi; \
	  test $$rc -eq $$want || { echo "FALHA: perfstat.sh rc=$$rc (esperado $$want)"; exit 1; }; \
	  echo "ok: perfstat.sh rc=$$rc (2 = perf não instalado)"
	@echo "analysis-selftest: OK"
