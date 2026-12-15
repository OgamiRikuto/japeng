#include "vm.h"
#include "gc_heap.h"
#include "builtin_convert.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    const char* target_class;
    char* out_buf;
    size_t max_len;
    bool found;
} ErrorMsgLookupCtx;

static void match_error_msg_cb(const char* key, const char* val, void* user_data)
{
    ErrorMsgLookupCtx* ctx = (ErrorMsgLookupCtx*)user_data;
    if (ctx->found) return;
    if (strcmp(key, ctx->target_class) == 0) {
        strncpy(ctx->out_buf, val, ctx->max_len - 1);
        ctx->out_buf[ctx->max_len - 1] = '\0';
        ctx->found = true;
    }
}

static bool native_error_init(VM* vm, uint8_t arg_count)
{
    Value msg_val  = (arg_count >= 2) ? pop(vm) : make_nil();
    Value code_val = (arg_count >= 1) ? pop(vm) : make_int(1);
    Value self_val = peek(vm, 0);

    if (!is_obj_type(self_val, OBJ_INSTANCE)) {
        return true;
    }

    ObjInstance* self = (ObjInstance*)as_obj(self_val);
    int32_t code = is_int(code_val) ? as_int(code_val) : 1;

    bool use_default = true;
    if (is_obj_type(msg_val, OBJ_STRING)) {
        ObjString* s = (ObjString*)as_obj(msg_val);
        if (s->length > 0) {
            use_default = false;
        }
    }

    if (use_default) {
        ObjClass* klass = (ObjClass*)self->klass;
        const char* class_name = (klass && klass->name)
                                 ? klass->name->chars
                                 : "Error";
        const char* lang = output_lang_to_code(current_lang);

        char lib_dir[512];
        get_japeng_lib_dir_buf(lib_dir, sizeof(lib_dir));

        char path[512];
        char msg_buf[512];
        ErrorMsgLookupCtx ctx = { class_name, msg_buf, sizeof(msg_buf), false };

        snprintf(path, sizeof(path), "%s/builtin/dict/Errors.msg.%s", lib_dir, lang);
        parse_dict_file(path, match_error_msg_cb, &ctx);

        // 該当言語に未登録なら英語にフォールバック
        if (!ctx.found && strcmp(lang, "en") != 0) {
            snprintf(path, sizeof(path), "%s/builtin/dict/Errors.msg.en", lib_dir);
            parse_dict_file(path, match_error_msg_cb, &ctx);
        }

        if (!ctx.found) {
            snprintf(msg_buf, sizeof(msg_buf), "%s", class_name);
        }

        ObjString* resolved = gc_new_string(&vm->heap, msg_buf, (int)strlen(msg_buf));
        msg_val = make_obj((Obj*)resolved);
    }

    // fields[0]: message, fields[1]: code
    self->fields[0] = msg_val;
    gc_write_barrier(&vm->heap, self, msg_val);
    self->fields[1] = make_int(code);

    return true;
}

void register_error_natives(ObjClass* klass) {
    vm_define_native(klass, "init", native_error_init);
}
