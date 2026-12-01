#include "vm.h"
#include "builtins.h"
#include "common.h"
#include "vm_bigint.h"
#include "gc_layout.h"
#include "gc_heap.h"

#include <stdio.h>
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

    table_set(vm->globals, sym_String, make_obj((Obj*)vm->class_string));
}
