#include "vm_calc.h"
#include "object.h"
#include "vm-error.h"
#include <string.h>
#include <stdlib.h>

// Value (SmallInt または ObjBigInt) を TempBigInt にセットするヘルパー
static inline void value_to_tbi(TempBigInt* out, Value v) {
    if (is_obj_type(v, OBJ_BIGINTEGER)) {
        tbi_from_obj_view(out, as_bigint(v));
    } else {
        tbi_from_i64(out, as_int(v));
    }
}

// -----------------------------------------------------------------------------
// 高速パス: 最適化整数演算
// -----------------------------------------------------------------------------
Value calc_add_int(GCHeap* heap, int32_t a, int32_t b) {
    int32_t res;
    if (!__builtin_add_overflow(a, b, &res)) {
        return make_int(res);
    }
    int64_t wide = (int64_t)a + (int64_t)b;
    return make_obj((Obj*)vm_bi_from_i64(heap, wide));
}

Value calc_add_int_slow(GCHeap* heap, Value a, Value b) {
    TempBigInt ta, tb, out;
    value_to_tbi(&ta, a);
    value_to_tbi(&tb, b);
    tbi_add(&out, &ta, &tb);
    tbi_free(&ta);
    tbi_free(&tb);
    return tbi_to_value_and_demote(heap, &out);
}

Value calc_sub_int(GCHeap* heap, int32_t a, int32_t b) {
    int32_t res;
    if (!__builtin_sub_overflow(a, b, &res)) {
        return make_int(res);
    }
    int64_t wide = (int64_t)a - (int64_t)b;
    return make_obj((Obj*)vm_bi_from_i64(heap, wide));
}

Value calc_sub_int_slow(GCHeap* heap, Value a, Value b) {
    TempBigInt ta, tb, out;
    value_to_tbi(&ta, a);
    value_to_tbi(&tb, b);
    tbi_sub(&out, &ta, &tb);
    tbi_free(&ta);
    tbi_free(&tb);
    return tbi_to_value_and_demote(heap, &out);
}

Value calc_mul_int(GCHeap* heap, int32_t a, int32_t b) {
    int32_t res;
    if (!__builtin_mul_overflow(a, b, &res)) {
        return make_int(res);
    }
    int64_t wide = (int64_t)a * (int64_t)b;
    return make_obj((Obj*)vm_bi_from_i64(heap, wide));
}

Value calc_mul_int_slow(GCHeap* heap, Value a, Value b) {
    TempBigInt ta, tb, out;
    value_to_tbi(&ta, a);
    value_to_tbi(&tb, b);
    tbi_mul(&out, &ta, &tb);
    tbi_free(&ta);
    tbi_free(&tb);
    return tbi_to_value_and_demote(heap, &out);
}

Value calc_div_int(GCHeap* heap, int32_t a, int32_t b) {
    if (b == 0) {
        error_runtime(ERR_DIVISION_BY_ZERO);
        return make_nil();
    }
    if (a == INT32_MIN && b == -1) {
        int64_t wide = -(int64_t)INT32_MIN;
        return make_obj((Obj*)vm_bi_from_i64(heap, wide));
    }
    return make_int(a / b);
}

Value calc_div_int_slow(GCHeap* heap, Value a, Value b) {
    TempBigInt ta, tb, q, r;
    value_to_tbi(&ta, a);
    value_to_tbi(&tb, b);
    if (tbi_is_zero(&tb)) {
        tbi_free(&ta);
        tbi_free(&tb);
        error_runtime(ERR_DIVISION_BY_ZERO);
        return make_nil();
    }
    tbi_divmod(&q, &r, &ta, &tb);
    tbi_free(&ta);
    tbi_free(&tb);
    tbi_free(&r);
    return tbi_to_value_and_demote(heap, &q);
}

Value calc_rem_int(GCHeap* heap, int32_t a, int32_t b) {
    (void)heap;
    if (b == 0) {
        error_runtime(ERR_DIVISION_BY_ZERO);
        return make_nil();
    }
    return make_int(a % b);
}

Value calc_rem_int_slow(GCHeap* heap, Value a, Value b) {
    TempBigInt ta, tb, q, r;
    value_to_tbi(&ta, a);
    value_to_tbi(&tb, b);
    if (tbi_is_zero(&tb)) {
        tbi_free(&ta);
        tbi_free(&tb);
        error_runtime(ERR_DIVISION_BY_ZERO);
        return make_nil();
    }
    tbi_divmod(&q, &r, &ta, &tb);
    tbi_free(&ta);
    tbi_free(&tb);
    tbi_free(&q);
    return tbi_to_value_and_demote(heap, &r);
}

// -----------------------------------------------------------------------------
// 整数比較 Slow Path
// -----------------------------------------------------------------------------
int calc_compare_int_slow(Value a, Value b) {
    TempBigInt ta, tb;
    value_to_tbi(&ta, a);
    value_to_tbi(&tb, b);
    int res = tbi_compare(&ta, &tb);
    tbi_free(&ta);
    tbi_free(&tb);
    return res;
}

// -----------------------------------------------------------------------------
// 文字列結合 (OP_CONCAT 用: 32B ObjString 直結)
// -----------------------------------------------------------------------------
Value calc_concat(GCHeap* heap, Value a, Value b) {
    ObjString* sa = as_string(a);
    ObjString* sb = as_string(b);
    size_t length = (size_t)sa->length + (size_t)sb->length;

    char stack_buf[256];
    char* chars = (length + 1 <= sizeof(stack_buf)) ? stack_buf : (char*)malloc(length + 1);
    memcpy(chars, string_chars(sa), sa->length);
    memcpy(chars + sa->length, string_chars(sb), sb->length);
    chars[length] = '\0';

    ObjString* str = gc_new_string(heap, chars, length);
    if (chars != stack_buf) free(chars);
    return make_obj((Obj*)str);
}

// -----------------------------------------------------------------------------
// 汎用比較 (Float / Decimal / String / BigInt 用)
// -----------------------------------------------------------------------------
int calc_compare(Value a, Value b) {
    if (a == b) return 0;
    if (is_nil(a) || is_nil(b)) return -1;
    if (is_int(a) && is_int(b)) {
        int32_t ia = as_int(a);
        int32_t ib = as_int(b);
        return (ia < ib) ? -1 : 1;
    }

    if (is_obj_type(a, OBJ_BIGINTEGER) || is_obj_type(b, OBJ_BIGINTEGER)) {
        return calc_compare_int_slow(a, b);
    }

    if (is_float(a) && is_float(b)) {
        double fa = as_float(a);
        double fb = as_float(b);
        if (fa < fb) return -1;
        if (fa > fb) return 1;
        return 0;
    }

    if (is_obj_type(a, OBJ_DECIMAL) && is_obj_type(b, OBJ_DECIMAL)) {
        return vm_dec_compare(as_decimal(a), as_decimal(b));
    }

    if (is_obj_type(a, OBJ_STRING) && is_obj_type(b, OBJ_STRING)) {
        ObjString* sa = as_string(a);
        ObjString* sb = as_string(b);
        uint8_t min_len = (sa->length < sb->length) ? sa->length : sb->length;
        int cmp = memcmp(string_chars(sa), string_chars(sb), min_len);
        if (cmp != 0) return (cmp > 0) ? 1 : -1;
        if (sa->length < sb->length) return -1;
        if (sa->length > sb->length) return 1;
        return 0;
    }

    return (a < b) ? -1 : 1;
}

// -----------------------------------------------------------------------------
// 汎用加算 (フォールバック用)
// -----------------------------------------------------------------------------
Value calc_add(GCHeap* heap, Value a, Value b) {
    if (is_obj_type(a, OBJ_DECIMAL) || is_obj_type(b, OBJ_DECIMAL)) {
        ObjDecimal* da = is_obj_type(a, OBJ_DECIMAL) ? as_decimal(a) : vm_new_decimal_from_i64(heap, as_int(a));
        gc_push_temp_root(heap, da);
        ObjDecimal* db = is_obj_type(b, OBJ_DECIMAL) ? as_decimal(b) : vm_new_decimal_from_i64(heap, as_int(b));
        gc_push_temp_root(heap, db);

        ObjDecimal* res = vm_dec_add(heap, da, db);

        gc_pop_temp_root(heap);
        gc_pop_temp_root(heap);
        return make_obj((Obj*)res);
    }

    if (is_float(a) || is_float(b)) {
        double fa = is_float(a) ? as_float(a) : (double)as_int(a);
        double fb = is_float(b) ? as_float(b) : (double)as_int(b);
        return make_float(fa + fb);
    }

    error_runtime(ERR_TYPE_OP_ADD);
    return make_nil();
}
