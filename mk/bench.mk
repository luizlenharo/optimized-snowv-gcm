# Benchmark (bench/). Ver bench/bench.c e scripts/run_bench.sh.
#
#   make bench           compila e roda scripts/run_bench.sh (results/bench-<data>.csv)
#   make bench-selftest  autoverificação do contador + mini-execução com CSV conferido
#
# Os objetos ficam em build/bench-obj/ e não em build/bench/ (onde a regra
# padrão os poria), porque build/bench é o próprio binário.

BENCH_OBJS := $(BUILD)/bench-obj/bench.o $(BUILD)/bench-obj/cycles.o

BINS             += $(BUILD)/bench
SELFTEST_TARGETS += bench-selftest

$(BUILD)/bench-obj/%.o: bench/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

# Flags do próprio bench gravadas nos metadados do CSV.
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
