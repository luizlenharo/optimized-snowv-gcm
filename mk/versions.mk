# Fontes e flags das versões v0..v3. Ao adicionar uma versão, registre-a
# também em src/registry.c. Flags por versão via variável específica de alvo:
#
#   VERSION_SRCS += versions/v0/snowv_gcm_v0.c
#
#   VERSION_SRCS += versions/v1/snowv_gcm_v1.c
#   $(BUILD)/versions/v1/%.o: CFLAGS += -maes -mpclmul -mavx2
#
#   VERSION_SRCS += versions/v3/snowv_gcm_v3.c
#   $(BUILD)/versions/v3/%.o: CFLAGS += -maes -mavx2 -mvaes -mvpclmulqdq

VERSION_SRCS += versions/v0/snowv_gcm_v0.c
VERSION_SRCS += versions/v1/snowv_gcm_v1.c
$(BUILD)/versions/v1/%.o: CFLAGS += -maes -mpclmul -mavx2
VERSION_SRCS += versions/v2/snowv_gcm_v2.c
$(BUILD)/versions/v2/%.o: CFLAGS += -maes -mpclmul -mavx2
VERSION_SRCS += versions/v3/snowv_gcm_v3.c
$(BUILD)/versions/v3/%.o: CFLAGS += -maes -mpclmul -mavx2 -mvpclmulqdq
