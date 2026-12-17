#include "gc.h"
#include "gc_heap.h"
#include "gc_debug.h"
#include "vm_class.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline void update_peak_bytes(GCHeap* heap) {
    size_t used = heap->allocated_count * sizeof(Slot) + gc_calc_slab_used_bytes(heap);
    if (used > heap->peak_used_bytes) {
        heap->peak_used_bytes = used;
    }
}

bool gc_heap_expand(GCHeap* heap) {
    if (heap->chunk_count >= heap->chunk_capacity) {
        size_t new_cap = heap->chunk_capacity == 0 ? 8 : heap->chunk_capacity * 2;
        Slot** new_chunks = (Slot**)realloc(heap->chunks, sizeof(Slot*) * new_cap);
        if (!new_chunks) return false;
        heap->chunks = new_chunks;
        heap->chunk_capacity = new_cap;
    }

    Slot* new_chunk = (Slot*)calloc(heap->chunk_size, sizeof(Slot));
    if (!new_chunk) return false;

    uint32_t start_idx = (uint32_t)(heap->chunk_count * heap->chunk_size);
    size_t new_total_capacity = heap->capacity + heap->chunk_size;

    uint32_t* new_free = (uint32_t*)realloc(heap->free_stack, sizeof(uint32_t) * new_total_capacity);
    if (!new_free) {
        free(new_chunk);
        return false;
    }
    heap->free_stack = new_free;

    uint32_t* new_young = (uint32_t*)realloc(heap->young_slots, sizeof(uint32_t) * new_total_capacity);
    if (!new_young) {
        free(new_chunk);
        return false;
    }
    heap->young_slots = new_young;

    heap->chunks[heap->chunk_count++] = new_chunk;
    heap->capacity = new_total_capacity;

    // for (uint32_t i = 0; i < (uint32_t)heap->chunk_size; i++) {
    //     heap->free_stack[heap->free_top++] = start_idx + i;
    // }
    if (heap->free_top > 0) {
        memmove(heap->free_stack + heap->chunk_size,
                heap->free_stack,
                sizeof(uint32_t) * (size_t)heap->free_top);
    }
    for (uint32_t i = 0; i < (uint32_t)heap->chunk_size; i++) {
        heap->free_stack[i] = start_idx + (uint32_t)heap->chunk_size - 1 - i;
    }
    heap->free_top += (int)heap->chunk_size;

    // 閾値を拡張後の 80% に再設定
    heap->next_gc = (heap->capacity * 4) / 5;
    if (heap->next_gc <= heap->allocated_count) {
        heap->next_gc = heap->allocated_count + (heap->chunk_size / 2);
    }

    return true;
}

void gc_heap_init(GCHeap* heap, size_t slot_capacity) {
    if (slot_capacity == 0) slot_capacity = 64;
    memset(heap, 0, sizeof(GCHeap));

    heap->chunk_size = slot_capacity;
    heap->chunk_capacity = 8;
    heap->chunks = (Slot**)malloc(sizeof(Slot*) * heap->chunk_capacity);
    heap->free_stack = NULL;
    heap->young_slots = NULL;
    heap->free_top = 0;
    heap->young_count = 0;
    heap->capacity = 0;
    heap->allocated_count = 0;

    slab_init(&heap->slab);

    heap->remembered_set = NULL;
    heap->remembered_count = 0;
    heap->remembered_capacity = 0;
    heap->temp_roots = NULL;
    heap->temp_root_count = 0;
    heap->temp_root_capacity = 0;
    heap->finalize_queue = NULL;
    heap->finalize_count = 0;
    heap->finalize_capacity = 0;
    heap->owner_vm = NULL;
    heap->gc_enabled = true;
    heap->in_gc = false;
    heap->force_full_gc = false;

    // 最初の1チャンクを確保
    gc_heap_expand(heap);
}

void gc_heap_destroy(GCHeap* heap) {
    slab_free_all(&heap->slab);
    for (size_t c = 0; c < heap->chunk_count; c++) {
        free(heap->chunks[c]);
    }
    free(heap->chunks);
    free(heap->free_stack);
    free(heap->young_slots);
    free(heap->remembered_set);
    free(heap->temp_roots);
    free(heap->finalize_queue);
}

Slot* gc_alloc_slot(GCHeap* heap, ObjType type) {
    if (heap->owner_vm != NULL && heap->gc_enabled && !heap->in_gc) {
        VM* vm = (VM*)heap->owner_vm;

        // 1. 完全枯渇 または Remembered Set 溢れ時
        if (heap->free_top <= 0 || heap->force_full_gc) {
            heap->in_gc = true;
            if (heap->force_full_gc) {
                gc_collect_full(vm);
            } else {
                gc_collect_minor(vm);
                if ((size_t)heap->free_top < heap->capacity / 4) {
                    gc_collect_full(vm);
                }
            }
            heap->in_gc = false;

            // Full GC 後も高密度（80%以上使用中）ならヒープを拡張
            if (heap->free_top <= 0 || heap->allocated_count >= (heap->capacity * 4) / 5) {
                gc_heap_expand(heap);
            }
        }
        // 2. 動的閾値到達時の予防的発火
        else if (heap->allocated_count >= heap->next_gc) {
            heap->in_gc = true;
            gc_collect_minor(vm);
            if (heap->allocated_count >= (heap->capacity * 4) / 5) {
                gc_collect_full(vm);
            }
            heap->in_gc = false;

            // Full GC 後も 80% 以上が生き残っていたらヒープを拡張してスラッシング防止
            if (heap->allocated_count >= (heap->capacity * 4) / 5) {
                gc_heap_expand(heap);
            }
        }
    }

    // GC 停止中（gc_enabled == false）または緊急時に空きがゼロならチャンク増設で避難
    if (heap->free_top <= 0) {
        if (!gc_heap_expand(heap)) {
            return NULL;
        }
    }

    uint32_t slot_idx = heap->free_stack[--heap->free_top];
    Slot* slot = gc_get_slot(heap, slot_idx);
    memset(slot, 0, sizeof(Slot));

    slot->header.type = (uint8_t)type;
    slot->header.flags = GC_FLAG_ALLOCATED;
    slot->header.slot_idx = slot_idx;
    heap->allocated_count++;
    heap->young_slots[heap->young_count++] = slot_idx;
    update_peak_bytes(heap);

    return slot;
}

void gc_remember_add(GCHeap* heap, ObjHeader* parent) {
    if (parent == NULL || (parent->flags & GC_FLAG_REMEMBERED)) return;

    if (heap->remembered_count >= heap->remembered_capacity) {
        int new_cap = (heap->remembered_capacity == 0) ? 256 : heap->remembered_capacity * 2;
        ObjHeader** new_set = (ObjHeader**)realloc(
            heap->remembered_set, sizeof(ObjHeader*) * (size_t)new_cap
        );
        if (!new_set) {
            heap->force_full_gc = true;
            return;
        }
        heap->remembered_set = new_set;
        heap->remembered_capacity = new_cap;
    }

    parent->flags |= GC_FLAG_REMEMBERED;
    heap->remembered_set[heap->remembered_count++] = parent;
}

void gc_write_barrier(GCHeap* heap, void* parent_ptr, Value child_val) {
    if (!is_obj(child_val)) return;

    void* child_ptr = as_obj(child_val);
    if (!is_in_dynamic_heap(heap, parent_ptr) || !is_in_dynamic_heap(heap, child_ptr)) {
        return;
    }

    ObjHeader* parent = (ObjHeader*)parent_ptr;
    ObjHeader* child  = (ObjHeader*)child_ptr;

    uint8_t parent_age = (parent->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
    uint8_t child_age  = (child->flags & GC_AGE_MASK) >> GC_AGE_SHIFT;

    if (parent_age >= GC_AGE_MAX && child_age < GC_AGE_MAX) {
        gc_remember_add(heap, parent);
    }
}

// ---------------------------------------------------------
// オブジェクト生成 API 群
// ---------------------------------------------------------
ObjInstance* gc_new_instance(GCHeap* heap, ObjClass* klass) {
    Slot* slot = gc_alloc_slot(heap, OBJ_INSTANCE);
    if (!slot) return NULL;
    ObjInstance* inst = &slot->instance;
    inst->klass = klass;

    uint32_t fc = (klass != NULL) ? (uint32_t)klass->field_count : 0;
    inst->field_count = fc;

    if (fc > 0) {
        size_t bytes = sizeof(Value) * fc;
        inst->fields = (Value*)slab_alloc(&heap->slab, bytes);
        if (klass->default_values != NULL) {
            memcpy(inst->fields, klass->default_values, bytes);
        } else {
            for (uint32_t i = 0; i < fc; i++) {
                inst->fields[i] = make_nil();
            }
        }
    } else {
        inst->fields = NULL;
    }
    gc_debug_log_alloc((VM*)heap->owner_vm, (Slot*)inst);
    update_peak_bytes(heap);
    return inst;
}

ObjString* gc_new_string(GCHeap* heap, const char* chars, size_t length) {
    Slot* slot = gc_alloc_slot(heap, OBJ_STRING);
    if (!slot) return NULL;
    ObjString* str = &slot->string;
    str->length = (uint32_t)length;
    str->hash = 0;

    if (length <= SSO_MAX_LEN) {
        memcpy(str->as.inline_chars, chars, length);
        str->as.inline_chars[length] = '\0';
    } else {
        str->as.heap.capacity = (uint32_t)(length + 1);
        str->as.heap.ptr = (char*)slab_alloc(&heap->slab, str->as.heap.capacity);
        memcpy(str->as.heap.ptr, chars, length);
        str->as.heap.ptr[length] = '\0';
    }
    gc_debug_log_alloc((VM*)heap->owner_vm, (Slot*)slot);
    update_peak_bytes(heap);
    return str;
}

ObjList* gc_new_list(GCHeap* heap, uint32_t initial_capacity) {
    Slot* slot = gc_alloc_slot(heap, OBJ_LIST);
    if (!slot) return NULL;
    ObjList* list = &slot->list;
    list->size = 0;
    list->capacity = (initial_capacity < 8) ? 8 : initial_capacity;
    list->elements = (Value*)slab_alloc(&heap->slab, sizeof(Value) * list->capacity);
    gc_debug_log_alloc((VM*)heap->owner_vm, (Slot*)list);
    update_peak_bytes(heap);
    return list;
}

// Slab 対応のリスト拡張処理
void gc_list_grow(GCHeap* heap, ObjList* list) {
    uint32_t old_cap = list->capacity;
    if (old_cap < list->size + 1) {
        uint32_t new_cap = (old_cap < 8) ? 8 : old_cap * 2;
        Value* new_elems = (Value*)slab_alloc(&heap->slab, sizeof(Value) * new_cap);
        if (list->elements != NULL && list->size > 0) {
            memcpy(new_elems, list->elements, sizeof(Value) * list->size);
            slab_free(&heap->slab, list->elements, sizeof(Value) * old_cap);
        }
        list->elements = new_elems;
        list->capacity = new_cap;
        update_peak_bytes(heap);
    }
}

ObjClosure* gc_new_closure(GCHeap* heap, void* function, uint32_t capture_count) {
    Slot* slot = gc_alloc_slot(heap, OBJ_CLOSURE);
    if (!slot) return NULL;
    ObjClosure* closure = &slot->closure;
    closure->function = function;
    closure->capture_count = capture_count;
    if (capture_count > 0) {
        size_t bytes = sizeof(Value) * capture_count;
        closure->captures = (Value*)slab_alloc(&heap->slab, bytes);
        for (uint32_t i = 0; i < capture_count; i++) {
            closure->captures[i] = make_nil();
        }
    } else {
        closure->captures = NULL;
    }
    gc_debug_log_alloc((VM*)heap->owner_vm, (Slot*)closure);
    update_peak_bytes(heap);
    return closure;
}

ObjBigInt* gc_new_bigint(GCHeap* heap, uint32_t init_capacity) {
    if (init_capacity == 0) init_capacity = 1;
    Slot* slot = gc_alloc_slot(heap, OBJ_BIGINTEGER);
    if (!slot) return NULL;

    ObjBigInt* bi = &slot->bigint;
    bi->length = 0;
    bi->capacity = init_capacity;
    bi->sign = true;
    bi->digits = (uint32_t*)slab_alloc(&heap->slab, sizeof(uint32_t) * init_capacity);
    gc_debug_log_alloc((VM*)heap->owner_vm, (Slot*)slot);
    update_peak_bytes(heap);
    return bi;
}

ObjDecimal* gc_new_decimal(GCHeap* heap, ObjBigInt* mantissa, int32_t scale) {
    gc_push_temp_root(heap, mantissa);
    Slot* slot = gc_alloc_slot(heap, OBJ_DECIMAL);
    gc_pop_temp_root(heap);
    if (!slot) return NULL;

    ObjDecimal* dec = &slot->decimal;
    dec->mantissa = mantissa;
    dec->scale = (scale < 0) ? 0 : scale;
    gc_debug_log_alloc((VM*)heap->owner_vm, (Slot*)dec);
    update_peak_bytes(heap);
    return dec;
}

void gc_temp_roots_grow(GCHeap* heap) {
    int new_cap = (heap->temp_root_capacity == 0) ? 64 : heap->temp_root_capacity * 2;
    ObjHeader** new_roots = (ObjHeader**)realloc(
        heap->temp_roots, sizeof(ObjHeader*) * (size_t)new_cap
    );
    if (!new_roots) {
        fprintf(stderr, "Fatal: out of memory growing GC temp_roots.\n");
        abort();
    }
    heap->temp_roots = new_roots;
    heap->temp_root_capacity = new_cap;
}

void gc_push_finalizer(GCHeap* heap, ObjInstance* inst) {
    if (heap == NULL || inst == NULL) return;
    if (heap->finalize_count >= heap->finalize_capacity) {
        int new_cap = (heap->finalize_capacity == 0) ? 64 : heap->finalize_capacity * 2;
        ObjInstance** new_queue = (ObjInstance**)realloc(
            heap->finalize_queue, sizeof(ObjInstance*) * (size_t)new_cap
        );
        if (!new_queue) {
            fprintf(stderr, "Fatal: out of memory growing GC finalize_queue.\n");
            abort();
        }
        heap->finalize_queue = new_queue;
        heap->finalize_capacity = new_cap;
    }
    heap->finalize_queue[heap->finalize_count++] = inst;
}
