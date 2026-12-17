#include "vm_class.h"
#include "gc_layout.h"
#include "chunk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STRING_TAG 0x57A7

ObjClass* vm_new_class(Symbol* name, ObjClass* superclass) 
{
    ObjClass* klass = (ObjClass*)malloc(sizeof(ObjClass));
    klass->header.type = OBJ_CLASS;
    klass->name = name;
    klass->canonical_id = NULL;
    klass->superclass = superclass;

    // 1. 親クラスのフィールドを継承
    if (superclass != NULL && superclass->field_count > 0) {
        klass->field_count    = superclass->field_count;
        klass->default_values = (Value*)malloc(sizeof(Value) * klass->field_count);
        klass->field_names    = (Symbol**)malloc(sizeof(Symbol*) * klass->field_count);

        for (uint32_t i = 0; i < superclass->field_count; i++) {
            klass->default_values[i] = superclass->default_values[i];
            klass->field_names[i]    = superclass->field_names[i];
        }
    } else {
        klass->field_count    = 0;
        klass->default_values = NULL;
        klass->field_names    = NULL;
    }

    if (superclass != NULL && superclass->delegate_count > 0 && superclass->delegate_cids != NULL) {
        klass->delegate_count = superclass->delegate_count;
        klass->delegate_cids  = (Symbol**)malloc(sizeof(Symbol*) * klass->delegate_count);
        for (uint16_t i = 0; i < klass->delegate_count; i++) {
            klass->delegate_cids[i] = superclass->delegate_cids[i];
        }
    } else {
        klass->delegate_count = 0;
        klass->delegate_cids  = NULL;
    }

    // 静的フィールドのゼロ初期化
    klass->static_field_count = 0;
    klass->static_fields      = NULL;
    klass->static_field_names = NULL;

    // 2. 親クラスの vtable を継承
    if (superclass != NULL && superclass->vtable_count > 0) {
        klass->vtable_count    = superclass->vtable_count;
        klass->vtable_capacity = superclass->vtable_count;
        klass->vtable          = (Value*)malloc(sizeof(Value) * klass->vtable_capacity);
        klass->vtable_names    = (Symbol**)malloc(sizeof(Symbol*) * klass->vtable_capacity);

        for (uint16_t i = 0; i < superclass->vtable_count; i++) {
            klass->vtable[i]       = superclass->vtable[i];
            klass->vtable_names[i] = superclass->vtable_names[i];
        }
    } else {
        klass->vtable_count    = 0;
        klass->vtable_capacity = 0;
        klass->vtable          = NULL;
        klass->vtable_names    = NULL;
    }

    // 静的メソッドのゼロ初期化
    klass->static_method_count    = 0;
    klass->static_method_capacity = 0;
    klass->static_methods         = NULL;
    klass->static_method_names    = NULL;

    klass->has_custom_destroy = (superclass != NULL) ? superclass->has_custom_destroy : false;

    klass->is_interface       = false;
    klass->interface_count    = 0;
    klass->interface_table = NULL;
    klass->interface_capacity = 0;
    klass->interface_mask = 0;

    return klass;
}

uint32_t vm_define_field(ObjClass* klass, const char* name, Value default_value) 
{
    Symbol* sym = intern_cstr(name);
    uint32_t slot = klass->field_count++;

    klass->default_values = (Value*)realloc(klass->default_values, sizeof(Value) * klass->field_count);
    klass->field_names    = (Symbol**)realloc(klass->field_names, sizeof(Symbol*) * klass->field_count);

    klass->field_names[slot]    = sym;
    klass->default_values[slot] = default_value;

    return slot;
}

void vm_define_native(ObjClass* klass, const char* name, NativeFn func) 
{
    Symbol* sym = intern_cstr(name);
    if (sym == sym_destroy && klass->name != sym_Object) {
        klass->has_custom_destroy = true;
    }
    // 既存スロットのオーバーライド
    for (uint16_t i = 0; i < klass->vtable_count; i++) {
        if (klass->vtable_names[i] == sym) {
            if (klass->superclass == NULL || i >= klass->superclass->vtable_count ||
                klass->vtable[i] != klass->superclass->vtable[i]) {
                vm_free_static_value(klass->vtable[i]);
            }
            klass->vtable[i] = make_obj((Obj*)new_native(func, sym));
            return;
        }
    }

    // 新規スロットの追加（倍々拡張）
    if (klass->vtable_count >= klass->vtable_capacity) {
        klass->vtable_capacity = (klass->vtable_capacity < 8) ? 8 : klass->vtable_capacity * 2;
        klass->vtable       = (Value*)realloc(klass->vtable, sizeof(Value) * klass->vtable_capacity);
        klass->vtable_names = (Symbol**)realloc(klass->vtable_names, sizeof(Symbol*) * klass->vtable_capacity);
    }

    uint16_t slot = klass->vtable_count++;
    klass->vtable_names[slot] = sym;
    klass->vtable[slot]       = make_obj((Obj*)new_native(func, sym));
}

void vm_define_static_native(ObjClass* klass, const char* name, NativeFn func)
{
    if (klass == NULL || name == NULL) return;
    Symbol* sym = intern_cstr(name);

    // 既存スロットの上書き
    for (uint16_t i = 0; i < klass->static_method_count; i++) {
        if (klass->static_method_names[i] == sym) {
            vm_free_static_value(klass->static_methods[i]);
            klass->static_methods[i] = make_obj((Obj*)new_native(func, sym));
            return;
        }
    }

    // 新規スロットの追加（組み込みクラス用・倍々拡張）
    if (klass->static_method_count >= klass->static_method_capacity) {
        klass->static_method_capacity =
            (klass->static_method_capacity < 8) ? 8 : klass->static_method_capacity * 2;
        klass->static_methods = (Value*)realloc(
            klass->static_methods, sizeof(Value) * klass->static_method_capacity);
        klass->static_method_names = (Symbol**)realloc(
            klass->static_method_names, sizeof(Symbol*) * klass->static_method_capacity);
    }

    uint16_t slot = klass->static_method_count++;
    klass->static_method_names[slot] = sym;
    klass->static_methods[slot]      = make_obj((Obj*)new_native(func, sym));
}

void vm_free_class(ObjClass* klass) 
{
    if (klass == NULL) return;

    if (klass->default_values != NULL) {
        for (uint32_t i = 0; i < klass->field_count; i++) {
            vm_free_static_value(klass->default_values[i]);
        }
        free(klass->default_values);
    }
    if (klass->field_names != NULL) free(klass->field_names);

    if (klass->static_fields != NULL) {
        for (uint32_t i = 0; i < klass->static_field_count; i++) {
            vm_free_static_value(klass->static_fields[i]);
        }
        free(klass->static_fields);
    }
    if (klass->static_field_names != NULL) free(klass->static_field_names);

    if (klass->vtable != NULL) {
        for (uint16_t i = 0; i < klass->vtable_count; i++) {
            // 親クラスから継承したメソッドの二重解放を防ぐため、親と異なるスロットのみ解放
            if (klass->superclass == NULL || i >= klass->superclass->vtable_count ||
                klass->vtable[i] != klass->superclass->vtable[i]) {
                vm_free_static_value(klass->vtable[i]);
            }
        }
        free(klass->vtable);
    }
    if (klass->vtable_names != NULL) free(klass->vtable_names);

    if (klass->static_methods != NULL) {
        for (uint16_t i = 0; i < klass->static_method_count; i++) {
            vm_free_static_value(klass->static_methods[i]);
        }
        free(klass->static_methods);
    }
    if (klass->static_method_names != NULL) free(klass->static_method_names);

    if (klass->interface_table != NULL) {
        for (uint16_t i = 0; i < klass->interface_count; i++) {
            if (klass->interface_table[i].vtable_slots != NULL) {
                free(klass->interface_table[i].vtable_slots);
            }
        }
        free(klass->interface_table);
    }
    free(klass);
}

void vm_free_all_classes(ObjClass** classes, int count)
{
    // パス 1: 全クラスの vtable が生きているうちに、各クラス固有の値だけを解放
    for (int c = 0; c < count; c++) {
        ObjClass* klass = classes[c];
        if (klass == NULL) continue;

        if (klass->default_values != NULL) {
            for (uint32_t i = 0; i < klass->field_count; i++) {
                if (klass->superclass == NULL || i >= klass->superclass->field_count ||
                    klass->default_values[i] != klass->superclass->default_values[i]) {
                    vm_free_static_value(klass->default_values[i]);
                }
            }
        }
        if (klass->static_fields != NULL) {
            for (uint32_t i = 0; i < klass->static_field_count; i++) {
                vm_free_static_value(klass->static_fields[i]);
            }
        }
        if (klass->vtable != NULL) {
            for (uint16_t i = 0; i < klass->vtable_count; i++) {
                if (klass->superclass == NULL || i >= klass->superclass->vtable_count ||
                    klass->vtable[i] != klass->superclass->vtable[i]) {
                    vm_free_static_value(klass->vtable[i]);
                }
            }
        }
        if (klass->static_methods != NULL) {
            for (uint16_t i = 0; i < klass->static_method_count; i++) {
                vm_free_static_value(klass->static_methods[i]);
            }
        }
    }

    // パス 2: 全クラスの配列と本体を解放
    for (int c = 0; c < count; c++) {
        ObjClass* klass = classes[c];
        if (klass == NULL) continue;

        free(klass->default_values);
        free(klass->field_names);
        free(klass->delegate_cids);
        free(klass->static_fields);
        free(klass->static_field_names);
        free(klass->vtable);
        free(klass->vtable_names);
        free(klass->static_methods);
        free(klass->static_method_names);

        if (klass->interface_table != NULL) {
            uint16_t cap = (klass->interface_capacity > 0)
                           ? klass->interface_capacity
                           : klass->interface_count;
            for (uint16_t i = 0; i < cap; i++) {
                free(klass->interface_table[i].vtable_slots);
            }
            free(klass->interface_table);
        }
        free(klass);
    }
}

// =============================================================================
// 不滅定数 (GC管理外 malloc, flags = 0) の生成と解放
// =============================================================================
ObjString* new_static_string(const char* chars, size_t length) {
    ObjString* str = (ObjString*)calloc(1, sizeof(ObjString));
    str->header.type = OBJ_STRING;
    str->header.flags = 0;
    str->header.unused = STRING_TAG;
    str->length = (uint32_t)length;

    if (length <= SSO_MAX_LEN) {
        if (length > 0) memcpy(str->as.inline_chars, chars, length);
        str->as.inline_chars[length] = '\0';
    } else {
        str->as.heap.capacity = (uint32_t)(length + 1);
        str->as.heap.ptr = (char*)malloc(str->as.heap.capacity);
        memcpy(str->as.heap.ptr, chars, length);
        str->as.heap.ptr[length] = '\0';
    }
    return str;
}

void vm_free_static_value(Value val) 
{
    if (!is_obj(val)) return;
    Obj* obj = as_obj(val);
    if (obj == NULL) return;

    // GCヒープ管理下のスロット (GC_FLAG_ALLOCATED が立っている) は gc_heap_destroy に任せる
    ObjHeader* header = (ObjHeader*)obj;
    if (header->flags & GC_FLAG_ALLOCATED) return;

    switch (obj->type) {
        case OBJ_STRING: {
            if (header->unused != STRING_TAG) break;
            ObjString* str = (ObjString*)obj;
            if (str->length > SSO_MAX_LEN && str->as.heap.ptr != NULL) {
                free(str->as.heap.ptr);
            }
            free(str);
            break;
        }
        case OBJ_BIGINTEGER: {
            ObjBigInt* bi = (ObjBigInt*)obj;
            if (bi->digits != NULL) {
                free(bi->digits);
            }
            free(bi);
            break;
        }
        case OBJ_DECIMAL: {
            ObjDecimal* dec = (ObjDecimal*)obj;
            if (dec->mantissa != NULL) {
                vm_free_static_value(make_obj((Obj*)dec->mantissa));
            }
            free(dec);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction* fn = (ObjFunction*)obj;
            if (fn->chunk != NULL) {
                vm_free_static_chunk(fn->chunk);
                free(fn->chunk);
            }
            if (fn->upvalues != NULL) {
                free(fn->upvalues);
            }
            free(fn);
            break;
        }
        case OBJ_CALL_SITE: {
            free(obj);
            break;
        }
        case OBJ_NATIVE: {
            free(obj);
            break;
        }
        default:
            break;
    }
}

void vm_free_static_chunk(Chunk* chunk) 
{
    if (chunk == NULL) return;
    for (int i = 0; i < chunk->constant_count; i++) {
        vm_free_static_value(chunk->constants[i]);
    }
    free_chunk(chunk);
}
