#ifndef SUPPORT_IMPLS_H
#define SUPPORT_IMPLS_H

#include <stdio.h>

#include "snowv_gcm.h"

const aead_impl *impl_find(const char *name);

void impl_list(FILE *f);

extern const char *const mutant_kinds[];

const aead_impl *mutant_make(const char *kind, const aead_impl *base);

#endif
