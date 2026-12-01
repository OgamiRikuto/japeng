#include "vm_bigint.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>

// -----------------------------------------------------------------------------
// TempBigInt 基本管理
// -----------------------------------------------------------------------------
void tbi_init(TempBigInt* t, uint32_t init_cap) {
    if (init_cap == 0) init_cap = 1;
    if (init_cap <= TEMP_BI_INLINE_CAP) {
        t->digits = t->inline_buf;
        t->capacity = TEMP_BI_INLINE_CAP;
        t->is_heap = false;
    } else {
        t->digits = (uint32_t*)malloc(sizeof(uint32_t) * init_cap);
        t->capacity = init_cap;
        t->is_heap = true;
    }
    t->digits[0] = 0;
    t->length = 1;
    t->sign = true;
}

void tbi_free(TempBigInt* t) {
    if (t != NULL && t->is_heap && t->digits != NULL) {
        free(t->digits);
        t->digits = NULL;
        t->is_heap = false;
    }
}

void tbi_move(TempBigInt* dst, TempBigInt* src) {
    if (dst == src) return;
    tbi_free(dst);
    dst->length = src->length;
    dst->sign = src->sign;
    if (src->is_heap) {
        dst->digits = src->digits;
        dst->capacity = src->capacity;
        dst->is_heap = true;
        src->digits = NULL;
        src->is_heap = false;
    } else {
        dst->digits = dst->inline_buf;
        dst->capacity = TEMP_BI_INLINE_CAP;
        dst->is_heap = false;
        memcpy(dst->inline_buf, src->inline_buf, sizeof(uint32_t) * src->length);
    }
}

void tbi_swap(TempBigInt* a, TempBigInt* b) {
    if (a == b) return;
    TempBigInt tmp;
    tmp.is_heap = false;
    tbi_move(&tmp, a);
    tbi_move(a, b);
    tbi_move(b, &tmp);
    tbi_free(&tmp);
}

static void tbi_ensure_cap(TempBigInt* t, uint32_t needed) {
    if (needed <= t->capacity) return;
    uint32_t new_cap = t->capacity * 2;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    uint32_t* new_buf = (uint32_t*)malloc(sizeof(uint32_t) * new_cap);
    memcpy(new_buf, t->digits, sizeof(uint32_t) * t->length);
    if (t->is_heap) {
        free(t->digits);
    }
    t->digits = new_buf;
    t->capacity = new_cap;
    t->is_heap = true;
}

static void tbi_trim(TempBigInt* t) {
    while (t->length > 1 && t->digits[t->length - 1] == 0) {
        t->length--;
    }
    if (t->length == 1 && t->digits[0] == 0) {
        t->sign = true;
    }
}

void tbi_from_obj_view(TempBigInt* t, const ObjBigInt* obj) {
    t->digits = obj->digits;
    t->length = obj->length;
    t->capacity = obj->capacity;
    t->sign = obj->sign;
    t->is_heap = false;
}

void tbi_from_i64(TempBigInt* t, int64_t val) {
    tbi_init(t, 2);
    uint64_t uval;
    if (val < 0) {
        t->sign = false;
        uval = (val == INT64_MIN) ? ((uint64_t)INT64_MAX + 1ULL) : (uint64_t)(-val);
    } else {
        t->sign = true;
        uval = (uint64_t)val;
    }

    t->digits[0] = (uint32_t)(uval & 0xFFFFFFFFULL);
    uint32_t high = (uint32_t)(uval >> 32);
    if (high > 0) {
        t->digits[1] = high;
        t->length = 2;
    } else {
        t->length = 1;
    }
}

void tbi_copy(TempBigInt* dst, const TempBigInt* src) {
    tbi_init(dst, src->length);
    dst->length = src->length;
    dst->sign = src->sign;
    memcpy(dst->digits, src->digits, sizeof(uint32_t) * src->length);
}

ObjBigInt* tbi_to_obj(GCHeap* heap, const TempBigInt* t) {
    ObjBigInt* bi = gc_new_bigint(heap, t->length);
    if (!bi) return NULL;
    bi->length = t->length;
    bi->sign = t->sign;
    memcpy(bi->digits, t->digits, sizeof(uint32_t) * t->length);
    return bi;
}

Value tbi_to_value_and_demote(GCHeap* heap, TempBigInt* t) {
    tbi_trim(t);
    if (t->length == 1) {
        uint32_t u = t->digits[0];
        if (t->sign && u <= (uint32_t)INT32_MAX) {
            int32_t val = (int32_t)u;
            tbi_free(t);
            return make_int(val);
        }
        if (!t->sign) {
            if (u <= (uint32_t)INT32_MAX) {
                int32_t val = -(int32_t)u;
                tbi_free(t);
                return make_int(val);
            } else if (u == 0x80000000U) {
                tbi_free(t);
                return make_int(INT32_MIN);
            }
        }
    }
    ObjBigInt* bi = tbi_to_obj(heap, t);
    tbi_free(t);
    return make_obj((Obj*)bi);
}

bool tbi_is_zero(const TempBigInt* t) {
    return (t == NULL) || (t->length == 0) || (t->length == 1 && t->digits[0] == 0);
}

// -----------------------------------------------------------------------------
// TempBigInt 比較
// -----------------------------------------------------------------------------
int tbi_compare_abs(const TempBigInt* lhs, const TempBigInt* rhs) {
    if (lhs->length != rhs->length) {
        return (lhs->length > rhs->length) ? 1 : -1;
    }
    for (int64_t idx = (int64_t)lhs->length - 1; idx >= 0; idx--) {
        if (lhs->digits[idx] == rhs->digits[idx]) continue;
        return (lhs->digits[idx] > rhs->digits[idx]) ? 1 : -1;
    }
    return 0;
}

int tbi_compare(const TempBigInt* lhs, const TempBigInt* rhs) {
    if (lhs->sign != rhs->sign) {
        return lhs->sign ? 1 : -1;
    }
    if (lhs->length != rhs->length) {
        if (lhs->sign) return (lhs->length > rhs->length) ? 1 : -1;
        else           return (lhs->length < rhs->length) ? 1 : -1;
    }
    for (int64_t idx = (int64_t)lhs->length - 1; idx >= 0; idx--) {
        if (lhs->digits[idx] == rhs->digits[idx]) continue;
        bool greater = lhs->digits[idx] > rhs->digits[idx];
        return (lhs->sign == greater) ? 1 : -1;
    }
    return 0;
}

// -----------------------------------------------------------------------------
// TempBigInt シフト演算
// -----------------------------------------------------------------------------
static void tbi_shl(TempBigInt* out, const TempBigInt* a, size_t shift_bits) {
    if (shift_bits == 0 || tbi_is_zero(a)) {
        tbi_copy(out, a);
        return;
    }

    uint32_t word_shift = (uint32_t)(shift_bits / 32);
    int bit_shift = (int)(shift_bits % 32);

    uint32_t max_len = a->length + word_shift + 1;
    tbi_init(out, max_len);
    out->sign = a->sign;
    memset(out->digits, 0, sizeof(uint32_t) * word_shift);

    if (bit_shift == 0) {
        memcpy(out->digits + word_shift, a->digits, sizeof(uint32_t) * a->length);
        out->length = a->length + word_shift;
    } else {
        uint32_t carry = 0;
        for (uint32_t i = 0; i < a->length; i++) {
            uint64_t cur = ((uint64_t)a->digits[i] << bit_shift) | carry;
            out->digits[word_shift + i] = (uint32_t)cur;
            carry = (uint32_t)(cur >> 32);
        }
        uint32_t final_len = a->length + word_shift;
        if (carry > 0) {
            out->digits[final_len++] = carry;
        }
        out->length = final_len;
    }
    tbi_trim(out);
}

static void tbi_shr(TempBigInt* out, const TempBigInt* a, size_t shift_bits) {
    uint32_t word_shift = (uint32_t)(shift_bits / 32);
    int bit_shift = (int)(shift_bits % 32);

    if (word_shift >= a->length) {
        tbi_init(out, 1);
        return;
    }

    uint32_t new_len = a->length - word_shift;
    tbi_init(out, new_len);
    out->sign = a->sign;

    if (bit_shift == 0) {
        memcpy(out->digits, a->digits + word_shift, sizeof(uint32_t) * new_len);
        out->length = new_len;
    } else {
        uint32_t carry = 0;
        for (int64_t i = (int64_t)a->length - 1; i >= (int64_t)word_shift; i--) {
            uint64_t cur = ((uint64_t)carry << 32) | a->digits[i];
            out->digits[i - word_shift] = (uint32_t)(cur >> bit_shift);
            carry = a->digits[i] & ((1U << bit_shift) - 1);
        }
        out->length = new_len;
    }
    tbi_trim(out);
}

// -----------------------------------------------------------------------------
// TempBigInt 加減算
// -----------------------------------------------------------------------------
static void tbi_add_abs(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs) {
    tbi_init(out, lhs->length + 1);
    uint64_t carry = 0;
    uint32_t idx = 0;

    for (; idx < rhs->length; idx++) {
        uint64_t sum = (uint64_t)lhs->digits[idx] + (uint64_t)rhs->digits[idx] + carry;
        out->digits[idx] = (uint32_t)sum;
        carry = sum >> 32;
    }
    for (; idx < lhs->length; idx++) {
        uint64_t sum = (uint64_t)lhs->digits[idx] + carry;
        out->digits[idx] = (uint32_t)sum;
        carry = sum >> 32;
    }
    if (carry > 0) {
        out->digits[idx++] = (uint32_t)carry;
    }
    out->length = idx;
    out->sign = true;
}

static void tbi_sub_abs(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs) {
    tbi_init(out, lhs->length);
    uint64_t borrow = 0;
    uint32_t idx = 0;

    for (; idx < rhs->length; idx++) {
        uint64_t l = lhs->digits[idx];
        uint64_t r = (uint64_t)rhs->digits[idx] + borrow;
        if (l < r) {
            out->digits[idx] = (uint32_t)((l + (1ULL << 32)) - r);
            borrow = 1;
        } else {
            out->digits[idx] = (uint32_t)(l - r);
            borrow = 0;
        }
    }
    for (; idx < lhs->length; idx++) {
        uint64_t l = lhs->digits[idx];
        if (l < borrow) {
            out->digits[idx] = (uint32_t)((l + (1ULL << 32)) - borrow);
            borrow = 1;
        } else {
            out->digits[idx] = (uint32_t)(l - borrow);
            borrow = 0;
        }
    }
    out->length = lhs->length;
    out->sign = true;
    tbi_trim(out);
}

void tbi_add(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs) {
    if (lhs->sign == rhs->sign) {
        if (tbi_compare_abs(lhs, rhs) >= 0) {
            tbi_add_abs(out, lhs, rhs);
        } else {
            tbi_add_abs(out, rhs, lhs);
        }
        out->sign = lhs->sign;
        return;
    }

    if (tbi_compare_abs(lhs, rhs) >= 0) {
        tbi_sub_abs(out, lhs, rhs);
        out->sign = lhs->sign;
    } else {
        tbi_sub_abs(out, rhs, lhs);
        out->sign = rhs->sign;
    }
}

void tbi_sub(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs) {
    if (lhs->sign != rhs->sign) {
        if (tbi_compare_abs(lhs, rhs) >= 0) {
            tbi_add_abs(out, lhs, rhs);
        } else {
            tbi_add_abs(out, rhs, lhs);
        }
        out->sign = lhs->sign;
        return;
    }

    if (tbi_compare_abs(lhs, rhs) >= 0) {
        tbi_sub_abs(out, lhs, rhs);
        out->sign = lhs->sign;
    } else {
        tbi_sub_abs(out, rhs, lhs);
        out->sign = !lhs->sign;
    }
}

// -----------------------------------------------------------------------------
// TempBigInt 乗算
// -----------------------------------------------------------------------------
void tbi_mul(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs) {
    uint32_t res_len = lhs->length + rhs->length;
    tbi_init(out, res_len);
    memset(out->digits, 0, sizeof(uint32_t) * res_len);

    for (uint32_t i = 0; i < lhs->length; i++) {
        uint64_t carry = 0;
        for (uint32_t j = 0; j < rhs->length; j++) {
            uint64_t cur = (uint64_t)out->digits[i + j]
                         + (uint64_t)lhs->digits[i] * rhs->digits[j]
                         + carry;
            out->digits[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        out->digits[i + rhs->length] += (uint32_t)carry;
    }

    out->length = res_len;
    out->sign = !(lhs->sign ^ rhs->sign);
    tbi_trim(out);
}

// -----------------------------------------------------------------------------
// TempBigInt 除算・剰余 (Knuth Algorithm D)
// -----------------------------------------------------------------------------
static void tbi_divmod_abs(const TempBigInt* u, const TempBigInt* v, TempBigInt* out_q, TempBigInt* out_r) {
    int cmp = tbi_compare_abs(u, v);
    if (cmp < 0) {
        tbi_init(out_q, 1);
        tbi_copy(out_r, u);
        out_r->sign = true;
        return;
    }

    if (v->length == 1) {
        uint32_t divisor = v->digits[0];
        tbi_init(out_q, u->length);
        uint64_t rem = 0;

        for (int64_t i = (int64_t)u->length - 1; i >= 0; i--) {
            uint64_t cur = (rem << 32) | u->digits[i];
            out_q->digits[i] = (uint32_t)(cur / divisor);
            rem = cur % divisor;
        }
        out_q->length = u->length;
        out_q->sign = true;
        tbi_trim(out_q);

        tbi_init(out_r, 1);
        out_r->digits[0] = (uint32_t)rem;
        out_r->length = 1;
        out_r->sign = true;
        return;
    }

    uint32_t n = v->length;
    uint32_t m = u->length - n;

    int shift = __builtin_clz(v->digits[n - 1]);
    TempBigInt un, vn;
    tbi_shl(&un, u, (size_t)shift);
    tbi_shl(&vn, v, (size_t)shift);

    if (un.length == u->length) {
        tbi_ensure_cap(&un, un.length + 1);
        un.digits[un.length++] = 0;
    }

    tbi_init(out_q, m + 1);
    out_q->length = m + 1;
    out_q->sign = true;

    for (int64_t j = (int64_t)m; j >= 0; j--) {
        uint64_t u_high = ((uint64_t)un.digits[j + n] << 32) | un.digits[j + n - 1];
        uint64_t qhat = u_high / vn.digits[n - 1];
        uint64_t rhat = u_high % vn.digits[n - 1];

        while (qhat >= (1ULL << 32) ||
               (qhat * vn.digits[n - 2] > ((rhat << 32) | un.digits[j + n - 2]))) {
            qhat--;
            rhat += vn.digits[n - 1];
            if (rhat >= (1ULL << 32)) break;
        }

        int64_t borrow = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint64_t p = qhat * vn.digits[i];
            int64_t diff = (int64_t)un.digits[j + i] - borrow - (uint32_t)p;
            un.digits[j + i] = (uint32_t)diff;
            borrow = (p >> 32) - (diff >> 32);
        }
        int64_t diff = (int64_t)un.digits[j + n] - borrow;
        un.digits[j + n] = (uint32_t)diff;

        if (diff < 0) {
            qhat--;
            uint64_t carry = 0;
            for (uint32_t i = 0; i < n; i++) {
                uint64_t sum = (uint64_t)un.digits[j + i] + vn.digits[i] + carry;
                un.digits[j + i] = (uint32_t)sum;
                carry = sum >> 32;
            }
            un.digits[j + n] += (uint32_t)carry;
        }

        out_q->digits[j] = (uint32_t)qhat;
    }

    tbi_trim(out_q);

    un.length = n;
    tbi_trim(&un);
    tbi_shr(out_r, &un, (size_t)shift);

    tbi_free(&un);
    tbi_free(&vn);
}

void tbi_divmod(TempBigInt* out_q, TempBigInt* out_r, const TempBigInt* lhs, const TempBigInt* rhs) {
    tbi_divmod_abs(lhs, rhs, out_q, out_r);
    out_q->sign = !(lhs->sign ^ rhs->sign);
    if (out_q->length == 1 && out_q->digits[0] == 0) out_q->sign = true;
    out_r->sign = lhs->sign;
    if (out_r->length == 1 && out_r->digits[0] == 0) out_r->sign = true;
}

// -----------------------------------------------------------------------------
// TempBigInt 文字列相互変換
// -----------------------------------------------------------------------------
static void tbi_mul_add_chunk(TempBigInt* t, uint32_t base_mul, uint32_t chunk) {
    uint64_t carry = chunk;
    for (uint32_t i = 0; i < t->length; i++) {
        uint64_t cur = (uint64_t)t->digits[i] * base_mul + carry;
        t->digits[i] = (uint32_t)cur;
        carry = cur >> 32;
    }
    if (carry > 0) {
        tbi_ensure_cap(t, t->length + 1);
        t->digits[t->length++] = (uint32_t)carry;
    }
}

void tbi_from_string(TempBigInt* t, const char* str, size_t len) {
    if (str == NULL || len == 0) {
        tbi_init(t, 1);
        return;
    }

    size_t start = 0;
    bool sign = true;
    if (str[0] == '+' || str[0] == '-') {
        sign = (str[0] == '+');
        start = 1;
    }

    tbi_init(t, 4);
    t->sign = sign;

    size_t i = start;
    while (i < len) {
        size_t chunk_len = 0;
        uint32_t chunk_val = 0;
        while (i < len && chunk_len < 9) {
            char c = str[i++];
            if (c >= '0' && c <= '9') {
                chunk_val = chunk_val * 10 + (uint32_t)(c - '0');
                chunk_len++;
            }
        }
        if (chunk_len > 0) {
            uint32_t base_mul = 1;
            for (size_t k = 0; k < chunk_len; k++) base_mul *= 10;
            tbi_mul_add_chunk(t, base_mul, chunk_val);
        }
    }
    tbi_trim(t);
}

char* tbi_to_string(const TempBigInt* t, size_t* out_len) {
    if (t == NULL || tbi_is_zero(t)) {
        char* res = (char*)malloc(2);
        strcpy(res, "0");
        if (out_len) *out_len = 1;
        return res;
    }

    TempBigInt copy, base;
    tbi_copy(&copy, t);
    copy.sign = true;

    tbi_init(&base, 1);
    base.digits[0] = 1000000000U;

    size_t max_chunks = ((size_t)t->length * 10 / 9) + 2;
    uint32_t* chunks = (uint32_t*)malloc(sizeof(uint32_t) * max_chunks);
    size_t chunk_count = 0;

    while (!tbi_is_zero(&copy)) {
        TempBigInt q, r;
        tbi_divmod_abs(&copy, &base, &q, &r);
        chunks[chunk_count++] = r.digits[0];
        tbi_free(&copy);
        tbi_free(&r);
        tbi_move(&copy, &q);
    }
    tbi_free(&copy);
    tbi_free(&base);

    size_t buf_size = (size_t)t->length * 10 + 4;
    char* buf = (char*)malloc(buf_size);
    size_t out_idx = 0;

    if (!t->sign) {
        buf[out_idx++] = '-';
    }

    out_idx += sprintf(buf + out_idx, "%u", chunks[chunk_count - 1]);
    for (int64_t i = (int64_t)chunk_count - 2; i >= 0; i--) {
        out_idx += sprintf(buf + out_idx, "%09u", chunks[i]);
    }
    buf[out_idx] = '\0';
    free(chunks);

    if (out_len) *out_len = out_idx;
    return buf;
}

// -----------------------------------------------------------------------------
// VM 公開 API (32Bスロット + Slab 直結)
// -----------------------------------------------------------------------------
ObjBigInt* vm_bi_from_i64(GCHeap* heap, int64_t val) {
    TempBigInt t;
    tbi_from_i64(&t, val);
    ObjBigInt* res = tbi_to_obj(heap, &t);
    tbi_free(&t);
    return res;
}

ObjBigInt* vm_new_bi_from_string(GCHeap* heap, const char* str, size_t len) {
    TempBigInt t;
    tbi_from_string(&t, str, len);
    ObjBigInt* res = tbi_to_obj(heap, &t);
    tbi_free(&t);
    return res;
}

Value vm_bi_to_value_and_demote(GCHeap* heap, ObjBigInt* bi) {
    TempBigInt view;
    tbi_from_obj_view(&view, bi);
    tbi_trim(&view);
    bi->length = view.length;
    bi->sign = view.sign;

    if (bi->length == 1) {
        uint32_t u = bi->digits[0];
        if (bi->sign && u <= (uint32_t)INT32_MAX) {
            return make_int((int32_t)u);
        }
        if (!bi->sign) {
            if (u <= (uint32_t)INT32_MAX) return make_int(-(int32_t)u);
            if (u == 0x80000000U)          return make_int(INT32_MIN);
        }
    }
    (void)heap;
    return make_obj((Obj*)bi);
}

int vm_bi_compare_abs(const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    return tbi_compare_abs(&a, &b);
}

int vm_compare_bi(const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    return tbi_compare(&a, &b);
}

ObjBigInt* vm_bi_shl(GCHeap* heap, const ObjBigInt* a, size_t shift_bits) {
    TempBigInt va, out;
    tbi_from_obj_view(&va, a);
    tbi_shl(&out, &va, shift_bits);
    ObjBigInt* res = tbi_to_obj(heap, &out);
    tbi_free(&out);
    return res;
}

ObjBigInt* vm_bi_shr(GCHeap* heap, const ObjBigInt* a, size_t shift_bits) {
    TempBigInt va, out;
    tbi_from_obj_view(&va, a);
    tbi_shr(&out, &va, shift_bits);
    ObjBigInt* res = tbi_to_obj(heap, &out);
    tbi_free(&out);
    return res;
}

ObjBigInt* vm_bi_add(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b, out;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    tbi_add(&out, &a, &b);
    ObjBigInt* res = tbi_to_obj(heap, &out);
    tbi_free(&out);
    return res;
}

ObjBigInt* vm_bi_sub(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b, out;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    tbi_sub(&out, &a, &b);
    ObjBigInt* res = tbi_to_obj(heap, &out);
    tbi_free(&out);
    return res;
}

ObjBigInt* vm_bi_mul(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b, out;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    tbi_mul(&out, &a, &b);
    ObjBigInt* res = tbi_to_obj(heap, &out);
    tbi_free(&out);
    return res;
}

ObjBigInt* vm_bi_div(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b, q, r;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    tbi_divmod(&q, &r, &a, &b);
    tbi_free(&r);
    ObjBigInt* res = tbi_to_obj(heap, &q);
    tbi_free(&q);
    return res;
}

ObjBigInt* vm_bi_mod(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs) {
    TempBigInt a, b, q, r;
    tbi_from_obj_view(&a, lhs);
    tbi_from_obj_view(&b, rhs);
    tbi_divmod(&q, &r, &a, &b);
    tbi_free(&q);
    ObjBigInt* res = tbi_to_obj(heap, &r);
    tbi_free(&r);
    return res;
}

ObjBigInt* vm_bi_pow(GCHeap* heap, const ObjBigInt* base, uint64_t exp) {
    if (exp == 0) return vm_bi_from_i64(heap, 1);
    if (vm_bi_is_zero(base)) return vm_bi_from_i64(heap, 0);

    TempBigInt result, cur, vbase;
    tbi_from_i64(&result, 1);
    tbi_from_obj_view(&vbase, base);
    tbi_copy(&cur, &vbase);

    while (exp > 0) {
        if (exp & 1) {
            TempBigInt next_res;
            tbi_mul(&next_res, &result, &cur);
            tbi_move(&result, &next_res);
        }
        exp >>= 1;
        if (exp > 0) {
            TempBigInt next_cur;
            tbi_mul(&next_cur, &cur, &cur);
            tbi_move(&cur, &next_cur);
        }
    }

    tbi_free(&cur);
    ObjBigInt* res = tbi_to_obj(heap, &result);
    tbi_free(&result);
    return res;
}

static size_t tbi_ctz(const TempBigInt* a) {
    if (tbi_is_zero(a)) return 0;
    size_t count = 0;
    for (uint32_t i = 0; i < a->length; i++) {
        if (a->digits[i] == 0) {
            count += 32;
        } else {
            count += (size_t)__builtin_ctz(a->digits[i]);
            break;
        }
    }
    return count;
}

static void tbi_shr_inplace(TempBigInt* a, size_t shift_bits) {
    if (shift_bits == 0 || tbi_is_zero(a)) return;
    uint32_t word_shift = (uint32_t)(shift_bits / 32);
    int bit_shift = (int)(shift_bits % 32);

    if (word_shift >= a->length) {
        a->digits[0] = 0;
        a->length = 1;
        a->sign = true;
        return;
    }

    uint32_t new_len = a->length - word_shift;
    if (bit_shift == 0) {
        memmove(a->digits, a->digits + word_shift, sizeof(uint32_t) * new_len);
    } else {
        for (uint32_t j = 0; j < new_len; j++) {
            uint32_t low = a->digits[j + word_shift] >> bit_shift;
            uint32_t high = (j + word_shift + 1 < a->length)
                            ? (a->digits[j + word_shift + 1] << (32 - bit_shift))
                            : 0;
            a->digits[j] = low | high;
        }
    }
    a->length = new_len;
    tbi_trim(a);
}

static void tbi_sub_inplace(TempBigInt* a, const TempBigInt* b) {
    uint64_t borrow = 0;
    for (uint32_t i = 0; i < b->length; i++) {
        uint64_t l = a->digits[i];
        uint64_t r = (uint64_t)b->digits[i] + borrow;
        if (l < r) {
            a->digits[i] = (uint32_t)((l + (1ULL << 32)) - r);
            borrow = 1;
        } else {
            a->digits[i] = (uint32_t)(l - r);
            borrow = 0;
        }
    }
    for (uint32_t i = b->length; i < a->length; i++) {
        uint64_t l = a->digits[i];
        if (l < borrow) {
            a->digits[i] = (uint32_t)((l + (1ULL << 32)) - borrow);
            borrow = 1;
        } else {
            a->digits[i] = (uint32_t)(l - borrow);
            borrow = 0;
        }
    }
    tbi_trim(a);
}

ObjBigInt* vm_bi_gcd(GCHeap* heap, const ObjBigInt* a, const ObjBigInt* b) {
    if (vm_bi_is_zero(a)) return vm_bi_abs_copy(heap, b);
    if (vm_bi_is_zero(b)) return vm_bi_abs_copy(heap, a);

    TempBigInt va, vb, u, v;
    tbi_from_obj_view(&va, a);
    tbi_from_obj_view(&vb, b);
    tbi_copy(&u, &va);
    tbi_copy(&v, &vb);
    u.sign = true;
    v.sign = true;

    size_t u_shift = tbi_ctz(&u);
    size_t v_shift = tbi_ctz(&v);
    size_t common_shift = (u_shift < v_shift) ? u_shift : v_shift;

    tbi_shr_inplace(&u, u_shift);
    tbi_shr_inplace(&v, v_shift);

    while (!tbi_is_zero(&v)) {
        int cmp = tbi_compare_abs(&u, &v);
        if (cmp > 0) tbi_swap(&u, &v);
        else if (cmp == 0) break;

        tbi_sub_inplace(&v, &u);
        size_t s = tbi_ctz(&v);
        tbi_shr_inplace(&v, s);
    }

    TempBigInt shifted;
    tbi_shl(&shifted, &u, common_shift);
    shifted.sign = true;

    tbi_free(&u);
    tbi_free(&v);

    ObjBigInt* res = tbi_to_obj(heap, &shifted);
    tbi_free(&shifted);
    return res;
}

char* vm_bi_to_string(const ObjBigInt* bi, size_t* out_len) {
    if (bi == NULL) {
        char* res = (char*)malloc(2);
        strcpy(res, "0");
        if (out_len) *out_len = 1;
        return res;
    }
    TempBigInt view;
    tbi_from_obj_view(&view, bi);
    return tbi_to_string(&view, out_len);
}

bool vm_bi_is_zero(const ObjBigInt* bi) {
    if (bi == NULL) return true;
    return (bi->length == 0) || (bi->length == 1 && bi->digits[0] == 0);
}

ObjBigInt* vm_bi_copy(GCHeap* heap, const ObjBigInt* bi) {
    if (bi == NULL) return NULL;
    ObjBigInt* copy = gc_new_bigint(heap, bi->length);
    if (!copy) return NULL;
    copy->length = bi->length;
    copy->sign = bi->sign;
    memcpy(copy->digits, bi->digits, sizeof(uint32_t) * bi->length);
    return copy;
}

ObjBigInt* vm_bi_abs_copy(GCHeap* heap, const ObjBigInt* bi) {
    ObjBigInt* copy = vm_bi_copy(heap, bi);
    if (copy != NULL) {
        copy->sign = true;
    }
    return copy;
}

ObjBigInt* new_static_bigint(const char* chars, size_t length) {
    TempBigInt t;
    tbi_from_string(&t, chars, length);

    ObjBigInt* bi = (ObjBigInt*)calloc(1, sizeof(ObjBigInt));
    bi->header.type = OBJ_BIGINTEGER;
    bi->header.flags = 0;
    bi->length = t.length;
    bi->capacity = t.length;
    bi->sign = t.sign;
    bi->digits = (uint32_t*)malloc(sizeof(uint32_t) * t.length);
    memcpy(bi->digits, t.digits, sizeof(uint32_t) * t.length);

    tbi_free(&t);
    return bi;
}
