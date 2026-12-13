#ifndef VM_FORMAT_H
#define VM_FORMAT_H

#include <stdbool.h>
#include <stdint.h>
#include "vm.h"

bool native_int_format(VM* vm, uint8_t arg_count);
bool native_float_format(VM* vm, uint8_t arg_count);
bool native_decimal_format(VM* vm, uint8_t arg_count);
bool native_string_format(VM* vm, uint8_t arg_count);

#endif // VM_FORMAT_H
