#ifndef GC_DEBUG_H
#define GC_DEBUG_H

#include "gc.h"
#include <stddef.h>

#define DEBUG_TRACE_GC 0  // 1: 自動トレース有効 / 0: 自動トレース無効

// =========================================================
// 常時有効 API（GC.snapshot / GC.stats / GC.usedBytes から呼ぶ）
// =========================================================
void   gc_print_snapshot(VM* vm, const char* title);
void   gc_print_stats(VM* vm);
size_t gc_calc_slab_used_bytes(const GCHeap* heap);
size_t gc_calc_slab_capacity_bytes(const GCHeap* heap);

// =========================================================
// 自動デバッグトレース用フック（DEBUG_TRACE_GC == 0 で完全無効化）
// =========================================================
#if DEBUG_TRACE_GC
#define gc_debug_snapshot(vm, title)    gc_print_snapshot((vm), (title))
void gc_debug_log_alloc(VM* vm, const Slot* slot);
void gc_debug_announce_start(const char* kind);
void gc_debug_progress(const char* phase, size_t current, size_t total);
void gc_debug_announce_end(const GCHeap* heap);
#else
#define gc_debug_snapshot(vm, title)    ((void)0)
#define gc_debug_log_alloc(vm, slot)    ((void)0)
#define gc_debug_announce_start(kind)   ((void)0)
#define gc_debug_progress(p, c, t)      ((void)0)
#define gc_debug_announce_end(heap)     ((void)0)
#endif

#endif // GC_DEBUG_H
