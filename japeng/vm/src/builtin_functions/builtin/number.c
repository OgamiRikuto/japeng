#include "common.h"
#include "vm_bigint.h"
#include "vm_decimal.h"
#include "vm.h"
#include "builtins.h"

#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>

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

static bool native_float_toString(VM* vm, uint8_t arg_count) 
{
    Value receiver = pop(vm);
    char buf[64];
    int len = snprintf(buf, sizeof(buf), "%g", as_float(receiver));
    ObjString* str = gc_new_string(&vm->heap, buf, len);
    push(vm, make_obj((Obj*)str));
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

void setup_number(VM* vm) 
{
    // Integer クラス
    vm->class_integer = vm_new_class(sym_Integer, vm->class_object);
    table_set(vm->globals, sym_Integer, make_obj((Obj*)vm->class_integer));
    vm_define_native(vm->class_integer, "pow", native_int_pow);
    vm_define_native(vm->class_integer, "gcd", native_int_gcd);
    vm_define_native(vm->class_integer, "toString", native_int_toString);

    // Float クラス
    vm->class_float = vm_new_class(sym_Float, vm->class_object);
    table_set(vm->globals, sym_Float, make_obj((Obj*)vm->class_float));
    vm_define_native(vm->class_float, "toString", native_float_toString);

    // Decimal クラス (★ 第3引数はスーパークラスなので vm->class_object を指定！)
    vm->class_decimal = vm_new_class(sym_Decimal, vm->class_object);
    table_set(vm->globals, sym_Decimal, make_obj((Obj*)vm->class_decimal));
    vm_define_native(vm->class_decimal, "toString", native_decimal_toString);
}
