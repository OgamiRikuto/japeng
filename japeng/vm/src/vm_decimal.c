#include "vm_decimal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>

// =============================================================================
// 1. 最大公約数 (GCD)
// =============================================================================
int64_t gcd_i64(int64_t a, int64_t b) {
    if (a == 0) return (b >= 0) ? b : -b;
    if (b == 0) return (a >= 0) ? a : -a;

    uint64_t ua = (a == INT64_MIN) ? (uint64_t)INT64_MAX + 1ULL : (uint64_t)(a < 0 ? -a : a);
    uint64_t ub = (b == INT64_MIN) ? (uint64_t)INT64_MAX + 1ULL : (uint64_t)(b < 0 ? -b : b);

    int shift = __builtin_ctzll(ua | ub);
    ua >>= __builtin_ctzll(ua);

    do {
        ub >>= __builtin_ctzll(ub);
        if (ua > ub) {
            uint64_t temp = ua;
            ua = ub;
            ub = temp;
        }
        ub -= ua;
    } while (ub != 0);

    return (int64_t)(ua << shift);
}

ObjBigInt* vm_dec_gcd(GCHeap* heap, const ObjBigInt* a, const ObjBigInt* b) {
    return vm_bi_gcd(heap, a, b);
}

// =============================================================================
// 2. 内部ヘルパー: TempBigInt 上での 10^n 倍 & 末尾ゼロ正規化
// =============================================================================
static void tbi_mul_pow10(TempBigInt* out, const TempBigInt* a, int32_t n) {
    if (n <= 0 || tbi_is_zero(a)) {
        tbi_copy(out, a);
        return;
    }

    char stack_pow[128];
    char* pow_str = ((size_t)n + 2 <= sizeof(stack_pow)) ? stack_pow : (char*)malloc((size_t)n + 2);
    pow_str[0] = '1';
    memset(pow_str + 1, '0', (size_t)n);
    pow_str[n + 1] = '\0';

    TempBigInt p10;
    tbi_from_string(&p10, pow_str, (size_t)n + 1);
    if (pow_str != stack_pow) free(pow_str);

    tbi_mul(out, a, &p10);
    tbi_free(&p10);
}

// 末尾の不要な 0 を削って scale を詰める（TempBigInt 上で完結しゴミを出さない）
static ObjDecimal* finalize_normalized_decimal(GCHeap* heap, TempBigInt* m, int32_t scale) {
    if (scale < 0) scale = 0;

    if (scale > 0 && !tbi_is_zero(m)) {
        TempBigInt ten;
        tbi_from_i64(&ten, 10);

        while (scale > 0) {
            TempBigInt q, r;
            tbi_divmod(&q, &r, m, &ten);
            if (!tbi_is_zero(&r)) {
                tbi_free(&q);
                tbi_free(&r);
                break;
            }
            tbi_free(&r);
            tbi_move(m, &q);
            scale--;
        }
        tbi_free(&ten);
    }

    ObjBigInt* mantissa = tbi_to_obj(heap, m);
    tbi_free(m);
    if (!mantissa) return NULL;
    gc_push_temp_root(heap, mantissa);
    ObjDecimal* dec = gc_new_decimal(heap, mantissa, scale);
    gc_pop_temp_root(heap);
    return dec;
}

// =============================================================================
// 3. Decimal 生成
// =============================================================================
ObjDecimal* vm_new_decimal(GCHeap* heap, ObjBigInt* mantissa, int32_t scale) {
    return gc_new_decimal(heap, mantissa, scale);
}

ObjDecimal* vm_new_decimal_from_i64(GCHeap* heap, int64_t val) {
    TempBigInt m;
    tbi_from_i64(&m, val);
    ObjBigInt* mantissa = tbi_to_obj(heap, &m);
    tbi_free(&m);
    if (!mantissa) return NULL;
    gc_push_temp_root(heap, mantissa);
    ObjDecimal* dec = gc_new_decimal(heap, mantissa, 0);
    gc_pop_temp_root(heap);
    return dec;
}

ObjDecimal* vm_new_decimal_from_string(GCHeap* heap, const char* str, size_t len) {
    char stack_buf[256];
    char* buf = (len + 1 <= sizeof(stack_buf)) ? stack_buf : (char*)malloc(len + 1);

    size_t buf_idx = 0;
    int64_t dot_pos = -1;

    for (size_t i = 0; i < len; i++) {
        if (str[i] == '.') {
            dot_pos = (int64_t)i;
        } else {
            buf[buf_idx++] = str[i];
        }
    }
    buf[buf_idx] = '\0';

    TempBigInt m;
    tbi_from_string(&m, buf, buf_idx);
    if (buf != stack_buf) free(buf);

    int32_t scale = (dot_pos == -1) ? 0 : (int32_t)((int64_t)len - 1 - dot_pos);
    ObjBigInt* mantissa = tbi_to_obj(heap, &m);
    tbi_free(&m);
    if (!mantissa) return NULL;
    gc_push_temp_root(heap, mantissa);
    ObjDecimal* dec = gc_new_decimal(heap, mantissa, scale);
    gc_pop_temp_root(heap);
    return dec;
}

ObjDecimal* vm_new_decimal_from_fraction(GCHeap* heap, const ObjBigInt* num, const ObjBigInt* den, int32_t precision) {
    if (vm_bi_is_zero(den)) return NULL;

    TempBigInt vnum, vden, scaled_num, q, r;
    tbi_from_obj_view(&vnum, num);
    tbi_from_obj_view(&vden, den);

    tbi_mul_pow10(&scaled_num, &vnum, precision);
    tbi_divmod(&q, &r, &scaled_num, &vden);
    tbi_free(&scaled_num);
    tbi_free(&r);

    ObjBigInt* mantissa = tbi_to_obj(heap, &q);
    tbi_free(&q);
    if (!mantissa) return NULL;
    gc_push_temp_root(heap, mantissa);
    ObjDecimal* dec = gc_new_decimal(heap, mantissa, precision);
    gc_pop_temp_root(heap);
    return dec;
}

// =============================================================================
// 4. 四則演算 & 比較 & 文字列化
// =============================================================================
ObjDecimal* vm_dec_add(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b) {
    int32_t max_scale = (a->scale > b->scale) ? a->scale : b->scale;

    TempBigInt va, vb, ma, mb, m_res;
    tbi_from_obj_view(&va, a->mantissa);
    tbi_from_obj_view(&vb, b->mantissa);

    tbi_mul_pow10(&ma, &va, max_scale - a->scale);
    tbi_mul_pow10(&mb, &vb, max_scale - b->scale);
    tbi_add(&m_res, &ma, &mb);

    tbi_free(&ma);
    tbi_free(&mb);

    return finalize_normalized_decimal(heap, &m_res, max_scale);
}

ObjDecimal* vm_dec_sub(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b) {
    int32_t max_scale = (a->scale > b->scale) ? a->scale : b->scale;

    TempBigInt va, vb, ma, mb, m_res;
    tbi_from_obj_view(&va, a->mantissa);
    tbi_from_obj_view(&vb, b->mantissa);

    tbi_mul_pow10(&ma, &va, max_scale - a->scale);
    tbi_mul_pow10(&mb, &vb, max_scale - b->scale);
    tbi_sub(&m_res, &ma, &mb);

    tbi_free(&ma);
    tbi_free(&mb);

    return finalize_normalized_decimal(heap, &m_res, max_scale);
}

ObjDecimal* vm_dec_mul(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b) {
    int32_t new_scale = a->scale + b->scale;

    TempBigInt va, vb, m_res;
    tbi_from_obj_view(&va, a->mantissa);
    tbi_from_obj_view(&vb, b->mantissa);
    tbi_mul(&m_res, &va, &vb);

    return finalize_normalized_decimal(heap, &m_res, new_scale);
}

ObjDecimal* vm_dec_div(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b, int32_t precision) {
    int32_t shift = precision + b->scale - a->scale;

    TempBigInt va, vb, ma_scaled, q, r;
    tbi_from_obj_view(&va, a->mantissa);
    tbi_from_obj_view(&vb, b->mantissa);

    if (shift >= 0) {
        tbi_mul_pow10(&ma_scaled, &va, shift);
    } else {
        TempBigInt one, p10, rem;
        tbi_from_i64(&one, 1);
        tbi_mul_pow10(&p10, &one, -shift);
        tbi_divmod(&ma_scaled, &rem, &va, &p10);
        tbi_free(&one);
        tbi_free(&p10);
        tbi_free(&rem);
    }

    tbi_divmod(&q, &r, &ma_scaled, &vb);
    tbi_free(&ma_scaled);
    tbi_free(&r);

    return finalize_normalized_decimal(heap, &q, precision);
}

int vm_dec_compare(const ObjDecimal* a, const ObjDecimal* b) {
    int32_t max_scale = (a->scale > b->scale) ? a->scale : b->scale;

    TempBigInt va, vb, ma, mb;
    tbi_from_obj_view(&va, a->mantissa);
    tbi_from_obj_view(&vb, b->mantissa);

    tbi_mul_pow10(&ma, &va, max_scale - a->scale);
    tbi_mul_pow10(&mb, &vb, max_scale - b->scale);

    int res = tbi_compare(&ma, &mb);

    tbi_free(&ma);
    tbi_free(&mb);
    return res;
}

char* vm_dec_to_string(const ObjDecimal* dec, size_t* out_len) {
    size_t m_len = 0;
    char* m_str = vm_bi_to_string(dec->mantissa, &m_len);

    if (dec->scale <= 0) {
        if (out_len) *out_len = m_len;
        return m_str;
    }

    bool is_neg = (m_str[0] == '-');
    const char* digits = is_neg ? (m_str + 1) : m_str;
    size_t num_digits = is_neg ? (m_len - 1) : m_len;

    size_t alloc_size = m_len + (size_t)dec->scale + 8;
    char* buf = (char*)malloc(alloc_size);
    size_t out_idx = 0;

    if (is_neg) {
        buf[out_idx++] = '-';
    }

    if (num_digits > (size_t)dec->scale) {
        size_t int_part_len = num_digits - (size_t)dec->scale;
        memcpy(buf + out_idx, digits, int_part_len);
        out_idx += int_part_len;
        buf[out_idx++] = '.';
        memcpy(buf + out_idx, digits + int_part_len, (size_t)dec->scale);
        out_idx += (size_t)dec->scale;
    } else {
        buf[out_idx++] = '0';
        buf[out_idx++] = '.';
        size_t leading_zeros = (size_t)dec->scale - num_digits;
        memset(buf + out_idx, '0', leading_zeros);
        out_idx += leading_zeros;
        memcpy(buf + out_idx, digits, num_digits);
        out_idx += num_digits;
    }

    buf[out_idx] = '\0';
    free(m_str);

    if (out_len) *out_len = out_idx;
    return buf;
}

ObjDecimal* new_static_decimal(const char* chars, size_t length, int32_t scale) {
    ObjDecimal* dec = (ObjDecimal*)calloc(1, sizeof(ObjDecimal));
    dec->header.type = OBJ_DECIMAL;
    dec->header.flags = 0;
    dec->mantissa = new_static_bigint(chars, length);
    dec->scale = (scale < 0) ? 0 : scale;
    return dec;
}
