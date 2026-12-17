#ifndef VM_H
#define VM_H

#include "gc.h"
#include "vm_class.h"
#include "vm-error.h"
#include <stdbool.h>
#include <stdint.h>
#include <signal.h>

typedef struct chunk Chunk;
typedef uint64_t Value;
typedef struct table Table;

#define FRAME_MAX 64
#define STACK_MAX (FRAME_MAX * 256)

typedef struct callframe{
    ObjClosure* closure;
    Chunk* chunk;
    uint32_t* ip;
    Value* slots;
} CallFrame;

typedef struct vm{
    CallFrame frames[FRAME_MAX];
    int frame_count;

    Value stack[STACK_MAX];
    Value* stack_top;
    Table* globals;

    bool should_exit;
    int exit_code;
    bool draining_finalizers;

    GCHeap    heap;
    const char* project_dir;

    // 組み込み関数
    ObjClass* class_object;
    ObjClass* class_integer;
    ObjClass* class_float;
    ObjClass* class_decimal;
    ObjClass* class_boolean;
    ObjClass* class_string;
    ObjClass* class_list;
} VM;

typedef enum {
    INTERPRET_OK,
    INTERPRET_COMPILE_ERROR,
    INTERPRET_RUNTIME_ERROR,
    INTERPRET_EXIT,
} InterpretResult;

void init_vm(VM* vm);
void free_vm(VM* vm);
InterpretResult interpret(VM* vm, Chunk* chunk);
bool vm_call_function(VM* vm, Value func_val, uint8_t arg_count, Value* args, Value* out_result);
void vm_call_destroy(VM* vm, ObjInstance* inst);
void vm_drain_finalizers(VM* vm);

void push(VM* vm, Value value);
Value pop(VM* vm);
void pops(VM* vm, uint32_t count);

ObjClass* get_class_for_value(VM* vm, Value val);

static inline Value peek(VM* vm, int distance) {
    return vm->stack_top[-1 - distance];
}
void bind_native_class_if_needed(ObjClass* klass);
extern volatile sig_atomic_t g_vm_interrupted;

#endif
