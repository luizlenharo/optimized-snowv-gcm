ifeq ($(origin CC),default)
CC := gcc
endif
CFLAGS   ?= -O2 -g -Wall -Wextra -std=gnu11
CPPFLAGS += -Iinclude -Isupport
LDLIBS   += -lcrypto

BUILD := build
LIB   := $(BUILD)/libsnowv.a

LINK = $(CC) $(CFLAGS) $(LDFLAGS) $(filter %.o,$^) $(filter %.a,$^) $(LDLIBS) -o $@

CORE_SRCS := src/registry.c src/cpu.c src/baselines/ossl.c \
             support/util.c support/impls.c support/mutants.c

VERSION_SRCS     :=
BINS             :=
TEST_TARGETS     :=
SELFTEST_TARGETS :=

.PHONY: all test selftest clean
all:

ANALYSIS_DIR   := analysis
ANALYSIS_OUT   := $(BUILD)/analysis
ANALYSIS_DEMO  := $(ANALYSIS_DIR)/demo_kernel.c
ANALYSIS_EXPECT := vaesenc,vpclmulqdq,vmovdqu

.PHONY: mca-demo analysis-selftest
SELFTEST_TARGETS += analysis-selftest

mca-demo:
	$(ANALYSIS_DIR)/mca.sh -c clang -x $(ANALYSIS_EXPECT) $(ANALYSIS_DEMO)
	$(ANALYSIS_DIR)/mca.sh -c gcc   -x $(ANALYSIS_EXPECT) $(ANALYSIS_DEMO)

analysis-selftest: mca-demo
	@set -e; for cc in clang gcc; do \
	  r=$(ANALYSIS_OUT)/demo_kernel-$$cc-alderlake.txt; \
	  test -s $$r || { echo "FAIL: $$r missing"; exit 1; }; \
	  grep -q '^Block RThroughput:' $$r || { echo "FAIL: no throughput in $$r"; exit 1; }; \
	  grep -q 'CAVEAT' $$r || { echo "FAIL: no caveat in $$r"; exit 1; }; \
	done; echo "ok: llvm-mca reports (clang, gcc)"
	@set -e; $(ANALYSIS_DIR)/mca.sh -c gcc -r mul -x imul -- $(ANALYSIS_DIR)/testdata/two_regions.c >/dev/null; \
	  n=$$(grep -c '^\[[0-9]*\] Code Region' $(ANALYSIS_OUT)/two_regions-gcc-alderlake-mul.txt); \
	  test "$$n" -eq 1 || { echo "FAIL: -r mul gave $$n regions"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/mca.sh -r mix -x vaesenc -- $(ANALYSIS_DIR)/testdata/two_regions.c >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -ne 0 || { echo "FAIL: -x did not detect a missing mnemonic"; exit 1; }; \
	  echo "ok: mca.sh -r (1 region of 2) and negative -x"
	@set -e; $(ANALYSIS_DIR)/plot.py --table $(ANALYSIS_DIR)/testdata/synthetic_bench.csv; \
	  $(ANALYSIS_DIR)/plot.py --markdown --op keystream $(ANALYSIS_DIR)/testdata/synthetic_bench.csv 2>/dev/null | grep -q '^| v3 |'; \
	  w=$$($(ANALYSIS_DIR)/plot.py $(ANALYSIS_DIR)/testdata/synthetic_tsc.csv 2>&1 >/dev/null | grep -c WARNING); \
	  test "$$w" -ge 3 || { echo "FAIL: metadata warnings ($$w)"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/plot.py $(ANALYSIS_DIR)/testdata/bad_header.csv >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -eq 1 || { echo "FAIL: invalid header accepted (rc=$$rc)"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/plot.py --plot $(ANALYSIS_OUT)/selftest.png $(ANALYSIS_DIR)/testdata/synthetic_bench.csv >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -eq 0 -o $$rc -eq 2 || { echo "FAIL: plot.py --plot rc=$$rc"; exit 1; }; \
	  echo "ok: plot.py (table, markdown, warnings, invalid header, --plot rc=$$rc)"
	@set -e; $(ANALYSIS_DIR)/uica.sh -E $(ANALYSIS_DEMO); \
	  o=$(ANALYSIS_OUT)/demo_kernel-clang-demo.uica; \
	  test -s $$o.o && grep -q vaesenc $$o.dis && grep -q vpclmul $$o.dis \
	    || { echo "FAIL: region extraction/assembly"; exit 1; }; \
	  rc=0; $(ANALYSIS_DIR)/uica.sh $(ANALYSIS_DEMO) >/dev/null 2>&1 || rc=$$?; \
	  test $$rc -eq 2 -o $$rc -eq 0 || { echo "FAIL: uica.sh rc=$$rc"; exit 1; }; \
	  echo "ok: uica.sh extraction+assembly; uiCA rc=$$rc (2 = not installed)"
	@set -e; rc=0; $(ANALYSIS_DIR)/perfstat.sh -r 1 -- true >/dev/null 2>&1 || rc=$$?; \
	  if command -v perf >/dev/null; then want=0; else want=2; fi; \
	  test $$rc -eq $$want || { echo "FAIL: perfstat.sh rc=$$rc (expected $$want)"; exit 1; }; \
	  echo "ok: perfstat.sh rc=$$rc (2 = perf not installed)"
	@echo "analysis-selftest: OK"

BENCH_OBJS := $(BUILD)/bench-obj/bench.o $(BUILD)/bench-obj/cycles.o

BINS             += $(BUILD)/bench
SELFTEST_TARGETS += bench-selftest

$(BUILD)/bench-obj/%.o: bench/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/bench-obj/bench.o: CPPFLAGS += -DBENCH_CFLAGS='"$(CFLAGS)"'

$(BUILD)/bench: LDLIBS += -lm
$(BUILD)/bench: $(BENCH_OBJS) $(LIB)
	$(LINK)

BENCH_SELFTEST_CSV := $(BUILD)/bench-selftest.csv

.PHONY: bench bench-selftest
bench: $(BUILD)/bench
	scripts/run_bench.sh

bench-selftest: $(BUILD)/bench
	$(BUILD)/bench --check-counter
	$(BUILD)/bench --impl ossl-aes256gcm --sizes 64,1024 --samples 51 --warmup-ms 20 \
	    --out $(BENCH_SELFTEST_CSV)
	python3 bench/check_csv.py $(BENCH_SELFTEST_CSV)
	@echo "bench-selftest: ok"

BD_OBJS := $(BUILD)/bench-obj/breakdown.o $(BUILD)/bench-obj/bd_v2.o \
           $(BUILD)/bench-obj/bd_v3.o $(BUILD)/bench-obj/cycles.o

BINS += $(BUILD)/breakdown

$(BUILD)/bench-obj/breakdown.o: CPPFLAGS += -DBENCH_CFLAGS='"$(CFLAGS)"'
$(BUILD)/bench-obj/bd_v2.o: CFLAGS += -maes -mpclmul -mavx2
$(BUILD)/bench-obj/bd_v3.o: CFLAGS += -maes -mpclmul -mavx2 -mvpclmulqdq

$(BUILD)/breakdown: LDLIBS += -lm
$(BUILD)/breakdown: $(BD_OBJS) $(LIB)
	$(LINK)

.PHONY: breakdown
breakdown: $(BUILD)/breakdown
	@mkdir -p results
	$(BUILD)/breakdown --out results/breakdown-$$(date +%Y%m%d-%H%M%S).csv

BINS             += $(BUILD)/difftest
TEST_TARGETS     += diff
SELFTEST_TARGETS += diff-selftest

.PHONY: diff diff-selftest

$(BUILD)/difftest: $(BUILD)/tests/diff/difftest.o $(LIB)
	$(LINK)

diff: $(BUILD)/difftest
	@$(BUILD)/difftest; rc=$$?; \
	if [ $$rc -eq 77 ]; then echo "diff: SKIP"; else exit $$rc; fi

diff-selftest: $(BUILD)/difftest
	@$(BUILD)/difftest --selftest

CAMPAIGN ?= results/campaign-20261121-160231
PY       ?= .venv/bin/python
DOC_FIGS := cpb-seal cpb-seal-fast fixed-cost compilers

.PHONY: docs docs-clean report/numbers.tex
docs: report/numbers.tex
	$(PY) analysis/report.py $(CAMPAIGN) >/dev/null
	cp $(foreach f,$(DOC_FIGS),$(CAMPAIGN)/report/$(f).pdf) report/fig/
	cd report && latexmk -pdf -interaction=nonstopmode paper.tex

report/numbers.tex:
	$(PY) analysis/texnums.py $(CAMPAIGN) > $@

docs-clean:
	cd report && latexmk -c paper.tex

BINS             += $(BUILD)/ghashtest
TEST_TARGETS     += ghash
SELFTEST_TARGETS += ghash-selftest

.PHONY: ghash ghash-selftest

$(BUILD)/ghashtest: $(BUILD)/tests/ghash/ghashtest.o $(BUILD)/tests/ghash/ghash_ref.o \
                    $(BUILD)/tests/ghash/paper_vec.o $(LIB)
	$(LINK)

ghash: $(BUILD)/ghashtest
	@$(BUILD)/ghashtest

ghash-selftest: $(BUILD)/ghashtest
	@$(BUILD)/ghashtest --selftest

KAT_BASELINE := $(BUILD)/kat_baseline.txt

BINS             += $(BUILD)/kat $(BUILD)/kat_gen
TEST_TARGETS     += kat
SELFTEST_TARGETS += kat-selftest

.PHONY: kat kat-selftest

$(BUILD)/kat: $(BUILD)/tests/kat/kat.o $(BUILD)/tests/kat/vecfile.o \
             $(BUILD)/tests/ghash/ghash_ref.o $(LIB)
	$(LINK)

$(BUILD)/kat_gen: $(BUILD)/tests/kat/gen_vectors.o $(LIB)
	$(LINK)

$(KAT_BASELINE): $(BUILD)/kat_gen
	$(BUILD)/kat_gen > $@.tmp && mv $@.tmp $@

kat: $(BUILD)/kat
	@$(BUILD)/kat; r=$$?; \
	if [ $$r -eq 77 ]; then echo "kat: SKIP (nothing to test)"; exit 0; fi; \
	if [ $$r -ne 0 ]; then echo "kat: FAILED (exit $$r)"; fi; exit $$r

kat-selftest: $(BUILD)/kat $(KAT_BASELINE)
	@sh tests/kat/selftest.sh $(BUILD)

VERSION_SRCS += versions/v0/snowv_gcm_v0.c
VERSION_SRCS += versions/v1/snowv_gcm_v1.c
$(BUILD)/versions/v1/%.o: CFLAGS += -maes -mpclmul -mavx2
VERSION_SRCS += versions/v2/snowv_gcm_v2.c
$(BUILD)/versions/v2/%.o: CFLAGS += -maes -mpclmul -mavx2
VERSION_SRCS += versions/v3/snowv_gcm_v3.c
$(BUILD)/versions/v3/%.o: CFLAGS += -maes -mpclmul -mavx2 -mvpclmulqdq

LIB_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CORE_SRCS) $(VERSION_SRCS))

all: $(LIB) $(BINS)

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

test: $(TEST_TARGETS)
selftest: $(SELFTEST_TARGETS)

clean:
	rm -rf $(BUILD)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
