#include "vm.h"
#include "builtins.h"
#include "common.h"
#include "vm_bigint.h"
#include "gc_layout.h"
#include "gc_heap.h"
#include "vm_decimal.h"
#include "vm_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <limits.h>

static bool native_string_init(VM* vm, uint8_t arg_count)
{
    Value* args_start = vm->stack_top - arg_count;
    vm->stack_top = args_start;
    return true;
}

static bool native_string_get(VM* vm, uint8_t arg_count)
{
    if (arg_count != 1) return false;

    Value idx_val = pop(vm);
    Value receiver = pop(vm);

    ObjString* string = (ObjString*)as_obj(receiver);
    int index = (int)as_int(idx_val);

    if (index < 0) {
        error_runtime(ERR_INDEX_OUT_OF_BOUNDS, index, 0);
        return false;
    }

    const char* s = string_chars(string);
    uint32_t byte_len = string->length;

    uint32_t current_char = 0;
    uint32_t byte_pos = 0;

    while (byte_pos < byte_len && current_char < (uint32_t)index) {
        byte_pos += utf8_char_len((unsigned char)s[byte_pos]);
        current_char++;
    }

    if (byte_pos >= byte_len || current_char != (uint32_t)index) {
        uint32_t total_chars = utf8_char_count(s, byte_len);
        error_runtime(ERR_INDEX_OUT_OF_BOUNDS, index, total_chars);
        return false;
    }

    int clen = utf8_char_len((unsigned char)s[byte_pos]);
    ObjString* c = gc_new_string(&vm->heap, s + byte_pos, clen);

    push(vm, make_obj((Obj*)c));
    return true;
}

static bool native_string_length(VM* vm, uint8_t arg_count)
{
    Value receiver = pop(vm);
    ObjString* string = (ObjString*)as_obj(receiver);
    const char* s = string_chars(string);

    uint32_t char_count = utf8_char_count(s, string->length);
    push(vm, make_int((int32_t)char_count));
    return true;
}

static bool native_string_split(VM* vm, uint8_t arg_count)
{
    ObjString* delim = NULL;
    Value receiver;

    if (arg_count == 1) {
        Value arg = pop(vm);
        receiver = pop(vm);
        delim = (ObjString*)as_obj(arg);
    } else if (arg_count == 0) {
        receiver = pop(vm);
    } else {
        error_runtime(ERR_WRONG_ARG_COUNT);
        return false;
    }

    ObjString* string = (ObjString*)as_obj(receiver);
    const char* str_chars = string_chars(string);
    ObjList* list = gc_new_list(&vm->heap, 8);
    gc_push_temp_root(&vm->heap, list);

    // 引数なし: 空白・タブ文字で分割
    if (delim == NULL) {
        uint32_t i = 0;
        while (i < string->length) {
            while (i < string->length && (str_chars[i] == ' ' || str_chars[i] == '\t')) {
                i++;
            }
            if (i >= string->length) break;

            uint32_t start = i;
            while (i < string->length && !(str_chars[i] == ' ' || str_chars[i] == '\t')) {
                i++;
            }

            ObjString* part = gc_new_string(&vm->heap, str_chars + start, i - start);
            list_append(vm, list, make_obj((Obj*)part));
        }
        push(vm, make_obj((Obj*)list));
        gc_pop_temp_root(&vm->heap);
        return true;
    }

    // 引数あり: 指定デリミタで分割
    const char* delim_chars = string_chars(delim);

    if (delim->length == 0) {
        list_append(vm, list, receiver);
        push(vm, make_obj((Obj*)list));
        gc_pop_temp_root(&vm->heap);
        return true;
    }

    uint32_t start = 0;
    if (string->length >= delim->length) {
        for (uint32_t i = 0; i <= string->length - delim->length; i++) {
            if (memcmp(str_chars + i, delim_chars, delim->length) == 0) {
                uint32_t len = i - start;
                ObjString* part = gc_new_string(&vm->heap, str_chars + start, len);
                list_append(vm, list, make_obj((Obj*)part));
                i += delim->length - 1;
                start = i + 1;
            }
        }
    }

    uint32_t remaining_len = string->length - start;
    ObjString* last_part = gc_new_string(&vm->heap, str_chars + start, remaining_len);
    list_append(vm, list, make_obj((Obj*)last_part));

    push(vm, make_obj((Obj*)list));
    gc_pop_temp_root(&vm->heap);
    return true;
}

static bool native_string_trim(VM* vm, uint8_t arg_count)
{
    Value receiver = pop(vm);
    ObjString* string = (ObjString*)as_obj(receiver);
    const char* str_chars = string_chars(string);

    uint32_t start = 0;
    while (start < string->length && (str_chars[start] == ' ' || str_chars[start] == '\t')) {
        start++;
    }

    if (start == string->length) {
        ObjString* empty = gc_new_string(&vm->heap, "", 0);
        push(vm, make_obj((Obj*)empty));
        return true;
    }

    int32_t end = (int32_t)string->length - 1;
    while (end >= (int32_t)start && (str_chars[end] == ' ' || str_chars[end] == '\t')) {
        end--;
    }

    uint32_t len = (uint32_t)(end - start + 1);
    ObjString* trimmed = gc_new_string(&vm->heap, str_chars + start, len);
    push(vm, make_obj((Obj*)trimmed));
    return true;
}

static bool native_string_toString(VM* vm, uint8_t arg_count) {
    // レシーバ (self) がすでにスタックトップにあるのでそのまま返す
    return true;
}

static bool native_string_toInteger(VM* vm, uint8_t arg_count) {
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }

    Value receiver = pop(vm);
    ObjString* string = (ObjString*)as_obj(receiver);

    const char* str = string_chars(string);
    size_t len = string->length;

    // 前後の空白を除外
    size_t start = 0;
    size_t end = len;

    while (start < end && isspace((unsigned char)str[start])) {
        start++;
    }

    while (end > start && isspace((unsigned char)str[end - 1])) {
        end--;
    }

    // 空文字列
    if (start == end) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toInteger", "Empty String");
        return false;
    }

    // 符号を確認
    size_t digit_start = start;

    if (str[digit_start] == '+' || str[digit_start] == '-') {
        digit_start++;
    }

    // 数字が存在しない
    if (digit_start == end) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toInteger", "Invalid Integer");
        return false;
    }

    // 全文字が数字であることを確認
    for (size_t i = digit_start; i < end; i++) {
        if (str[i] < '0' || str[i] > '9') {
            error_runtime(ERR_NON_NUMERIC_OPERATION, "toInteger", "Invalid Integer");
            return false;
        }
    }

    ObjBigInt* bi = vm_new_bi_from_string(&vm->heap, str + start, end - start);
    push(vm, vm_bi_to_value_and_demote(&vm->heap, bi));

    return true;
}

static bool is_valid_number_str(const char* s, size_t len)
{
    size_t i = 0;
    if (i < len && (s[i] == '+' || s[i] == '-')) i++;

    size_t int_digits = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') { int_digits++; i++; }

    size_t frac_digits = 0;
    if (i < len && s[i] == '.') {
        i++;
        while (i < len && s[i] >= '0' && s[i] <= '9') { frac_digits++; i++; }
    }
    if (int_digits + frac_digits == 0) return false;

    if (i < len && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < len && (s[i] == '+' || s[i] == '-')) i++;
        size_t exp_digits = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') { exp_digits++; i++; }
        if (exp_digits == 0) return false;
    }
    return (i == len);
}

static bool native_string_toFloat(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }

    Value receiver = pop(vm);
    ObjString* string = (ObjString*)as_obj(receiver);
    const char* str = string_chars(string);
    size_t start = 0, end = string->length;

    while (start < end && isspace((unsigned char)str[start])) start++;
    while (end > start && isspace((unsigned char)str[end - 1])) end--;

    if (start == end) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toFloat", "Empty String");
        return false;
    }

    size_t sub_len = end - start;
    if (!is_valid_number_str(str + start, sub_len)) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toFloat", "Invalid Float");
        return false;
    }

    char stack_buf[128];
    char* buf = (sub_len < sizeof(stack_buf)) ? stack_buf : (char*)malloc(sub_len + 1);
    memcpy(buf, str + start, sub_len);
    buf[sub_len] = '\0';

    double d = strtod(buf, NULL);
    if (buf != stack_buf) free(buf);

    push(vm, make_float(d));
    return true;
}

static bool native_string_toDecimal(VM* vm, uint8_t arg_count)
{
    if (arg_count != 0) {
        error_runtime(ERR_WRONG_ARG_COUNT, 0, arg_count);
        return false;
    }

    Value receiver = pop(vm);
    ObjString* string = (ObjString*)as_obj(receiver);
    const char* str = string_chars(string);
    size_t start = 0, end = string->length;

    while (start < end && isspace((unsigned char)str[start])) start++;
    while (end > start && isspace((unsigned char)str[end - 1])) end--;

    if (start == end) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toDecimal", "Empty String");
        return false;
    }

    const char* s = str + start;
    size_t sub_len = end - start;
    if (!is_valid_number_str(s, sub_len)) {
        error_runtime(ERR_NON_NUMERIC_OPERATION, "toDecimal", "Invalid Decimal");
        return false;
    }

    // 符号・仮数部・指数部を分解して通常表記へ正規化
    size_t i = 0;
    bool neg = false;
    if (s[i] == '-') { neg = true; i++; }
    else if (s[i] == '+') { i++; }

    size_t e_idx = sub_len;
    for (size_t k = i; k < sub_len; k++) {
        if (s[k] == 'e' || s[k] == 'E') { e_idx = k; break; }
    }

    long exp = 0;
    if (e_idx < sub_len) {
        char exp_buf[32];
        size_t elen = sub_len - (e_idx + 1);
        if (elen >= sizeof(exp_buf)) {
            error_runtime(ERR_FLOAT_OVERFLOW, "Decimal exponent too large");
            return false;
        }
        memcpy(exp_buf, s + e_idx + 1, elen);
        exp_buf[elen] = '\0';
        exp = strtol(exp_buf, NULL, 10);
        if (exp > 10000 || exp < -10000) {
            error_runtime(ERR_FLOAT_OVERFLOW, "Decimal exponent out of range");
            return false;
        }
    }

    char* digits = (char*)malloc(e_idx - i + 1);
    size_t dlen = 0;
    long frac_digits = 0;
    bool after_dot = false;
    for (size_t k = i; k < e_idx; k++) {
        if (s[k] == '.') {
            after_dot = true;
        } else {
            digits[dlen++] = s[k];
            if (after_dot) frac_digits++;
        }
    }

    long total_exp = exp - frac_digits;
    size_t abs_exp = (total_exp >= 0) ? (size_t)total_exp : (size_t)(-total_exp);
    char* plain = (char*)malloc(dlen + abs_exp + 4);
    size_t pos = 0;
    if (neg) plain[pos++] = '-';

    if (total_exp >= 0) {
        memcpy(plain + pos, digits, dlen);
        pos += dlen;
        memset(plain + pos, '0', (size_t)total_exp);
        pos += (size_t)total_exp;
    } else {
        size_t scale = (size_t)(-total_exp);
        if (dlen > scale) {
            size_t int_part = dlen - scale;
            memcpy(plain + pos, digits, int_part);
            pos += int_part;
            plain[pos++] = '.';
            memcpy(plain + pos, digits + int_part, scale);
            pos += scale;
        } else {
            plain[pos++] = '0';
            plain[pos++] = '.';
            size_t zeros = scale - dlen;
            memset(plain + pos, '0', zeros);
            pos += zeros;
            memcpy(plain + pos, digits, dlen);
            pos += dlen;
        }
    }
    plain[pos] = '\0';

    ObjDecimal* dec = vm_new_decimal_from_string(&vm->heap, plain, pos);
    free(digits);
    free(plain);

    push(vm, make_obj((Obj*)dec));
    return true;
}

void setup_string(VM* vm)
{
    vm->class_string = vm_new_class(sym_String, vm->class_object);

    vm_define_native(vm->class_string, "init",   native_string_init);
    vm_define_native(vm->class_string, "get",    native_string_get);
    vm_define_native(vm->class_string, "length", native_string_length);
    vm_define_native(vm->class_string, "split",  native_string_split);
    vm_define_native(vm->class_string, "trim",   native_string_trim);
    vm_define_native(vm->class_string, "toString", native_string_toString);
    vm_define_native(vm->class_string, "toInteger", native_string_toInteger);
    vm_define_native(vm->class_string, "toFloat",   native_string_toFloat);
    vm_define_native(vm->class_string, "toDecimal", native_string_toDecimal);
    vm_define_native(vm->class_string, "format", native_string_format);

    table_set(vm->globals, sym_String, make_obj((Obj*)vm->class_string));
}
