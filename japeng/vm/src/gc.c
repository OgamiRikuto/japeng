#include "gc.h"
#include "gc_debug.h"
#include "vm.h"
#include "chunk.h"
#include "table.h"
#include <stdio.h>
#include <time.h>

#define GC_PROGRESS_STEPS 20

static inline size_t calc_progress_step(size_t total) {
    return (total >= GC_PROGRESS_STEPS) ? (total / GC_PROGRESS_STEPS) : 1;
}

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
            for (uint32_t i = 0; i < inst->field_count; i++) {
                if (is_obj(inst->fields[i])) {
                    mark_object(heap, as_obj(inst->fields[i]), is_minor);
                }
            }
            break;
        }
        case OBJ_LIST: {
            ObjList* list = (ObjList*)slot;
            for (uint32_t i = 0; i < list->size; i++) {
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

    for (int i = 0; i < vm->heap.finalize_count; i++) {
        if (vm->heap.finalize_queue[i] != NULL) {
            mark_object(&vm->heap, vm->heap.finalize_queue[i], is_minor);
        }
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

    if (!is_minor) return; 
    for (int i = 0; i < vm->heap.remembered_count; i++) {
        ObjHeader* old_obj = vm->heap.remembered_set[i];
        if (!(old_obj && (old_obj->flags & GC_FLAG_ALLOCATED))) continue;
        if (old_obj->type == OBJ_INSTANCE) {
            ObjInstance* inst = (ObjInstance*)old_obj;
            for (uint32_t f = 0; f < inst->field_count; f++) {
                if (is_obj(inst->fields[f])) {
                    mark_object(&vm->heap, as_obj(inst->fields[f]), is_minor);
                }
            }
        } else if (old_obj->type == OBJ_LIST) {
            ObjList* list = (ObjList*)old_obj;
            for (uint32_t e = 0; e < list->size; e++) {
                if (is_obj(list->elements[e])) {
                    mark_object(&vm->heap, as_obj(list->elements[e]), is_minor);
                }
            }
        } else if (old_obj->type == OBJ_CLOSURE) { // ★ 追加
            ObjClosure* closure = (ObjClosure*)old_obj;
            for (uint32_t c = 0; c < closure->capture_count; c++) {
                if (is_obj(closure->captures[c])) {
                    mark_object(&vm->heap, as_obj(closure->captures[c]), is_minor);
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
            if (str->length > SSO_MAX_LEN && str->as.heap.ptr != NULL) {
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

static inline bool is_young_value(const GCHeap* heap, Value v) {
    if (!is_obj(v)) return false;
    void* ptr = as_obj(v);
    if (!is_in_dynamic_heap(heap, ptr)) return false;
    ObjHeader* h = &((Slot*)ptr)->header;
    if (!(h->flags & GC_FLAG_ALLOCATED)) return false;
    uint8_t age = (h->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
    return age < GC_AGE_MAX;
}

static bool has_young_reference(const GCHeap* heap, ObjHeader* obj) {
    switch (obj->type) {
        case OBJ_INSTANCE: {
            ObjInstance* inst = (ObjInstance*)obj;
            for (uint32_t i = 0; i < inst->field_count; i++) {
                if (is_young_value(heap, inst->fields[i])) return true;
            }
            break;
        }
        case OBJ_LIST: {
            ObjList* list = (ObjList*)obj;
            for (uint32_t i = 0; i < list->size; i++) {
                if (is_young_value(heap, list->elements[i])) return true;
            }
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure* closure = (ObjClosure*)obj;
            for (uint32_t i = 0; i < closure->capture_count; i++) {
                if (is_young_value(heap, closure->captures[i])) return true;
            }
            break;
        }
        default:
            break;
    }
    return false;
}

static void update_gc_threshold(GCHeap* heap) {
    size_t next = heap->allocated_count * 2;
    size_t min_threshold = heap->capacity / 4;
    if (min_threshold < 4) min_threshold = 4;
    if (next < min_threshold) {
        next = min_threshold;
    }

    size_t max_threshold = (heap->capacity * 85) / 100;
    if (max_threshold < min_threshold) max_threshold = heap->capacity;
    if (next > max_threshold) {
        next = max_threshold;
    }
    heap->next_gc = next;
}

static void sweep(GCHeap* heap, bool is_minor) {
    if (is_minor) {
        // Minor GC: young_slots (0〜2歳) だけをピンポイント走査
        size_t total = heap->young_count;
        size_t step = calc_progress_step(total);
        size_t new_young_count = 0;

        if (total == 0) {
            gc_debug_progress("sweeping...", 1, 1);
        }

        for (size_t idx = 0; idx < total; idx++) {
            uint32_t slot_idx = heap->young_slots[idx];
            Slot* slot = gc_get_slot(heap, slot_idx);
            ObjHeader* header = &slot->header;

            if (!(header->flags & GC_FLAG_ALLOCATED)) continue;

            if (header->flags & GC_FLAG_MARK) {
                header->flags &= ~GC_FLAG_MARK;
                uint8_t age = (header->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
                if (age < GC_AGE_MAX) {
                    age++;
                    header->flags = (header->flags & ~GC_AGE_MASK) | (age << GC_AGE_SHIFT);
                }

                if (age >= GC_AGE_MAX) {
                    // 3歳(Old)に昇格 → young_slots から除外
                    if (has_young_reference(heap, header)) {
                        gc_remember_add(heap, header);
                    }
                } else {
                    // まだ 1〜2歳なので young_slots に残留
                    heap->young_slots[new_young_count++] = slot_idx;
                }
            } else {
                // 死亡 → 解放して空きスタックへ戻し、young_slots から除外
                free_external_buffer(heap, slot);
                header->flags = 0;
                heap->allocated_count--;
                heap->free_stack[heap->free_top++] = slot_idx;
            }

            if (idx % step == 0 || idx == total - 1) {
                gc_debug_progress("sweeping...", idx + 1, total);
            }
        }
        heap->young_count = new_young_count;
    } else {
        // Full GC: ヒープ全体を走査し、生き残った Young だけで young_slots を再構築
        size_t new_young_count = 0;
        size_t step = calc_progress_step(heap->capacity);
        for (size_t i = 0; i < heap->capacity; i++) {
            Slot* slot = gc_get_slot(heap, (uint32_t)i);
            ObjHeader* header = &slot->header;

            if (!(header->flags & GC_FLAG_ALLOCATED)) {
                if (i % step == 0 || i == heap->capacity - 1) {
                    gc_debug_progress("sweeping...", i + 1, heap->capacity);
                }
                continue;
            }

            if (header->flags & GC_FLAG_MARK) {
                header->flags &= ~GC_FLAG_MARK;
                uint8_t age = (header->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
                if (age < GC_AGE_MAX) {
                    age++;
                    header->flags = (header->flags & ~GC_AGE_MASK) | (age << GC_AGE_SHIFT);
                }
                if (age < GC_AGE_MAX) {
                    heap->young_slots[new_young_count++] = (uint32_t)i;
                }
            } else {
                free_external_buffer(heap, slot);
                header->flags = 0;
                heap->allocated_count--;
                heap->free_stack[heap->free_top++] = (uint32_t)i;
            }

            if (i % step == 0 || i == heap->capacity - 1) {
                gc_debug_progress("sweeping...", i + 1, heap->capacity);
            }
        }
        heap->young_count = new_young_count;
        // Full GC 後に生存 Young が残っていれば、Old -> Young 参照を再登録
        if (heap->young_count > 0) {
            for (size_t i = 0; i < heap->capacity; i++) {
                Slot* slot = gc_get_slot(heap, (uint32_t)i);
                ObjHeader* header = &slot->header;
                if (!(header->flags & GC_FLAG_ALLOCATED)) continue;
                uint8_t age = (header->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
                if (age >= GC_AGE_MAX && has_young_reference(heap, header)) {
                    gc_remember_add(heap, header);
                }
            }
        }
    }

    // Remembered Set の掃除（もう Young を指していない親は解除）
    int new_rem_count = 0;
    for (int i = 0; i < heap->remembered_count; i++) {
        ObjHeader* old_obj = heap->remembered_set[i];
        if ((old_obj->flags & GC_FLAG_ALLOCATED) && has_young_reference(heap, old_obj)) {
            heap->remembered_set[new_rem_count++] = old_obj;
        } else {
            old_obj->flags &= ~GC_FLAG_REMEMBERED;
        }
    }
    heap->remembered_count = new_rem_count;
}

static void gc_enqueue_finalizers(VM* vm, bool is_minor) {
    GCHeap* heap = &vm->heap;
    if (is_minor) {
        for (size_t idx = 0; idx < heap->young_count; idx++) {
            uint32_t slot_idx = heap->young_slots[idx];
            Slot* slot = gc_get_slot(heap, slot_idx);
            ObjHeader* h = &slot->header;

            if (!(h->flags & GC_FLAG_ALLOCATED)) continue;
            if (h->flags & GC_FLAG_MARK) continue;
            if (h->type != OBJ_INSTANCE) continue;
            if (h->flags & GC_FLAG_FINALIZED) continue;

            ObjInstance* inst = &slot->instance;
            ObjClass* klass = (ObjClass*)inst->klass;
            if (klass == NULL || !klass->has_custom_destroy) continue;

            h->flags |= GC_FLAG_FINALIZED;
            gc_push_finalizer(heap, inst);
            mark_object(heap, (Obj*)inst, false);
        }
    } else {
        for (size_t i = 0; i < heap->capacity; i++) {
            Slot* slot = gc_get_slot(heap, (uint32_t)i);
            ObjHeader* h = &slot->header;

            if (!(h->flags & GC_FLAG_ALLOCATED)) continue;
            if (h->flags & GC_FLAG_MARK) continue;
            if (h->type != OBJ_INSTANCE) continue;
            if (h->flags & GC_FLAG_FINALIZED) continue;

            ObjInstance* inst = &slot->instance;
            ObjClass* klass = (ObjClass*)inst->klass;
            if (klass == NULL || !klass->has_custom_destroy) continue;

            h->flags |= GC_FLAG_FINALIZED;
            gc_push_finalizer(heap, inst);
            mark_object(heap, (Obj*)inst, false);
        }
    }
}

static inline uint64_t gc_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void gc_collect_minor(VM* vm) {
    if (vm->heap.force_full_gc) {
        gc_collect_full(vm);
        return;
    }
    vm->heap.minor_gc_count++;
    uint64_t t0 = gc_now_ns();

    gc_debug_snapshot(vm, "BEFORE MINOR GC");
    gc_debug_announce_start("MINOR");
    mark_roots(vm, true);
    gc_enqueue_finalizers(vm, true);
    sweep(&vm->heap, true);
    update_gc_threshold(&vm->heap);
    gc_debug_announce_end(&vm->heap);
    gc_debug_snapshot(vm, "AFTER MINOR GC");

    uint64_t elapsed = gc_now_ns() - t0;
    vm->heap.total_gc_ns += elapsed;
    if (elapsed > vm->heap.max_gc_pause_ns) {
        vm->heap.max_gc_pause_ns = elapsed;
    }
}

void gc_collect_full(VM* vm) {
    vm->heap.full_gc_count++;
    uint64_t t0 = gc_now_ns();
    gc_debug_snapshot(vm, "BEFORE FULL GC");
    gc_debug_announce_start("FULL");
    vm->heap.force_full_gc = false;
    for (int i = 0; i < vm->heap.remembered_count; i++) {
        vm->heap.remembered_set[i]->flags &= ~GC_FLAG_REMEMBERED;
    }
    vm->heap.remembered_count = 0;

    mark_roots(vm, false);
    gc_enqueue_finalizers(vm, false);
    sweep(&vm->heap, false);
    update_gc_threshold(&vm->heap);
    gc_debug_announce_end(&vm->heap);
    gc_debug_snapshot(vm, "AFTER FULL GC");

    uint64_t elapsed = gc_now_ns() - t0;
    vm->heap.total_gc_ns += elapsed;
    if (elapsed > vm->heap.max_gc_pause_ns) {
        vm->heap.max_gc_pause_ns = elapsed;
    }
}

void gc_finalize_all_on_exit(VM* vm) {
    if (vm == NULL) return;
    GCHeap* heap = &vm->heap;
    gc_set_enabled(heap, false);

    vm_drain_finalizers(vm);

    size_t initial_cap = heap->capacity;
    for (size_t i = 0; i < initial_cap; i++) {
        Slot* slot = gc_get_slot(heap, (uint32_t)i);
        ObjHeader* h = &slot->header;

        // 1. 空きスロットを弾く
        if (!(h->flags & GC_FLAG_ALLOCATED)) continue;
        // 2. インスタンス以外を弾く
        if (h->type != OBJ_INSTANCE) continue;
        // 3. 既に destroy 済みなら弾く
        if (h->flags & GC_FLAG_FINALIZED) continue;

        ObjInstance* inst = &slot->instance;
        ObjClass* klass = (ObjClass*)inst->klass;
        // 4. カスタム destroy 無しはスキップ
        if (klass == NULL || !klass->has_custom_destroy) continue;

        // 5. 二重実行防止のため呼ぶ前にフラグを立てる
        h->flags |= GC_FLAG_FINALIZED;
        vm_call_destroy(vm, inst);
    }
}
