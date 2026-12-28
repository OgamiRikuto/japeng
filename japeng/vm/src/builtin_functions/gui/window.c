#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdlib.h>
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

extern TTF_Font* get_native_font(ObjInstance* inst);

static bool sdl_initialized = false;

static void store_native_window(ObjInstance* inst, NativeWindow* nw) {
    uintptr_t ptr = (uintptr_t)nw;
    inst->fields[0] = make_int((int32_t)(uint32_t)(ptr >> 32));
    inst->fields[1] = make_int((int32_t)(uint32_t)(ptr & 0xFFFFFFFFULL));
}

NativeWindow* get_native_window(ObjInstance* inst) {
    if (inst == NULL) return NULL;
    uint64_t hi = (uint32_t)as_int(inst->fields[0]);
    uint64_t lo = (uint32_t)as_int(inst->fields[1]);
    return (NativeWindow*)(uintptr_t)((hi << 32) | lo);
}

static void unpack_rgb_u8(int32_t color, Uint8* r, Uint8* g, Uint8* b) {
    *r = (Uint8)((color >> 16) & 0xFF);
    *g = (Uint8)((color >> 8)  & 0xFF);
    *b = (Uint8)(color & 0xFF);
}

static double extract_coord(Value v) {
    if (is_float(v)) return as_float(v);
    if (is_int(v))   return (double)as_int(v);
    return 0.0;
}

static bool native_window_init(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t y         = as_int(pop(vm));
    int32_t x         = as_int(pop(vm));
    bool    resizable = as_bool(pop(vm));
    ObjString* title  = (ObjString*)as_obj(pop(vm));
    int32_t height    = as_int(pop(vm));
    int32_t width     = as_int(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));

    if (!sdl_initialized) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            push(vm, make_nil());
            return false;
        }
        sdl_initialized = true;
    }

    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (resizable) flags |= SDL_WINDOW_RESIZABLE;

    SDL_Window* win = SDL_CreateWindow(string_chars(title), width, height, flags);
    if (!win) {
        push(vm, make_nil());
        return false;
    }

    if (x >= 0 && y >= 0) {
        SDL_SetWindowPosition(win, x, y);
    }

    SDL_Renderer* ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        SDL_DestroyWindow(win);
        push(vm, make_nil());
        return false;
    }
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    // Retina (HiDPI) スケールをレンダラーに反映してマウス座標と一致させる
    float pixel_density = SDL_GetWindowPixelDensity(win);
    if (pixel_density > 0.0f) {
        SDL_SetRenderScale(ren, pixel_density, pixel_density);
    }

    NativeWindow* nw = (NativeWindow*)calloc(1, sizeof(NativeWindow));
    nw->window       = win;
    nw->renderer     = ren;
    nw->should_close = false;
    nw->scroll_y     = 0.0f;

    store_native_window(self, nw);
    push(vm, make_obj((Obj*)self));
    return true;
}

static bool native_window_should_close(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    push(vm, make_bool(nw ? nw->should_close : true));
    return true;
}

static bool native_window_poll_events(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);

    if (nw) {
        nw->scroll_y = 0.0f;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT ||
                ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                nw->should_close = true;
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                nw->scroll_y += ev.wheel.y;
            } else if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                       ev.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                float density = SDL_GetWindowPixelDensity(nw->window);
                if (density > 0.0f) {
                    SDL_SetRenderScale(nw->renderer, density, density);
                }
            }
        }
    }

    push(vm, make_nil());
    return true;
}

static bool native_window_swap_buffers(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    if (nw && nw->renderer) {
        SDL_RenderPresent(nw->renderer);
    }
    push(vm, make_nil());
    return true;
}

static bool native_window_clear(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t color     = as_int(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);

    if (nw && nw->renderer) {
        Uint8 r, g, b;
        unpack_rgb_u8(color, &r, &g, &b);
        SDL_SetRenderDrawColor(nw->renderer, r, g, b, 255);
        SDL_RenderClear(nw->renderer);
    }

    push(vm, make_nil());
    return true;
}

static bool native_window_close(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    if (nw) {
        if (nw->renderer) SDL_DestroyRenderer(nw->renderer);
        if (nw->window)   SDL_DestroyWindow(nw->window);
        free(nw);
        store_native_window(self, NULL);
    }
    push(vm, make_nil());
    return true;
}

static bool native_window_width(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    int w = 0, h = 0;
    if (nw && nw->window) SDL_GetWindowSize(nw->window, &w, &h);
    push(vm, make_int(w));
    return true;
}

static bool native_window_height(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    int w = 0, h = 0;
    if (nw && nw->window) SDL_GetWindowSize(nw->window, &w, &h);
    push(vm, make_int(h));
    return true;
}

static bool native_window_set_size(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t h         = as_int(pop(vm));
    int32_t w         = as_int(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    if (nw && nw->window) SDL_SetWindowSize(nw->window, w, h);
    push(vm, make_nil());
    return true;
}

static bool native_window_set_position(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t y         = as_int(pop(vm));
    int32_t x         = as_int(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    if (nw && nw->window) SDL_SetWindowPosition(nw->window, x, y);
    push(vm, make_nil());
    return true;
}

static bool native_window_set_title(VM* vm, uint8_t argc) {
    (void)argc;
    ObjString* title  = (ObjString*)as_obj(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);
    if (nw && nw->window) SDL_SetWindowTitle(nw->window, string_chars(title));
    push(vm, make_nil());
    return true;
}

static bool native_window_draw_line(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t color     = as_int(pop(vm));
    float   y2        = (float)as_float(pop(vm));
    float   x2        = (float)as_float(pop(vm));
    float   y1        = (float)as_float(pop(vm));
    float   x1        = (float)as_float(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);

    if (nw && nw->renderer) {
        Uint8 r, g, b;
        unpack_rgb_u8(color, &r, &g, &b);
        SDL_SetRenderDrawColor(nw->renderer, r, g, b, 255);
        SDL_RenderLine(nw->renderer, x1, y1, x2, y2);
    }

    push(vm, make_nil());
    return true;
}

static bool native_window_fill_polygon(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t color     = as_int(pop(vm));
    Value   pts_val   = pop(vm);
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeWindow* nw  = get_native_window(self);

    if (nw && nw->renderer && is_obj_type(pts_val, OBJ_LIST)) {
        ObjList* list = (ObjList*)as_obj(pts_val);
        int n = (int)list->size;
        if (n >= 3) {
            SDL_FColor fcol = {
                .r = (float)((color >> 16) & 0xFF) / 255.0f,
                .g = (float)((color >> 8)  & 0xFF) / 255.0f,
                .b = (float)(color & 0xFF)         / 255.0f,
                .a = 1.0f
            };

            SDL_Vertex* verts = (SDL_Vertex*)malloc(sizeof(SDL_Vertex) * n);
            int num_indices   = (n - 2) * 3;
            int* indices      = (int*)malloc(sizeof(int) * num_indices);

            for (int i = 0; i < n; i++) {
                Value item = list->elements[i];
                float px = 0.0f, py = 0.0f;
                if (is_obj_type(item, OBJ_INSTANCE)) {
                    ObjInstance* pt = (ObjInstance*)as_obj(item);
                    px = (float)extract_coord(pt->fields[0]);
                    py = (float)extract_coord(pt->fields[1]);
                }
                verts[i].position.x  = px;
                verts[i].position.y  = py;
                verts[i].color       = fcol;
                verts[i].tex_coord.x = 0.0f;
                verts[i].tex_coord.y = 0.0f;
            }

            for (int i = 0; i < n - 2; i++) {
                indices[i * 3 + 0] = 0;
                indices[i * 3 + 1] = i + 1;
                indices[i * 3 + 2] = i + 2;
            }

            SDL_RenderGeometry(nw->renderer, NULL, verts, n, indices, num_indices);
            free(indices);
            free(verts);
        }
    }

    push(vm, make_nil());
    return true;
}

// Window.drawText(font, text, x, y, color)
static bool native_window_draw_text(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t color     = as_int(pop(vm));
    float   y         = (float)as_float(pop(vm));
    float   x         = (float)as_float(pop(vm));
    Value   text_val  = pop(vm);
    Value   font_val  = pop(vm);
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));

    NativeWindow* nw = get_native_window(self);
    if (nw && nw->renderer && is_obj_type(font_val, OBJ_INSTANCE) && is_obj_type(text_val, OBJ_STRING)) {
        TTF_Font* font  = get_native_font((ObjInstance*)as_obj(font_val));
        ObjString* text = (ObjString*)as_obj(text_val);

        if (font && text->length > 0) {
            Uint8 r, g, b;
            unpack_rgb_u8(color, &r, &g, &b);
            SDL_Color fg = { r, g, b, 255 };

            SDL_Surface* surf = TTF_RenderText_Blended(font, string_chars(text), (size_t)text->length, fg);
            if (surf) {
                SDL_Texture* tex = SDL_CreateTextureFromSurface(nw->renderer, surf);
                float w = (float)surf->w;
                float h = (float)surf->h;
                SDL_DestroySurface(surf);

                if (tex) {
                    SDL_FRect dst = { x, y, w, h };
                    SDL_RenderTexture(nw->renderer, tex, NULL, &dst);
                    SDL_DestroyTexture(tex);
                }
            }
        }
    }

    push(vm, make_nil());
    return true;
}

void register_window_natives(ObjClass* klass) {
    vm_define_native(klass, "init",        native_window_init);
    vm_define_native(klass, "shouldClose", native_window_should_close);
    vm_define_native(klass, "pollEvents",  native_window_poll_events);
    vm_define_native(klass, "swapBuffers", native_window_swap_buffers);
    vm_define_native(klass, "clear",       native_window_clear);
    vm_define_native(klass, "close",       native_window_close);
    vm_define_native(klass, "width",       native_window_width);
    vm_define_native(klass, "height",      native_window_height);
    vm_define_native(klass, "setSize",     native_window_set_size);
    vm_define_native(klass, "setPosition", native_window_set_position);
    vm_define_native(klass, "setTitle",    native_window_set_title);
    vm_define_native(klass, "drawLine",    native_window_draw_line);
    vm_define_native(klass, "fillPolygon", native_window_fill_polygon);
    vm_define_native(klass, "drawText",    native_window_draw_text);
}
