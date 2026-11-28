/* Teste do mca.sh -r: duas regiões escalares (código portátil, sem ISA). */
#include <stddef.h>
#include <stdint.h>

#include "mca_markers.h"

uint64_t two_regions(const uint64_t *a, size_t n)
{
    uint64_t x = 0, y = 1;
    for (size_t i = 0; i < n; i++) {
        MCA_BEGIN("mix");
        x ^= a[i] + (x << 7);
        MCA_END("mix");
    }
    for (size_t i = 0; i < n; i++) {
        MCA_BEGIN("mul");
        y *= a[i] | 1;
        MCA_END("mul");
    }
    return x ^ y;
}
