# KAT: vetores conhecidos (Apêndice C do artigo do SNOW-V) contra as versões.
#
#   make kat            roda build/kat com os padrões (todas as versões,
#                       tests/vectors/snowv_appendix_c.txt); saída 77 = SKIP
#   make kat-selftest   prova que o KAT reprova arquivo vazio, erro de sintaxe
#                       e todos os mutantes, com vetores gerados pelo OpenSSL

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
	if [ $$r -eq 77 ]; then echo "kat: SKIP (nada a testar)"; exit 0; fi; \
	if [ $$r -ne 0 ]; then echo "kat: FALHOU (saída $$r)"; fi; exit $$r

kat-selftest: $(BUILD)/kat $(KAT_BASELINE)
	@sh tests/kat/selftest.sh $(BUILD)
