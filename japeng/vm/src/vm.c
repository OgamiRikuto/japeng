#include "vm.h"
#include "vm_class.h"
#include "vm_calc.h"
#include "vm_bigint.h"
#include "vm_decimal.h"
#include "bcd_class_reader.h"
#include "common.h"
#include "native.h"
#include "builtins.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#define DEBUG_TRACE_EXECUTION 0

#ifndef VM_USE_COMPUTED_GOTO
#define VM_USE_COMPUTED_GOTO 1
#endif

#if VM_USE_COMPUTED_GOTO && !DEBUG_TRACE_EXECUTION && (defined(__GNUC__) || defined(__clang__))
#define VM_COMPUTED_GOTO 1
#else
#define VM_COMPUTED_GOTO 0
#endif

#if DEBUG_TRACE_EXECUTION 
static void print_stack(VM* vm);
static void print_instruction(CallFrame* frame, uint32_t instruction, uint32_t current_ip);

const char* op_kind[OP_MAX] = {
    [OP_CONSTANT]      = "OP_CONSTANT",
    [OP_GET_LOCAL]     = "OP_GET_LOCAL",
    [OP_SET_LOCAL]     = "OP_SET_LOCAL",
    [OP_GET_GLOBAL]    = "OP_GET_GLOBAL",
    [OP_SET_GLOBAL]    = "OP_SET_GLOBAL",
    [OP_GET_FIELD]     = "OP_GET_FIELD",
    [OP_SET_FIELD]    = "OP_SET_FIELD",
    [OP_GET_STATIC]    = "OP_GET_STATIC",
    [OP_SET_STATIC]    = "OP_SET_STATIC",
    [OP_GET_UPVALUE]   = "OP_GET_UPVALUE",
    [OP_SET_UPVALUE]   = "OP_SET_UPVALUE",
    [OP_SEND]          = "OP_SEND",
    [OP_INVOKE_VIRTUAL]= "OP_INVOKE_VIRTUAL",
    [OP_IMPL_SEND]     = "OP_IMPL_SEND",
    [OP_SUPER_CALL]    = "OP_SUPER_CALL",
    [OP_STATIC_CALL]   = "OP_STATIC_CALL",
    [OP_CALL]          = "OP_CALL",
    [OP_POP]           = "OP_POP",
    [OP_DUP]           = "OP_DUP",
    [OP_RETURN]        = "OP_RETURN",
    [OP_JUMP]          = "OP_JUMP",
    [OP_JUMP_IF_FALSE] = "OP_JUMP_IF_FALSE",
    [OP_LOOP]          = "OP_LOOP",
    // 整数算術
    [OP_ADD_INT]       = "OP_ADD_INT",
    [OP_SUB_INT]       = "OP_SUB_INT",
    [OP_MUL_INT]       = "OP_MUL_INT",
    [OP_DIV_INT]       = "OP_DIV_INT",
    [OP_REM_INT]       = "OP_REM_INT",

    // Float 算術
    [OP_ADD_FLOAT]     = "OP_ADD_FLOAT",
    [OP_SUB_FLOAT]     = "OP_SUB_FLOAT",
    [OP_MUL_FLOAT]     = "OP_MUL_FLOAT",
    [OP_DIV_FLOAT]     = "OP_DIV_FLOAT",

    // Decimal 算術
    [OP_ADD_DEC]       = "OP_ADD_DEC",
    [OP_SUB_DEC]       = "OP_SUB_DEC",
    [OP_MUL_DEC]       = "OP_MUL_DEC",
    [OP_DIV_DEC]       = "OP_DIV_DEC",

    // 文字列結合
    [OP_CONCAT]        = "OP_CONCAT",

    // 整数高速比較
    [OP_EQUAL_INT]     = "OP_EQUAL_INT",
    [OP_NEQUAL_INT]    = "OP_NEQUAL_INT",
    [OP_LESS_INT]      = "OP_LESS_INT",
    [OP_GREAT_INT]     = "OP_GREAT_INT",
    [OP_NLESS_INT]     = "OP_NLESS_INT",
    [OP_NGREAT_INT]    = "OP_NGREAT_INT",
    [OP_EQUAL_FLOAT]    = "OP_EQUAL_FLOAT",
    [OP_NEQUAL_FLOAT]   = "OP_NEQUAL_FLOAT",
    [OP_LESS_FLOAT]     = "OP_LESS_FLOAT",
    [OP_GREAT_FLOAT]    = "OP_GREAT_FLOAT",
    [OP_NLESS_FLOAT]    = "OP_NLESS_FLOAT",
    [OP_NGREAT_FLOAT]   = "OP_NGREAT_FLOAT",
    [OP_LESS]         = "OP_LESS",
    [OP_GREAT]        = "OP_GREAT",
    [OP_EQUAL]        = "OP_EQUAL",
    [OP_NEQUAL]       = "OP_NEQUAL",
    [OP_NGREAT]       = "OP_NGREAT",
    [OP_NLESS]        = "OP_NLESS",
    [OP_SHL]           = "OP_SHL",
    [OP_SHR]           = "OP_SHR",
    [OP_BAND]          = "OP_BAND",
    [OP_BOR]           = "OP_BOR",
    [OP_BXOR]          = "OP_BXOR",
    [OP_BNOT]          = "OP_BNOT",
    [OP_NOT]           = "OP_NOT",
    [OP_CLOSURE]      = "OP_CLOSURE",
    [OP_GET_UPVALUE]  = "OP_GET_UPVALUE",
    [OP_NEW_INSTANCE] = "OP_NEW_INSTANCE",
    [OP_INDEX_GET]     = "OP_INDEX_GET",
    [OP_INDEX_SET]     = "OP_INDEX_SET",
    [OP_BUILD_LIST]    = "OP_BUILD_LIST"
    [OP_POP_JUMP_IF_FALSE] = "OP_POP_JUMP_IF_FALSE",
    [OP_GET_SELF_FIELD]    = "OP_GET_SELF_FIELD",
    [OP_IINC]              = "OP_IINC"
};
#endif

volatile sig_atomic_t g_vm_interrupted = 0;

static void reset_stack(VM* vm)
{
    vm->stack_top = vm->stack;
}

void init_vm(VM* vm)
{
    reset_stack(vm);
    vm->frame_count = 0;
    gc_heap_init(&vm->heap, 100000);
    vm->heap.owner_vm = vm;
    gc_set_enabled(&vm->heap, false);
    vm->globals = new_table(8);
    init_builtin_classes(vm);
    vm->should_exit = false;
    vm->exit_code   = 0;
    vm->draining_finalizers = false;
    g_vm_interrupted = 0;
}

void free_vm(VM* vm)
{
    if (vm->globals != NULL) {
        int cap = vm->globals->capacity + 16;
        ObjClass** classes = (ObjClass**)malloc(sizeof(ObjClass*) * cap);
        int count = 0;
        
        for (int i = 0; i < vm->globals->capacity; i++) {
            HashEntry* entry = &vm->globals->entries[i];
            if (entry->status != OCCUPIED || !is_obj(entry->value)) continue;
            Obj* obj = as_obj(entry->value);
            if (obj == NULL || obj->type != OBJ_CLASS) continue;
            
            ObjClass* klass = (ObjClass*)obj;
            bool dup = false;
            for (int j = 0; j < count; j++) {
                if (classes[j] == klass) { dup = true; break; }
            }
            if (!dup) classes[count++] = klass;
        }
        
        vm_free_all_classes(classes, count);
        free(classes);
    }
    table_free(vm->globals);
    gc_heap_destroy(&vm->heap);
}

void push(VM* vm, Value value)
{
    *vm->stack_top = value;
    vm->stack_top++;
}

Value pop(VM* vm)
{
    vm->stack_top--;
    return *vm->stack_top;
}

void pops(VM* vm, uint32_t count)
{
    vm->stack_top -= count;
}

ObjClass* get_class_for_value(VM* vm, Value val) 
{
    if (is_int(val)) {
        return vm->class_integer;
    }
    if (is_float(val)) {
        return vm->class_float;
    }
    if (is_bool(val)) {
        return vm->class_boolean;
    }

    if (is_obj(val)) {
        Obj* obj = as_obj(val);
        switch (obj->type) {
            case OBJ_BIGINTEGER:
                return vm->class_integer;
            case OBJ_DECIMAL:
                return vm->class_decimal;
            case OBJ_INSTANCE:
                return ((ObjInstance*)obj)->klass;
            case OBJ_LIST:
                return vm->class_list;
            case OBJ_STRING:
                return vm->class_string;
            default:
                break;
        }
    }
    return vm->class_object;
}

static inline bool is_falsy(Value value) {
    if (value == make_bool(true)) return false;
    if (value == make_bool(false) || is_nil(value)) return true;
    return is_int(value) && as_int(value) == 0;
}


static inline CallFrame* setup_call_frame(VM* vm, ObjFunction* func, ObjClosure* closure, uint8_t argc) {
    if (vm->frame_count >= FRAME_MAX) {
        error_runtime(ERR_STACK_OVERFLOW);
        return NULL;
    }
    CallFrame* next_frame = &vm->frames[vm->frame_count++];
    next_frame->closure = closure;
    next_frame->chunk   = func->chunk;
    next_frame->ip      = func->chunk->code;
    next_frame->slots   = vm->stack_top - (argc + 1);
    return next_frame;
}

static void init_delegate_fields(VM* vm, ObjInstance* inst) {
    ObjClass* klass = inst->klass;
    if (klass == NULL || klass->delegate_count == 0 || klass->field_count == 0 || klass->field_names == NULL) {
        return;
    }


    const char* prefix = "__delegate_";
    size_t prefix_len = 11;
    uint16_t del_idx = 0;

    for (uint32_t i = 0; i < klass->field_count; i++) {
        Symbol* fname = klass->field_names[i];
        if (fname != NULL && strncmp(fname->chars, prefix, prefix_len) == 0) {
            Symbol* del_sym = NULL;
            if (klass->delegate_cids != NULL && del_idx < klass->delegate_count && klass->delegate_cids[del_idx] != NULL) {
                del_sym = klass->delegate_cids[del_idx];
            } else {
                const char* delegate_class_name = fname->chars + prefix_len;
                del_sym = intern_string(delegate_class_name, (int)strlen(delegate_class_name));
            }
            del_idx++;

            ObjClass* del_klass = vm_resolve_class(vm, del_sym);
            if (del_klass != NULL) {
                ObjInstance* del_inst = gc_new_instance(&vm->heap, del_klass);
                init_delegate_fields(vm, del_inst);

                inst->fields[i] = make_obj((Obj*)del_inst);
                gc_write_barrier(&vm->heap, inst, inst->fields[i]);
            }
        }
    }
}

static const InterfaceMap* lookup_interface_map(ObjClass* klass, Symbol* key) {
    if (klass == NULL || klass->interface_table == NULL || key == NULL) return NULL;
    uint32_t idx = key->hash & klass->interface_mask;
    for (uint16_t probe = 0; probe < klass->interface_capacity; probe++) {
        const InterfaceMap* entry = &klass->interface_table[idx];
        if (entry->interface_name == NULL) return NULL;
        if (entry->interface_name == key) return entry;
        idx = (idx + 1) & klass->interface_mask;
    }
    return NULL;
}

static __attribute__((noinline)) bool vm_index_get_string(
    VM* vm, ObjString* string, int32_t idx, Value* out_val)
{
    const char* s = string_chars(string);
    uint32_t byte_len = string->length;

    if (idx < 0) {
        error_runtime(ERR_INDEX_OUT_OF_BOUNDS, idx, 0);
        return false;
    }

    uint32_t current_char = 0;
    uint32_t byte_pos = 0;
    while (byte_pos < byte_len && current_char < (uint32_t)idx) {
        byte_pos += utf8_char_len((unsigned char)s[byte_pos]);
        current_char++;
    }

    if (byte_pos >= byte_len || current_char != (uint32_t)idx) {
        uint32_t total_chars = utf8_char_count(s, byte_len);
        error_runtime(ERR_INDEX_OUT_OF_BOUNDS, idx, total_chars);
        return false;
    }

    int clen = utf8_char_len((unsigned char)s[byte_pos]);
    if ((uint32_t)clen > byte_len - byte_pos) {
        clen = (int)(byte_len - byte_pos);
    }
    char buf[4];
    memcpy(buf, s + byte_pos, (size_t)clen);

    ObjString* c = gc_new_string(&vm->heap, buf, clen);
    *out_val = make_obj((Obj*)c);
    return true;
}


static InterpretResult run(VM* vm, int stop_frame_count)
{
    CallFrame* frame  = &vm->frames[vm->frame_count - 1];
    uint32_t*  ip     = frame->ip;
    Value*     sp     = vm->stack_top;
    Value*     slots  = frame->slots;
    Value*     consts = frame->chunk->constants;
    uint32_t   instruction = 0;

#define PUSH(val)   (*sp++ = (val))
#define POP()       (*--sp)
#define PEEK(dist)  (sp[-1 - (dist)])

#define SYNC_SP()    (vm->stack_top = sp)
#define SAVE_FRAME() do { frame->ip = ip; vm->stack_top = sp; } while (0)
#define LOAD_FRAME() do { \
        frame  = &vm->frames[vm->frame_count - 1]; \
        ip     = frame->ip; \
        slots  = frame->slots; \
        consts = frame->chunk->constants; \
        sp     = vm->stack_top; \
    } while (0)
#define FAIL_RETURN() do { \
        SAVE_FRAME(); \
        return INTERPRET_RUNTIME_ERROR; \
    } while (0)

#define ENTER_FRAME(func_expr, closure_expr, argc_expr) do { \
        if (__builtin_expect(vm->frame_count >= FRAME_MAX, 0)) { \
            SAVE_FRAME(); \
            error_runtime(ERR_STACK_OVERFLOW); \
            return INTERPRET_RUNTIME_ERROR; \
        } \
        frame->ip = ip; \
        CallFrame* next_frame = &vm->frames[vm->frame_count++]; \
        ObjFunction* _fn = (func_expr); \
        Chunk* _ch = _fn->chunk; \
        next_frame->closure = (closure_expr); \
        next_frame->chunk   = _ch; \
        next_frame->ip      = _ch->code; \
        next_frame->slots   = sp - ((argc_expr) + 1); \
        frame  = next_frame; \
        ip     = _ch->code; \
        slots  = next_frame->slots; \
        consts = _ch->constants; \
    } while (0)

#define VM_CHECK_EVENTS() do { \
        if (__builtin_expect(g_vm_interrupted != 0, 0)) { \
            SAVE_FRAME(); \
            vm->exit_code   = 130; /* 128 + SIGINT(2) */ \
            vm->should_exit = true; \
            return INTERPRET_EXIT; \
        } \
        if (__builtin_expect(vm->heap.finalize_count > 0 && !vm->draining_finalizers, 0)) { \
            SAVE_FRAME(); \
            vm_drain_finalizers(vm); \
            if (vm->should_exit) return INTERPRET_EXIT; \
            LOAD_FRAME(); \
        } \
    } while (0)

#if VM_COMPUTED_GOTO
#define VM_CASE(op_name) L_##op_name:
#define VM_NEXT() do { \
        instruction = *ip++; \
        goto *dispatch_table[get_op(instruction)]; \
    } while (0)
#define VM_SAFEPOINT() VM_CHECK_EVENTS()

    static const void* const dispatch_table[OP_MAX] = {
        [OP_CONSTANT]       = &&L_OP_CONSTANT,
        [OP_GET_LOCAL]      = &&L_OP_GET_LOCAL,
        [OP_SET_LOCAL]      = &&L_OP_SET_LOCAL,
        [OP_GET_GLOBAL]     = &&L_OP_GET_GLOBAL,
        [OP_SET_GLOBAL]     = &&L_OP_SET_GLOBAL,
        [OP_GET_FIELD]      = &&L_OP_GET_FIELD,
        [OP_SET_FIELD]      = &&L_OP_SET_FIELD,
        [OP_GET_STATIC]     = &&L_OP_GET_STATIC,
        [OP_SET_STATIC]     = &&L_OP_SET_STATIC,
        [OP_JUMP]           = &&L_OP_JUMP,
        [OP_JUMP_IF_FALSE]  = &&L_OP_JUMP_IF_FALSE,
        [OP_LOOP]           = &&L_OP_LOOP,
        [OP_SEND]           = &&L_OP_SEND,
        [OP_INVOKE_VIRTUAL] = &&L_OP_INVOKE_VIRTUAL,
        [OP_IMPL_SEND]      = &&L_OP_IMPL_SEND,
        [OP_SUPER_CALL]     = &&L_OP_SUPER_CALL,
        [OP_STATIC_CALL]    = &&L_OP_STATIC_CALL,
        [OP_CALL]           = &&L_OP_CALL,
        [OP_POP]            = &&L_OP_POP,
        [OP_DUP]            = &&L_OP_DUP,
        [OP_RETURN]         = &&L_OP_RETURN,
        [OP_NEW_INSTANCE]   = &&L_OP_NEW_INSTANCE,
        [OP_CLOSURE]        = &&L_OP_CLOSURE,
        [OP_GET_UPVALUE]    = &&L_OP_GET_UPVALUE,
        [OP_SET_UPVALUE]    = &&L_OP_SET_UPVALUE,
        [OP_CONCAT]         = &&L_OP_CONCAT,
        [OP_ADD_INT]        = &&L_OP_ADD_INT,
        [OP_SUB_INT]        = &&L_OP_SUB_INT,
        [OP_MUL_INT]        = &&L_OP_MUL_INT,
        [OP_DIV_INT]        = &&L_OP_DIV_INT,
        [OP_REM_INT]        = &&L_OP_REM_INT,
        [OP_ADD_FLOAT]      = &&L_OP_ADD_FLOAT,
        [OP_SUB_FLOAT]      = &&L_OP_SUB_FLOAT,
        [OP_MUL_FLOAT]      = &&L_OP_MUL_FLOAT,
        [OP_DIV_FLOAT]      = &&L_OP_DIV_FLOAT,
        [OP_ADD_DEC]        = &&L_OP_ADD_DEC,
        [OP_SUB_DEC]        = &&L_OP_SUB_DEC,
        [OP_MUL_DEC]        = &&L_OP_MUL_DEC,
        [OP_DIV_DEC]        = &&L_OP_DIV_DEC,
        [OP_LESS]           = &&L_OP_LESS,
        [OP_GREAT]          = &&L_OP_GREAT,
        [OP_EQUAL]          = &&L_OP_EQUAL,
        [OP_NEQUAL]         = &&L_OP_NEQUAL,
        [OP_NGREAT]         = &&L_OP_NGREAT,
        [OP_NLESS]          = &&L_OP_NLESS,
        [OP_EQUAL_INT]      = &&L_OP_EQUAL_INT,
        [OP_NEQUAL_INT]     = &&L_OP_NEQUAL_INT,
        [OP_LESS_INT]       = &&L_OP_LESS_INT,
        [OP_GREAT_INT]      = &&L_OP_GREAT_INT,
        [OP_NLESS_INT]      = &&L_OP_NLESS_INT,
        [OP_NGREAT_INT]     = &&L_OP_NGREAT_INT,
        [OP_EQUAL_FLOAT]    = &&L_OP_EQUAL_FLOAT,
        [OP_NEQUAL_FLOAT]   = &&L_OP_NEQUAL_FLOAT,
        [OP_LESS_FLOAT]     = &&L_OP_LESS_FLOAT,
        [OP_GREAT_FLOAT]    = &&L_OP_GREAT_FLOAT,
        [OP_NLESS_FLOAT]    = &&L_OP_NLESS_FLOAT,
        [OP_NGREAT_FLOAT]   = &&L_OP_NGREAT_FLOAT,
        [OP_SHL]            = &&L_OP_SHL,
        [OP_SHR]            = &&L_OP_SHR,
        [OP_BAND]           = &&L_OP_BAND,
        [OP_BOR]            = &&L_OP_BOR,
        [OP_BXOR]           = &&L_OP_BXOR,
        [OP_BNOT]           = &&L_OP_BNOT,
        [OP_NOT]            = &&L_OP_NOT,
        [OP_INDEX_GET]      = &&L_OP_INDEX_GET,
        [OP_INDEX_SET]      = &&L_OP_INDEX_SET,
        [OP_BUILD_LIST]     = &&L_OP_BUILD_LIST,
        [OP_POP_JUMP_IF_FALSE] = &&L_OP_POP_JUMP_IF_FALSE,
        [OP_GET_SELF_FIELD]    = &&L_OP_GET_SELF_FIELD,
        [OP_IINC]              = &&L_OP_IINC,
    };

    VM_CHECK_EVENTS();
    VM_NEXT();
#else
#define VM_CASE(op_name) case op_name:
#define VM_NEXT() break
#define VM_SAFEPOINT() do {} while (0)

    Opcode op = OP_CONSTANT;
    for (;;) {
#if DEBUG_TRACE_EXECUTION
        SAVE_FRAME();
        print_stack(vm);
        uint32_t current_ip = (uint32_t)(ip - frame->chunk->code);
        uint32_t instruction_preview = *ip;
        print_instruction(frame, instruction_preview, current_ip);
#endif
        VM_CHECK_EVENTS();
        if (ip >= frame->chunk->code + frame->chunk->count) {
            error_runtime(ERR_FELL_OFF_END);
            FAIL_RETURN();
        }
        instruction = *ip++;
        op = get_op(instruction);

        switch (op) {
#endif
            VM_CASE(OP_CONSTANT) {
                PUSH(consts[get_operand(instruction)]);
                VM_NEXT();
            }
            VM_CASE(OP_GET_LOCAL) {
                PUSH(slots[get_operand(instruction)]);
                VM_NEXT();
            }
            VM_CASE(OP_SET_LOCAL) {
                slots[get_operand(instruction)] = PEEK(0);
                VM_NEXT();
            }
            VM_CASE(OP_GET_GLOBAL) {
                uint32_t name_idx = get_operand(instruction);
                Value name_val = consts[name_idx];
                Symbol* name = NULL;

                if (is_obj(name_val)) {
                Obj* obj = as_obj(name_val);
                if (obj->type == OBJ_STRING) {
                    ObjString* str = (ObjString*)obj;
                    name = intern_string(string_chars(str), str->length);
                } else {
                    name = (Symbol*)obj;
                }
            }

                if (name == NULL) {
                    error_runtime(ERR_UNDEFINED_GLOBAL, "");
                    FAIL_RETURN();
                }

                Value value;
                if (!table_get(vm->globals, name, &value)) {
                    SAVE_FRAME();
                    ObjClass* loaded_class = vm_resolve_class(vm, name);
                    LOAD_FRAME();
                    if (loaded_class != NULL) {
                        value = make_obj((Obj*)loaded_class);
                    } else {
                        error_runtime(ERR_UNDEFINED_GLOBAL, name->chars);
                        FAIL_RETURN();
                    }
                }
                PUSH(value);
                VM_NEXT();
            }
            VM_CASE(OP_SET_GLOBAL) {
                uint32_t name_idx = get_operand(instruction);
                Value name_val = consts[name_idx];
                Symbol* name = NULL;

                if (is_obj(name_val)) {
                    Obj* obj = as_obj(name_val);
                    if (obj->type == OBJ_STRING) {
                        ObjString* str = (ObjString*)obj;
                        name = intern_string(string_chars(str), str->length);
                    } else {
                        name = (Symbol*)obj;
                    }
                }

                Value val = PEEK(0);
                if (is_obj(val) && ((Obj*)as_obj(val))->type == OBJ_CLASS) {
                    ObjClass* klass = (ObjClass*)as_obj(val);
                    if (klass != vm->class_object && klass->superclass == NULL) {
                        klass->superclass = vm->class_object;
                    }
                }
                table_set(vm->globals, name, val);
                VM_NEXT();
            }
            VM_CASE(OP_GET_FIELD) {
                Value receiver = POP();

                if (__builtin_expect(!is_obj(receiver) || ((Obj*)as_obj(receiver))->type != OBJ_INSTANCE, 0)) {
                    if (is_nil(receiver)) error_runtime(ERR_NULL_REFERENCE, "field");
                    else error_runtime(ERR_CANNOT_ACCESS_FIELD_ON_CLASS);
                    FAIL_RETURN();
                }

                uint32_t field_idx = get_operand(instruction);
                ObjInstance* instance = (ObjInstance*)as_obj(receiver);
                PUSH(instance->fields[field_idx]);
                VM_NEXT();
            }

            VM_CASE(OP_SET_FIELD) {
                uint32_t field_idx = get_operand(instruction);
                Value value = POP();
                Value receiver = POP();

                if (__builtin_expect(is_nil(receiver), 0)) {
                    error_runtime(ERR_NULL_REFERENCE, "field");
                    FAIL_RETURN();
                }

                ObjInstance* instance = (ObjInstance*)as_obj(receiver);
                instance->fields[field_idx] = value;
                gc_write_barrier(&vm->heap, instance, value);
                PUSH(value);
                VM_NEXT();
            }
            VM_CASE(OP_GET_STATIC) {
                uint32_t slot = get_operand(instruction);
                Value receiver = POP();

                if (__builtin_expect(!is_obj_type(receiver, OBJ_CLASS), 0)) {
                    error_runtime(ERR_CANNOT_ACCESS_FIELD_ON_CLASS);
                    FAIL_RETURN();
                }

                ObjClass* klass = (ObjClass*)as_obj(receiver);
                PUSH(klass->static_fields[slot]);
                VM_NEXT();
            }
            VM_CASE(OP_SET_STATIC) {
                uint32_t slot = get_operand(instruction);
                Value value = POP();
                Value receiver = POP();

                if (__builtin_expect(!is_obj_type(receiver, OBJ_CLASS), 0)) {
                    error_runtime(ERR_CANNOT_ACCESS_FIELD_ON_CLASS);
                    FAIL_RETURN();
                }

                ObjClass* klass = (ObjClass*)as_obj(receiver);
                klass->static_fields[slot] = value;
                gc_write_barrier(&vm->heap, klass, value);
                PUSH(value);
                VM_NEXT();
            }

            VM_CASE(OP_NEW_INSTANCE) {
                Value class_val = POP();
                if (__builtin_expect(!is_obj(class_val) || ((Obj*)as_obj(class_val))->type != OBJ_CLASS, 0)) {
                    error_runtime(ERR_CANNOT_INSTANTIATE);
                    FAIL_RETURN();
                }

                ObjClass* klass = (ObjClass*)as_obj(class_val);
                if (klass != NULL && klass != vm->class_object && klass->superclass == NULL) {
                    klass->superclass = vm->class_object;
                }
                SYNC_SP();
                if (klass == vm->class_list) {
                    PUSH(make_obj((Obj*)gc_new_list(&vm->heap, 8)));
                } else {
                    ObjInstance* inst = gc_new_instance(&vm->heap, klass);
                    if (klass->delegate_count > 0) {
                        init_delegate_fields(vm, inst);
                    }
                    PUSH(make_obj((Obj*)inst));
                }
                VM_NEXT();
            }
            VM_CASE(OP_CLOSURE) {
                uint32_t fn_idx = get_operand(instruction);
                ObjFunction* fn = (ObjFunction*)as_obj(consts[fn_idx]);
                SYNC_SP();
                ObjClosure* closure = gc_new_closure(&vm->heap, fn, fn->upvalue_count);

                for (int i = 0; i < fn->upvalue_count; i++) {
                    uint8_t index = fn->upvalues[i].index;
                    if (fn->upvalues[i].is_local) {
                        closure->captures[i] = slots[index];
                    } else {
                        closure->captures[i] = frame->closure->captures[index];
                    }
                    gc_write_barrier(&vm->heap, closure, closure->captures[i]);
                }
                PUSH(make_obj((Obj*)closure));
                VM_NEXT();
            }
            VM_CASE(OP_GET_UPVALUE) {
                uint32_t slot = get_operand(instruction);
                PUSH(frame->closure->captures[slot]);
                VM_NEXT();
            }
            VM_CASE(OP_SET_UPVALUE) {
                uint32_t slot = get_operand(instruction);
                Value value = PEEK(0);
                frame->closure->captures[slot] = value;
                gc_write_barrier(&vm->heap, frame->closure, value);
                VM_NEXT();
            }
            VM_CASE(OP_JUMP) {
                ip += get_operand(instruction);
                VM_NEXT();
            }
            VM_CASE(OP_JUMP_IF_FALSE) {
                uint32_t offset = get_operand(instruction);
                if (is_falsy(PEEK(0))) ip += offset;
                VM_NEXT();
            }
            VM_CASE(OP_LOOP) {
                ip -= get_operand(instruction);
                VM_SAFEPOINT();
                VM_NEXT();
            }
            VM_CASE(OP_SEND) {
                uint8_t argc = get_send_args(instruction);
                uint16_t sym_idx = get_send_index(instruction);

                Value sym_val = consts[sym_idx];
                Symbol* msg = NULL;
                if (is_obj(sym_val)) {
                    Obj* obj = as_obj(sym_val);
                    if (obj->type == OBJ_STRING) {
                        ObjString* str = (ObjString*)obj;
                        msg = intern_string(string_chars(str), str->length);
                    } else {
                        msg = (Symbol*)obj;
                    }
                }

                Value receiver = PEEK(argc);
                if (__builtin_expect(is_nil(receiver), 0)) {
                    error_runtime(ERR_NULL_REFERENCE, msg ? msg->chars : "send");
                    FAIL_RETURN();
                }

                // 1. 組み込み型の二項演算ディスパッチ (argc == 1)
                if (argc == 1 && msg != NULL) {
                    Value rhs = PEEK(0);

                    // 1-A. Integer (SmallInteger / BigInteger)
                    if (is_int(receiver) || is_obj_type(receiver, OBJ_BIGINTEGER)) {
                        if (msg == sym_plus || msg == sym_minus || msg == sym_multi ||
                            msg == sym_div  || msg == sym_rem) {
                            Value b = POP();
                            Value a = POP();
                            if (is_int(a) && is_int(b)) {
                                int32_t ia = as_int(a), ib = as_int(b), res;
                                if (msg == sym_plus) {
                                    if (!__builtin_add_overflow(ia, ib, &res)) { PUSH(make_int(res)); VM_NEXT(); }
                                    SYNC_SP();
                                    PUSH(make_obj((Obj*)vm_bi_from_i64(&vm->heap, (int64_t)ia + (int64_t)ib)));
                                    VM_NEXT();
                                } else if (msg == sym_minus) {
                                    if (!__builtin_sub_overflow(ia, ib, &res)) { PUSH(make_int(res)); VM_NEXT(); }
                                    SYNC_SP();
                                    PUSH(make_obj((Obj*)vm_bi_from_i64(&vm->heap, (int64_t)ia - (int64_t)ib)));
                                    VM_NEXT();
                                } else if (msg == sym_multi) {
                                    if (!__builtin_mul_overflow(ia, ib, &res)) { PUSH(make_int(res)); VM_NEXT(); }
                                } else if (msg == sym_div) {
                                    if (ib == 0) { error_runtime(ERR_DIVISION_BY_ZERO); FAIL_RETURN(); }
                                    if (ia == INT32_MIN && ib == -1) {
                                        SYNC_SP();
                                        PUSH(make_obj((Obj*)vm_bi_from_i64(&vm->heap, -(int64_t)INT32_MIN)));
                                        VM_NEXT();
                                    }
                                    PUSH(make_int(ia / ib));
                                    VM_NEXT();
                                } else if (msg == sym_rem) {
                                    if (ib == 0) { error_runtime(ERR_DIVISION_BY_ZERO); FAIL_RETURN(); }
                                    PUSH(make_int(ia % ib));
                                    VM_NEXT();
                                }
                            }
                            SYNC_SP();
                            if (msg == sym_plus)       PUSH(calc_add_int_slow(&vm->heap, a, b));
                            else if (msg == sym_minus) PUSH(calc_sub_int_slow(&vm->heap, a, b));
                            else if (msg == sym_multi) PUSH(calc_mul_int_slow(&vm->heap, a, b));
                            else if (msg == sym_div)   PUSH(calc_div_int_slow(&vm->heap, a, b));
                            else if (msg == sym_rem)   PUSH(calc_rem_int_slow(&vm->heap, a, b));
                            VM_NEXT();
                        }

                        if (msg == sym_equal || msg == sym_nequal || msg == sym_less ||
                            msg == sym_gt    || msg == sym_nless  || msg == sym_ngt) {
                            Value b = POP();
                            Value a = POP();
                            int cmp = (is_int(a) && is_int(b))
                                      ? ((as_int(a) < as_int(b)) ? -1 : (as_int(a) > as_int(b) ? 1 : 0))
                                      : calc_compare_int_slow(a, b);
                            if (msg == sym_equal)       PUSH(make_bool(cmp == 0));
                            else if (msg == sym_nequal) PUSH(make_bool(cmp != 0));
                            else if (msg == sym_less)   PUSH(make_bool(cmp < 0));
                            else if (msg == sym_gt)     PUSH(make_bool(cmp > 0));
                            else if (msg == sym_nless)  PUSH(make_bool(cmp >= 0));
                            else if (msg == sym_ngt)    PUSH(make_bool(cmp <= 0));
                            VM_NEXT();
                        }
                    }

                    // 1-B. Float
                    if (is_float(receiver) && is_float(rhs)) {
                        if (msg == sym_plus || msg == sym_minus || msg == sym_multi || msg == sym_div) {
                            double b = as_float(POP());
                            double a = as_float(POP());
                            if (msg == sym_plus)       PUSH(make_float(a + b));
                            else if (msg == sym_minus) PUSH(make_float(a - b));
                            else if (msg == sym_multi) PUSH(make_float(a * b));
                            else if (msg == sym_div)   PUSH(make_float(a / b));
                            VM_NEXT();
                        }
                        if (msg == sym_equal || msg == sym_nequal || msg == sym_less ||
                            msg == sym_gt    || msg == sym_nless  || msg == sym_ngt) {
                            Value b = POP();
                            Value a = POP();
                            int cmp = calc_compare(a, b);
                            if (msg == sym_equal)       PUSH(make_bool(cmp == 0));
                            else if (msg == sym_nequal) PUSH(make_bool(cmp != 0));
                            else if (msg == sym_less)   PUSH(make_bool(cmp < 0));
                            else if (msg == sym_gt)     PUSH(make_bool(cmp > 0));
                            else if (msg == sym_nless)  PUSH(make_bool(cmp >= 0));
                            else if (msg == sym_ngt)    PUSH(make_bool(cmp <= 0));
                            VM_NEXT();
                        }
                    }

                    // 1-C. Decimal
                    if (is_obj_type(receiver, OBJ_DECIMAL) && is_obj_type(rhs, OBJ_DECIMAL)) {
                        if (msg == sym_plus || msg == sym_minus || msg == sym_multi || msg == sym_div) {
                            ObjDecimal* b = as_decimal(POP());
                            ObjDecimal* a = as_decimal(POP());
                            SYNC_SP();
                            if (msg == sym_plus)       PUSH(make_obj((Obj*)vm_dec_add(&vm->heap, a, b)));
                            else if (msg == sym_minus) PUSH(make_obj((Obj*)vm_dec_sub(&vm->heap, a, b)));
                            else if (msg == sym_multi) PUSH(make_obj((Obj*)vm_dec_mul(&vm->heap, a, b)));
                            else if (msg == sym_div)   PUSH(make_obj((Obj*)vm_dec_div(&vm->heap, a, b, 28)));
                            VM_NEXT();
                        }
                        if (msg == sym_equal || msg == sym_nequal || msg == sym_less ||
                            msg == sym_gt    || msg == sym_nless  || msg == sym_ngt) {
                            Value b = POP();
                            Value a = POP();
                            int cmp = calc_compare(a, b);
                            if (msg == sym_equal)       PUSH(make_bool(cmp == 0));
                            else if (msg == sym_nequal) PUSH(make_bool(cmp != 0));
                            else if (msg == sym_less)   PUSH(make_bool(cmp < 0));
                            else if (msg == sym_gt)     PUSH(make_bool(cmp > 0));
                            else if (msg == sym_nless)  PUSH(make_bool(cmp >= 0));
                            else if (msg == sym_ngt)    PUSH(make_bool(cmp <= 0));
                            VM_NEXT();
                        }
                    }

                    // 1-D. String
                    if (is_obj_type(receiver, OBJ_STRING) && is_obj_type(rhs, OBJ_STRING)) {
                        if (msg == sym_plus) {
                            Value b = POP();
                            Value a = POP();
                            SYNC_SP();
                            PUSH(calc_concat(&vm->heap, a, b));
                            VM_NEXT();
                        }
                        if (msg == sym_equal || msg == sym_nequal || msg == sym_less ||
                            msg == sym_gt    || msg == sym_nless  || msg == sym_ngt) {
                            Value b = POP();
                            Value a = POP();
                            int cmp = calc_compare(a, b);
                            if (msg == sym_equal)       PUSH(make_bool(cmp == 0));
                            else if (msg == sym_nequal) PUSH(make_bool(cmp != 0));
                            else if (msg == sym_less)   PUSH(make_bool(cmp < 0));
                            else if (msg == sym_gt)     PUSH(make_bool(cmp > 0));
                            else if (msg == sym_nless)  PUSH(make_bool(cmp >= 0));
                            else if (msg == sym_ngt)    PUSH(make_bool(cmp <= 0));
                            VM_NEXT();
                        }
                    }

                    // 1-E. Boolean
                    if (is_bool(receiver) && is_bool(rhs) && (msg == sym_equal || msg == sym_nequal)) {
                        bool b = as_bool(POP());
                        bool a = as_bool(POP());
                        PUSH(make_bool((msg == sym_equal) ? (a == b) : (a != b)));
                        VM_NEXT();
                    }
                }

                // 2. クラスメソッド / 演算子オーバーロードの動的解決
                ObjClass* klass = NULL;
                if (is_obj(receiver)) {
                    Obj* obj = as_obj(receiver);
                    if (obj->type == OBJ_INSTANCE) {
                        klass = ((ObjInstance*)obj)->klass;
                    } else if (obj->type == OBJ_CLASS) {
                        klass = (ObjClass*)obj;
                    } else {
                        klass = get_class_for_value(vm, receiver);
                    }
                } else {
                    klass = get_class_for_value(vm, receiver);
                }

                Value method = make_nil();
                if (klass != NULL && klass->vtable != NULL && klass->vtable_names != NULL && msg != NULL) {
                    for (uint16_t i = 0; i < klass->vtable_count; i++) {
                        if (klass->vtable_names[i] == msg) {
                            method = klass->vtable[i];
                            break;
                        }
                    }
                }

                if (__builtin_expect(is_nil(method), 0)) {
                    error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, 0);
                    FAIL_RETURN();
                }

                if (is_obj_type(method, OBJ_NATIVE)) {
                    ObjNative* native = (ObjNative*)as_obj(method);
                    SAVE_FRAME();
                    if (!native->function(vm, argc)) {
                        if (vm->should_exit) return INTERPRET_EXIT;
                        return INTERPRET_RUNTIME_ERROR;
                    }
                    LOAD_FRAME();
                    VM_NEXT();
                }

                if (is_obj_type(method, OBJ_FUNCTION)) {
                    ObjFunction* func = (ObjFunction*)as_obj(method);
                    if (__builtin_expect(argc != func->arity, 0)) {
                        error_runtime(ERR_WRONG_ARG_COUNT, func->arity, argc);
                        FAIL_RETURN();
                    }
                    ENTER_FRAME(func, NULL, argc);
                    VM_NEXT();
                }

                error_runtime(ERR_NOT_CALLABLE);
                FAIL_RETURN();
            }
            VM_CASE(OP_CALL) {
                uint8_t argc = (uint8_t)get_operand(instruction);
                Value callee = PEEK(argc);

                if (__builtin_expect(!is_obj(callee), 0)) {
                    if (is_nil(callee)) error_runtime(ERR_NULL_REFERENCE, "function");
                    else error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }

                Obj* obj = as_obj(callee);
                ObjFunction* func = NULL;
                ObjClosure* closure = NULL;

                if (obj->type == OBJ_FUNCTION) {
                    func = (ObjFunction*)obj;
                } else if (obj->type == OBJ_CLOSURE) {
                    closure = (ObjClosure*)obj;
                    func = closure->function;
                } else {
                    error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }

                if (__builtin_expect(argc != func->arity, 0)) {
                    error_runtime(ERR_WRONG_ARG_COUNT, func->arity, argc);
                    FAIL_RETURN();
                }

                ENTER_FRAME(func, closure, argc);
                VM_NEXT();
            }
            VM_CASE(OP_INVOKE_VIRTUAL) {
                uint8_t argc = get_send_args(instruction);
                uint16_t vtable_index = get_send_index(instruction);

                Value receiver = PEEK(argc);
                ObjClass* klass = NULL;
                if (is_obj(receiver)) {
                    Obj* obj = as_obj(receiver);
                    if (obj->type == OBJ_INSTANCE) {
                        klass = ((ObjInstance*)obj)->klass;
                    } else if (obj->type == OBJ_CLASS) {
                        klass = (ObjClass*)obj;
                    } else {
                        klass = get_class_for_value(vm, receiver);
                    }
                } else {
                    if (__builtin_expect(is_nil(receiver), 0)) {
                        error_runtime(ERR_NULL_REFERENCE, "vtable");
                        FAIL_RETURN();
                    }
                    klass = get_class_for_value(vm, receiver);
                }

                if (__builtin_expect(klass == NULL || vtable_index >= (uint16_t)klass->vtable_count, 0)) {
                    error_runtime(ERR_INVALID_VTABLE_ACCESS, vtable_index);
                    FAIL_RETURN();
                }

                Value method = klass->vtable[vtable_index];
                if (__builtin_expect(is_nil(method), 0)) {
                    error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, vtable_index);
                    FAIL_RETURN();
                }

                if (is_obj_type(method, OBJ_NATIVE)) {
                    ObjNative* native = (ObjNative*)as_obj(method);
                    SAVE_FRAME();
                    if (!native->function(vm, argc)) {
                        if (vm->should_exit) return INTERPRET_EXIT;
                        return INTERPRET_RUNTIME_ERROR;
                    }
                    LOAD_FRAME();
                    VM_NEXT();
                }

                if (is_obj_type(method, OBJ_FUNCTION)) {
                    ObjFunction* func = (ObjFunction*)as_obj(method);
                    if (__builtin_expect(argc != func->arity, 0)) {
                        error_runtime(ERR_WRONG_ARG_COUNT, func->arity, argc);
                        FAIL_RETURN();
                    }
                    ENTER_FRAME(func, NULL, argc);
                    VM_NEXT();
                }

                error_runtime(ERR_NOT_CALLABLE);
                FAIL_RETURN();
            }
            VM_CASE(OP_IMPL_SEND) {
                uint8_t  argc   = get_send_args(instruction);
                uint16_t cs_idx = get_send_index(instruction);

                ObjCallSite* cs = (ObjCallSite*)as_obj(consts[cs_idx]);
                uint16_t iface_method_idx = cs->method_index;

                Value receiver = PEEK(argc);
                if (is_nil(receiver)) {
                    error_runtime(ERR_NULL_REFERENCE, cs->interface_name ? cs->interface_name->chars : "interface");
                    FAIL_RETURN();
                }

                ObjClass* klass = get_class_for_value(vm, receiver);
                if (klass == NULL) {
                    error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }

                uint16_t real_vtable_slot;
                if (cs->cached_klass == klass) {
                    real_vtable_slot = cs->cached_slot;
                } else {
                    const InterfaceMap* map = lookup_interface_map(klass, cs->canonical_id);
                    if (map == NULL) {
                        map = lookup_interface_map(klass, cs->interface_name);
                    }

                    if (map == NULL || iface_method_idx >= map->method_count) {
                        error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, iface_method_idx);
                        FAIL_RETURN();
                    }

                    real_vtable_slot = map->vtable_slots[iface_method_idx];
                    if (real_vtable_slot == 0xFFFF || real_vtable_slot >= klass->vtable_count) {
                        error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, real_vtable_slot);
                        FAIL_RETURN();
                    }
                    cs->cached_klass = klass;
                    cs->cached_slot  = real_vtable_slot;
                }

                Value method = klass->vtable[real_vtable_slot];
                if (is_nil(method)) {
                    error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, real_vtable_slot);
                    FAIL_RETURN();
                }

                if (is_obj_type(method, OBJ_NATIVE)) {
                    ObjNative* native = (ObjNative*)as_obj(method);
                    SAVE_FRAME();
                    if (!native->function(vm, argc)) {
                        if (vm->should_exit) return INTERPRET_EXIT;
                        return INTERPRET_RUNTIME_ERROR;
                    }
                    LOAD_FRAME();
                    VM_NEXT();
                }

                if (is_obj_type(method, OBJ_FUNCTION)) {
                    ObjFunction* func = (ObjFunction*)as_obj(method);
                    if (argc != func->arity) {
                        error_runtime(ERR_WRONG_ARG_COUNT, func->arity, argc);
                        FAIL_RETURN();
                    }
                    ENTER_FRAME(func, NULL, argc);
                    VM_NEXT();
                }

                error_runtime(ERR_NOT_CALLABLE);
                FAIL_RETURN();
            }
            VM_CASE(OP_SUPER_CALL) {
                uint8_t arg_count = get_send_args(instruction);
                uint16_t cs_idx   = get_send_index(instruction);

                ObjCallSite* cs = (ObjCallSite*)as_obj(consts[cs_idx]);
                uint16_t vtable_idx = cs->method_index;

                ObjClass* superclass = (ObjClass*)cs->cached_klass;
                if (superclass == NULL) {
                    Symbol* super_cid = cs->canonical_id ? cs->canonical_id : cs->interface_name;
                    SAVE_FRAME();
                    superclass = vm_resolve_class(vm, super_cid);
                    LOAD_FRAME();
                    if (superclass == NULL || vtable_idx >= (uint16_t)superclass->vtable_count) {
                        error_runtime(ERR_INVALID_VTABLE_ACCESS, vtable_idx);
                        FAIL_RETURN();
                    }
                    cs->cached_klass = superclass;
                }

                Value method_val = superclass->vtable[vtable_idx];
                if (is_nil(method_val)) {
                    error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, vtable_idx);
                    FAIL_RETURN();
                }

                if (is_obj_type(method_val, OBJ_NATIVE)) {
                    ObjNative* native = (ObjNative*)as_obj(method_val);
                    SAVE_FRAME();
                    if (!native->function(vm, arg_count)) {
                        if (vm->should_exit) return INTERPRET_EXIT;
                        return INTERPRET_RUNTIME_ERROR;
                    }
                    LOAD_FRAME();
                    VM_NEXT();
                }

                if (!is_obj_type(method_val, OBJ_FUNCTION)) {
                    error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }

                ObjFunction* func = (ObjFunction*)as_obj(method_val);
                if (arg_count != func->arity) {
                    error_runtime(ERR_WRONG_ARG_COUNT, func->arity, arg_count);
                    FAIL_RETURN();
                }

                ENTER_FRAME(func, NULL, arg_count);
                VM_NEXT();
            }
            VM_CASE(OP_STATIC_CALL) {
                uint8_t arg_count = get_send_args(instruction);
                uint16_t slot = get_send_index(instruction);

                Value receiver = PEEK(arg_count);
                if (__builtin_expect(!is_obj_type(receiver, OBJ_CLASS), 0)) {
                    error_runtime(ERR_CANNOT_ACCESS_FIELD_ON_CLASS);
                    FAIL_RETURN();
                }


                ObjClass* klass = (ObjClass*)as_obj(receiver);
                if (__builtin_expect(klass->static_methods == NULL || slot >= klass->static_method_count, 0)) {
                    error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, slot);
                    FAIL_RETURN();
                }

                Value method_val = klass->static_methods[slot];
                if (__builtin_expect(is_nil(method_val), 0)) {
                    error_runtime(ERR_UNIMPLEMENTED_VIRTUAL_METHOD, slot);
                    FAIL_RETURN();
                }

                if (is_obj_type(method_val, OBJ_NATIVE)) {
                    ObjNative* native = (ObjNative*)as_obj(method_val);
                    SAVE_FRAME();
                    if (!native->function(vm, arg_count)) {
                        if (vm->should_exit) return INTERPRET_EXIT;
                        return INTERPRET_RUNTIME_ERROR;
                    }
                    LOAD_FRAME();
                    VM_NEXT();
                }

                if (__builtin_expect(!is_obj_type(method_val, OBJ_FUNCTION), 0)) {
                    error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }

                ObjFunction* func = (ObjFunction*)as_obj(method_val);
                ENTER_FRAME(func, NULL, arg_count);
                VM_NEXT();
            }
            VM_CASE(OP_POP) {
                uint32_t count = get_operand(instruction);
                sp -= (count > 0) ? count : 1;
                VM_NEXT();
            }
            VM_CASE(OP_DUP) {
                Value v = PEEK(0);
                PUSH(v);
                VM_NEXT();
            }
            VM_CASE(OP_RETURN) {
                uint8_t ret_count = (uint8_t)get_operand(instruction);
                CallFrame* ending_frame = frame;
                vm->frame_count--;

                if (__builtin_expect(ret_count == 1, 1)) {
                    Value ret_val = sp[-1];
                    sp = ending_frame->slots;
                    *sp++ = ret_val;
                } else {
                    Value ret_values[16];
                    for (int i = ret_count - 1; i >= 0; i--) {
                        ret_values[i] = POP();
                    }
                    sp = ending_frame->slots;
                    for (int i = 0; i < ret_count; i++) {
                        PUSH(ret_values[i]);
                    }
                }

                if (__builtin_expect(vm->frame_count == stop_frame_count, 0)) {
                    SYNC_SP();
                    return INTERPRET_OK;
                }

                frame  = &vm->frames[vm->frame_count - 1];
                ip     = frame->ip;
                slots  = frame->slots;
                consts = frame->chunk->constants;
                VM_SAFEPOINT();
                VM_NEXT();
            }
            // --- 整数専用算術 ---
            VM_CASE(OP_ADD_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    int32_t ia = as_int(a), ib = as_int(b), res;
                    if (__builtin_expect(!__builtin_add_overflow(ia, ib, &res), 1)) {
                        PUSH(make_int(res));
                        VM_NEXT();
                    }
                    SYNC_SP();
                    PUSH(make_obj((Obj*)vm_bi_from_i64(&vm->heap, (int64_t)ia + (int64_t)ib)));
                    VM_NEXT();
                }
                SYNC_SP();
                PUSH(calc_add_int_slow(&vm->heap, a, b));
                VM_NEXT();
            }
            VM_CASE(OP_SUB_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    int32_t ia = as_int(a), ib = as_int(b), res;
                    if (__builtin_expect(!__builtin_sub_overflow(ia, ib, &res), 1)) {
                        PUSH(make_int(res));
                        VM_NEXT();
                    }
                    SYNC_SP();
                    PUSH(make_obj((Obj*)vm_bi_from_i64(&vm->heap, (int64_t)ia - (int64_t)ib)));
                    VM_NEXT();
                }
                SYNC_SP();
                PUSH(calc_sub_int_slow(&vm->heap, a, b));
                VM_NEXT();
            }
            VM_CASE(OP_MUL_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    int32_t ia = as_int(a), ib = as_int(b), res;
                    if (__builtin_expect(!__builtin_mul_overflow(ia, ib, &res), 1)) {
                        PUSH(make_int(res));
                        VM_NEXT();
                    }
                }
                SYNC_SP();
                PUSH(calc_mul_int_slow(&vm->heap, a, b));
                VM_NEXT();
            }
            VM_CASE(OP_DIV_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    int32_t ia = as_int(a), ib = as_int(b);
                    if (__builtin_expect(ib == 0, 0)) {
                        error_runtime(ERR_DIVISION_BY_ZERO);
                        FAIL_RETURN();
                    }
                    if (__builtin_expect(ia == INT32_MIN && ib == -1, 0)) {
                        SYNC_SP();
                        PUSH(make_obj((Obj*)vm_bi_from_i64(&vm->heap, -(int64_t)INT32_MIN)));
                        VM_NEXT();
                    }
                    PUSH(make_int(ia / ib));
                    VM_NEXT();
                }
                SYNC_SP();
                PUSH(calc_div_int_slow(&vm->heap, a, b));
                VM_NEXT();
            }
            VM_CASE(OP_REM_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    int32_t ia = as_int(a), ib = as_int(b);
                    if (__builtin_expect(ib == 0, 0)) {
                        error_runtime(ERR_DIVISION_BY_ZERO);
                        FAIL_RETURN();
                    }
                    PUSH(make_int(ia % ib));
                    VM_NEXT();
                }
                SYNC_SP();
                PUSH(calc_rem_int_slow(&vm->heap, a, b));
                VM_NEXT();
            }
            VM_CASE(OP_EQUAL_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_bool(as_int(a) == as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_bool(calc_compare_int_slow(a, b) == 0));
                VM_NEXT();
            }
            VM_CASE(OP_NEQUAL_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_bool(as_int(a) != as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_bool(calc_compare_int_slow(a, b) != 0));
                VM_NEXT();
            }
            VM_CASE(OP_LESS_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_bool(as_int(a) < as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_bool(calc_compare_int_slow(a, b) < 0));
                VM_NEXT();
            }
            VM_CASE(OP_GREAT_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_bool(as_int(a) > as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_bool(calc_compare_int_slow(a, b) > 0));
                VM_NEXT();
            }
            VM_CASE(OP_NLESS_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_bool(as_int(a) >= as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_bool(calc_compare_int_slow(a, b) >= 0));
                VM_NEXT();
            }
            VM_CASE(OP_NGREAT_INT) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_bool(as_int(a) <= as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_bool(calc_compare_int_slow(a, b) <= 0));
                VM_NEXT();
            }
            // --- Float 専用 ---
            VM_CASE(OP_ADD_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_float(a + b));
                VM_NEXT();
            }
            VM_CASE(OP_SUB_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_float(a - b));
                VM_NEXT();
            }
            VM_CASE(OP_MUL_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_float(a * b));
                VM_NEXT();
            }
            VM_CASE(OP_DIV_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_float(a / b));
                VM_NEXT();
            }
            VM_CASE(OP_EQUAL_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_bool(a == b));
                VM_NEXT();
            }
            VM_CASE(OP_NEQUAL_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_bool(a != b));
                VM_NEXT();
            }
            VM_CASE(OP_LESS_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_bool(a < b));
                VM_NEXT();
            }
            VM_CASE(OP_GREAT_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_bool(a > b));
                VM_NEXT();
            }
            VM_CASE(OP_NLESS_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_bool(a >= b));
                VM_NEXT();
            }
            VM_CASE(OP_NGREAT_FLOAT) {
                double b = as_float(POP());
                double a = as_float(POP());
                PUSH(make_bool(a <= b));
                VM_NEXT();
            }
            // --- Decimal 専用 ---
            VM_CASE(OP_ADD_DEC) {
                ObjDecimal* b = as_decimal(POP());
                ObjDecimal* a = as_decimal(POP());
                SYNC_SP();
                PUSH(make_obj((Obj*)vm_dec_add(&vm->heap, a, b)));
                VM_NEXT();
            }
            VM_CASE(OP_SUB_DEC) {
                ObjDecimal* b = as_decimal(POP());
                ObjDecimal* a = as_decimal(POP());
                SYNC_SP();
                PUSH(make_obj((Obj*)vm_dec_sub(&vm->heap, a, b)));
                VM_NEXT();
            }
            VM_CASE(OP_MUL_DEC) {
                ObjDecimal* b = as_decimal(POP());
                ObjDecimal* a = as_decimal(POP());
                SYNC_SP();
                PUSH(make_obj((Obj*)vm_dec_mul(&vm->heap, a, b)));
                VM_NEXT();
            }
            VM_CASE(OP_DIV_DEC) {
                ObjDecimal* b = as_decimal(POP());
                ObjDecimal* a = as_decimal(POP());
                SYNC_SP();
                PUSH(make_obj((Obj*)vm_dec_div(&vm->heap, a, b, 28)));
                VM_NEXT();
            }
            // --- 文字列結合 ---
            VM_CASE(OP_CONCAT) {
                Value b = POP();
                Value a = POP();
                SYNC_SP();
                PUSH(calc_concat(&vm->heap, a, b));
                VM_NEXT();
            }
            VM_CASE(OP_EQUAL) {
                Value b = POP();
                Value a = POP();
                PUSH(make_bool(calc_compare(a, b) == 0));
                VM_NEXT();
            }
            VM_CASE(OP_NEQUAL) {
                Value b = POP();
                Value a = POP();
                PUSH(make_bool(calc_compare(a, b) != 0));
                VM_NEXT();
            }
            VM_CASE(OP_LESS) {
                Value b = POP();
                Value a = POP();
                PUSH(make_bool(calc_compare(a, b) < 0));
                VM_NEXT();
            }
            VM_CASE(OP_GREAT) {
                Value b = POP();
                Value a = POP();
                PUSH(make_bool(calc_compare(a, b) > 0));
                VM_NEXT();
            }
            VM_CASE(OP_NLESS) {
                Value b = POP();
                Value a = POP();
                PUSH(make_bool(calc_compare(a, b) >= 0));
                VM_NEXT();
            }
            VM_CASE(OP_NGREAT) {
                Value b = POP();
                Value a = POP();
                PUSH(make_bool(calc_compare(a, b) <= 0));
                VM_NEXT();
            }
            VM_CASE(OP_SHL) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_int(as_int(a) << as_int(b)));
                    VM_NEXT();
                }
                if (is_int(b)) {
                    SYNC_SP();
                    PUSH(make_obj((Obj*)vm_bi_shl(&vm->heap, (ObjBigInt*)as_obj(a), (size_t)as_int(b))));
                    VM_NEXT();
                }
                PUSH(make_int(0));
                VM_NEXT();
            }
            VM_CASE(OP_SHR) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_int(as_int(a) >> as_int(b)));
                    VM_NEXT();
                }
                if (is_int(b)) {
                    SYNC_SP();
                    PUSH(make_obj((Obj*)vm_bi_shr(&vm->heap, (ObjBigInt*)as_obj(a), (size_t)as_int(b))));
                    VM_NEXT();
                }
                PUSH(make_int(0));
                VM_NEXT();
            }
            VM_CASE(OP_BAND) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_int(as_int(a) & as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_int(0));
                VM_NEXT();
            }
            VM_CASE(OP_BOR) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_int(as_int(a) | as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_int(0));
                VM_NEXT();
            }
            VM_CASE(OP_BXOR) {
                Value b = POP();
                Value a = POP();
                if (__builtin_expect(is_int(a) && is_int(b), 1)) {
                    PUSH(make_int(as_int(a) ^ as_int(b)));
                    VM_NEXT();
                }
                PUSH(make_int(0));
                VM_NEXT();
            }
            VM_CASE(OP_BNOT) {
                Value a = POP();
                if (__builtin_expect(is_int(a), 1)) {
                    PUSH(make_int(~as_int(a)));
                    VM_NEXT();
                }
                PUSH(make_int(0));
                VM_NEXT();
            }
            VM_CASE(OP_NOT) {
                Value a = POP();
                if (is_bool(a)) {
                    PUSH(make_bool(!as_bool(a)));
                    VM_NEXT();
                }
                PUSH(make_bool(is_falsy(a)));
                VM_NEXT();
            }
            VM_CASE(OP_INDEX_GET) {
                Value index_val  = POP();
                Value target_val = POP();

                if (__builtin_expect(!is_obj(target_val), 0)) {
                    if (is_nil(target_val)) error_runtime(ERR_NULL_REFERENCE, "[]");
                    else error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }
                if (__builtin_expect(!is_int(index_val), 0)) {
                    error_runtime(ERR_TYPE_MISMATCH, "Integer", "Non-Integer");
                    FAIL_RETURN();
                }

                int32_t idx = as_int(index_val);
                Obj* obj = as_obj(target_val);

                if (obj->type == OBJ_LIST) {
                    ObjList* list = (ObjList*)obj;
                    if (__builtin_expect((uint32_t)idx >= list->size, 0)) {
                        error_runtime(ERR_INDEX_OUT_OF_BOUNDS, idx, list->size);
                        FAIL_RETURN();
                    }
                    PUSH(list->elements[idx]);
                    VM_NEXT();
                }
                if (obj->type == OBJ_STRING) {
                    Value ch;
                    SYNC_SP();
                    if (!vm_index_get_string(vm, (ObjString*)obj, idx, &ch)) {
                        FAIL_RETURN();
                    }
                    PUSH(ch);
                    VM_NEXT();
                }

                error_runtime(ERR_NOT_CALLABLE);
                FAIL_RETURN();
            }
            VM_CASE(OP_INDEX_SET) {
                Value val        = POP();
                Value index_val  = POP();
                Value target_val = POP();

                if (__builtin_expect(!is_obj(target_val), 0)) {
                    if (is_nil(target_val)) error_runtime(ERR_NULL_REFERENCE, "[]=");
                    else error_runtime(ERR_NOT_CALLABLE);
                    FAIL_RETURN();
                }
                if (__builtin_expect(!is_int(index_val), 0)) {
                    error_runtime(ERR_TYPE_MISMATCH, "Integer", "Non-Integer");
                    FAIL_RETURN();
                }

                int32_t idx = as_int(index_val);
                Obj* obj = as_obj(target_val);

                if (obj->type == OBJ_LIST) {
                    ObjList* list = (ObjList*)obj;
                    if (__builtin_expect((uint32_t)idx >= list->size, 0)) {
                        error_runtime(ERR_INDEX_OUT_OF_BOUNDS, idx, list->size);
                        FAIL_RETURN();
                    }
                    list->elements[idx] = val;
                    gc_write_barrier(&vm->heap, list, val);
                    PUSH(val);
                    VM_NEXT();
                }

                error_runtime(ERR_NOT_CALLABLE);
                FAIL_RETURN();
            }
            VM_CASE(OP_BUILD_LIST) {
                uint32_t count = get_operand(instruction);
                SYNC_SP();
                ObjList* list = gc_new_list(&vm->heap, count);

                if (count > 0) {
                    list->size = count;
                    for (int i = (int)count - 1; i >= 0; i--) {
                        list->elements[i] = POP();
                        gc_write_barrier(&vm->heap, list, list->elements[i]);
                    }
                }

                PUSH(make_obj((Obj*)list));
                VM_NEXT();
            }
            VM_CASE(OP_POP_JUMP_IF_FALSE) {
                uint32_t offset = get_operand(instruction);
                if (is_falsy(POP())) ip += offset;
                VM_NEXT();
            }
            VM_CASE(OP_GET_SELF_FIELD) {
                ObjInstance* self_inst = (ObjInstance*)as_obj(slots[0]);
                PUSH(self_inst->fields[get_operand(instruction)]);
                VM_NEXT();
            }
            VM_CASE(OP_IINC) {
                uint16_t slot = get_iinc_slot(instruction);
                int8_t delta  = get_iinc_delta(instruction);
                Value v = slots[slot];
                if (__builtin_expect(is_int(v), 1)) {
                    int32_t res;
                    if (__builtin_expect(!__builtin_add_overflow(as_int(v), (int32_t)delta, &res), 1)) {
                        slots[slot] = make_int(res);
                        VM_NEXT();
                    }
                }
                SYNC_SP();
                slots[slot] = calc_add_int_slow(&vm->heap, v, make_int((int32_t)delta));
                VM_NEXT();
            }
#if !VM_COMPUTED_GOTO
            default:
                error_runtime(ERR_UNKNOWN_OPCODE, op);
                FAIL_RETURN();
        }
    }
#endif

#undef VM_CHECK_EVENTS
#undef VM_SAFEPOINT
#undef VM_NEXT
#undef VM_CASE
#undef ENTER_FRAME
#undef FAIL_RETURN
#undef LOAD_FRAME
#undef SAVE_FRAME
#undef SYNC_SP
#undef PEEK
#undef POP
#undef PUSH
}

InterpretResult interpret(VM* vm, Chunk* chunk)
{
    reset_stack(vm);
    ObjInstance* top_level_self = gc_new_instance(&vm->heap, vm->class_object);
    push(vm, make_obj((Obj*)top_level_self));
    
    CallFrame* frame = &vm->frames[vm->frame_count++];
    frame->closure = NULL;
    frame->chunk = chunk;
    frame->ip = chunk->code;
    frame->slots = vm->stack;

    // gc_set_enabled(&vm->heap, false);
    gc_set_enabled(&vm->heap, true);
    return run(vm, 0);
}

// C言語から JapEng のクロージャ/関数をで実行し、戻り値を受け取る
bool vm_call_function(VM* vm, Value func_val, uint8_t arg_count, Value* args, Value* out_result)
{
    if (!is_obj(func_val)) {
        error_runtime(ERR_TYPE_OP_ADD);
        return false;
    }

    Obj* obj = as_obj(func_val);
    ObjFunction* func = NULL;
    ObjClosure* closure = NULL;

    if (obj->type == OBJ_CLOSURE) {
        closure = (ObjClosure*)obj;
        func = closure->function;
    } else if (obj->type == OBJ_FUNCTION) {
        func = (ObjFunction*)obj;
    } else {
        error_runtime(ERR_TYPE_OP_ADD);
        return false;
    }

    // ★ 引数の個数を柔軟にチェック
    if (func->arity != arg_count) {
        error_runtime(ERR_WRONG_ARG_COUNT, func->arity, arg_count);
        return false;
    }

    // 1. レシーバ (クロージャ/関数) を push
    push(vm, func_val);

    // 2. 引数を順番にすべて push
    for (int i = 0; i < arg_count; i++) {
        push(vm, args[i]);
    }

    int stop_frame_count = vm->frame_count;

    if (setup_call_frame(vm, func, closure, arg_count) == NULL) {
        return false;
    }

    InterpretResult res = run(vm, stop_frame_count);
    if (res != INTERPRET_OK) {
        return false;
    }

    if (out_result != NULL) {
        *out_result = pop(vm);
    } else {
        pop(vm); // 戻り値が不要な場合 (forEach など) は破棄
    }
    return true;
}

void vm_call_destroy(VM* vm, ObjInstance* inst)
{
    if (vm == NULL || inst == NULL || vm->frame_count >= FRAME_MAX) return;
    ObjClass* klass = (ObjClass*)inst->klass;
    if (klass == NULL || klass->vtable_count <= 1) return;

    // vtable[1] が destroy スロット
    Value method = klass->vtable[1];
    if (is_nil(method)) return;

    Value* saved_stack_top = vm->stack_top;
    bool saved_should_exit = vm->should_exit;
    int  saved_exit_code   = vm->exit_code;
    vm->should_exit = false;

    push(vm, make_obj((Obj*)inst));

    if (is_obj_type(method, OBJ_NATIVE)) {
        ObjNative* native = (ObjNative*)as_obj(method);
        native->function(vm, 0);
    } else if (is_obj_type(method, OBJ_FUNCTION)) {
        ObjFunction* func = (ObjFunction*)as_obj(method);
        if (func->arity == 0) {
            int stop_frame_count = vm->frame_count;
            if (setup_call_frame(vm, func, NULL, 0) != NULL) {
                run(vm, stop_frame_count);
            }
        }
    }

    vm->stack_top = saved_stack_top;
    if (saved_should_exit) {
        vm->should_exit = true;
        vm->exit_code   = saved_exit_code;
    }
}

void vm_drain_finalizers(VM* vm)
{
    if (vm == NULL || vm->draining_finalizers) return;
    GCHeap* heap = &vm->heap;
    if (heap->finalize_count == 0) return;

    vm->draining_finalizers = true;
    int idx = 0;
    while (idx < heap->finalize_count) {
        ObjInstance* inst = heap->finalize_queue[idx++];
        if (inst != NULL) {
            vm_call_destroy(vm, inst);
        }
    }
    heap->finalize_count = 0;
    vm->draining_finalizers = false;
}

#if DEBUG_TRACE_EXECUTION
static void print_stack(VM* vm) {
    // fprintf(stderr, "\n          ");
    if (vm->stack == vm->stack_top) {
        fprintf(stderr, "[ empty ]\n");
        return;
    }
    for (Value* slot = vm->stack; slot < vm->stack_top; slot++) {
        for (int f = 0; f < vm->frame_count; f++) {
            if (slot == vm->frames[f].slots) {
                fprintf(stderr, "\n          ");
                fprintf(stderr, "| f%d: ", f);
            }
        }
        fprintf(stderr, "[ ");
        if (is_int(*slot)) {
            fprintf(stderr, "%d", as_int(*slot));
        } else if (is_bool(*slot)) {
            fprintf(stderr, "%s", as_bool(*slot) ? "true" : "false");
        } else if (is_nil(*slot)) {
            fprintf(stderr, "nil");
        } else if (is_float(*slot)) {
            fprintf(stderr, "%g", as_float(*slot));
        } else if (is_obj(*slot)) {
            Obj* obj = (Obj*)as_obj(*slot);
            if (obj == NULL) {
                fprintf(stderr, "XXX");
            } else {
                switch (obj->type) {
                    case OBJ_CLASS: {
                        ObjClass* klass = (ObjClass*)obj;
                        fprintf(stderr, "<class %s>", klass->name ? klass->name->chars : "Anon");
                        break;
                    }
                    case OBJ_INSTANCE: {
                        ObjInstance* inst = (ObjInstance*)obj;
                        fprintf(stderr, "<inst %s>", (inst->klass && ((ObjClass*)inst->klass)->name) 
                                            ? ((ObjClass*)inst->klass)->name->chars : "Anon");
                        break;
                    }
                    case OBJ_BIGINTEGER: {
                        ObjBigInt* bi = (ObjBigInt*)obj;
                        char* s = vm_bi_to_string(bi, NULL);
                        fprintf(stderr, "%s", s);
                        free(s);
                        break;
                    }
                    case OBJ_DECIMAL: {
                        ObjDecimal* dec = (ObjDecimal*)obj;
                        char* s = vm_dec_to_string(dec, NULL);
                        fprintf(stderr, "%s", s);
                        free(s);
                        break;
                    }
                    case OBJ_STRING: {
                        ObjString* str = (ObjString*)obj;
                        fprintf(stderr, "\"%s\"", string_chars(str));
                        break;
                    }
                    case OBJ_LIST: {
                        ObjList* list = (ObjList*)obj;
                        fprintf(stderr, "<list len:%d>", list->size);
                        break;
                    }
                    case OBJ_FUNCTION:
                        fprintf(stderr, "<fn>");
                        break;
                    case OBJ_CLOSURE:
                        fprintf(stderr, "<closure>");
                        break;
                    default:
                        fprintf(stderr, "XXX");
                        break;
                }
            }
        } else {
            fprintf(stderr, "<unknown>");
        }
        fprintf(stderr, " ]");
    }
    fprintf(stderr, "\n\n");
}

static void print_instruction(CallFrame* frame, uint32_t instruction, uint32_t current_ip)
{
    Opcode op = get_op(instruction);
    uint32_t operand = get_operand(instruction);
    const char* name = (op < OP_MAX && op_kind[op]) ? op_kind[op] : "UNKNOWN";

    fprintf(stderr, "%04d  op: %-15s", current_ip, name);

    switch (op) {
        case OP_SEND: {
            uint8_t argc = get_send_args(instruction);
            uint16_t sym_idx = get_send_index(instruction);
            Value sym_val = frame->chunk->constants[sym_idx];
            const char* msg = (is_obj(sym_val) && ((Obj*)as_obj(sym_val))->type == OBJ_STRING)
                              ? (string_chars((ObjString*)as_obj(sym_val))) : "?";
            fprintf(stderr, "argc: %u, msg: #%s (idx: %u)\n", argc, msg, sym_idx);
            break;
        }
        case OP_INVOKE_VIRTUAL: {
            uint8_t argc = get_send_args(instruction);
            uint16_t vtable_idx = get_send_index(instruction);
            fprintf(stderr, "argc: %u, vtable_idx: %u\n", argc, vtable_idx);
            break;
        }
        case OP_SUPER_CALL: {
            uint8_t argc = get_send_args(instruction);
            uint16_t fn_idx = get_send_index(instruction);
            fprintf(stderr, "argc: %u, fn_idx: %u\n", argc, fn_idx);
            break;
        }
        case OP_STATIC_CALL: {
            uint8_t argc = get_send_args(instruction);
            uint16_t slot = get_send_index(instruction);
            fprintf(stderr, "argc: %u, static_slot: %u\n", argc, slot);
            break;
        }
        case OP_CONSTANT: {
            Value val = frame->chunk->constants[operand];
            fprintf(stderr, "const[%u] = ", operand);
            if (is_int(val))        fprintf(stderr, "%d\n", as_int(val));
            else if (is_float(val)) fprintf(stderr, "%g\n", as_float(val));
            else if (is_bool(val))  fprintf(stderr, "%s\n", as_bool(val) ? "true" : "false");
            else if (is_nil(val))   fprintf(stderr, "nil\n");
            else if (is_obj(val)) {
                Obj* obj = as_obj(val);
                if (obj->type == OBJ_STRING)   fprintf(stderr, "\"%s\"\n", string_chars((ObjString*)obj));
                else if (obj->type == OBJ_CLASS) fprintf(stderr, "<class %s>\n", ((ObjClass*)obj)->name->chars);
                else fprintf(stderr, "<obj type:%d>\n", obj->type);
            } else {
                fprintf(stderr, "<unknown>\n");
            }
            break;
        }
        case OP_GET_GLOBAL:
        case OP_SET_GLOBAL: {
            Value name_val = frame->chunk->constants[operand];
            const char* gname = (is_obj(name_val) && ((Obj*)as_obj(name_val))->type == OBJ_STRING)
                                ? ((Symbol*)as_obj(name_val))->chars : "?";
            fprintf(stderr, "global: '%s' (idx: %u)\n", gname, operand);
            break;
        }
        case OP_GET_LOCAL:
        case OP_SET_LOCAL:
            fprintf(stderr, "slot: %u\n", operand);
            break;
        case OP_GET_FIELD:
        case OP_SET_FIELD:
            fprintf(stderr, "field[%u]\n", operand);
            break;
        case OP_GET_UPVALUE:
        case OP_SET_UPVALUE:
            fprintf(stderr, "upvalue[%u]\n", operand);
            break;
        case OP_JUMP:
        case OP_JUMP_IF_FALSE:
            fprintf(stderr, "offset: +%u -> %04d\n", operand, current_ip + 1 + operand);
            break;
        case OP_LOOP:
            fprintf(stderr, "offset: -%u -> %04d\n", operand, current_ip + 1 - operand);
            break;
        case OP_IMPL_SEND: {
            uint8_t argc = get_send_args(instruction);
            uint16_t cs_idx = get_send_index(instruction);
            fprintf(stderr, "argc: %u, cs_idx: %u\n", argc, cs_idx);
            break;
        }
        case OP_POP:
        case OP_DUP:
        case OP_RETURN:
        case OP_NEW_INSTANCE:
        case OP_CONCAT:
        case OP_ADD_INT:
        case OP_SUB_INT:
        case OP_MUL_INT:
        case OP_DIV_INT:
        case OP_REM_INT:
        case OP_ADD_FLOAT:
        case OP_SUB_FLOAT:
        case OP_MUL_FLOAT:
        case OP_DIV_FLOAT:
        case OP_ADD_DEC:
        case OP_SUB_DEC:
        case OP_MUL_DEC:
        case OP_DIV_DEC:
        case OP_LESS:
        case OP_GREAT:
        case OP_EQUAL:
        case OP_NEQUAL:
        case OP_NGREAT:
        case OP_NLESS:
        case OP_EQUAL_INT:
        case OP_NEQUAL_INT:
        case OP_LESS_INT:
        case OP_GREAT_INT:
        case OP_NLESS_INT:
        case OP_NGREAT_INT:
        case OP_SHL:
        case OP_SHR:
        case OP_BAND:
        case OP_BOR:
        case OP_BXOR:
        case OP_BNOT:
        case OP_NOT:
            fprintf(stderr, "\n");
            break;
        default:
            fprintf(stderr, "(operand: %u)\n", operand);
            break;
    }
}

#endif
