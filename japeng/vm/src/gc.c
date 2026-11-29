#include "gc.h"
#include "gc_debug.h"
#include "vm.h"
#include "chunk.h"
#include "table.h"

static void mark_object(GCHeap* heap, void* ptr, bool is_minor) {
    if (ptr == NULL) return;
    if (!is_in_dynamic_heap(heap, ptr)) return;

    Slot* slot = (Slot*)ptr;
    ObjHeader* header = &slot->header;
    if (!(header->flags & GC_FLAG_ALLOCATED)) return;

    uint8_t age = (header->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
    if (is_minor && age >= GC_AGE_MAX) {
        return;
    }

    if (header->flags & GC_FLAG_MARK) return;
    header->flags |= GC_FLAG_MARK;

    switch (header->type) {
        case OBJ_INSTANCE: {
            ObjInstance* inst = (ObjInstance*)slot;
            for (uint32_t i = 0; i < inst->field_count; i++) { // ★ 全フィールド走査
                if (is_obj(inst->fields[i])) {
                    mark_object(heap, as_obj(inst->fields[i]), is_minor);
                }
            }
            break;
        }
        case OBJ_LIST: {
            ObjList* list = (ObjList*)slot;
            for (uint32_t i = 0; i < list->size; i++) { // ★ size に修正
                if (is_obj(list->elements[i])) {
                    mark_object(heap, as_obj(list->elements[i]), is_minor);
                }
            }
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)slot;
            for (uint32_t i = 0; i < closure->capture_count; i++) {
                if (is_obj(closure->captures[i])) {
                    mark_object(heap, as_obj(closure->captures[i]), is_minor);
                }
            }
            break;
        }
        case OBJ_DECIMAL: {
            ObjDecimal* dec = (ObjDecimal*)slot;
            if (dec->mantissa != NULL) {
                mark_object(heap, dec->mantissa, is_minor);
            }
            break;
        }
        case OBJ_STRING:
        case OBJ_BIGINTEGER:
            break;
        default:
            break;
    }
}

static void mark_roots(VM* vm, bool is_minor) {
    size_t stack_len = (size_t)(vm->stack_top - vm->stack);
    if (stack_len == 0) {
        gc_debug_progress("marking...", 1, 1);
    } else {
        for (size_t i = 0; i < stack_len; i++) {
            gc_debug_progress("marking...", i, stack_len);
            if (is_obj(vm->stack[i])) {
                mark_object(&vm->heap, as_obj(vm->stack[i]), is_minor);
            }
        }
        gc_debug_progress("marking...", stack_len, stack_len);
    }

    for (int i = 0; i < vm->frame_count; i++) {
        if (vm->frames[i].closure != NULL) {
            mark_object(&vm->heap, vm->frames[i].closure, is_minor);
        }
    }

    for (int i = 0; i < vm->heap.temp_root_count; i++) {
        mark_object(&vm->heap, vm->heap.temp_roots[i], is_minor);
    }

    // 1. コールフレームが保持するチャンクの定数プールを保護
    for (int i = 0; i < vm->frame_count; i++) {
        Chunk* chunk = vm->frames[i].chunk;
        if (chunk != NULL && chunk->constants != NULL) {
            for (int c = 0; c < chunk->constant_count; c++) {
                if (is_obj(chunk->constants[c])) {
                    mark_object(&vm->heap, as_obj(chunk->constants[c]), is_minor);
                }
            }
        }
    }

    // 2. globals（全クラスの default_values と static_fields）を保護
    if (vm->globals != NULL && vm->globals->entries != NULL) {
        for (int i = 0; i < vm->globals->capacity; i++) {
            HashEntry* entry = &vm->globals->entries[i];
            if (entry->status != OCCUPIED || !is_obj(entry->value)) continue;

            Obj* obj = as_obj(entry->value);
            if (obj == NULL) continue;

            if (obj->type == OBJ_CLASS) {
                ObjClass* klass = (ObjClass*)obj;
                for (uint32_t f = 0; f < klass->field_count; f++) {
                    if (is_obj(klass->default_values[f])) {
                        mark_object(&vm->heap, as_obj(klass->default_values[f]), is_minor);
                    }
                }
                for (uint16_t sf = 0; sf < klass->static_field_count; sf++) {
                    if (is_obj(klass->static_fields[sf])) {
                        mark_object(&vm->heap, as_obj(klass->static_fields[sf]), is_minor);
                    }
                }
            } else {
                mark_object(&vm->heap, obj, is_minor);
            }
        }
    }

    if (is_minor) {
        for (int i = 0; i < vm->heap.remembered_count; i++) {
            ObjHeader* old_obj = vm->heap.remembered_set[i];
            if (old_obj && (old_obj->flags & GC_FLAG_ALLOCATED)) {
                if (old_obj->type == OBJ_INSTANCE) {
                    ObjInstance* inst = (ObjInstance*)old_obj;
                    for (uint32_t f = 0; f < inst->field_count; f++) { // ★ field_count 走査
                        if (is_obj(inst->fields[f])) {
                            mark_object(&vm->heap, as_obj(inst->fields[f]), is_minor);
                        }
                    }
                } else if (old_obj->type == OBJ_LIST) {
                    ObjList* list = (ObjList*)old_obj;
                    for (uint32_t e = 0; e < list->size; e++) { // ★ size に修正
                        if (is_obj(list->elements[e])) {
                            mark_object(&vm->heap, as_obj(list->elements[e]), is_minor);
                        }
                    }
                }
            }
        }
    }
}

static void free_external_buffer(GCHeap* heap, Slot* slot) {
    ObjHeader* obj = &slot->header;
    switch (obj->type) {
        case OBJ_STRING: {
            ObjString* str = (ObjString*)slot;
            if (!str->is_inline && str->as.heap.ptr != NULL) {
                slab_free(&heap->slab, str->as.heap.ptr, str->as.heap.capacity);
                str->as.heap.ptr = NULL;
            }
            break;
        }
        case OBJ_LIST: {
            ObjList* list = (ObjList*)slot;
            if (list->elements != NULL) {
                slab_free(&heap->slab, list->elements, sizeof(Value) * list->capacity);
                list->elements = NULL;
            }
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)slot;
            if (closure->captures != NULL) {
                slab_free(&heap->slab, closure->captures, sizeof(Value) * closure->capture_count);
                closure->captures = NULL;
            }
            break;
        }
        case OBJ_INSTANCE: {
            ObjInstance* inst = (ObjInstance*)slot;
            if (inst->fields != NULL) {
                slab_free(&heap->slab, inst->fields, sizeof(Value) * inst->field_count);
                inst->fields = NULL;
            }
            break;
        }
        case OBJ_BIGINTEGER: {
            ObjBigInt* bi = (ObjBigInt*)slot;
            if (bi->digits != NULL) {
                slab_free(&heap->slab, bi->digits, sizeof(uint32_t) * bi->capacity);
                bi->digits = NULL;
            }
            break;
        }
        case OBJ_DECIMAL:
            // mantissa は別の 32B スロットとして独立管理されるため何もしない
            break;
        default:
            break;
    }
}

static void sweep(GCHeap* heap, bool is_minor) {
    for (size_t i = 0; i < heap->capacity; i++) {
        Slot* slot = &heap->slots[i];
        ObjHeader* header = &slot->header;

        if (!(header->flags & GC_FLAG_ALLOCATED)) continue;

        uint8_t age = (header->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
        if (is_minor && age >= GC_AGE_MAX) {
            continue;
        }

        if (header->flags & GC_FLAG_MARK) {
            header->flags &= ~GC_FLAG_MARK;
            if (age < GC_AGE_MAX) {
                age++;
                header->flags = (header->flags & ~GC_AGE_MASK) | (age << GC_AGE_SHIFT);
            }
        } else {
            free_external_buffer(heap, slot);
            header->flags = 0;
            heap->allocated_count--;
            heap->free_stack[heap->free_top++] = (uint32_t)i;
        }
        if (i % 1024 == 0 || i == heap->capacity - 1) {
            gc_debug_progress("sweeping...", i + 1, heap->capacity);
        }
    }

    int new_rem_count = 0;
    for (int i = 0; i < heap->remembered_count; i++) {
        ObjHeader* old_obj = heap->remembered_set[i];
        if (old_obj->flags & GC_FLAG_ALLOCATED) {
            heap->remembered_set[new_rem_count++] = old_obj;
        } else {
            old_obj->flags &= ~GC_FLAG_REMEMBERED;
        }

    }
    heap->remembered_count = new_rem_count;
}

void gc_collect_minor(VM* vm) {
    gc_debug_announce_start("MINOR");
    mark_roots(vm, true);
    sweep(&vm->heap, true);
    gc_debug_announce_end(&vm->heap);
}

void gc_collect_full(VM* vm) {
    gc_debug_announce_start("FULL");
    for (int i = 0; i < vm->heap.remembered_count; i++) {
        vm->heap.remembered_set[i]->flags &= ~GC_FLAG_REMEMBERED;
    }
    vm->heap.remembered_count = 0;

    mark_roots(vm, false);
    sweep(&vm->heap, false);
    gc_debug_announce_end(&vm->heap);
}
