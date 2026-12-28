#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include "vm.h"
#include "vm_class.h"
#include "object.h"

extern void vm_define_static_native(ObjClass* klass, const char* name, NativeFn func);

static double extract_num(Value v) {
    if (is_float(v)) return as_float(v);
    if (is_int(v))   return (double)as_int(v);
    return 0.0;
}

#define DEFINE_MATH_UNARY(name, c_func) \
static bool native_math_##name(VM* vm, uint8_t argc) { \
    (void)argc; \
    double x = extract_num(pop(vm)); \
    pop(vm); \
    push(vm, make_float(c_func(x))); \
    return true; \
}

DEFINE_MATH_UNARY(sin,   sin)
DEFINE_MATH_UNARY(cos,   cos)
DEFINE_MATH_UNARY(tan,   tan)
DEFINE_MATH_UNARY(asin,  asin)
DEFINE_MATH_UNARY(acos,  acos)
DEFINE_MATH_UNARY(atan,  atan)
DEFINE_MATH_UNARY(sqrt,  sqrt)
DEFINE_MATH_UNARY(floor, floor)
DEFINE_MATH_UNARY(ceil,  ceil)
DEFINE_MATH_UNARY(round, round)
DEFINE_MATH_UNARY(exp,   exp)
DEFINE_MATH_UNARY(log,   log)

static bool native_math_atan2(VM* vm, uint8_t argc) {
    (void)argc;
    double x = extract_num(pop(vm));
    double y = extract_num(pop(vm));
    pop(vm);
    push(vm, make_float(atan2(y, x)));
    return true;
}

static bool native_math_pow(VM* vm, uint8_t argc) {
    (void)argc;
    double exp  = extract_num(pop(vm));
    double base = extract_num(pop(vm));
    pop(vm);
    push(vm, make_float(pow(base, exp)));
    return true;
}

static bool native_math_hypot(VM* vm, uint8_t argc) {
    (void)argc;
    double y = extract_num(pop(vm));
    double x = extract_num(pop(vm));
    pop(vm);
    push(vm, make_float(hypot(x, y)));
    return true;
}

static bool native_math_fmod(VM* vm, uint8_t argc) {
    (void)argc;
    double y = extract_num(pop(vm));
    double x = extract_num(pop(vm));
    pop(vm);
    push(vm, make_float(fmod(x, y)));
    return true;
}

void register_math_natives(ObjClass* klass) {
    vm_define_static_native(klass, "sin",   native_math_sin);
    vm_define_static_native(klass, "cos",   native_math_cos);
    vm_define_static_native(klass, "tan",   native_math_tan);
    vm_define_static_native(klass, "asin",  native_math_asin);
    vm_define_static_native(klass, "acos",  native_math_acos);
    vm_define_static_native(klass, "atan",  native_math_atan);
    vm_define_static_native(klass, "atan2", native_math_atan2);
    vm_define_static_native(klass, "sqrt",  native_math_sqrt);
    vm_define_static_native(klass, "pow",   native_math_pow);
    vm_define_static_native(klass, "hypot", native_math_hypot);
    vm_define_static_native(klass, "floor", native_math_floor);
    vm_define_static_native(klass, "ceil",  native_math_ceil);
    vm_define_static_native(klass, "round", native_math_round);
    vm_define_static_native(klass, "fmod",  native_math_fmod);
    vm_define_static_native(klass, "exp",   native_math_exp);
    vm_define_static_native(klass, "log",   native_math_log);
}
