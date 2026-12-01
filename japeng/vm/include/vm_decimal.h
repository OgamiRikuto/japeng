#ifndef VM_DECIMAL_H
#define VM_DECIMAL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "gc_layout.h"
#include "gc_heap.h"
#include "vm_bigint.h"

// 最大公約数 (GCD)
int64_t     gcd_i64(int64_t a, int64_t b);
ObjBigInt*  vm_dec_gcd(GCHeap* heap, const ObjBigInt* a, const ObjBigInt* b);

// Decimal 生成
ObjDecimal* vm_new_decimal(GCHeap* heap, ObjBigInt* mantissa, int32_t scale);
ObjDecimal* vm_new_decimal_from_string(GCHeap* heap, const char* str, size_t len);
ObjDecimal* vm_new_decimal_from_i64(GCHeap* heap, int64_t val);
ObjDecimal* vm_new_decimal_from_fraction(GCHeap* heap, const ObjBigInt* num, const ObjBigInt* den, int32_t precision);

// Decimal 演算
ObjDecimal* vm_dec_add(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b);
ObjDecimal* vm_dec_sub(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b);
ObjDecimal* vm_dec_mul(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b);
ObjDecimal* vm_dec_div(GCHeap* heap, const ObjDecimal* a, const ObjDecimal* b, int32_t precision);
int         vm_dec_compare(const ObjDecimal* a, const ObjDecimal* b);
char*       vm_dec_to_string(const ObjDecimal* dec, size_t* out_len);

ObjDecimal* new_static_decimal(const char* chars, size_t length, int32_t scale);

#endif // VM_DECIMAL_H
