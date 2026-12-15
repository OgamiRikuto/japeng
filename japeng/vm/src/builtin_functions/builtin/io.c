#include "builtins.h"
#include "vm.h"
#include "common.h"
#include "vm_bigint.h"
#include "vm_decimal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>



static void print_value(Value value, FILE *fp)
{
    if (is_int(value)) {
        fprintf(fp, "%d", as_int(value));
    } else if (is_float(value)) {
        fprintf(fp, "%g", as_float(value));
    } else if (is_bool(value)) {
        fprintf(fp, "%s", as_bool(value) ? "true" : "false");
    } else if (is_nil(value)) {
        fprintf(fp, "nil");
    } else if (is_obj(value)) {
        Obj* obj = as_obj(value);
        if (obj == NULL) {
            fprintf(fp, "nil");
            return;
        }
        switch (obj->type) {
            case OBJ_BIGINTEGER: {
                char* s = vm_bi_to_string((ObjBigInt*)obj, NULL);
                fprintf(fp, "%s", s);
                free(s);
                break;
            }
            case OBJ_DECIMAL: {
                char* s = vm_dec_to_string((ObjDecimal*)obj, NULL);
                fprintf(fp, "%s", s);
                free(s);
                break;
            }
            case OBJ_STRING: {
                ObjString* str = (ObjString*)obj;
                fprintf(fp, "%s", string_chars(str)); // ★ string_chars を使用
                break;
            }
            case OBJ_LIST: {
                ObjList* list = (ObjList*)obj;
                fprintf(fp, "list: [ ");
                for (int index = 0; index < list->size; index++) {
                    print_value(list->elements[index], fp);
                    fprintf(fp, ", ");
                }
                fprintf(fp, "]");
                break;
            }
            case OBJ_CLASS:
                fprintf(fp, "<class %s>", ((ObjClass*)obj)->name ? ((ObjClass*)obj)->name->chars : "Anon");
                break;
            case OBJ_INSTANCE: {
                ObjInstance* inst = (ObjInstance*)obj;
                ObjClass* klass = (ObjClass*)inst->klass;
                fprintf(fp, "<instance %s>", (klass && klass->name) ? klass->name->chars : "Anon");
                break;
            }
            case OBJ_FUNCTION:
                fprintf(fp, "<fn>");
                break;
            case OBJ_CLOSURE:
                fprintf(fp, "<closure>");
                break;
            default:
                fprintf(fp, "<obj>");
                break;
        }
    }
}

static bool native_println(VM* vm, uint8_t arg_count) 
{
    Value target;
    if (arg_count == 0) {
        target = peek(vm, 0);
    } else if (arg_count == 1) {\
        target = peek(vm, 0);
    } else {
        error_runtime(ERR_PRINTLN_ARG_COUNT);
        return false;
    }

    print_value(target, stdout);
    printf("\n");

    for (int i = 0; i <= arg_count; i++) {
        pop(vm);
    }

    push(vm, target);
    return true;
}

static bool native_print(VM* vm, uint8_t arg_count) 
{
    Value target = peek(vm, 0);
    print_value(target, stdout);
    fflush(stdout);

    for (int i = 0; i <= arg_count; i++) {
        pop(vm);
    }
    push(vm, target);
    return true;
}

static bool native_eprintln(VM* vm, uint8_t arg_count)
{
    Value target;
    if (arg_count == 0 || arg_count == 1) {
        target = peek(vm, 0);
    } else {
        error_runtime(ERR_PRINTLN_ARG_COUNT);
        return false;
    }

    print_value(target, stderr);
    fprintf(stderr, "\n");
    fflush(stderr);

    for (int i = 0; i <= arg_count; i++) {
        pop(vm);
    }

    push(vm, target);
    return true;
}

static bool native_eprint(VM* vm, uint8_t arg_count)
{
    Value target = peek(vm, 0);
    print_value(target, stderr);
    fflush(stderr);

    for (int i = 0; i <= arg_count; i++) {
        pop(vm);
    }

    push(vm, target);
    return true;
}

static bool native_input(VM* vm, uint8_t arg_count)
{
    if (arg_count == 1) {
        Value prompt_val = pop(vm);
        if (is_obj_type(prompt_val, OBJ_STRING)) {
            ObjString* prompt = (ObjString*)as_obj(prompt_val);
            printf("%s", string_chars(prompt));
            fflush(stdout);
        }
    }

    char input[1024];
    if (fgets(input, sizeof(input), stdin) == NULL) {
        if (g_vm_interrupted) {
            vm->exit_code   = 130;
            vm->should_exit = true;
            return false;
        }
        ObjString* empty = gc_new_string(&vm->heap, "", 0);
        push(vm, make_obj((Obj*)empty));
        return true;
    }

    size_t len = strlen(input);
    while (len > 0 && (input[len - 1] == '\n' || input[len - 1] == '\r')) {
        input[--len] = '\0';
    }

    ObjString* string = gc_new_string(&vm->heap, input, (int)len);
    push(vm, make_obj((Obj*)string));
    return true;
}

static bool native_exit(VM* vm, uint8_t arg_count)
{
    int code = 0;
    if (arg_count >= 1) {
        Value code_val = pop(vm);
        if (is_int(code_val)) {
            code = as_int(code_val);
        }
    }
    pop(vm); // receiver

    vm->exit_code   = code;
    vm->should_exit = true;
    return false;
}

static bool native_panic(VM* vm, uint8_t arg_count)
{
    Value msg_val = make_nil();
    if (arg_count >= 1) {
        msg_val = pop(vm);
    }
    pop(vm); // receiver

    print_value(msg_val, stderr);
    fprintf(stderr, "\n");
    fflush(stderr);

    vm->exit_code   = 1;
    vm->should_exit = true;
    return false;
}

void setup_print(VM* vm, ObjClass* klass)
{
    vm_define_native(klass, "print",    native_print);
    vm_define_native(klass, "println",  native_println);
    vm_define_native(klass, "eprint",   native_eprint);
    vm_define_native(klass, "eprintln", native_eprintln);
    vm_define_native(klass, "input",    native_input);
    vm_define_native(klass, "exit",     native_exit);
    vm_define_native(klass, "panic",    native_panic);
}
