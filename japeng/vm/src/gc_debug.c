#include "gc_debug.h"
#include "vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GC_OUT stderr

typedef struct {
    uint32_t    slab_idx;
    uint32_t    heap_idx;
    const Slot* slot;
    const void* ext_ptr;
    size_t      bytes;
} SlabDumpEntry;

static int cmp_slab_entry(const void* a, const void* b) {
    uint32_t ia = ((const SlabDumpEntry*)a)->slab_idx;
    uint32_t ib = ((const SlabDumpEntry*)b)->slab_idx;
    return (ia > ib) - (ia < ib);
}

static inline bool ptr_in_slab_pool(const SlabPool* pool, const void* ptr, uint32_t* out_idx) {
    const uint8_t* p = (const uint8_t*)ptr;
    if (p >= pool->pool && p < pool->pool + (pool->block_size * pool->capacity)) {
        if (out_idx) {
            *out_idx = (uint32_t)((p - pool->pool) / pool->block_size);
        }
        return true;
    }
    return false;
}

// スタックから、そのオブジェクトを指しているスロット位置を逆引きする
static void find_owner_label(VM* vm, const void* target_ptr, char* buf, size_t buf_size) {
    if (vm == NULL || target_ptr == NULL) {
        snprintf(buf, buf_size, "ref/field");
        return;
    }

    for (int f = vm->frame_count - 1; f >= 0; f--) {
        CallFrame* frame = &vm->frames[f];
        Value* end = (f + 1 < vm->frame_count) ? vm->frames[f + 1].slots : vm->stack_top;
        for (Value* slot = frame->slots; slot < end; slot++) {
            if (is_obj(*slot) && as_obj(*slot) == target_ptr) {
                int local_idx = (int)(slot - frame->slots);
                snprintf(buf, buf_size, "f%d:slot%d", f, local_idx);
                return;
            }
        }
    }

    snprintf(buf, buf_size, "ref/field");
}

static bool get_slot_external_buffer(const Slot* s, const void** out_ptr, size_t* out_bytes) {
    switch (s->header.type) {
        case OBJ_STRING:
            if (s->string.length > SSO_MAX_LEN && s->string.as.heap.ptr != NULL) {
                *out_ptr   = s->string.as.heap.ptr;
                *out_bytes = s->string.as.heap.capacity;
                return true;
            }
            return false;
        case OBJ_LIST:
            if (s->list.elements != NULL) {
                *out_ptr   = s->list.elements;
                *out_bytes = sizeof(Value) * s->list.capacity;
                return true;
            }
            return false;
        case OBJ_CLOSURE:
            if (s->closure.captures != NULL) {
                *out_ptr   = s->closure.captures;
                *out_bytes = sizeof(Value) * s->closure.capture_count;
                return true;
            }
            return false;
        case OBJ_INSTANCE:
            if (s->instance.fields != NULL) {
                *out_ptr   = s->instance.fields;
                *out_bytes = sizeof(Value) * s->instance.field_count;
                return true;
            }
            return false;
        case OBJ_BIGINTEGER:
            if (s->bigint.digits != NULL) {
                *out_ptr   = s->bigint.digits;
                *out_bytes = sizeof(uint32_t) * s->bigint.capacity;
                return true;
            }
            return false;
        default:
            return false;
    }
}

static const char* obj_type_name(ObjType type) {
    switch (type) {
        case OBJ_INSTANCE:   return "Instance";
        case OBJ_STRING:     return "String";
        case OBJ_LIST:       return "List";
        case OBJ_CLOSURE:    return "Closure";
        case OBJ_BIGINTEGER: return "BigInt";
        case OBJ_DECIMAL:    return "Decimal";
        default:             return "Unknown";
    }
}

static void format_heap_content(const Slot* s, char* buf, size_t size) {
    switch (s->header.type) {
        case OBJ_INSTANCE: {
            ObjClass* cls = (ObjClass*)s->instance.klass;
            const char* cname = (cls && cls->name) ? cls->name->chars : "Anon";
            snprintf(buf, size, "<inst %s> (fields:%u)", cname, s->instance.field_count);
            break;
        }
        case OBJ_STRING:
            if (s->string.length <= SSO_MAX_LEN) {
                snprintf(buf, size, "<sso:\"%s\">", s->string.as.inline_chars);
            } else {
                snprintf(buf, size, "<str* len:%u>", s->string.length);
            }
            break;
        case OBJ_LIST:
            snprintf(buf, size, "<list len:%u/%u>", s->list.size, s->list.capacity);
            break;
        case OBJ_CLOSURE:
            snprintf(buf, size, "<closure cap:%u>", s->closure.capture_count);
            break;
        case OBJ_BIGINTEGER:
            snprintf(buf, size, "<bigint len:%u/%u>", s->bigint.length, s->bigint.capacity);
            break;
        case OBJ_DECIMAL:
            snprintf(buf, size, "<decimal scale:%d>", s->decimal.scale);
            break;
        default:
            snprintf(buf, size, "<obj>");
            break;
    }
}

static void format_slab_content(const Slot* s, char* buf, size_t size) {
    switch (s->header.type) {
        case OBJ_STRING: {
            const char* p = s->string.as.heap.ptr ? s->string.as.heap.ptr : "";
            if (s->string.length > 36) {
                snprintf(buf, size, "<\"%.36s...\"> (len:%u)", p, s->string.length);
            } else {
                snprintf(buf, size, "<\"%s\">", p);
            }
            break;
        }
        case OBJ_LIST:
            snprintf(buf, size, "<list %u/%u>", s->list.size, s->list.capacity);
            break;
        case OBJ_CLOSURE:
            snprintf(buf, size, "<captures:%u>", s->closure.capture_count);
            break;
        case OBJ_INSTANCE:
            snprintf(buf, size, "<fields:%u>", s->instance.field_count);
            break;
        case OBJ_BIGINTEGER:
            snprintf(buf, size, "<digits:%u/%u>", s->bigint.length, s->bigint.capacity);
            break;
        default:
            snprintf(buf, size, "<buf>");
            break;
    }
}

size_t gc_calc_slab_used_bytes(const GCHeap* heap) {
    size_t s64  = (heap->slab.pool_64.capacity  - (size_t)heap->slab.pool_64.free_top)  * 64;
    size_t s128 = (heap->slab.pool_128.capacity - (size_t)heap->slab.pool_128.free_top) * 128;
    size_t s256 = (heap->slab.pool_256.capacity - (size_t)heap->slab.pool_256.free_top) * 256;
    return s64 + s128 + s256;
}

size_t gc_calc_slab_capacity_bytes(const GCHeap* heap) {
    return (heap->slab.pool_64.capacity  * 64)  +
           (heap->slab.pool_128.capacity * 128) +
           (heap->slab.pool_256.capacity * 256);
}

void gc_print_stats(VM* vm) {
    const GCHeap* heap = &vm->heap;
    size_t heap_used_b = heap->allocated_count * sizeof(Slot);
    size_t heap_cap_b  = heap->capacity * sizeof(Slot);
    size_t slab_used_b = gc_calc_slab_used_bytes(heap);
    size_t slab_cap_b  = gc_calc_slab_capacity_bytes(heap);
    size_t total_used  = heap_used_b + slab_used_b;
    size_t total_cap   = heap_cap_b + slab_cap_b;

    double heap_pct  = heap->capacity > 0 ? (100.0 * heap->allocated_count / heap->capacity) : 0.0;
    double slab_pct  = slab_cap_b > 0 ? (100.0 * slab_used_b / slab_cap_b) : 0.0;
    double total_pct = total_cap > 0 ? (100.0 * total_used / total_cap) : 0.0;
    size_t old_count = (heap->allocated_count >= heap->young_count)
                       ? (heap->allocated_count - heap->young_count) : 0;

    fprintf(GC_OUT,
            "  Heap : %4zu / %4zu slots (%5.1f%%) | chunks: %zu | young: %zu | old: %zu | next_gc: %zu | rem: %d/%d\n",
            heap->allocated_count, heap->capacity, heap_pct,
            heap->chunk_count, heap->young_count, old_count,
            heap->next_gc, heap->remembered_count, heap->remembered_capacity);
    fprintf(GC_OUT,
            "  Slab : %zu / %zu B (%5.1f%%) | Total: %zu / %zu B (%5.1f%%) | AutoGC: %s\n",
            slab_used_b, slab_cap_b, slab_pct,
            total_used, total_cap, total_pct,
            heap->gc_enabled ? "ON" : "OFF");
    fflush(GC_OUT);
}

static void print_slab_bucket(VM* vm, const char* label, const SlabPool* pool,
                              SlabDumpEntry* entries, size_t count) {
    if (pool != NULL) {
        size_t used = pool->capacity - (size_t)pool->free_top;
        if (count == 0) {
            fprintf(GC_OUT, "  %s -> (empty)\n", label);
            return;
        }
        fprintf(GC_OUT, "  %s -> (used: %zu/%zu)\n", label, used, pool->capacity);
        qsort(entries, count, sizeof(SlabDumpEntry), cmp_slab_entry);
        fprintf(GC_OUT, "    %-6s %-6s %-11s %s\n", "INDEX", "HEAP#", "OWNER", "CONTENT");
        fprintf(GC_OUT, "    --------------------------------------------------------------------------------\n");
    } else {
        if (count == 0) {
            fprintf(GC_OUT, "  %s -> (empty)\n", label);
            return;
        }
        fprintf(GC_OUT, "  %s -> (count: %zu)\n", label, count);
        fprintf(GC_OUT, "    %-14s %-7s %-6s %-11s %s\n", "ADDR", "BYTES", "HEAP#", "OWNER", "CONTENT");
        fprintf(GC_OUT, "    --------------------------------------------------------------------------------\n");
    }

    char owner[32];
    char content[96];
    for (size_t i = 0; i < count; i++) {
        find_owner_label(vm, entries[i].slot, owner, sizeof(owner));
        format_slab_content(entries[i].slot, content, sizeof(content));

        if (pool != NULL) {
            fprintf(GC_OUT, "    %04u   #%04u  %-11s %s\n",
                    entries[i].slab_idx, entries[i].heap_idx, owner, content);
        } else {
            fprintf(GC_OUT, "    %-14p %-7zu #%04u  %-11s %s\n",
                    entries[i].ext_ptr, entries[i].bytes, entries[i].heap_idx, owner, content);
        }
    }
}

void gc_print_snapshot(VM* vm, const char* title) {
    GCHeap* heap = &vm->heap;
    size_t old_count = (heap->allocated_count >= heap->young_count)
                       ? (heap->allocated_count - heap->young_count) : 0;

    fprintf(GC_OUT, "\n\033[1;36m====================================================================================\033[0m\n");
    fprintf(GC_OUT, "\033[1;36m  [GC Snapshot: %s]\033[0m\n", title ? title : "Manual");
    gc_print_stats(vm);
    fprintf(GC_OUT, "\033[1;36m====================================================================================\033[0m\n");

    // 1. heap (32B slots): スロットインデックス昇順の表
    fprintf(GC_OUT, "heap (32B slots: %zu/%zu [chunks:%zu], young: %zu, old: %zu):\n",
            heap->allocated_count, heap->capacity, heap->chunk_count,
            heap->young_count, old_count);

    size_t max_entries = heap->allocated_count > 0 ? heap->allocated_count : 1;
    SlabDumpEntry* b64    = (SlabDumpEntry*)malloc(sizeof(SlabDumpEntry) * max_entries);
    SlabDumpEntry* b128   = (SlabDumpEntry*)malloc(sizeof(SlabDumpEntry) * max_entries);
    SlabDumpEntry* b256   = (SlabDumpEntry*)malloc(sizeof(SlabDumpEntry) * max_entries);
    SlabDumpEntry* blarge = (SlabDumpEntry*)malloc(sizeof(SlabDumpEntry) * max_entries);
    size_t n64 = 0, n128 = 0, n256 = 0, nlarge = 0;

    if (heap->allocated_count == 0) {
        fprintf(GC_OUT, "  (empty)\n");
    } else {
        fprintf(GC_OUT, "  %-6s %-4s %-6s %-4s %-9s %-11s %s\n",
                "INDEX", "AGE", "GEN", "FLG", "TYPE", "OWNER", "CONTENT");
        fprintf(GC_OUT, "  ----------------------------------------------------------------------------------\n");

        char owner[32];
        char content[96];
        for (size_t i = 0; i < heap->capacity; i++) {
            Slot* s = gc_get_slot(heap, (uint32_t)i);
            if (!(s->header.flags & GC_FLAG_ALLOCATED)) continue;

            uint8_t age = (s->header.flags & GC_AGE_MASK) >> GC_AGE_SHIFT;
            bool is_old = (age >= GC_AGE_MAX);
            const char* gen_color = is_old ? "\033[33m" : "\033[32m";
            const char* gen_str   = is_old ? "OLD" : "young";

            char flg[4] = "-";
            int fp = 0;
            if (s->header.flags & GC_FLAG_REMEMBERED) flg[fp++] = 'R';
            if (s->header.flags & GC_FLAG_MARK)       flg[fp++] = 'M';
            if (fp > 0) flg[fp] = '\0';

            find_owner_label(vm, s, owner, sizeof(owner));
            format_heap_content(s, content, sizeof(content));

            fprintf(GC_OUT, "  %04u   %-4u %s%-6s\033[0m %-4s %-9s %-11s %s\n",
                    s->header.slot_idx, age, gen_color, gen_str, flg,
                    obj_type_name((ObjType)s->header.type), owner, content);

            const void* ext_ptr = NULL;
            size_t ext_bytes = 0;
            if (get_slot_external_buffer(s, &ext_ptr, &ext_bytes)) {
                SlabDumpEntry e = { 0, s->header.slot_idx, s, ext_ptr, ext_bytes };
                if (ptr_in_slab_pool(&heap->slab.pool_64, ext_ptr, &e.slab_idx)) {
                    b64[n64++] = e;
                } else if (ptr_in_slab_pool(&heap->slab.pool_128, ext_ptr, &e.slab_idx)) {
                    b128[n128++] = e;
                } else if (ptr_in_slab_pool(&heap->slab.pool_256, ext_ptr, &e.slab_idx)) {
                    b256[n256++] = e;
                } else {
                    blarge[nlarge++] = e;
                }
            }
        }
    }

    // 2. Slab: 64B / 128B / 256B / >256B をそれぞれのインデックス順で表出力
    fprintf(GC_OUT, "\nSlab:\n");
    print_slab_bucket(vm, "64B",   &heap->slab.pool_64,  b64,    n64);
    print_slab_bucket(vm, "128B",  &heap->slab.pool_128, b128,   n128);
    print_slab_bucket(vm, "256B",  &heap->slab.pool_256, b256,   n256);
    print_slab_bucket(vm, ">256B", NULL,                 blarge, nlarge);
    fprintf(GC_OUT, "====================================================================================\n\n");
    fflush(GC_OUT);

    free(b64);
    free(b128);
    free(b256);
    free(blarge);
}

#if DEBUG_TRACE_GC

void gc_debug_log_alloc(VM* vm, const Slot* slot) {
    if (vm == NULL || slot == NULL) return;
    GCHeap* heap = &vm->heap;
    char content[96];
    format_heap_content(slot, content, sizeof(content));

    char slab_info[40] = "";
    const void* ext_ptr = NULL;
    size_t ext_bytes = 0;
    if (get_slot_external_buffer(slot, &ext_ptr, &ext_bytes)) {
        uint32_t sidx = 0;
        if (ptr_in_slab_pool(&heap->slab.pool_64, ext_ptr, &sidx)) {
            snprintf(slab_info, sizeof(slab_info), " + Slab 64B#%04u", sidx);
        } else if (ptr_in_slab_pool(&heap->slab.pool_128, ext_ptr, &sidx)) {
            snprintf(slab_info, sizeof(slab_info), " + Slab 128B#%04u", sidx);
        } else if (ptr_in_slab_pool(&heap->slab.pool_256, ext_ptr, &sidx)) {
            snprintf(slab_info, sizeof(slab_info), " + Slab 256B#%04u", sidx);
        } else {
            snprintf(slab_info, sizeof(slab_info), " + >256B(%zuB)", ext_bytes);
        }
    }

    fprintf(GC_OUT, "\033[36m[GC Alloc]\033[0m heap #%04u  age:0  young  %-9s %-28s%s  [Heap: %zu/%zu]\n",
            slot->header.slot_idx,
            obj_type_name((ObjType)slot->header.type),
            content, slab_info,
            heap->allocated_count, heap->capacity);
}

void gc_debug_announce_start(const char* kind) {
    fprintf(GC_OUT, "\n\033[1;33m========================================\033[0m\n");
    fprintf(GC_OUT, "\033[1;33m   The WORLD!!! (GC Start: %s)   \033[0m\n", kind ? kind : "GC");
    fprintf(GC_OUT, "\033[1;33m========================================\033[0m\n");
    fflush(GC_OUT);
    usleep(120000);
}

void gc_debug_progress(const char* phase, size_t current, size_t total) {
    int percent = (total == 0) ? 100 : (int)((current * 100) / total);
    if (percent > 100) percent = 100;

    int bar_width = 20;
    int filled = (percent * bar_width) / 100;

    fprintf(GC_OUT, "\r%-11s [", phase);
    for (int i = 0; i < bar_width; i++) {
        fputc(i < filled ? '#' : ' ', GC_OUT);
    }
    fprintf(GC_OUT, "] %3d%%", percent);
    fflush(GC_OUT);

    if (current >= total) {
        fprintf(GC_OUT, "\n");
    } else {
        usleep(15000);
    }
}

void gc_debug_announce_end(const GCHeap* heap) {
    size_t heap_used_b = heap->allocated_count * sizeof(Slot);
    size_t heap_max_b  = heap->capacity * sizeof(Slot);
    size_t slab_used_b = gc_calc_slab_used_bytes(heap);
    size_t slab_max_b  = gc_calc_slab_capacity_bytes(heap);
    size_t total_used  = heap_used_b + slab_used_b;
    size_t total_max   = heap_max_b + slab_max_b;
    double usage_pct   = (total_max == 0) ? 0.0 : ((double)total_used * 100.0 / (double)total_max);

    fprintf(GC_OUT, "\033[1;32m時は再び動き出す！！\033[0m\n");
    fprintf(GC_OUT, "Memory Usage: %zu / %zu bytes (\033[1;36m%.1f%%\033[0m) [Heap: %zu/%zu slots, Slab: %zu/%zu B]\n\n",
            total_used, total_max, usage_pct,
            heap->allocated_count, heap->capacity,
            slab_used_b, slab_max_b);
    fflush(GC_OUT);
}

#endif // DEBUG_TRACE_GC
