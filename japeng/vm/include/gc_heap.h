#ifndef GC_HEAP_H
#define GC_HEAP_H

#include "gc_layout.h"
#include "gc_slab.h"
#include "vm_class.h"

typedef struct {
    Slot**         chunks;           // 32Bスロット配列のチャンク一覧
    size_t         chunk_count;      // 現在のチャンク数
    size_t         chunk_capacity;   // chunks配列自体の確保枠数
    size_t         chunk_size;       // 1チャンクあたりのスロット数

    uint32_t*      free_stack;       // 空きスロットLIFOスタック
    int            free_top;
    uint32_t*      young_slots;      // Young世代(0〜2歳)のスロット番号配列
    size_t         young_count;
    size_t         capacity;         // 全チャンク合計の総スロット数
    size_t         allocated_count;

    SlabAllocator  slab;             // 外部バッファ用 Slab

    ObjHeader**    remembered_set;
    int            remembered_count;
    int            remembered_capacity;

    ObjHeader**     temp_roots;
    int            temp_root_count;
    int            temp_root_capacity;

    ObjInstance**  finalize_queue;
    int            finalize_count;
    int            finalize_capacity;
    
    void*          owner_vm;

    size_t         next_gc;          // 次のGC発火ライン (スロット数)
    bool           gc_enabled;       // true: 自動GC有効 / false: 停止中
    bool           in_gc;            // GC実行中の再入防止ガード
    bool           force_full_gc;    // Remembered Set溢れ時の次回Full GC強制フラグ

    size_t         peak_used_bytes;  // 起動(またはresetPeak)からの最大使用バイト数
    size_t         minor_gc_count;   // Minor GC 累計回数
    size_t         full_gc_count;    // Full GC 累計回数
    uint64_t       total_gc_ns;      // GCに費やした累計時間 (ナノ秒)
    uint64_t       max_gc_pause_ns;  // 1回あたりの最大停止時間 (ナノ秒)
} GCHeap;

void         gc_heap_init(GCHeap* heap, size_t slot_capacity);
void         gc_heap_destroy(GCHeap* heap);
bool         gc_heap_expand(GCHeap* heap);
Slot*        gc_alloc_slot(GCHeap* heap, ObjType type);
void         gc_remember_add(GCHeap* heap, ObjHeader* parent);
void gc_write_barrier_slow(GCHeap* heap, void* parent_ptr, Value child_val);

static inline void gc_write_barrier(GCHeap* heap, void* parent_ptr, Value child_val) {
    if (!is_obj(child_val)) return;
    gc_write_barrier_slow(heap, parent_ptr, child_val);
}

// 各オブジェクトのファクトリ
ObjInstance* gc_new_instance(GCHeap* heap, ObjClass* klass);
ObjString*   gc_new_string(GCHeap* heap, const char* chars, size_t length);
ObjList*     gc_new_list(GCHeap* heap, uint32_t initial_capacity);
void         gc_list_grow(GCHeap* heap, ObjList* list);
ObjClosure*  gc_new_closure(GCHeap* heap, void* function, uint32_t capture_count);
ObjBigInt*  gc_new_bigint(GCHeap* heap, uint32_t init_capacity);
ObjDecimal* gc_new_decimal(GCHeap* heap, ObjBigInt* mantissa, int32_t scale);

static inline Slot* gc_get_slot(const GCHeap* heap, uint32_t slot_idx) {
    return &heap->chunks[slot_idx / heap->chunk_size][slot_idx % heap->chunk_size];
}

static inline bool is_in_dynamic_heap(const GCHeap* heap, const void* ptr) {
    const Slot* target = (const Slot*)ptr;
    for (size_t c = 0; c < heap->chunk_count; c++) {
        const Slot* base = heap->chunks[c];
        if (target >= base && target < base + heap->chunk_size) {
            return true;
        }
    }
    return false;
}

void gc_temp_roots_grow(GCHeap* heap);
void gc_push_finalizer(GCHeap* heap, ObjInstance* inst);

static inline void gc_push_temp_root(GCHeap* heap, void* ptr) {
    if (ptr == NULL) return;
    if (heap->temp_root_count >= heap->temp_root_capacity) {
        gc_temp_roots_grow(heap);
    }
    heap->temp_roots[heap->temp_root_count++] = (ObjHeader*)ptr;
}

static inline void gc_pop_temp_root(GCHeap* heap) {
    if (heap->temp_root_count > 0) {
        heap->temp_root_count--;
    }
}

static inline void gc_set_enabled(GCHeap* heap, bool enabled) {
    heap->gc_enabled = enabled;
}

static inline bool gc_is_enabled(const GCHeap* heap) {
    return heap->gc_enabled;
}

#endif // GC_HEAP_H
