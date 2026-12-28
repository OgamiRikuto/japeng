#include "builtins.h"
#include "vm_class.h"
#include "symbol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

void register_error_natives(ObjClass* klass);
void register_file_natives(ObjClass* klass);
void register_clock_natives(ObjClass* klass);
void register_random_natives(ObjClass* klass);
void register_math_natives(ObjClass* klass);
#ifndef __EMSCRIPTEN__
void register_window_natives(ObjClass* klass);
void register_input_natives(ObjClass* klass);
void register_key_natives(ObjClass* klass);
void register_mouse_natives(ObjClass* klass);
void register_font_natives(ObjClass* klass);
void register_sound_natives(ObjClass* klass);
#endif

typedef void (*NativeRegisterFn)(ObjClass* klass);

typedef struct {
    const char*      name;
    Symbol*          sym;
    NativeRegisterFn register_fn;
} NativeModuleEntry;

static NativeModuleEntry native_modules[] = {
    { "Error",  NULL, register_error_natives },
    { "File",   NULL, register_file_natives },
    { "Clock",  NULL, register_clock_natives },
    { "Random", NULL, register_random_natives },
    { "Math",   NULL, register_math_natives }, 
#ifndef __EMSCRIPTEN__
    { "Window", NULL, register_window_natives },
    { "Input",  NULL, register_input_natives },
    { "Key",    NULL, register_key_natives },
    { "Mouse",  NULL, register_mouse_natives },
    { "Font",   NULL, register_font_natives },
    { "Sound",  NULL, register_sound_natives}
#endif
};

static bool native_modules_initialized = false;

void init_native_modules(void)
{
    if (native_modules_initialized) return;

    size_t count = sizeof(native_modules) / sizeof(native_modules[0]);
    for (size_t i = 0; i < count; i++) {
        native_modules[i].sym = intern_cstr(native_modules[i].name);
    }
    native_modules_initialized = true;
}

void set_static_int(ObjClass* klass, const char* name, int32_t val)
{
    Symbol* sym = intern_cstr(name);
    for (uint16_t i = 0; i < klass->static_field_count; i++) {
        if (klass->static_field_names[i] == sym) {
            klass->static_fields[i] = make_int(val);
            return;
        }
    }
}

// クラス名を見て、ネイティブバインドが必要なら関数を差し込む
void bind_native_class_if_needed(ObjClass* klass)
{
    if (klass == NULL || klass->name == NULL) return;
    if (!native_modules_initialized) {
        init_native_modules();
    }

    size_t count = sizeof(native_modules) / sizeof(native_modules[0]);
    for (size_t i = 0; i < count; i++) {
        if (klass->name == native_modules[i].sym) {
            native_modules[i].register_fn(klass);
            return;
        }
    }
}
