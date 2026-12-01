#include "vm.h"
#include "builtins.h"
#include "gc.h"
#include "gc_debug.h"
#include "vm_class.h"
#include "symbol.h"
#include "table.h"

// GC.collect() -> Void (Full GC)
static bool native_gc_collect(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm); // レシーバ (GC クラス) をポップ

    if (!vm->heap.in_gc) {
        vm->heap.in_gc = true;
        gc_collect_full(vm);
        vm->heap.in_gc = false;
    }

    push(vm, make_nil());
    return true;
}

// GC.collectMinor() -> Void
static bool native_gc_collect_minor(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);

    if (!vm->heap.in_gc) {
        vm->heap.in_gc = true;
        gc_collect_minor(vm);
        vm->heap.in_gc = false;
    }

    push(vm, make_nil());
    return true;
}

// GC.collectFull() -> Void
static bool native_gc_collect_full(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);

    if (!vm->heap.in_gc) {
        vm->heap.in_gc = true;
        gc_collect_full(vm);
        vm->heap.in_gc = false;
    }

    push(vm, make_nil());
    return true;
}

// GC.enable() -> Void
static bool native_gc_enable(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    gc_set_enabled(&vm->heap, true);
    push(vm, make_nil());
    return true;
}

// GC.disable() -> Void
static bool native_gc_disable(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    gc_set_enabled(&vm->heap, false);
    push(vm, make_nil());
    return true;
}

// GC.isEnabled() -> Boolean
static bool native_gc_is_enabled(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    push(vm, make_bool(gc_is_enabled(&vm->heap)));
    return true;
}

// GC.snapshot(title: String = "Manual") -> Void
static bool native_gc_snapshot(VM* vm, uint8_t argc) {
    const char* title = "Manual";
    if (argc >= 1) {
        Value title_val = pop(vm);
        if (is_obj(title_val) && ((Obj*)as_obj(title_val))->type == OBJ_STRING) {
            title = string_chars((ObjString*)as_obj(title_val));
        }
    }
    pop(vm); // レシーバ (GC クラス)

    gc_print_snapshot(vm, title);
    push(vm, make_nil());
    return true;
}

// GC.stats() -> Void
static bool native_gc_stats(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    gc_print_stats(vm);
    push(vm, make_nil());
    return true;
}

// GC.usedBytes() -> Integer
static bool native_gc_used_bytes(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    size_t heap_b = vm->heap.allocated_count * sizeof(Slot);
    size_t slab_b = gc_calc_slab_used_bytes(&vm->heap);
    push(vm, make_int((int32_t)(heap_b + slab_b)));
    return true;
}

// GC.usedSlots() -> Integer
static bool native_gc_used_slots(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    push(vm, make_int((int32_t)vm->heap.allocated_count));
    return true;
}

// GC.capacity() -> Integer
static bool native_gc_capacity(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    push(vm, make_int((int32_t)vm->heap.capacity));
    return true;
}

void setup_gc(VM* vm) 
{
    Symbol* sym_gc = intern_cstr("GC");
    ObjClass* gc_class = vm_new_class(sym_gc, vm->class_object);

    vm_define_static_native(gc_class, "collect",      native_gc_collect);      // 0
    vm_define_static_native(gc_class, "collectMinor", native_gc_collect_minor);// 1
    vm_define_static_native(gc_class, "collectFull",  native_gc_collect_full); // 2
    vm_define_static_native(gc_class, "enable",       native_gc_enable);       // 3
    vm_define_static_native(gc_class, "disable",      native_gc_disable);      // 4
    vm_define_static_native(gc_class, "isEnabled",    native_gc_is_enabled);   // 5
    vm_define_static_native(gc_class, "snapshot",     native_gc_snapshot);     // 6
    vm_define_static_native(gc_class, "stats",        native_gc_stats);        // 7
    vm_define_static_native(gc_class, "usedBytes",    native_gc_used_bytes);   // 8
    vm_define_static_native(gc_class, "usedSlots",    native_gc_used_slots);   // 9
    vm_define_static_native(gc_class, "capacity",     native_gc_capacity);     // 10

    table_set(vm->globals, sym_gc, make_obj((Obj*)gc_class));
}
