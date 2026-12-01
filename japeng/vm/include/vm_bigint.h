#ifndef VM_BIGINT_H
#define VM_BIGINT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "gc_layout.h"
#include "gc_heap.h"

// -----------------------------------------------------------------------------
// 内部計算用ワーク構造体 (32ワード=1024bitまではスタック完結・GCスロット非消費)
// -----------------------------------------------------------------------------
#define TEMP_BI_INLINE_CAP 32

typedef struct {
    uint32_t* digits;
    uint32_t  length;
    uint32_t  capacity;
    bool      sign;
    bool      is_heap;
    uint32_t  inline_buf[TEMP_BI_INLINE_CAP];
} TempBigInt;

void       tbi_init(TempBigInt* t, uint32_t init_cap);
void       tbi_free(TempBigInt* t);
void       tbi_move(TempBigInt* dst, TempBigInt* src);
void       tbi_swap(TempBigInt* a, TempBigInt* b);
void       tbi_from_obj_view(TempBigInt* t, const ObjBigInt* obj);
void       tbi_from_i64(TempBigInt* t, int64_t val);
void       tbi_from_string(TempBigInt* t, const char* str, size_t len);
ObjBigInt* tbi_to_obj(GCHeap* heap, const TempBigInt* t);
Value      tbi_to_value_and_demote(GCHeap* heap, TempBigInt* t);

// TempBigInt 同士の演算 (vm_decimal からもゼロGCプレッシャーで利用可能)
int        tbi_compare_abs(const TempBigInt* lhs, const TempBigInt* rhs);
int        tbi_compare(const TempBigInt* lhs, const TempBigInt* rhs);
bool       tbi_is_zero(const TempBigInt* t);
void       tbi_copy(TempBigInt* dst, const TempBigInt* src);
void       tbi_add(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs);
void       tbi_sub(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs);
void       tbi_mul(TempBigInt* out, const TempBigInt* lhs, const TempBigInt* rhs);
void       tbi_divmod(TempBigInt* out_q, TempBigInt* out_r, const TempBigInt* lhs, const TempBigInt* rhs);
char*      tbi_to_string(const TempBigInt* t, size_t* out_len);

// -----------------------------------------------------------------------------
// VM 公開 API (32Bスロット + Slab 直結)
// -----------------------------------------------------------------------------
ObjBigInt* vm_bi_from_i64(GCHeap* heap, int64_t val);
ObjBigInt* vm_new_bi_from_string(GCHeap* heap, const char* str, size_t len);
Value      vm_bi_to_value_and_demote(GCHeap* heap, ObjBigInt* bi);

int        vm_bi_compare_abs(const ObjBigInt* lhs, const ObjBigInt* rhs);
int        vm_compare_bi(const ObjBigInt* lhs, const ObjBigInt* rhs);

ObjBigInt* vm_bi_shl(GCHeap* heap, const ObjBigInt* a, size_t shift_bits);
ObjBigInt* vm_bi_shr(GCHeap* heap, const ObjBigInt* a, size_t shift_bits);
ObjBigInt* vm_bi_add(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs);
ObjBigInt* vm_bi_sub(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs);
ObjBigInt* vm_bi_mul(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs);
ObjBigInt* vm_bi_div(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs);
ObjBigInt* vm_bi_mod(GCHeap* heap, const ObjBigInt* lhs, const ObjBigInt* rhs);
ObjBigInt* vm_bi_pow(GCHeap* heap, const ObjBigInt* base, uint64_t exp);
ObjBigInt* vm_bi_gcd(GCHeap* heap, const ObjBigInt* a, const ObjBigInt* b);

char*      vm_bi_to_string(const ObjBigInt* bi, size_t* out_len);
bool       vm_bi_is_zero(const ObjBigInt* bi);
ObjBigInt* vm_bi_copy(GCHeap* heap, const ObjBigInt* bi);
ObjBigInt* vm_bi_abs_copy(GCHeap* heap, const ObjBigInt* bi);

ObjBigInt* new_static_bigint(const char* chars, size_t length);

#endif // VM_BIGINT_H
