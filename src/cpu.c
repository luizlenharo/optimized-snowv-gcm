#include <cpuid.h>

#include "snowv_gcm.h"

static unsigned long long xgetbv0(void)
{
    unsigned lo, hi;
    __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return ((unsigned long long)hi << 32) | lo;
}

unsigned cpu_features(void)
{
    static unsigned cached = ~0u;
    if (cached != ~0u)
        return cached;

    unsigned a, b, c, d, f = 0;
    if (__get_cpuid(1, &a, &b, &c, &d)) {
        if (c & bit_AES)
            f |= FEAT_AESNI;
        if (c & bit_PCLMUL)
            f |= FEAT_PCLMUL;
        /* AVX2/VAES/VPCLMULQDQ só valem se o SO salva os registradores YMM. */
        int ymm_ok = (c & bit_OSXSAVE) && (xgetbv0() & 0x6) == 0x6;
        if (ymm_ok && __get_cpuid_count(7, 0, &a, &b, &c, &d)) {
            if (b & bit_AVX2)
                f |= FEAT_AVX2;
            if (c & bit_VAES)
                f |= FEAT_VAES;
            if (c & bit_VPCLMULQDQ)
                f |= FEAT_VPCLMUL;
        }
    }
    cached = f;
    return f;
}

int impl_supported(const aead_impl *impl)
{
    return (cpu_features() & impl->features) == impl->features;
}
