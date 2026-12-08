#include "impls.h"

#include <string.h>

static const aead_impl *find_in(const aead_impl *const *tab, const char *name)
{
    for (; *tab; tab++)
        if (strcmp((*tab)->name, name) == 0)
            return *tab;
    return NULL;
}

const aead_impl *impl_find(const char *name)
{
    const aead_impl *impl;
    if ((impl = find_in(aead_versions, name)) || (impl = find_in(aead_baselines, name)))
        return impl;

    if (strncmp(name, "mut-", 4) == 0) {
        const char *colon = strchr(name, ':');
        char kind[32];
        size_t n = colon ? (size_t)(colon - (name + 4)) : 0;
        if (!colon || n == 0 || n >= sizeof kind)
            return NULL;
        memcpy(kind, name + 4, n);
        kind[n] = '\0';
        const aead_impl *base = impl_find(colon + 1);
        return base ? mutant_make(kind, base) : NULL;
    }
    return NULL;
}

static void list_tab(FILE *f, const char *title, const aead_impl *const *tab)
{
    fprintf(f, "%s:\n", title);
    if (!*tab)
        fprintf(f, "  (none)\n");
    for (; *tab; tab++)
        fprintf(f, "  %-24s %s%s\n", (*tab)->name, (*tab)->desc,
                impl_supported(*tab) ? "" : "  [not supported on this CPU]");
}

void impl_list(FILE *f)
{
    list_tab(f, "versions", aead_versions);
    list_tab(f, "baselines", aead_baselines);
    fprintf(f, "mutants (mut-<kind>:<base>):\n ");
    for (const char *const *k = mutant_kinds; *k; k++)
        fprintf(f, " %s", *k);
    fputc('\n', f);
}
