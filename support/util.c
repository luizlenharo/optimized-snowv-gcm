#include "util.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int nibble(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

long hex_decode(const char *hex, uint8_t *out, size_t max)
{
    size_t n = 0;
    int hi = -1;
    for (const char *p = hex; *p; p++) {
        if (isspace((unsigned char)*p))
            continue;
        /* "0x" só é aceito como prefixo do texto inteiro. */
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && n == 0 && hi < 0) {
            p++;
            continue;
        }
        int v = nibble((unsigned char)*p);
        if (v < 0)
            return -1;
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= max)
                return -1;
            out[n++] = (uint8_t)(hi << 4 | v);
            hi = -1;
        }
    }
    return hi < 0 ? (long)n : -1;
}

void hex_print(FILE *f, const char *label, const uint8_t *buf, size_t len)
{
    fprintf(f, "%s: ", label);
    for (size_t i = 0; i < len; i++)
        fprintf(f, "%02x", buf[i]);
    fputc('\n', f);
}

void hex_diff(FILE *f, const char *label, const uint8_t *got,
              const uint8_t *want, size_t len)
{
    size_t i = 0;
    while (i < len && got[i] == want[i])
        i++;
    fprintf(f, "%s: primeiro byte diferente em %zu de %zu\n", label, i, len);
    hex_print(f, "  got ", got, len);
    hex_print(f, "  want", want, len);
}

static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

static uint64_t splitmix64(uint64_t *x)
{
    uint64_t z = (*x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

void rng_seed(rng_t *r, uint64_t seed)
{
    for (int i = 0; i < 4; i++)
        r->s[i] = splitmix64(&seed);
}

uint64_t rng_u64(rng_t *r)
{
    uint64_t *s = r->s;
    uint64_t res = rotl(s[1] * 5, 7) * 9, t = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl(s[3], 45);
    return res;
}

uint64_t rng_below(rng_t *r, uint64_t n)
{
    if (n == 0)
        return 0;
    uint64_t lim = -n % n, x;   /* rejeita para evitar viés de módulo */
    do
        x = rng_u64(r);
    while (x < lim);
    return x % n;
}

void rng_bytes(rng_t *r, uint8_t *out, size_t len)
{
    while (len >= 8) {
        uint64_t x = rng_u64(r);
        memcpy(out, &x, 8);
        out += 8;
        len -= 8;
    }
    if (len) {
        uint64_t x = rng_u64(r);
        memcpy(out, &x, len);
    }
}

uint64_t seed_from_env(void)
{
    const char *s = getenv("SEED");
    if (s && *s)
        return strtoull(s, NULL, 0);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000000007ULL ^ (uint64_t)ts.tv_nsec;
}
