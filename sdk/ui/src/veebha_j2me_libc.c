/*
 * VeebhaOS - Freestanding Ctype, IEEE-754 Soft-Float, and Math Helpers for nano_j2me
 * Used on bare-metal freestanding targets (-ffreestanding -nostdlib -msoft-float).
 * Soft-float primitives operate strictly on uint32_t/uint64_t bit patterns.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef TEST_VEEBHA_SOFTFLOAT
#include "boards/board_config.h"
#endif

#if BOARD_HAS_FREESTANDING_LIBC || defined(TEST_VEEBHA_SOFTFLOAT)

#include <stdint.h>
#include <stddef.h>

#ifdef TEST_VEEBHA_SOFTFLOAT
#define SF_SYM(name) sf_test_##name
#else
#define SF_SYM(name) name
#endif

/* ---- Ctype & Sorting --------------------------------------------------- */

int SF_SYM(tolower)(int c)
{
    return (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
}

int SF_SYM(toupper)(int c)
{
    return (c >= 'a' && c <= 'z') ? (c - ('a' - 'A')) : c;
}

void SF_SYM(qsort)(void *base, size_t nmemb, size_t size,
                   int (*compar)(const void *, const void *))
{
    if (!base || nmemb < 2 || size == 0 || !compar) return;
    uint8_t *arr = (uint8_t *)base;
    /* In-place Shellsort (Ciura gaps): O(1) stack, deterministic, fast for small N */
    static const size_t gaps[] = { 701, 301, 132, 57, 23, 10, 4, 1 };
    for (size_t gi = 0; gi < sizeof(gaps) / sizeof(gaps[0]); gi++) {
        size_t gap = gaps[gi];
        for (size_t i = gap; i < nmemb; i++) {
            for (size_t j = i; j >= gap; j -= gap) {
                uint8_t *a = arr + (j - gap) * size;
                uint8_t *b = arr + j * size;
                if (compar(a, b) <= 0) break;
                for (size_t k = 0; k < size; k++) {
                    uint8_t t = a[k];
                    a[k] = b[k];
                    b[k] = t;
                }
            }
        }
    }
}

int64_t SF_SYM(__ashrdi3)(int64_t u, int b)
{
    if (b <= 0) return u;
    if (b >= 64) return (u < 0) ? -1LL : 0LL;
    uint64_t uu = (uint64_t)u;
    uint64_t res = uu >> b;
    if (u < 0) {
        res |= (~0ULL) << (64 - b);
    }
    return (int64_t)res;
}

int SF_SYM(__ucmpdi2)(uint64_t a, uint64_t b)
{
    uint32_t ah = (uint32_t)(a >> 32), bh = (uint32_t)(b >> 32);
    if (ah < bh) return 0;
    if (ah > bh) return 2;
    uint32_t al = (uint32_t)a, bl = (uint32_t)b;
    if (al < bl) return 0;
    if (al > bl) return 2;
    return 1;
}

/* ---- Minimal IEEE-754 Soft-Float (binary32 & binary64, RNE) ------------- */

int SF_SYM(__signbitf)(uint32_t a)
{
    return (int)(a >> 31);
}

int SF_SYM(__signbitd)(uint64_t a)
{
    return (int)(a >> 63);
}

static inline int sf_isnan(uint32_t a) { return (a & 0x7FFFFFFFu) > 0x7F800000u; }
static inline int df_isnan(uint64_t a) { return (a & 0x7FFFFFFFFFFFFFFFULL) > 0x7FF0000000000000ULL; }

static inline uint32_t sf_round_pack(uint32_t sign, int exp, uint32_t sig)
{
    /* sig is aligned so bit 26 is implicit 1 (i.e. 3 guard/round/sticky bits at 2..0) */
    if (sig == 0u) return sign;
    while (sig >= (1u << 27)) {
        sig = (sig >> 1) | (sig & 1u);
        exp++;
    }
    while (sig < (1u << 26) && exp > -126) {
        sig <<= 1;
        exp--;
    }
    if (exp < -126) {
        int shift = -126 - exp;
        if (shift >= 30) return sign;
        uint32_t sticky = (sig & ((1u << shift) - 1u)) ? 1u : 0u;
        sig = (sig >> shift) | sticky;
        exp = -127;
    } else if (sig < (1u << 26) && exp == -126) {
        exp = -127;
    }
    if (exp >= 128) return sign | 0x7F800000u;
    uint32_t grs = sig & 7u;
    uint32_t mant = sig >> 3;
    if (grs > 4u || (grs == 4u && (mant & 1u))) {
        mant++;
        if (exp == -127 && mant == (1u << 23)) {
            exp = -126;
        } else if (mant >= (1u << 24)) {
            mant >>= 1;
            exp++;
            if (exp >= 128) return sign | 0x7F800000u;
        }
    }
    uint32_t biased = (exp == -127) ? 0u : (uint32_t)(exp + 127);
    return sign | (biased << 23) | (mant & 0x007FFFFFu);
}

static inline uint64_t df_round_pack(uint64_t sign, int exp, uint64_t hi, uint64_t lo)
{
    /* 128-bit significand with binary point at bit 55 of hi (3 GRS bits: bits 2..0 of hi) */
    if (hi == 0 && lo == 0) return sign;
    while (hi >= (1ULL << 56)) {
        uint64_t sticky = (hi & 1ULL) | (lo ? 1ULL : 0ULL);
        lo = (lo >> 1) | (hi << 63);
        hi = (hi >> 1) | sticky;
        exp++;
    }
    while (hi < (1ULL << 55) && exp > -1022) {
        hi = (hi << 1) | (lo >> 63);
        lo <<= 1;
        exp--;
    }
    if (exp < -1022) {
        int shift = -1022 - exp;
        if (shift >= 57) return sign;
        uint64_t sticky = ((hi & ((1ULL << shift) - 1ULL)) | lo) ? 1ULL : 0ULL;
        hi = (hi >> shift) | sticky;
        lo = 0;
        exp = -1023;
    } else if (hi < (1ULL << 55) && exp == -1022) {
        exp = -1023;
    }
    if (exp >= 1024) return sign | 0x7FF0000000000000ULL;
    uint64_t grs = (hi & 7ULL) | (lo ? 1ULL : 0ULL);
    if ((hi & 7ULL) == 4ULL && lo != 0) grs = 5ULL;
    uint64_t mant = hi >> 3;
    uint64_t g = grs & 7ULL;
    if (g > 4ULL || (g == 4ULL && (mant & 1ULL))) {
        mant++;
        if (exp == -1023 && mant == (1ULL << 52)) {
            exp = -1022;
        } else if (mant >= (1ULL << 53)) {
            mant >>= 1;
            exp++;
            if (exp >= 1024) return sign | 0x7FF0000000000000ULL;
        }
    }
    uint64_t biased = (exp == -1023) ? 0ULL : (uint64_t)(exp + 1023);
    return sign | (biased << 52) | (mant & 0x000FFFFFFFFFFFFFULL);
}

static inline void mul64x64(uint64_t a, uint64_t b, uint64_t *hi_out, uint64_t *lo_out)
{
    uint64_t a0 = (uint32_t)a, a1 = a >> 32;
    uint64_t b0 = (uint32_t)b, b1 = b >> 32;
    uint64_t p00 = a0 * b0;
    uint64_t p01 = a0 * b1;
    uint64_t p10 = a1 * b0;
    uint64_t p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    *lo_out = (p00 & 0xFFFFFFFFULL) | (mid << 32);
    *hi_out = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

static inline uint32_t sf_add_abs(uint32_t a, uint32_t b, int sub)
{
    uint32_t sa = a & 0x80000000u;
    uint32_t sb = b & 0x80000000u;
    if (sub) sb ^= 0x80000000u;
    uint32_t aa = a & 0x7FFFFFFFu;
    uint32_t ab = b & 0x7FFFFFFFu;
    if (aa > 0x7F800000u) return a | 0x00400000u;
    if (ab > 0x7F800000u) return b | 0x00400000u;
    if (aa == 0x7F800000u) {
        if (ab == 0x7F800000u && sa != sb) return 0x7FC00000u;
        return sa | 0x7F800000u;
    }
    if (ab == 0x7F800000u) return sb | 0x7F800000u;
    if (aa == 0u && ab == 0u) return (sa == sb) ? sa : 0u;
    if (aa == 0u) return sb | ab;
    if (ab == 0u) return sa | aa;

    int ea = (int)(aa >> 23);
    int eb = (int)(ab >> 23);
    uint32_t ma = aa & 0x007FFFFFu;
    uint32_t mb = ab & 0x007FFFFFu;
    if (ea == 0) ea = 1; else ma |= (1u << 23);
    if (eb == 0) eb = 1; else mb |= (1u << 23);
    ea -= 127;
    eb -= 127;

    if (aa < ab) {
        int te = ea; ea = eb; eb = te;
        uint32_t tm = ma; ma = mb; mb = tm;
        uint32_t ts = sa; sa = sb; sb = ts;
    }

    int diff = ea - eb;
    ma <<= 3;
    mb <<= 3;
    if (diff > 0) {
        if (diff >= 30) {
            mb = mb ? 1u : 0u;
        } else {
            uint32_t sticky = (mb & ((1u << diff) - 1u)) ? 1u : 0u;
            mb = (mb >> diff) | sticky;
        }
    }
    if (sa == sb) {
        return sf_round_pack(sa, ea, ma + mb);
    }
    if (ma == mb) return 0u;
    return sf_round_pack(sa, ea, ma - mb);
}

uint32_t SF_SYM(__addsf3)(uint32_t a, uint32_t b) { return sf_add_abs(a, b, 0); }
uint32_t SF_SYM(__subsf3)(uint32_t a, uint32_t b) { return sf_add_abs(a, b, 1); }

uint32_t SF_SYM(__mulsf3)(uint32_t a, uint32_t b)
{
    uint32_t sign = (a ^ b) & 0x80000000u;
    uint32_t aa = a & 0x7FFFFFFFu;
    uint32_t ab = b & 0x7FFFFFFFu;
    if (aa > 0x7F800000u || ab > 0x7F800000u) return 0x7FC00000u;
    if (aa == 0x7F800000u || ab == 0x7F800000u) {
        if (aa == 0u || ab == 0u) return 0x7FC00000u;
        return sign | 0x7F800000u;
    }
    if (aa == 0u || ab == 0u) return sign;
    int ea = (int)(aa >> 23);
    int eb = (int)(ab >> 23);
    uint32_t ma = aa & 0x007FFFFFu;
    uint32_t mb = ab & 0x007FFFFFu;
    if (ea == 0) ea = 1; else ma |= (1u << 23);
    if (eb == 0) eb = 1; else mb |= (1u << 23);
    while (!(ma & (1u << 23))) { ma <<= 1; ea--; }
    while (!(mb & (1u << 23))) { mb <<= 1; eb--; }
    int exp = (ea - 127) + (eb - 127);
    uint64_t prod = (uint64_t)ma * (uint64_t)mb;
    uint32_t sticky = ((uint32_t)prod & ((1u << 20) - 1u)) ? 1u : 0u;
    return sf_round_pack(sign, exp, (uint32_t)(prod >> 20) | sticky);
}

uint32_t SF_SYM(__divsf3)(uint32_t a, uint32_t b)
{
    uint32_t sign = (a ^ b) & 0x80000000u;
    uint32_t aa = a & 0x7FFFFFFFu;
    uint32_t ab = b & 0x7FFFFFFFu;
    if (aa > 0x7F800000u || ab > 0x7F800000u) return 0x7FC00000u;
    if (aa == 0x7F800000u) {
        return (ab == 0x7F800000u) ? 0x7FC00000u : (sign | 0x7F800000u);
    }
    if (ab == 0x7F800000u) return sign;
    if (ab == 0u) return (aa == 0u) ? 0x7FC00000u : (sign | 0x7F800000u);
    if (aa == 0u) return sign;
    int ea = (int)(aa >> 23);
    int eb = (int)(ab >> 23);
    uint32_t ma = aa & 0x007FFFFFu;
    uint32_t mb = ab & 0x007FFFFFu;
    if (ea == 0) ea = 1; else ma |= (1u << 23);
    if (eb == 0) eb = 1; else mb |= (1u << 23);
    while (!(ma & (1u << 23))) { ma <<= 1; ea--; }
    while (!(mb & (1u << 23))) { mb <<= 1; eb--; }
    int exp = (ea - 127) - (eb - 127);
    if (ma < mb) { ma <<= 1; exp--; }
    uint32_t q = 0;
    for (int k = 0; k < 27; k++) {
        q <<= 1;
        if (ma >= mb) {
            ma -= mb;
            q |= 1u;
        }
        ma <<= 1;
    }
    if (ma != 0u) q |= 1u;
    return sf_round_pack(sign, exp, q);
}

static uint64_t df_add_abs(uint64_t a, uint64_t b, int sub)
{
    uint64_t sa = a & 0x8000000000000000ULL;
    uint64_t sb = b & 0x8000000000000000ULL;
    if (sub) sb ^= 0x8000000000000000ULL;
    uint64_t aa = a & 0x7FFFFFFFFFFFFFFFULL;
    uint64_t ab = b & 0x7FFFFFFFFFFFFFFFULL;
    if (aa > 0x7FF0000000000000ULL) return a | 0x0008000000000000ULL;
    if (ab > 0x7FF0000000000000ULL) return b | 0x0008000000000000ULL;
    if (aa == 0x7FF0000000000000ULL) {
        if (ab == 0x7FF0000000000000ULL && sa != sb) return 0x7FF8000000000000ULL;
        return sa | 0x7FF0000000000000ULL;
    }
    if (ab == 0x7FF0000000000000ULL) return sb | 0x7FF0000000000000ULL;
    if (aa == 0 && ab == 0) return (sa == sb) ? sa : 0ULL;
    if (aa == 0) return sb | ab;
    if (ab == 0) return sa | aa;

    int ea = (int)(aa >> 52);
    int eb = (int)(ab >> 52);
    uint64_t ma = aa & 0x000FFFFFFFFFFFFFULL;
    uint64_t mb = ab & 0x000FFFFFFFFFFFFFULL;
    if (ea == 0) ea = 1; else ma |= (1ULL << 52);
    if (eb == 0) eb = 1; else mb |= (1ULL << 52);
    ea -= 1023;
    eb -= 1023;

    if (aa < ab) {
        int te = ea; ea = eb; eb = te;
        uint64_t tm = ma; ma = mb; mb = tm;
        uint64_t ts = sa; sa = sb; sb = ts;
    }

    int diff = ea - eb;
    ma <<= 3;
    mb <<= 3;
    if (diff > 0) {
        if (diff >= 60) {
            mb = mb ? 1ULL : 0ULL;
        } else {
            uint64_t sticky = (mb & ((1ULL << diff) - 1ULL)) ? 1ULL : 0ULL;
            mb = (mb >> diff) | sticky;
        }
    }
    if (sa == sb) {
        return df_round_pack(sa, ea, ma + mb, 0ULL);
    }
    if (ma == mb) return 0ULL;
    return df_round_pack(sa, ea, ma - mb, 0ULL);
}

uint64_t SF_SYM(__adddf3)(uint64_t a, uint64_t b) { return df_add_abs(a, b, 0); }
uint64_t SF_SYM(__subdf3)(uint64_t a, uint64_t b) { return df_add_abs(a, b, 1); }

uint64_t SF_SYM(__muldf3)(uint64_t a, uint64_t b)
{
    uint64_t sign = (a ^ b) & 0x8000000000000000ULL;
    uint64_t aa = a & 0x7FFFFFFFFFFFFFFFULL;
    uint64_t ab = b & 0x7FFFFFFFFFFFFFFFULL;
    if (aa > 0x7FF0000000000000ULL || ab > 0x7FF0000000000000ULL) return 0x7FF8000000000000ULL;
    if (aa == 0x7FF0000000000000ULL || ab == 0x7FF0000000000000ULL) {
        if (aa == 0 || ab == 0) return 0x7FF8000000000000ULL;
        return sign | 0x7FF0000000000000ULL;
    }
    if (aa == 0 || ab == 0) return sign;
    int ea = (int)(aa >> 52);
    int eb = (int)(ab >> 52);
    uint64_t ma = aa & 0x000FFFFFFFFFFFFFULL;
    uint64_t mb = ab & 0x000FFFFFFFFFFFFFULL;
    if (ea == 0) ea = 1; else ma |= (1ULL << 52);
    if (eb == 0) eb = 1; else mb |= (1ULL << 52);
    while (!(ma & (1ULL << 52))) { ma <<= 1; ea--; }
    while (!(mb & (1ULL << 52))) { mb <<= 1; eb--; }
    int exp = (ea - 1023) + (eb - 1023);
    /* align ma, mb to bit 62 so product bit 124/125 lands nicely */
    uint64_t hi, lo;
    mul64x64(ma << 10, mb << 11, &hi, &lo);
    /* (ma<<10)*(mb<<11) has bit 52+10+52+11 = 125 => hi bit 61 (or 62).
     * Shift right by 6 bits so hi bit 61 becomes hi bit 55! */
    uint64_t new_hi = hi >> 6;
    uint64_t new_lo = (hi << 58) | (lo >> 6);
    if (lo & 0x3FULL) new_lo |= 1ULL;
    return df_round_pack(sign, exp, new_hi, new_lo);
}

uint64_t SF_SYM(__divdf3)(uint64_t a, uint64_t b)
{
    uint64_t sign = (a ^ b) & 0x8000000000000000ULL;
    uint64_t aa = a & 0x7FFFFFFFFFFFFFFFULL;
    uint64_t ab = b & 0x7FFFFFFFFFFFFFFFULL;
    if (aa > 0x7FF0000000000000ULL || ab > 0x7FF0000000000000ULL) return 0x7FF8000000000000ULL;
    if (aa == 0x7FF0000000000000ULL) {
        return (ab == 0x7FF0000000000000ULL) ? 0x7FF8000000000000ULL : (sign | 0x7FF0000000000000ULL);
    }
    if (ab == 0x7FF0000000000000ULL) return sign;
    if (ab == 0) return (aa == 0) ? 0x7FF8000000000000ULL : (sign | 0x7FF0000000000000ULL);
    if (aa == 0) return sign;
    int ea = (int)(aa >> 52);
    int eb = (int)(ab >> 52);
    uint64_t ma = aa & 0x000FFFFFFFFFFFFFULL;
    uint64_t mb = ab & 0x000FFFFFFFFFFFFFULL;
    if (ea == 0) ea = 1; else ma |= (1ULL << 52);
    if (eb == 0) eb = 1; else mb |= (1ULL << 52);
    while (!(ma & (1ULL << 52))) { ma <<= 1; ea--; }
    while (!(mb & (1ULL << 52))) { mb <<= 1; eb--; }
    int exp = (ea - 1023) - (eb - 1023);
    /* Bit-by-bit restoring division for 56 quotient bits + sticky remainder */
    if (ma < mb) { ma <<= 1; exp--; }
    uint64_t q = 0;
    for (int i = 0; i < 56; i++) {
        q <<= 1;
        if (ma >= mb) {
            ma -= mb;
            q |= 1ULL;
        }
        ma <<= 1;
    }
    if (ma != 0) q |= 1ULL;
    return df_round_pack(sign, exp, q, 0ULL);
}

/* ---- Comparisons (GCC libgcc soft-float conventions) ------------------ */

static int sf_cmp_core(uint32_t a, uint32_t b, int nan_ret)
{
    if (sf_isnan(a) || sf_isnan(b)) return nan_ret;
    uint32_t aa = a & 0x7FFFFFFFu;
    uint32_t ab = b & 0x7FFFFFFFu;
    if (aa == 0 && ab == 0) return 0;
    int sa = (int)(a >> 31);
    int sb = (int)(b >> 31);
    if (sa != sb) return sa ? -1 : 1;
    if (aa == ab) return 0;
    return (sa ? (aa > ab ? -1 : 1) : (aa < ab ? -1 : 1));
}

static int df_cmp_core(uint64_t a, uint64_t b, int nan_ret)
{
    if (df_isnan(a) || df_isnan(b)) return nan_ret;
    uint64_t aa = a & 0x7FFFFFFFFFFFFFFFULL;
    uint64_t ab = b & 0x7FFFFFFFFFFFFFFFULL;
    if (aa == 0 && ab == 0) return 0;
    int sa = (int)(a >> 63);
    int sb = (int)(b >> 63);
    if (sa != sb) return sa ? -1 : 1;
    if (aa == ab) return 0;
    return (sa ? (aa > ab ? -1 : 1) : (aa < ab ? -1 : 1));
}

int SF_SYM(__eqsf2)(uint32_t a, uint32_t b) { return sf_cmp_core(a, b, 1); }
int SF_SYM(__nesf2)(uint32_t a, uint32_t b) { return sf_cmp_core(a, b, 1); }
int SF_SYM(__ltsf2)(uint32_t a, uint32_t b) { return sf_cmp_core(a, b, 1); }
int SF_SYM(__lesf2)(uint32_t a, uint32_t b) { return sf_cmp_core(a, b, 1); }
int SF_SYM(__gtsf2)(uint32_t a, uint32_t b) { return sf_cmp_core(a, b, -1); }
int SF_SYM(__gesf2)(uint32_t a, uint32_t b) { return sf_cmp_core(a, b, -1); }

int SF_SYM(__eqdf2)(uint64_t a, uint64_t b) { return df_cmp_core(a, b, 1); }
int SF_SYM(__nedf2)(uint64_t a, uint64_t b) { return df_cmp_core(a, b, 1); }
int SF_SYM(__ltdf2)(uint64_t a, uint64_t b) { return df_cmp_core(a, b, 1); }
int SF_SYM(__ledf2)(uint64_t a, uint64_t b) { return df_cmp_core(a, b, 1); }
int SF_SYM(__gtdf2)(uint64_t a, uint64_t b) { return df_cmp_core(a, b, -1); }
int SF_SYM(__gedf2)(uint64_t a, uint64_t b) { return df_cmp_core(a, b, -1); }

/* ---- Conversions ------------------------------------------------------- */

uint64_t SF_SYM(__extendsfdf2)(uint32_t a)
{
    uint64_t sign = ((uint64_t)(a & 0x80000000u)) << 32;
    uint32_t aa = a & 0x7FFFFFFFu;
    if (aa == 0) return sign;
    int exp = (int)(aa >> 23);
    uint64_t mant = aa & 0x007FFFFFu;
    if (exp == 0xFF) {
        if (mant) return sign | 0x7FF8000000000000ULL | (mant << 29);
        return sign | 0x7FF0000000000000ULL;
    }
    if (exp == 0) {
        int shift = 0;
        while (!(mant & (1ULL << 23))) { mant <<= 1; shift++; }
        exp = 1 - shift;
    }
    return sign | ((uint64_t)(exp - 127 + 1023) << 52) | ((mant & 0x007FFFFFu) << 29);
}

uint32_t SF_SYM(__truncdfsf2)(uint64_t d)
{
    uint32_t sign = (uint32_t)(d >> 32) & 0x80000000u;
    uint64_t ad = d & 0x7FFFFFFFFFFFFFFFULL;
    if (ad == 0ULL) return sign;
    int exp64 = (int)(ad >> 52);
    uint64_t mant64 = ad & 0x000FFFFFFFFFFFFFULL;
    if (exp64 == 0x7FF) {
        if (mant64) return sign | 0x7FC00000u | (uint32_t)(mant64 >> 29);
        return sign | 0x7F800000u;
    }
    if (exp64 == 0) return sign; /* double subnormals (< 2^-1022) underflow to +/-0 */
    int exp = exp64 - 1023;
    if (exp >= 128) return sign | 0x7F800000u;
    if (exp < -150) return sign;
    uint64_t m = (1ULL << 52) | mant64;
    uint32_t sig = (uint32_t)(m >> 26) | ((m & 0x03FFFFFFULL) ? 1u : 0u);
    return sf_round_pack(sign, exp, sig);
}

uint32_t SF_SYM(__floatunsisf)(uint32_t m)
{
    if (m == 0u) return 0u;
    int exp = 31;
    while (!(m & (1u << 31))) { m <<= 1; exp--; }
    uint32_t sticky = (m & 0x1Fu) ? 1u : 0u;
    return sf_round_pack(0u, exp, (m >> 5) | sticky);
}

uint32_t SF_SYM(__floatsisf)(int32_t i)
{
    if (i == 0) return 0u;
    uint32_t sign = (i < 0) ? 0x80000000u : 0u;
    uint32_t m = (i < 0) ? (0u - (uint32_t)i) : (uint32_t)i;
    int exp = 31;
    while (!(m & (1u << 31))) { m <<= 1; exp--; }
    /* m has MSB at bit 31; shift right by 5 to put MSB at bit 26 with 3 GRS bits */
    uint32_t sticky = (m & 0x1Fu) ? 1u : 0u;
    return sf_round_pack(sign, exp, (m >> 5) | sticky);
}

uint32_t SF_SYM(__floatdisf)(int64_t i)
{
    if (i == 0) return 0u;
    uint32_t sign = (i < 0) ? 0x80000000u : 0u;
    uint64_t m = (i < 0) ? (uint64_t)(-(uint64_t)i) : (uint64_t)i;
    int exp = 63;
    while (!(m & (1ULL << 63))) { m <<= 1; exp--; }
    uint64_t sticky = (m & ((1ULL << 37) - 1ULL)) ? 1ULL : 0ULL;
    return sf_round_pack(sign, exp, (m >> 37) | sticky);
}

uint64_t SF_SYM(__floatunsidf)(uint32_t i)
{
    if (i == 0) return 0ULL;
    uint64_t m = i;
    int exp = 31;
    while (!(m & (1ULL << 31))) { m <<= 1; exp--; }
    return ((uint64_t)(exp + 1023) << 52) | ((m << 21) & 0x000FFFFFFFFFFFFFULL);
}

uint64_t SF_SYM(__floatsidf)(int32_t i)
{
    if (i == 0) return 0ULL;
    uint64_t sign = (i < 0) ? 0x8000000000000000ULL : 0ULL;
    uint32_t m = (i < 0) ? (uint32_t)(-(int64_t)i) : (uint32_t)i;
    return sign | SF_SYM(__floatunsidf)(m);
}

uint64_t SF_SYM(__floatundidf)(uint64_t i)
{
    if (i == 0) return 0ULL;
    int exp = 63;
    while (!(i & (1ULL << 63))) { i <<= 1; exp--; }
    uint64_t sticky = (i & 0xFFULL) ? 1ULL : 0ULL;
    return df_round_pack(0ULL, exp, (i >> 8) | sticky, 0ULL);
}

uint64_t SF_SYM(__floatdidf)(int64_t i)
{
    if (i == 0) return 0ULL;
    uint64_t sign = (i < 0) ? 0x8000000000000000ULL : 0ULL;
    uint64_t m = (i < 0) ? (uint64_t)(-(uint64_t)i) : (uint64_t)i;
    return sign | SF_SYM(__floatundidf)(m);
}

int64_t SF_SYM(__fixsfdi)(uint32_t a)
{
    if (sf_isnan(a)) return 0;
    int neg = (int)(a >> 31);
    int exp = (int)((a >> 23) & 0xFFu) - 127;
    if (exp < 0) return 0;
    if (exp >= 63) return neg ? INT64_MIN : INT64_MAX;
    uint64_t m = (uint64_t)(a & 0x007FFFFFu) | (1ULL << 23);
    int64_t r = (exp >= 23) ? (int64_t)(m << (exp - 23)) : (int64_t)(m >> (23 - exp));
    return neg ? -r : r;
}

int32_t SF_SYM(__fixsfsi)(uint32_t a)
{
    if (sf_isnan(a)) return 0;
    int neg = (int)(a >> 31);
    int exp = (int)((a >> 23) & 0xFFu) - 127;
    if (exp < 0) return 0;
    if (exp >= 31) return neg ? INT32_MIN : INT32_MAX;
    uint32_t m = (a & 0x007FFFFFu) | (1u << 23);
    int32_t r = (exp >= 23) ? (int32_t)(m << (exp - 23)) : (int32_t)(m >> (23 - exp));
    return neg ? -r : r;
}

uint64_t SF_SYM(__fixunsdfdi)(uint64_t a)
{
    if (df_isnan(a) || (a >> 63)) return 0ULL;
    int exp = (int)((a >> 52) & 0x7FFu) - 1023;
    if (exp < 0) return 0ULL;
    if (exp >= 64) return UINT64_MAX;
    uint64_t m = (a & 0x000FFFFFFFFFFFFFULL) | (1ULL << 52);
    return (exp >= 52) ? (m << (exp - 52)) : (m >> (52 - exp));
}

int64_t SF_SYM(__fixdfdi)(uint64_t a)
{
    if (df_isnan(a)) return 0;
    int neg = (int)(a >> 63);
    int exp = (int)((a >> 52) & 0x7FFu) - 1023;
    if (exp < 0) return 0;
    if (exp >= 63) return neg ? INT64_MIN : INT64_MAX;
    uint64_t m = (a & 0x000FFFFFFFFFFFFFULL) | (1ULL << 52);
    int64_t r = (exp >= 52) ? (int64_t)(m << (exp - 52)) : (int64_t)(m >> (52 - exp));
    return neg ? -r : r;
}

int32_t SF_SYM(__fixdfsi)(uint64_t a)
{
    int64_t r = SF_SYM(__fixdfdi)(a);
    if (r > INT32_MAX) return INT32_MAX;
    if (r < INT32_MIN) return INT32_MIN;
    return (int32_t)r;
}

#ifndef TEST_VEEBHA_SOFTFLOAT

/* ---- <math.h> functions ------------------------------------------------ */

static inline uint64_t dbl_to_u64(double x)
{
    union { double d; uint64_t u; } v;
    v.d = x;
    return v.u;
}

static inline double u64_to_dbl(uint64_t u)
{
    union { double d; uint64_t u; } v;
    v.u = u;
    return v.d;
}

static inline int is_nan_d(double x) { return x != x; }

static inline int is_finite_d(double x)
{
    uint64_t u = dbl_to_u64(x);
    return ((u >> 52) & 0x7FFu) != 0x7FFu;
}

double fabs(double x)
{
    return u64_to_dbl(dbl_to_u64(x) & 0x7FFFFFFFFFFFFFFFULL);
}

double fmin(double x, double y)
{
    if (is_nan_d(x)) return y;
    if (is_nan_d(y)) return x;
    return (x < y) ? x : y;
}

double fmax(double x, double y)
{
    if (is_nan_d(x)) return y;
    if (is_nan_d(y)) return x;
    return (x > y) ? x : y;
}

double floor(double x)
{
    if (!is_finite_d(x)) return x;
    uint64_t u = dbl_to_u64(x);
    int sign = (int)(u >> 63);
    int exp = (int)((u >> 52) & 0x7FFu) - 1023;
    if (exp < 0) {
        if ((u & 0x7FFFFFFFFFFFFFFFULL) == 0ULL) return x;
        return sign ? -1.0 : 0.0;
    }
    if (exp >= 52) return x;
    uint64_t frac_mask = (1ULL << (52 - exp)) - 1ULL;
    if ((u & frac_mask) == 0ULL) return x;
    double r = u64_to_dbl(u & ~frac_mask);
    return sign ? (r - 1.0) : r;
}

double ceil(double x)
{
    return -floor(-x);
}

double rint(double x)
{
    if (!is_finite_d(x)) return x;
    uint64_t u = dbl_to_u64(x);
    int exp = (int)((u >> 52) & 0x7FFu) - 1023;
    if (exp >= 52) return x;
    double a = fabs(x);
    double f = floor(a);
    double rem = a - f;
    double res;
    if (rem > 0.5) res = f + 1.0;
    else if (rem < 0.5) res = f;
    else res = (((uint64_t)f) & 1ULL) ? (f + 1.0) : f;
    return (x < 0.0) ? -res : res;
}

double fmod(double x, double y)
{
    if (is_nan_d(x) || is_nan_d(y) || !is_finite_d(x) || y == 0.0) return 0.0 / 0.0;
    if (!is_finite_d(y)) return x;
    double ay = fabs(y);
    double ax = fabs(x);
    if (ax < ay) return x;
    double q = floor(ax / ay);
    double r = ax - q * ay;
    if (r >= ay) r -= ay;
    if (r < 0.0) r += ay;
    return (x < 0.0) ? -r : r;
}

double sqrt(double x)
{
    if (is_nan_d(x) || x < 0.0) return 0.0 / 0.0;
    if (x == 0.0 || !is_finite_d(x)) return x;
    uint64_t u = dbl_to_u64(x);
    int exp = (int)((u >> 52) & 0x7FFu) - 1023;
    double m = u64_to_dbl((u & 0x000FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL);
    if (exp & 1) { m *= 2.0; exp -= 1; }
    double g = 0.5 * (1.0 + m);
    for (int i = 0; i < 6; i++) g = 0.5 * (g + m / g);
    uint64_t gu = dbl_to_u64(g) + (((uint64_t)(int64_t)(exp / 2)) << 52);
    return u64_to_dbl(gu);
}

double cbrt(double x)
{
    if (is_nan_d(x) || x == 0.0 || !is_finite_d(x)) return x;
    int neg = (x < 0.0);
    double ax = neg ? -x : x;
    uint64_t u = dbl_to_u64(ax);
    int exp = (int)((u >> 52) & 0x7FFu) - 1023;
    int exp3 = exp / 3;
    int rem = exp - exp3 * 3;
    if (rem < 0) { rem += 3; exp3 -= 1; }
    double m = u64_to_dbl((u & 0x000FFFFFFFFFFFFFULL) | ((uint64_t)(1023 + rem) << 52));
    double g = 1.0 + (m - 1.0) * 0.3333333333333333;
    for (int i = 0; i < 7; i++) g = (2.0 * g + m / (g * g)) * (1.0 / 3.0);
    double r = u64_to_dbl(dbl_to_u64(g) + (((uint64_t)(int64_t)exp3) << 52));
    return neg ? -r : r;
}

static const double NJ_PI      = 3.14159265358979323846;
static const double NJ_HALF_PI = 1.57079632679489661923;
static const double NJ_TWO_PI  = 6.28318530717958647693;
static const double NJ_LN2     = 0.69314718055994530942;
static const double NJ_LN10    = 2.30258509299404568402;

static double poly_sin_reduced(double x)
{
    double x2 = x * x;
    return x * (1.0 + x2 * (-1.0/6.0 + x2 * (1.0/120.0 + x2 * (-1.0/5040.0 +
           x2 * (1.0/362880.0 + x2 * (-1.0/39916800.0 + x2 * (1.0/6227020800.0)))))));
}

static double poly_cos_reduced(double x)
{
    double x2 = x * x;
    return 1.0 + x2 * (-0.5 + x2 * (1.0/24.0 + x2 * (-1.0/720.0 +
           x2 * (1.0/40320.0 + x2 * (-1.0/3628800.0 + x2 * (1.0/479001600.0))))));
}

static void sincos_range(double x, double *s_out, double *c_out)
{
    double n_d = rint(x / NJ_HALF_PI);
    double r = x - n_d * NJ_HALF_PI;
    int q = ((int)(int64_t)n_d) & 3;
    double sr = poly_sin_reduced(r);
    double cr = poly_cos_reduced(r);
    if (q == 0)      { *s_out = sr;  *c_out = cr;  }
    else if (q == 1) { *s_out = cr;  *c_out = -sr; }
    else if (q == 2) { *s_out = -sr; *c_out = -cr; }
    else             { *s_out = -cr; *c_out = sr;  }
}

double sin(double x)
{
    if (!is_finite_d(x)) return 0.0 / 0.0;
    double s, c;
    if (x > 1e8 || x < -1e8) x = fmod(x, NJ_TWO_PI);
    sincos_range(x, &s, &c);
    return s;
}

double cos(double x)
{
    if (!is_finite_d(x)) return 0.0 / 0.0;
    double s, c;
    if (x > 1e8 || x < -1e8) x = fmod(x, NJ_TWO_PI);
    sincos_range(x, &s, &c);
    return c;
}

double tan(double x)
{
    if (!is_finite_d(x)) return 0.0 / 0.0;
    double s, c;
    if (x > 1e8 || x < -1e8) x = fmod(x, NJ_TWO_PI);
    sincos_range(x, &s, &c);
    return s / c;
}

double atan(double x)
{
    if (is_nan_d(x)) return x;
    int neg = 0, rec = 0, hi = 0;
    if (x < 0.0) { neg = 1; x = -x; }
    if (!is_finite_d(x)) return neg ? -NJ_HALF_PI : NJ_HALF_PI;
    if (x > 1.0) { rec = 1; x = 1.0 / x; }
    if (x > 0.2679491924311227) {
        hi = 1;
        x = (x * 1.7320508075688772 - 1.0) / (1.7320508075688772 + x);
    }
    double x2 = x * x;
    double a = x * (1.0 + x2 * (-1.0/3.0 + x2 * (1.0/5.0 + x2 * (-1.0/7.0 +
               x2 * (1.0/9.0 + x2 * (-1.0/11.0 + x2 * (1.0/13.0 - x2 * (1.0/15.0))))))));
    if (hi) a += 0.5235987755982989;
    if (rec) a = NJ_HALF_PI - a;
    return neg ? -a : a;
}

double atan2(double y, double x)
{
    if (is_nan_d(x) || is_nan_d(y)) return 0.0 / 0.0;
    if (x > 0.0) return atan(y / x);
    if (x < 0.0) return (y >= 0.0) ? (atan(y / x) + NJ_PI) : (atan(y / x) - NJ_PI);
    if (y > 0.0) return NJ_HALF_PI;
    if (y < 0.0) return -NJ_HALF_PI;
    return 0.0;
}

double asin(double x)
{
    if (is_nan_d(x) || x < -1.0 || x > 1.0) return 0.0 / 0.0;
    if (x == 1.0) return NJ_HALF_PI;
    if (x == -1.0) return -NJ_HALF_PI;
    return atan2(x, sqrt(1.0 - x * x));
}

double acos(double x)
{
    if (is_nan_d(x) || x < -1.0 || x > 1.0) return 0.0 / 0.0;
    return NJ_HALF_PI - asin(x);
}

double exp(double x)
{
    if (is_nan_d(x)) return x;
    if (x > 709.78) return u64_to_dbl(0x7FF0000000000000ULL);
    if (x < -745.13) return 0.0;
    int k = (int)rint(x / NJ_LN2);
    double r = x - (double)k * NJ_LN2;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i <= 14; i++) {
        term *= r / (double)i;
        sum += term;
    }
    if (k < -1022) {
        return sum * u64_to_dbl((uint64_t)(1023 + k + 500) << 52) *
               u64_to_dbl((uint64_t)(1023 - 500) << 52);
    }
    return sum * u64_to_dbl((uint64_t)(1023 + k) << 52);
}

double log(double x)
{
    if (is_nan_d(x) || x < 0.0) return 0.0 / 0.0;
    if (x == 0.0) return u64_to_dbl(0xFFF0000000000000ULL);
    if (!is_finite_d(x)) return x;
    uint64_t u = dbl_to_u64(x);
    int k = (int)((u >> 52) & 0x7FFu) - 1023;
    if (k == -1023) {
        x *= 4503599627370496.0;
        u = dbl_to_u64(x);
        k = (int)((u >> 52) & 0x7FFu) - 1023 - 52;
    }
    double m = u64_to_dbl((u & 0x000FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL);
    if (m > 1.4142135623730951) { m *= 0.5; k += 1; }
    double t = (m - 1.0) / (m + 1.0);
    double t2 = t * t;
    double p = t * (2.0 + t2 * (2.0/3.0 + t2 * (2.0/5.0 + t2 * (2.0/7.0 +
               t2 * (2.0/9.0 + t2 * (2.0/11.0 + t2 * (2.0/13.0 + t2 * (2.0/15.0))))))));
    return p + (double)k * NJ_LN2;
}

double log10(double x)
{
    return log(x) / NJ_LN10;
}

double pow(double x, double y)
{
    if (y == 0.0) return 1.0;
    if (is_nan_d(x) || is_nan_d(y)) return 0.0 / 0.0;
    if (x == 1.0) return 1.0;
    if (x > 0.0) return exp(y * log(x));
    if (x == 0.0) {
        if (y > 0.0) return 0.0;
        return u64_to_dbl(0x7FF0000000000000ULL);
    }
    double fy = floor(y);
    if (fy != y) return 0.0 / 0.0;
    double r = exp(y * log(-x));
    double y_half = floor(y * 0.5) * 2.0;
    return (y_half == y) ? r : -r;
}

#endif /* !TEST_VEEBHA_SOFTFLOAT */

#endif /* BOARD_HAS_FREESTANDING_LIBC || TEST_VEEBHA_SOFTFLOAT */
