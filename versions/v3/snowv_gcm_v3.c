/*
 * v3 — SNOW-V-GCM em passada única: keystream e GHASH fundidos, GHASH com
 * VPCLMULQDQ de 256 bits e stitching. O SNOW-V é o da v1
 * (versions/common/snowv_avx2.h) e o GHASH agregado é o da v2
 * (versions/common/ghash_clmul.h), que aqui cuida só do AAD que não fecha
 * grupo e do resto < 8 blocos.
 *
 * Passada única: os dados são lidos e escritos uma vez só, em grupos de 8
 * blocos (128 bytes). Em cada grupo saem 8 blocos de keystream e o grupo
 * entra no GHASH sem voltar à memória.
 *
 * GHASH de 256 bits: os 8 blocos de um grupo viram 4 registradores ymm com
 * 2 blocos cada, multiplicados pelas potências empacotadas aos pares
 *     [H^8 | H^7], [H^6 | H^5], [H^4 | H^3], [H^2 | H^1]
 * (lane 0 = bloco de endereço menor). Karatsuba de 256 bits: 3 VPCLMULQDQ
 * por par de blocos. No fim do grupo as duas lanes são somadas e passam
 * pela redução de 128 bits da v2 (uma por grupo).
 *
 * Stitching:
 *   - encrypt: o GHASH de um grupo depende do texto cifrado desse grupo,
 *     então o laço multiplica o grupo ANTERIOR enquanto gera o keystream do
 *     atual (pipeline de software de um estágio). As duas cadeias de
 *     dependência (estado do SNOW-V e Y do GHASH) ficam independentes dentro
 *     do laço e as instruções vêm intercaladas no fonte, um produto de
 *     256 bits a cada 2 blocos de keystream;
 *   - decrypt: o texto cifrado já está pronto, então GHASH e keystream do
 *     mesmo grupo são independentes. A tag só é conhecida no fim, então pt é
 *     escrito antes; na falha, os len bytes de pt são zerados (o contrato
 *     de include/snowv_gcm.h prevê isso). Com ct == pt, cada bloco é lido e
 *     multiplicado antes de ser sobrescrito.
 *
 * Potências: H^2..H^8 em árvore (H^4 = H^2·H^2, H^8 = H^4·H^4, ...),
 * profundidade 3 em vez das 7 multiplicações em série da v2.
 *
 * Não usa VAES: o SNOW-V faz 2 AESENC por bloco sobre R1 e R2, que mudam a
 * cada bloco; juntá-los num ymm pediria inserts entre lanes no caminho
 * crítico da FSM.
 */
#include <immintrin.h>
#include <string.h>

#include "snowv_gcm.h"
#include "../common/ghash_clmul.h"
#include "../common/snowv_avx2.h"

/* ---- GHASH de 256 bits ---- */

typedef struct {
    ghash_key k;          /* H^1..H^8 em 128 bits (resto e AAD) */
    __m256i hp[AGG / 2];  /* hp[j] = [H^(8-2j) | H^(7-2j)], lane 0 primeiro */
    __m256i hpk[AGG / 2]; /* termos de Karatsuba de hp[j] */
} ghash_key256;

typedef struct { __m256i lo, hi, mid; } acc512;   /* dois acc256, um por lane */

static inline acc512 acc512_zero(void)
{
    acc512 a = { _mm256_setzero_si256(), _mm256_setzero_si256(), _mm256_setzero_si256() };
    return a;
}

/* acc += x · h, lane a lane, sem reduzir. */
static inline void acc_mul256(acc512 *a, __m256i x, __m256i h, __m256i hk)
{
    __m256i xk = _mm256_xor_si256(x, _mm256_shuffle_epi32(x, 0x4e));
    a->lo  = _mm256_xor_si256(a->lo,  _mm256_clmulepi64_epi128(x, h, 0x00));
    a->hi  = _mm256_xor_si256(a->hi,  _mm256_clmulepi64_epi128(x, h, 0x11));
    a->mid = _mm256_xor_si256(a->mid, _mm256_clmulepi64_epi128(xk, hk, 0x00));
}

static inline __m128i fold128(__m256i x)
{
    return _mm_xor_si128(_mm256_castsi256_si128(x), _mm256_extracti128_si256(x, 1));
}

/* Soma as duas lanes e reduz: uma redução por grupo de 8 blocos. */
static inline __m128i reduce512(acc512 a)
{
    acc256 b = { fold128(a.lo), fold128(a.hi), fold128(a.mid) };
    return reduce(b);
}

static inline __m256i bswap256(__m256i x)
{
    const __m256i rev = _mm256_broadcastsi128_si256(
        _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
    return _mm256_shuffle_epi8(x, rev);
}

/* H^e = H^a · H^(e-a), com a = maior potência de 2 menor que e: profundidade log2. */
static inline void ghash_key256_init(ghash_key256 *K, __m128i h_mem, int n)
{
    ghash_key *k = &K->k;
    k->h[0] = bswap128(h_mem);
    k->hk[0] = kara_term(k->h[0]);
    for (int e = 2; e <= n; e++) {
        int a = 1;
        while (2 * a < e)
            a *= 2;
        k->h[e - 1] = gfmul(k->h[a - 1], k->h[e - a - 1], k->hk[e - a - 1]);
        k->hk[e - 1] = kara_term(k->h[e - 1]);
    }
    if (n == AGG)
        for (int j = 0; j < AGG / 2; j++) {
            K->hp[j] = _mm256_set_m128i(k->h[AGG - 2 - 2 * j], k->h[AGG - 1 - 2 * j]);
            K->hpk[j] = _mm256_set_m128i(k->hk[AGG - 2 - 2 * j], k->hk[AGG - 1 - 2 * j]);
        }
}

/* Y' = (Y ^ X1)·H^8 ^ ... ^ X8·H, com x[] = 4 pares de blocos já refletidos. */
static inline __m128i ghash8(const ghash_key256 *K, __m128i y, const __m256i x[AGG / 2])
{
    acc512 a = acc512_zero();
    acc_mul256(&a, _mm256_xor_si256(x[0], _mm256_zextsi128_si256(y)), K->hp[0], K->hpk[0]);
    for (int j = 1; j < AGG / 2; j++)
        acc_mul256(&a, x[j], K->hp[j], K->hpk[j]);
    return reduce512(a);
}

/* Absorve data em grupos de 8 blocos com 256 bits, resto pelo caminho de 128. */
static inline __m128i ghash_update256(const ghash_key256 *K, __m128i y,
                                      const uint8_t *data, size_t len)
{
    __m256i x[AGG / 2];
    size_t i = 0;

    for (; i + 16 * AGG <= len; i += 16 * AGG) {
        for (int j = 0; j < AGG / 2; j++)
            x[j] = bswap256(_mm256_loadu_si256((const __m256i *)(data + i + 32 * j)));
        y = ghash8(K, y, x);
    }
    return ghash_tail(&K->k, y, data + i, len - i);
}

static inline __m128i ghash_final(const ghash_key256 *K, __m128i y,
                                  size_t aadlen, size_t ctlen)
{
    __m128i len = ghash_lenblock(aadlen, ctlen);
    return bswap128(ghash_blocks(&K->k, y, &len, 1));
}

/* GHASH isolado (hook ghash): mesmas peças do caminho fundido, sem keystream. */
static void v3_ghash(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
                     const uint8_t *ct, size_t ctlen, uint8_t out[16])
{
    ghash_key256 K;
    ghash_key256_init(&K, _mm_loadu_si128((const __m128i *)h), ghash_npowers(aadlen, ctlen));

    __m128i y = _mm_setzero_si128();
    y = ghash_update256(&K, y, aad, aadlen);
    y = ghash_update256(&K, y, ct, ctlen);
    _mm_storeu_si128((__m128i *)out, ghash_final(&K, y, aadlen, ctlen));
}

/* ---- SNOW-V-GCM em passada única ---- */

/* Dois blocos de keystream num ymm (lane 0 = o primeiro). */
static inline __m256i keystream2(snowv256 *s)
{
    __m128i z0 = snowv_keystream(s);
    __m128i z1 = snowv_keystream(s);
    return _mm256_set_m128i(z1, z0);
}

/* Prepara estado, H, máscara e potências; absorve o AAD. Devolve Y. */
static inline __m128i gcm_start(snowv256 *s, ghash_key256 *K, __m128i *mask,
                                const uint8_t *key, const uint8_t *iv,
                                const uint8_t *aad, size_t aadlen, size_t len)
{
    snowv_setup(s, key, iv, 1);
    __m128i h = snowv_keystream(s);           /* z(0): chave do GHASH */
    *mask = snowv_keystream(s);               /* z(1): máscara da tag */
    ghash_key256_init(K, h, ghash_npowers(aadlen, len));
    return ghash_update256(K, _mm_setzero_si128(), aad, aadlen);
}

static int v3_encrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *pt, size_t len,
                      uint8_t *ct, uint8_t tag[AEAD_TAG_BYTES])
{
    snowv256 s;
    ghash_key256 K;
    __m128i mask;
    __m128i y = gcm_start(&s, &K, &mask, key, iv, aad, aadlen, len);
    size_t i = 0;

    if (len >= 16 * AGG) {
        __m256i c[AGG / 2];                   /* grupo anterior, já refletido */

        /* prólogo: primeiro grupo só cifra */
        for (int j = 0; j < AGG / 2; j++) {
            __m256i o = _mm256_xor_si256(_mm256_loadu_si256((const __m256i *)(pt + 32 * j)),
                                         keystream2(&s));
            _mm256_storeu_si256((__m256i *)(ct + 32 * j), o);
            c[j] = bswap256(o);
        }

        /* regime: cifra o grupo i e multiplica o grupo i-1, intercalados */
        for (i = 16 * AGG; i + 16 * AGG <= len; i += 16 * AGG) {
            MCA_BEGIN("v3_enc");
            acc512 a = acc512_zero();
            for (int j = 0; j < AGG / 2; j++) {
                __m256i x = j ? c[j] : _mm256_xor_si256(c[0], _mm256_zextsi128_si256(y));
                __m256i o = _mm256_xor_si256(
                    _mm256_loadu_si256((const __m256i *)(pt + i + 32 * j)), keystream2(&s));
                acc_mul256(&a, x, K.hp[j], K.hpk[j]);
                _mm256_storeu_si256((__m256i *)(ct + i + 32 * j), o);
                c[j] = bswap256(o);
            }
            y = reduce512(a);
            MCA_END("v3_enc");
        }

        /* epílogo: último grupo completo só multiplica */
        y = ghash8(&K, y, c);
    }

    /* resto < 8 blocos */
    snowv_xor(&s, pt + i, ct + i, len - i);
    y = ghash_tail(&K.k, y, ct + i, len - i);

    _mm_storeu_si128((__m128i *)tag, _mm_xor_si128(ghash_final(&K, y, aadlen, len), mask));
    return 0;
}

static int v3_decrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *ct, size_t len,
                      const uint8_t tag[AEAD_TAG_BYTES], uint8_t *pt)
{
    snowv256 s;
    ghash_key256 K;
    __m128i mask;
    __m128i y = gcm_start(&s, &K, &mask, key, iv, aad, aadlen, len);
    size_t i = 0;

    /* GHASH e keystream do mesmo grupo, intercalados; cada bloco de ct é
     * lido antes de pt ser escrito no mesmo lugar */
    for (; i + 16 * AGG <= len; i += 16 * AGG) {
        MCA_BEGIN("v3_dec");
        acc512 a = acc512_zero();
        for (int j = 0; j < AGG / 2; j++) {
            __m256i o = _mm256_loadu_si256((const __m256i *)(ct + i + 32 * j));
            __m256i x = bswap256(o);
            if (!j)
                x = _mm256_xor_si256(x, _mm256_zextsi128_si256(y));
            acc_mul256(&a, x, K.hp[j], K.hpk[j]);
            _mm256_storeu_si256((__m256i *)(pt + i + 32 * j),
                                _mm256_xor_si256(o, keystream2(&s)));
        }
        y = reduce512(a);
        MCA_END("v3_dec");
    }

    /* resto < 8 blocos: autentica antes de sobrescrever */
    y = ghash_tail(&K.k, y, ct + i, len - i);
    snowv_xor(&s, ct + i, pt + i, len - i);

    __m128i d = _mm_xor_si128(_mm_xor_si128(ghash_final(&K, y, aadlen, len), mask),
                              _mm_loadu_si128((const __m128i *)tag));
    if (!_mm_testz_si128(d, d)) {             /* tempo constante nos 16 bytes */
        if (len)
            memset(pt, 0, len);
        return -1;
    }
    return 0;
}

/* Keystream do modo puro: igual ao da v1 (o SNOW-V não mudou). */
static void v3_keystream(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                         uint8_t *out, size_t len)
{
    snowv256 s;
    snowv_setup(&s, key, iv, 0);
    snowv_fill(&s, out, len);
}

const aead_impl impl_v3 = {
    .name = "v3",
    .desc = "Passada única: keystream e GHASH fundidos, VPCLMULQDQ 256, stitching",
    .kind = IMPL_SNOWV,
    .features = FEAT_AESNI | FEAT_PCLMUL | FEAT_AVX2 | FEAT_VPCLMUL,
    .ivlen = 16,
    .encrypt = v3_encrypt,
    .decrypt = v3_decrypt,
    .keystream = v3_keystream,
    .ghash = v3_ghash,
};
