/*
 * Resolução de implementações por nome, para os harnesses.
 *
 * Nomes aceitos:
 *   "v0", "v1", ...             versões registradas (aead_versions)
 *   "ossl-aes256gcm", ...       baselines (aead_baselines)
 *   "mut-<tipo>:<base>"         mutante construído sobre <base>
 *
 * Mutantes (support/mutants.c) são implementações erradas de propósito, para
 * provar que cada harness detecta a classe de erro correspondente:
 *   zeros      ct e tag todos zero
 *   tagflip    último byte da tag invertido
 *   partial    erra o último byte de ct só quando len % 16 != 0
 *   noaad      ignora o AAD (cifra e decifra com aadlen = 0)
 *   ivtrunc    zera os bytes 8..15 do IV antes de chamar a base
 *   acceptall  decrypt devolve 0 mesmo com tag errada
 *   ksflip     keystream com o byte 63 invertido (se len > 63)
 *
 * Limitação: um mutante de cada tipo por processo (a base fica num slot
 * global); resolver "mut-zeros:A" e depois "mut-zeros:B" faz os dois
 * apontarem para B.
 */
#ifndef SUPPORT_IMPLS_H
#define SUPPORT_IMPLS_H

#include <stdio.h>

#include "snowv_gcm.h"

/* NULL se o nome não existe. */
const aead_impl *impl_find(const char *name);

/* Lista versões, baselines e tipos de mutante (para --list). */
void impl_list(FILE *f);

/* Tipos de mutante, terminado em NULL (para os selftests iterarem). */
extern const char *const mutant_kinds[];

/* Constrói o mutante `kind` sobre `base`; NULL se `kind` não existe. */
const aead_impl *mutant_make(const char *kind, const aead_impl *base);

#endif
