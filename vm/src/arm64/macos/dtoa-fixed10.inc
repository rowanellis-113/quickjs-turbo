/* Exact guarded 128-bit binary64 formatter for toFixed/toPrecision/toExponential.
 * Uses the existing qjs_schub_pow10[617] table with a strict midpoint guard band;
 * any exact tie or out-of-range case returns -1 to fall back to js_dtoa(). MIT. */
static const uint64_t qjs_pow10_u64[19] = {
    UINT64_C(1),
    UINT64_C(10),
    UINT64_C(100),
    UINT64_C(1000),
    UINT64_C(10000),
    UINT64_C(100000),
    UINT64_C(1000000),
    UINT64_C(10000000),
    UINT64_C(100000000),
    UINT64_C(1000000000),
    UINT64_C(10000000000),
    UINT64_C(100000000000),
    UINT64_C(1000000000000),
    UINT64_C(10000000000000),
    UINT64_C(100000000000000),
    UINT64_C(1000000000000000),
    UINT64_C(10000000000000000),
    UINT64_C(100000000000000000),
    UINT64_C(1000000000000000000),
};

static inline int64_t qjs_schub_round_u64(uint64_t c, int32_t q_exp, int32_t k)
{
    if (unlikely(k < -324 || k > 292))
        return -1;
    int32_t r = qjs_ashr64((int64_t)(-k) * 217706, 16);
    int32_t s = 62 - (q_exp + r);
    if (unlikely(s < 1 || s > 126))
        return -1;
    const QJSSchubPow10 *pow10 = &qjs_schub_pow10[k + 324];
    __uint128_t p_lo = (__uint128_t)c * pow10->g0;
    __uint128_t p_hi = (__uint128_t)c * pow10->g1 + (p_lo >> 64);
    __uint128_t q128 = p_hi >> s;
    if (unlikely(q128 >= (UINT64_C(1) << 61)))
        return -1;
    uint64_t q = (uint64_t)q128;
    uint64_t frac = (s >= 64) ? (uint64_t)(p_hi >> (s - 64))
                              : ((uint64_t)(p_hi << (64 - s)) | ((uint64_t)p_lo >> s));
    const uint64_t half = UINT64_C(0x8000000000000000);
    const uint64_t eps = UINT64_C(1) << 54;
    if (frac < half - eps)
        return (int64_t)q;
    if (frac > half + eps)
        return (int64_t)(q + 1u);
    return -1;
}

static int qjs_dtoa_fast_fixed10(char *buf, double d, int n_digits, int flags)
{
    uint64_t bits;
    memcpy(&bits, &d, sizeof(bits));
    uint32_t sign = (uint32_t)(bits >> 63);
    uint32_t b_exp = (uint32_t)((bits >> 52) & 0x7ffu);
    if (unlikely(b_exp == 0u || b_exp == 0x7ffu))
        return -1;
    uint64_t mant = bits & ((UINT64_C(1) << 52) - 1u);
    uint64_t c = mant | (UINT64_C(1) << 52);
    int32_t q_exp = (int32_t)b_exp - 1075;
    char *q = buf;

    if (flags == JS_DTOA_FORMAT_FRAC) {
        if (unlikely(n_digits < 0 || n_digits > 18 || b_exp >= 1075u))
            return -1;
        double ad = fabs(d);
        uint64_t ip = (uint64_t)ad;
        double fp = ad - (double)ip;
        uint64_t fq = 0;
        if (fp != 0.0) {
            uint64_t fbits;
            memcpy(&fbits, &fp, sizeof(fbits));
            uint32_t fb_exp = (uint32_t)((fbits >> 52) & 0x7ffu);
            if (unlikely(fb_exp == 0u))
                return -1;
            uint64_t fc = (fbits & ((UINT64_C(1) << 52) - 1u)) | (UINT64_C(1) << 52);
            int32_t fq_exp = (int32_t)fb_exp - 1075;
            int64_t rq = qjs_schub_round_u64(fc, fq_exp, -n_digits);
            if (unlikely(rq < 0))
                return -1;
            fq = (uint64_t)rq;
            if (unlikely(fq >= qjs_pow10_u64[n_digits])) {
                ip++;
                fq -= qjs_pow10_u64[n_digits];
            }
        }
        if (sign)
            *q++ = '-';
        q += qjs_u64_write_digits(q, ip);
        if (n_digits > 0) {
            *q++ = '.';
            char storage[24];
            const char *fbuf;
            int flen = qjs_u64_to_digits(storage, fq, &fbuf);
            if (flen < n_digits) {
                memset(q, '0', (size_t)(n_digits - flen));
                q += n_digits - flen;
            }
            memcpy(q, fbuf, (size_t)flen);
            q += flen;
        }
        *q = '\0';
        return (int)(q - buf);
    }

    if (likely((flags == JS_DTOA_FORMAT_FIXED ||
                flags == (JS_DTOA_FORMAT_FIXED | JS_DTOA_EXP_ENABLED)) &&
               n_digits >= 1 && n_digits <= 17)) {
        int32_t E = 1 + qjs_ashr64((int64_t)((int32_t)b_exp - 1024) * 315653, 20);
        int32_t k = E - n_digits;
        int64_t rq = qjs_schub_round_u64(c, q_exp, k);
        if (unlikely(rq < 0))
            return -1;
        uint64_t uq = (uint64_t)rq;
        if (unlikely(uq >= qjs_pow10_u64[n_digits])) {
            E++;
            k++;
            rq = qjs_schub_round_u64(c, q_exp, k);
            if (unlikely(rq < 0))
                return -1;
            uq = (uint64_t)rq;
            if (unlikely(uq >= qjs_pow10_u64[n_digits]))
                return -1;
        } else if (unlikely(uq < qjs_pow10_u64[n_digits - 1])) {
            E--;
            k--;
            rq = qjs_schub_round_u64(c, q_exp, k);
            if (unlikely(rq < 0))
                return -1;
            uq = (uint64_t)rq;
            if (unlikely(uq < qjs_pow10_u64[n_digits - 1] || uq >= qjs_pow10_u64[n_digits]))
                return -1;
        }
        if (sign)
            *q++ = '-';
        char storage[24];
        const char *digits;
        qjs_u64_to_digits(storage, uq, &digits);
        int P = n_digits;
        if ((flags & JS_DTOA_EXP_MASK) == JS_DTOA_EXP_ENABLED || E <= -6 || E > P) {
            *q++ = digits[0];
            if (P > 1) {
                *q++ = '.';
                memcpy(q, digits + 1, (size_t)(P - 1));
                q += P - 1;
            }
            *q++ = 'e';
            int32_t exp = E - 1;
            if (exp < 0) {
                *q++ = '-';
                exp = -exp;
            } else {
                *q++ = '+';
            }
            q += u32toa(q, (uint32_t)exp);
        } else if (E <= 0) {
            *q++ = '0';
            *q++ = '.';
            if (E < 0) {
                memset(q, '0', (size_t)(-E));
                q += -E;
            }
            memcpy(q, digits, (size_t)P);
            q += P;
        } else if (E < P) {
            memcpy(q, digits, (size_t)E);
            q += E;
            *q++ = '.';
            memcpy(q, digits + E, (size_t)(P - E));
            q += P - E;
        } else {
            memcpy(q, digits, (size_t)P);
            q += P;
        }
        *q = '\0';
        return (int)(q - buf);
    }
    return -1;
}
