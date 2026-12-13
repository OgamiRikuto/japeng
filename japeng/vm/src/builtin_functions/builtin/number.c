#include "common.h"
#include "vm_bigint.h"
#include "vm_decimal.h"
#include "vm_format.h"
#include "vm.h"
#include "builtins.h"

#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <limits.h>

static ObjDecimal* decimal_from_double(GCHeap* heap, double d)
{
    if (d == 0.0) d = 0.0; // -0.0 を 0.0 に正規化

    char gbuf[64];
    snprintf(gbuf, sizeof(gbuf), "%.15g", d);

    char* e_pos = strpbrk(gbuf, "eE");
    if (e_pos == NULL) {
        return vm_new_decimal_from_string(heap, gbuf, strlen(gbuf));
    }

    int exp = atoi(e_pos + 1);
    const char* p = gbuf;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }

    char digits[64];
    int dlen = 0;
    int frac_digits = 0;
    bool after_dot = false;
    while (p < e_pos) {
        if (*p == '.') {
            after_dot = true;
        } else {
            digits[dlen++] = *p;
            if (after_dot) frac_digits++;
        }
        p++;
    }

    int total_exp = exp - frac_digits;
    char plain[512];
    int pos = 0;
    if (neg) plain[pos++] = '-';

    if (total_exp >= 0) {
        memcpy(plain + pos, digits, (size_t)dlen);
        pos += dlen;
        memset(plain + pos, '0', (size_t)total_exp);
        pos += total_exp;
    } else {
        int scale = -total_exp;
        if (dlen > scale) {
            int int_part = dlen - scale;
            memcpy(plain + pos, digits, (size_t)int_part);
            pos += int_part;
            plain[pos++] = '.';
            memcpy(plain + pos, digits + int_part, (size_t)scale);
            pos += scale;
        } else {
            plain[pos++] = '0';
            plain[pos++] = '.';
            int zeros = scale - dlen;
            memset(plain + pos, '0', (size_t)zeros);
            pos += zeros;
            memcpy(plain + pos, digits, (size_t)dlen);
            pos += dlen;
        }
    }
    plain[pos] = '\0';
    return vm_new_decimal_from_string(heap, plain, (size_t)pos);
}

static bool native_int_pow(VM* vm, uint8_t arg_count)
{
    if (arg_count != 1) {
        error_runtime(ERR_WRONG_ARG_COUNT, 1, arg_count);
        return false;
    }
    Value exp_val = pop(vm);
    Value rec_val = pop(vm);

    bool rec_is_num = is_int(rec_val) || is_obj_type(rec_val, OBJ_BIGINTEGER);
    bool exp_is_num = is_int(exp_val) || is_obj_type(exp_val, OBJ_BIGINTEGER);

    if (!rec_is_num || !exp_is_num) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "pow", "Non-Integer");
        return false;
    }

    // 1. 指数の取得 (負数なら 0 を返す)
    uint64_t exp = 0;
    if (is_int(exp_val)) {
        int32_t iexp = as_int(exp_val);
        if (iexp < 0) {
            push(vm, make_int(0));
            return true;
        }
        exp = (uint64_t)iexp;
    } else {
        ObjBigInt* b_exp = (ObjBigInt*)as_obj(exp_val);
        if (!b_exp->sign) {
            push(vm, make_int(0));
            return true;
        }
        if (b_exp->length > 2) {
            error_runtime(ERR_FLOAT_OVERFLOW, "Exponent too large");
            return false;
        }
        exp = b_exp->digits[0];
        if (b_exp->length == 2) {
            exp |= ((uint64_t)b_exp->digits[1] << 32);
        }
    }

    ObjBigInt* base_bi = is_int(rec_val) 
                         ? vm_bi_from_i64(&vm->heap, as_int(rec_val)) 
                         : (ObjBigInt*)as_obj(rec_val);
    if (is_int(rec_val)) gc_push_temp_root(&vm->heap, base_bi);

    ObjBigInt* res_bi = vm_bi_pow(&vm->heap, base_bi, exp);

    if (is_int(rec_val)) gc_pop_temp_root(&vm->heap);

    push(vm, vm_bi_to_value_and_demote(&vm->heap, res_bi));
    return true;
}

// ★ 追加: gcd メソッド (バイナリGCD呼び出し)
static bool native_int_gcd(VM* vm, uint8_t arg_count)
{
    if (arg_count != 1) {
        error_runtime(ERR_WRONG_ARG_COUNT, 1, arg_count);
        return false;
    }
    Value b_val = pop(vm);
    Value a_val = pop(vm);

    bool a_is_num = is_int(a_val) || is_obj_type(a_val, OBJ_BIGINTEGER);
    bool b_is_num = is_int(b_val) || is_obj_type(b_val, OBJ_BIGINTEGER);

    if (!a_is_num || !b_is_num) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "gcd", "Non-Integer");
        return false;
    }

    ObjBigInt* ba = is_int(a_val) ? vm_bi_from_i64(&vm->heap, as_int(a_val)) : (ObjBigInt*)as_obj(a_val);
    if (is_int(a_val)) gc_push_temp_root(&vm->heap, ba);

    ObjBigInt* bb = is_int(b_val) ? vm_bi_from_i64(&vm->heap, as_int(b_val)) : (ObjBigInt*)as_obj(b_val);
    if (is_int(b_val)) gc_push_temp_root(&vm->heap, bb);

    ObjBigInt* res = vm_bi_gcd(&vm->heap, ba, bb);

    if (is_int(b_val)) gc_pop_temp_root(&vm->heap);
    if (is_int(a_val)) gc_pop_temp_root(&vm->heap);

    push(vm, vm_bi_to_value_and_demote(&vm->heap, res));
    return true;
}

static bool native_int_toString(VM* vm, uint8_t arg_count) 
{
    Value receiver = pop(vm);
    if (is_int(receiver)) {
        char buf[32];
        int len = snprintf(buf, sizeof(buf), "%d", as_int(receiver));
        ObjString* str = gc_new_string(&vm->heap, buf, len);
        push(vm, make_obj((Obj*)str));
        return true;
    } else {
        ObjBigInt* bi = (ObjBigInt*)as_obj(receiver);
        size_t len = 0;
        char* s = vm_bi_to_string(bi, &len);
        ObjString* str = gc_new_string(&vm->heap, s, (int)len);
        free(s);
        push(vm, make_obj((Obj*)str));
        return true;
    }
}

static bool native_int_toFloat(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }
    Value receiver = pop(vm);
    if (is_int(receiver)) {
        push(vm, make_float((double)as_int(receiver)));
        return true;
    }
    ObjBigInt* bi = (ObjBigInt*)as_obj(receiver);
    double d = 0.0;
    for (int i = (int)bi->length - 1; i >= 0; i--) {
        d = d * 4294967296.0 + (double)bi->digits[i];
        if (isinf(d)) break;
    }
    if (!bi->sign && d != 0.0) d = -d;
    push(vm, make_float(d));
    return true;
}

static bool native_int_toDecimal(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }
    Value receiver = pop(vm);
    if (is_int(receiver)) {
        ObjDecimal* dec = vm_new_decimal_from_i64(&vm->heap, (int64_t)as_int(receiver));
        push(vm, make_obj((Obj*)dec));
        return true;
    }
    ObjBigInt* bi = (ObjBigInt*)as_obj(receiver);
    gc_push_temp_root(&vm->heap, bi);
    ObjBigInt* copy = vm_bi_copy(&vm->heap, bi);
    gc_pop_temp_root(&vm->heap);

    gc_push_temp_root(&vm->heap, copy);
    ObjDecimal* dec = vm_new_decimal(&vm->heap, copy, 0);
    gc_pop_temp_root(&vm->heap);

    push(vm, make_obj((Obj*)dec));
    return true;
}

static bool native_float_toString(VM* vm, uint8_t arg_count) 
{
    Value receiver = pop(vm);
    char buf[64];
    int len = snprintf(buf, sizeof(buf), "%g", as_float(receiver));
    ObjString* str = gc_new_string(&vm->heap, buf, len);
    push(vm, make_obj((Obj*)str));
    return true;
}

static bool native_float_toInteger(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }
    Value receiver = pop(vm);
    double d = as_float(receiver);
    if (!isfinite(d)) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toInteger", "NaN or Infinity");
        return false;
    }

    double t = trunc(d);
    if (t >= (double)INT32_MIN && t <= (double)INT32_MAX) {
        push(vm, make_int((int32_t)t));
        return true;
    }

    char buf[512];
    int len = snprintf(buf, sizeof(buf), "%.0f", t);
    ObjBigInt* bi = vm_new_bi_from_string(&vm->heap, buf, (size_t)len);
    push(vm, vm_bi_to_value_and_demote(&vm->heap, bi));
    return true;
}

static bool native_float_toDecimal(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }
    Value receiver = pop(vm);
    double d = as_float(receiver);
    if (!isfinite(d)) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toDecimal", "NaN or Infinity");
        return false;
    }

    ObjDecimal* dec = decimal_from_double(&vm->heap, d);
    push(vm, make_obj((Obj*)dec));
    return true;
}

static bool native_decimal_toString(VM* vm, uint8_t arg_count) 
{
    Value receiver = pop(vm);
    ObjDecimal* dec = (ObjDecimal*)as_obj(receiver);
    size_t len = 0;
    char* s = vm_dec_to_string(dec, &len);
    ObjString* str = gc_new_string(&vm->heap, s, (int)len);
    free(s);
    push(vm, make_obj((Obj*)str));
    return true;
}

static bool native_decimal_toInteger(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }
    Value receiver = pop(vm);
    ObjDecimal* dec = (ObjDecimal*)as_obj(receiver);

    size_t len = 0;
    char* s = vm_dec_to_string(dec, &len);
    const char* dot = strchr(s, '.');
    size_t int_len = (dot != NULL) ? (size_t)(dot - s) : len;

    // "0" や "-0" (例: -0.5 の整数部) は即値 0 として返す
    if (int_len == 0 ||
        (int_len == 1 && s[0] == '0') ||
        (int_len == 2 && s[0] == '-' && s[1] == '0')) {
        free(s);
        push(vm, make_int(0));
        return true;
    }

    ObjBigInt* bi = vm_new_bi_from_string(&vm->heap, s, int_len);
    free(s);
    push(vm, vm_bi_to_value_and_demote(&vm->heap, bi));
    return true;
}

static bool native_decimal_toFloat(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }
    Value receiver = pop(vm);
    ObjDecimal* dec = (ObjDecimal*)as_obj(receiver);

    size_t len = 0;
    char* s = vm_dec_to_string(dec, &len);
    double d = strtod(s, NULL);
    free(s);
    push(vm, make_float(d));
    return true;
}

void setup_number(VM* vm) 
{
    // Integer クラス
    vm->class_integer = vm_new_class(sym_Integer, vm->class_object);
    table_set(vm->globals, sym_Integer, make_obj((Obj*)vm->class_integer));
    vm_define_native(vm->class_integer, "pow", native_int_pow);
    vm_define_native(vm->class_integer, "gcd", native_int_gcd);
    vm_define_native(vm->class_integer, "toString", native_int_toString);
    vm_define_native(vm->class_integer, "toFloat",   native_int_toFloat);
    vm_define_native(vm->class_integer, "toDecimal", native_int_toDecimal);
    vm_define_native(vm->class_integer, "format", native_int_format);

    // Float クラス
    vm->class_float = vm_new_class(sym_Float, vm->class_object);
    table_set(vm->globals, sym_Float, make_obj((Obj*)vm->class_float));
    vm_define_native(vm->class_float, "toString", native_float_toString);
    vm_define_native(vm->class_float, "toInteger", native_float_toInteger);
    vm_define_native(vm->class_float, "toDecimal", native_float_toDecimal);
    vm_define_native(vm->class_float, "format", native_float_format);

    // Decimal クラス (★ 第3引数はスーパークラスなので vm->class_object を指定！)
    vm->class_decimal = vm_new_class(sym_Decimal, vm->class_object);
    table_set(vm->globals, sym_Decimal, make_obj((Obj*)vm->class_decimal));
    vm_define_native(vm->class_decimal, "toString", native_decimal_toString);
    vm_define_native(vm->class_decimal, "toInteger", native_decimal_toInteger);
    vm_define_native(vm->class_decimal, "toFloat",   native_decimal_toFloat);
    vm_define_native(vm->class_decimal, "format", native_decimal_format);
}
