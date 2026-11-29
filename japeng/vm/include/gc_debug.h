#ifndef GC_DEBUG_H
#define GC_DEBUG_H

#include "gc.h"

#define DEBUG_TRACE_GC 0  // 1: ビジュアルデバッグ有効 / 0: 無効

#if DEBUG_TRACE_GC
void gc_debug_dump_memory(GCHeap* heap, const char* trigger_event);
void gc_debug_announce_start(const char* mode);
void gc_debug_progress(const char* phase, size_t current, size_t total);
void gc_debug_announce_end(GCHeap* heap);

static inline void* gc_debug_commit(GCHeap* heap, void* obj, const char* label) {
    if (obj != NULL) {
        gc_debug_dump_memory(heap, label);
    }
    return obj;
}
#define GC_RETURN_NEW(heap, obj, label) return gc_debug_commit((heap), (obj), (label))
#else
#define gc_debug_dump_memory(heap, event) ((void)0)
#define gc_debug_announce_start(mode)     ((void)0)
#define gc_debug_progress(p, c, t)        ((void)0)
#define gc_debug_announce_end(heap)       ((void)0)
#define GC_RETURN_NEW(heap, obj, label)   return (obj)
#endif

#endif // GC_DEBUG_H
