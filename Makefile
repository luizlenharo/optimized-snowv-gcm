# Build do projeto SNOW-V-GCM.
#
# O núcleo (registry, baselines, utilidades de suporte e versões) vira
# build/libsnowv.a. Cada componente (testes, benchmark, scripts) mora num
# fragmento mk/<componente>.mk que acrescenta seus binários e alvos às
# variáveis abaixo; este arquivo não precisa mudar quando um componente entra.
#
# Alvos:
#   make            compila a biblioteca e todos os binários
#   make test       roda os testes de corretude das versões registradas
#   make selftest   prova que os harnesses reprovam todos os mutantes
#   make bench      roda o benchmark (ver mk/bench.mk)
#   make clean

ifeq ($(origin CC),default)
CC := gcc
endif
CFLAGS   ?= -O2 -g -Wall -Wextra -std=gnu11
CPPFLAGS += -Iinclude -Isupport
LDLIBS   += -lcrypto

BUILD := build
LIB   := $(BUILD)/libsnowv.a

# Receita de link para os fragmentos: objetos primeiro, a biblioteca no fim.
LINK = $(CC) $(CFLAGS) $(LDFLAGS) $(filter %.o,$^) $(filter %.a,$^) $(LDLIBS) -o $@

CORE_SRCS := src/registry.c src/cpu.c src/baselines/ossl.c \
             support/util.c support/impls.c support/mutants.c

# Os fragmentos acrescentam a estas variáveis.
VERSION_SRCS     :=
BINS             :=
TEST_TARGETS     :=
SELFTEST_TARGETS :=

.PHONY: all test selftest clean
all:

-include $(sort $(wildcard mk/*.mk))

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
