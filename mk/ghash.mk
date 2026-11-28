# Teste do GHASH (tests/ghash/).
#   make ghash            ghash_ref contra o OpenSSL e os vetores do artigo;
#                         hooks ghash contra ghash_ref
#   make ghash-selftest   variantes quebradas de ghash_ref têm de ser reprovadas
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
