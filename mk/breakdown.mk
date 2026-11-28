# Microbench do custo fixo por pacote (bench/breakdown.c, objetivo 5).
#
#   make breakdown    compila e roda build/breakdown (results/breakdown-<data>.csv)
#
# bd_v2.c e bd_v3.c incluem o .c da versão inteiro; compilam com as mesmas
# flags de ISA de mk/versions.mk para medir o mesmo código.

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
