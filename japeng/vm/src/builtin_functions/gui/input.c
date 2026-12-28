#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdbool.h>
#include "vm.h"
#include "vm_class.h"
#include "object.h"

typedef struct {
    SDL_Window*   window;
    SDL_Renderer* renderer;
    bool          should_close;
    float         scroll_y;
} NativeWindow;

extern NativeWindow* get_native_window(ObjInstance* inst);

static bool prev_key_state[SDL_SCANCODE_COUNT] = {false};
static bool prev_mouse_down[8] = {false};
static bool prev_mouse_up[8]   = {false};

static bool native_input_is_key_down(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t key = as_int(pop(vm));
    pop(vm);

    int numkeys = 0;
    const bool* state = SDL_GetKeyboardState(&numkeys);
    bool down = (state && key >= 0 && key < numkeys) ? state[key] : false;

    push(vm, make_bool(down));
    return true;
}

static bool native_input_is_key_pressed(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t key = as_int(pop(vm));
    pop(vm);

    int numkeys = 0;
    const bool* state = SDL_GetKeyboardState(&numkeys);
    bool pressed = false;
    if (state && key >= 0 && key < numkeys) {
        bool curr = state[key];
        pressed = (curr && !prev_key_state[key]);
        prev_key_state[key] = curr;
    }

    push(vm, make_bool(pressed));
    return true;
}

static bool native_input_mouse_x(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    float mx = 0.0f, my = 0.0f;
    SDL_GetMouseState(&mx, &my);
    push(vm, make_float((double)mx));
    return true;
}

static bool native_input_mouse_y(VM* vm, uint8_t argc) {
    (void)argc;
    pop(vm);
    float mx = 0.0f, my = 0.0f;
    SDL_GetMouseState(&mx, &my);
    push(vm, make_float((double)my));
    return true;
}

static bool native_input_is_mouse_down(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t btn = as_int(pop(vm));
    pop(vm);
    SDL_MouseButtonFlags flags = SDL_GetMouseState(NULL, NULL);
    bool down = (btn >= 1 && btn < 8) ? ((flags & SDL_BUTTON_MASK(btn)) != 0) : false;
    push(vm, make_bool(down));
    return true;
}

static bool native_input_is_mouse_pressed(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t btn = as_int(pop(vm));
    pop(vm);
    bool pressed = false;
    if (btn >= 1 && btn < 8) {
        SDL_MouseButtonFlags flags = SDL_GetMouseState(NULL, NULL);
        bool curr = (flags & SDL_BUTTON_MASK(btn)) != 0;
        pressed = (curr && !prev_mouse_down[btn]);
        prev_mouse_down[btn] = curr;
    }
    push(vm, make_bool(pressed));
    return true;
}

static bool native_input_is_mouse_released(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t btn = as_int(pop(vm));
    pop(vm);
    bool released = false;
    if (btn >= 1 && btn < 8) {
        SDL_MouseButtonFlags flags = SDL_GetMouseState(NULL, NULL);
        bool curr = (flags & SDL_BUTTON_MASK(btn)) != 0;
        released = (!curr && prev_mouse_up[btn]);
        prev_mouse_up[btn] = curr;
    }
    push(vm, make_bool(released));
    return true;
}

static bool native_input_scroll_y(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    ObjInstance* win_inst = (ObjInstance*)as_obj(self->fields[0]);
    NativeWindow* nw = get_native_window(win_inst);
    push(vm, make_float(nw ? (double)nw->scroll_y : 0.0));
    return true;
}

void register_input_natives(ObjClass* klass) {
    vm_define_native(klass, "isKeyDown",       native_input_is_key_down);
    vm_define_native(klass, "isKeyPressed",    native_input_is_key_pressed);
    vm_define_native(klass, "mouseX",          native_input_mouse_x);
    vm_define_native(klass, "mouseY",          native_input_mouse_y);
    vm_define_native(klass, "isMouseDown",     native_input_is_mouse_down);
    vm_define_native(klass, "isMousePressed",  native_input_is_mouse_pressed);
    vm_define_native(klass, "isMouseReleased", native_input_is_mouse_released);
    vm_define_native(klass, "scrollY",         native_input_scroll_y);
}

static void set_static_int(ObjClass* klass, const char* name, int32_t val) {
    Symbol* sym = intern_cstr(name);
    for (uint16_t i = 0; i < klass->static_field_count; i++) {
        if (klass->static_field_names[i] == sym) {
            klass->static_fields[i] = make_int(val);
            return;
        }
    }
}

void register_key_natives(ObjClass* klass) {
    set_static_int(klass, "space",  SDL_SCANCODE_SPACE);
    set_static_int(klass, "enter",  SDL_SCANCODE_RETURN);
    set_static_int(klass, "escape", SDL_SCANCODE_ESCAPE);
    set_static_int(klass, "tab",    SDL_SCANCODE_TAB);
    set_static_int(klass, "lshift",    SDL_SCANCODE_LSHIFT);
    set_static_int(klass, "right",  SDL_SCANCODE_RIGHT);
    set_static_int(klass, "left",   SDL_SCANCODE_LEFT);
    set_static_int(klass, "down",   SDL_SCANCODE_DOWN);
    set_static_int(klass, "up",     SDL_SCANCODE_UP);
    set_static_int(klass, "a", SDL_SCANCODE_A);
    set_static_int(klass, "b", SDL_SCANCODE_B);
    set_static_int(klass, "c", SDL_SCANCODE_C);
    set_static_int(klass, "d", SDL_SCANCODE_D);
    set_static_int(klass, "e", SDL_SCANCODE_E);
    set_static_int(klass, "f", SDL_SCANCODE_F);
    set_static_int(klass, "g", SDL_SCANCODE_G);
    set_static_int(klass, "h", SDL_SCANCODE_H);
    set_static_int(klass, "i", SDL_SCANCODE_I);
    set_static_int(klass, "j", SDL_SCANCODE_J);
    set_static_int(klass, "k", SDL_SCANCODE_K);
    set_static_int(klass, "l", SDL_SCANCODE_L);
    set_static_int(klass, "m", SDL_SCANCODE_M);
    set_static_int(klass, "n", SDL_SCANCODE_N);
    set_static_int(klass, "o", SDL_SCANCODE_O);
    set_static_int(klass, "p", SDL_SCANCODE_P);
    set_static_int(klass, "q", SDL_SCANCODE_Q);
    set_static_int(klass, "r", SDL_SCANCODE_R);
    set_static_int(klass, "s", SDL_SCANCODE_S);
    set_static_int(klass, "t", SDL_SCANCODE_T);
    set_static_int(klass, "u", SDL_SCANCODE_U);
    set_static_int(klass, "v", SDL_SCANCODE_V);
    set_static_int(klass, "w", SDL_SCANCODE_W);
    set_static_int(klass, "x", SDL_SCANCODE_X);
    set_static_int(klass, "y", SDL_SCANCODE_Y);
    set_static_int(klass, "z", SDL_SCANCODE_Z);
}

void register_mouse_natives(ObjClass* klass) {
    set_static_int(klass, "left",   SDL_BUTTON_LEFT);
    set_static_int(klass, "middle", SDL_BUTTON_MIDDLE);
    set_static_int(klass, "right",  SDL_BUTTON_RIGHT);
}
