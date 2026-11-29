#include "gc_debug.h"
#include "vm.h"
#include <stdio.h>
#include <unistd.h>

#if DEBUG_TRACE_GC

// コールフレームのスタックから、対象オブジェクトを指すスロット番号を逆引き
static void find_owner_label(VM* vm, void* target_ptr, char* buf, size_t buf_size) {
    if (vm == NULL) {
        snprintf(buf, buf_size, "temp");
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

void gc_debug_dump_memory(GCHeap* heap, const char* trigger_event) {
    VM* vm = (VM*)heap->owner_vm;
    // VM起動中の組み込み初期化フェーズはスキップ
    if (vm == NULL || vm->frame_count == 0) return;

    char label[32];
    printf("\n\033[1;36m=== [GC Alloc: %s] ===\033[0m\n", trigger_event);

    // 1. 固定スロット (32B Heap) の表示
    printf("heap (32B slots: %zu/%zu):\n  ", heap->allocated_count, heap->capacity);
    bool has_heap_obj = false;
    for (size_t i = 0; i < heap->capacity; i++) {
        Slot* s = &heap->slots[i];
        if (!(s->header.flags & GC_FLAG_ALLOCATED)) continue;

        if (has_heap_obj) printf(" | ");
        has_heap_obj = true;
        find_owner_label(vm, s, label, sizeof(label));

        switch (s->header.type) {
            case OBJ_INSTANCE: {
                ObjClass* cls = (ObjClass*)s->instance.klass;
                const char* cname = (cls && cls->name) ? cls->name->chars : "Anon";
                printf("<inst %s#%u>(%s)", cname, s->header.slot_idx, label);
                break;
            }
            case OBJ_STRING:
                if (s->string.is_inline) {
                    printf("<sso:\"%s\">(%s)", s->string.as.inline_chars, label);
                } else {
                    printf("<str* len:%u>(%s)", s->string.length, label);
                }
                break;
            case OBJ_LIST:
                printf("<list len:%u>(%s)", s->list.size, label);
                break;
            case OBJ_CLOSURE:
                printf("<closure cap:%u>(%s)", s->closure.capture_count, label);
                break;
            case OBJ_BIGINTEGER:
                printf("<bigint len:%u>(%s)", s->bigint.length, label);
                break;
            case OBJ_DECIMAL:
                printf("<decimal scale:%d>(%s)", s->decimal.scale, label);
                break;
            default:
                printf("<obj>(%s)", label);
                break;
        }
    }
    if (!has_heap_obj) printf("(empty)");
    printf("\n");

    // 2. 外部Slab (64B / 128B / 256B / >256B fallback) の表示
    printf("Slab:\n");
    const size_t bucket_sizes[4] = {64, 128, 256, 0};
    for (int b = 0; b < 4; b++) {
        if (b < 3) printf("  %zuB -> ", bucket_sizes[b]);
        else       printf("  >256B-> ");

        bool has_slab_item = false;
        for (size_t i = 0; i < heap->capacity; i++) {
            Slot* s = &heap->slots[i];
            if (!(s->header.flags & GC_FLAG_ALLOCATED)) continue;

            size_t alloc_bytes = 0;
            if (s->header.type == OBJ_STRING && !s->string.is_inline) {
                alloc_bytes = s->string.as.heap.capacity;
            } else if (s->header.type == OBJ_LIST && s->list.elements != NULL) {
                alloc_bytes = sizeof(Value) * s->list.capacity;
            } else if (s->header.type == OBJ_CLOSURE && s->closure.captures != NULL) {
                alloc_bytes = sizeof(Value) * s->closure.capture_count;
            } else if (s->header.type == OBJ_INSTANCE && s->instance.fields != NULL) {
                alloc_bytes = sizeof(Value) * s->instance.field_count;
            } else if (s->header.type == OBJ_BIGINTEGER && s->bigint.digits != NULL) {
                alloc_bytes = sizeof(uint32_t) * s->bigint.capacity;
            }

            bool match = (b == 0 && alloc_bytes > 0   && alloc_bytes <= 64)  ||
                         (b == 1 && alloc_bytes > 64  && alloc_bytes <= 128) ||
                         (b == 2 && alloc_bytes > 128 && alloc_bytes <= 256) ||
                         (b == 3 && alloc_bytes > 256);

            if (match) {
                if (has_slab_item) printf(" | ");
                has_slab_item = true;
                find_owner_label(vm, s, label, sizeof(label));

                switch (s->header.type) {
                    case OBJ_STRING:
                        printf("<\"%s\">(%s)", s->string.as.heap.ptr, label);
                        break;
                    case OBJ_LIST:
                        printf("<list %u/%u>(%s)", s->list.size, s->list.capacity, label);
                        break;
                    case OBJ_CLOSURE:
                        printf("<captures:%u>(%s)", s->closure.capture_count, label);
                        break;
                    case OBJ_INSTANCE:
                        printf("<fields:%u>(%s)", s->instance.field_count, label);
                        break;
                    case OBJ_BIGINTEGER:
                        printf("<digits:%u/%u>(%s)", s->bigint.length, s->bigint.capacity, label);
                        break;
                    default:
                        break;
                }
            }
        }
        if (!has_slab_item) printf("(empty)");
        printf("\n");
    }
}

void gc_debug_announce_start(const char* mode) {
    printf("\n\033[1;33m========================================\033[0m\n");
    printf("\033[1;33m   The WORLD!!! (GC Start: %s)   \033[0m\n", mode);
    printf("\033[1;33m========================================\033[0m\n");
    fflush(stdout);
    usleep(120000);
}

void gc_debug_progress(const char* phase, size_t current, size_t total) {
    int percent = (total == 0) ? 100 : (int)((current * 100) / total);
    if (percent > 100) percent = 100;

    int bar_width = 20;
    int filled = (percent * bar_width) / 100;

    printf("\r%-10s [", phase);
    for (int i = 0; i < bar_width; i++) {
        putchar(i < filled ? '#' : ' ');
    }
    printf("] %3d%%", percent);
    fflush(stdout);

    if (current >= total) {
        printf("\n");
    } else {
        usleep(15000);
    }
}

void gc_debug_announce_end(GCHeap* heap) {
    size_t heap_used_bytes = heap->allocated_count * sizeof(Slot);
    size_t heap_max_bytes  = heap->capacity * sizeof(Slot);

    size_t slab64_used  = (heap->slab.pool_64.capacity  - (size_t)heap->slab.pool_64.free_top)  * 64;
    size_t slab128_used = (heap->slab.pool_128.capacity - (size_t)heap->slab.pool_128.free_top) * 128;
    size_t slab256_used = (heap->slab.pool_256.capacity - (size_t)heap->slab.pool_256.free_top) * 256;

    size_t slab_used_bytes = slab64_used + slab128_used + slab256_used;
    size_t slab_max_bytes  = (heap->slab.pool_64.capacity  * 64) +
                             (heap->slab.pool_128.capacity * 128) +
                             (heap->slab.pool_256.capacity * 256);

    size_t total_used = heap_used_bytes + slab_used_bytes;
    size_t total_max  = heap_max_bytes  + slab_max_bytes;
    double usage_pct  = (total_max == 0) ? 0.0 : ((double)total_used * 100.0 / (double)total_max);

    printf("\033[1;32m時は再び動き出す！！\033[0m\n");
    printf("Memory Usage: %zu / %zu bytes (\033[1;36m%.1f%%\033[0m) "
           "[Heap: %zu/%zu slots, Slab: %zu/%zu B]\n\n",
           total_used, total_max, usage_pct,
           heap->allocated_count, heap->capacity,
           slab_used_bytes, slab_max_bytes);
    fflush(stdout);
}

#endif
