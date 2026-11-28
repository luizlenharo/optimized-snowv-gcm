# Teste diferencial (tests/diff/difftest.c).
#   make diff            versões registradas contra v0 (SKIP se não houver)
#   make diff-selftest   baselines passam contra si mesmas, mutantes reprovam
BINS             += $(BUILD)/difftest
TEST_TARGETS     += diff
SELFTEST_TARGETS += diff-selftest

.PHONY: diff diff-selftest

$(BUILD)/difftest: $(BUILD)/tests/diff/difftest.o $(LIB)
	$(LINK)

# 77 = nada a comparar: avisa e não falha o make.
diff: $(BUILD)/difftest
	@$(BUILD)/difftest; rc=$$?; \
	if [ $$rc -eq 77 ]; then echo "diff: SKIP"; else exit $$rc; fi

diff-selftest: $(BUILD)/difftest
	@$(BUILD)/difftest --selftest
