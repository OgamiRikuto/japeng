#ifndef VM_CLASS_H
#define VM_CLASS_H

#include <stdint.h>
#include <stdbool.h>
#include "gc_layout.h"
#include "literal.h"
#include "symbol.h"
#include "object.h"
#include "native.h"

typedef struct {
    Symbol*  interface_name; // 対象インターフェース名 (例: "Speak")
    uint16_t method_count;   // そのインターフェースのメソッド数
    uint16_t* vtable_slots;  // インターフェースの 0, 1, 2... 番が自クラスの何番スロットか
} InterfaceMap;

typedef struct ObjClass {
    Obj              header;
    Symbol*          name;
    Symbol*          canonical_id;
    struct ObjClass* superclass;

    // フィールド情報
    uint32_t         field_count;
    Value*           default_values;
    Symbol**         field_names;

    // 委譲元クラス情報 (canonical_id 配列)
    uint16_t         delegate_count;
    Symbol**         delegate_cids;

    // メソッドディスパッチ用 vtable
    uint16_t         vtable_count;
    uint16_t         vtable_capacity;
    Value*           vtable;
    Symbol**         vtable_names;

    // 静的フィールド・静的メソッド
    uint32_t         static_field_count;
    Value*           static_fields;
    Symbol**         static_field_names;

    uint16_t         static_method_count;
    uint16_t         static_method_capacity;
    Value*           static_methods;
    Symbol**         static_method_names;

    bool             has_custom_destroy;
    // インターフェース対応表 (canonical_id をキーとするオープンアドレスハッシュ表)
    bool             is_interface;
    uint16_t         interface_count;
    uint16_t         interface_capacity;
    uint16_t         interface_mask;
    InterfaceMap*    interface_table;
} ObjClass;

// クラス生成 (数値指定なし)
ObjClass* vm_new_class(Symbol* name, ObjClass* superclass);

// フィールド・ネイティブメソッド登録 API
uint32_t  vm_define_field(ObjClass* klass, const char* name, Value default_value);
void      vm_define_native(ObjClass* klass, const char* name, NativeFn func);
void      vm_define_static_native(ObjClass* klass, const char* name, NativeFn func);

void      vm_free_class(ObjClass* klass);
void vm_free_all_classes(ObjClass** classes, int count);
ObjString* new_static_string(const char* chars, size_t length);
void      vm_free_static_value(Value val);
void      vm_free_static_chunk(Chunk* chunk);
#endif // VM_CLASS_H
