#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef __APPLE__
#include <CoreText/CoreText.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

#include "vm.h"
#include "vm_class.h"
#include "object.h"

static bool ttf_initialized = false;

static void store_native_font(ObjInstance* inst, TTF_Font* font) {
    uintptr_t ptr = (uintptr_t)font;
    inst->fields[0] = make_int((int32_t)(uint32_t)(ptr >> 32));
    inst->fields[1] = make_int((int32_t)(uint32_t)(ptr & 0xFFFFFFFFULL));
}

TTF_Font* get_native_font(ObjInstance* inst) {
    if (inst == NULL) return NULL;
    uint64_t hi = (uint32_t)as_int(inst->fields[0]);
    uint64_t lo = (uint32_t)as_int(inst->fields[1]);
    return (TTF_Font*)(uintptr_t)((hi << 32) | lo);
}

static bool font_file_exists(const char* path) {
    if (!path || path[0] == '\0') return false;
    struct stat st;
    return (stat(path, &st) == 0 && !S_ISDIR(st.st_mode));
}

#ifdef __APPLE__
static bool extract_ctfont_path(CTFontRef ct_font, char* out, size_t out_size) {
    if (!ct_font) return false;
    CFURLRef url = (CFURLRef)CTFontCopyAttribute(ct_font, kCTFontURLAttribute);
    if (!url) return false;

    CFStringRef path_str = CFURLCopyFileSystemPath(url, kCFURLPOSIXPathStyle);
    CFRelease(url);
    if (!path_str) return false;

    Boolean ok = CFStringGetCString(path_str, out, (CFIndex)out_size, kCFStringEncodingUTF8);
    CFRelease(path_str);
    return (ok && font_file_exists(out));
}

static bool resolve_system_font_apple(const char* name, float size, char* out, size_t out_size) {
    CTFontRef ct_font = NULL;

    if (strcmp(name, "sans") == 0 || strcmp(name, "gothic") == 0 || strcmp(name, "ゴシック") == 0) {
        ct_font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, (CGFloat)size, CFSTR("ja"));
    } else if (strcmp(name, "bold") == 0 || strcmp(name, "太字") == 0) {
        ct_font = CTFontCreateUIFontForLanguage(kCTFontUIFontEmphasizedSystem, (CGFloat)size, CFSTR("ja"));
    } else if (strcmp(name, "mono") == 0 || strcmp(name, "monospace") == 0 || strcmp(name, "等幅") == 0) {
        ct_font = CTFontCreateUIFontForLanguage(kCTFontUIFontUserFixedPitch, (CGFloat)size, CFSTR("ja"));
    } else {
        CFStringRef cf_name = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
        if (cf_name) {
            CTFontDescriptorRef desc = CTFontDescriptorCreateWithNameAndSize(cf_name, (CGFloat)size);
            CFRelease(cf_name);
            if (desc) {
                ct_font = CTFontCreateWithFontDescriptor(desc, (CGFloat)size, NULL);
                CFRelease(desc);
            }
        }
    }

    bool resolved = false;
    if (ct_font) {
        resolved = extract_ctfont_path(ct_font, out, out_size);
        CFRelease(ct_font);
    }

    // 見つからない場合はシステムの日本語対応デフォルトフォントへフォールバック
    if (!resolved) {
        CTFontRef fallback = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, (CGFloat)size, CFSTR("ja"));
        if (fallback) {
            resolved = extract_ctfont_path(fallback, out, out_size);
            CFRelease(fallback);
        }
    }
    return resolved;
}
#endif

static bool resolve_font_path(const char* input, float size, char* out, size_t out_size) {
    // 1. 相対パス（"assets/font.ttf" など）や絶対パスが直接存在すればそのまま使う
    if (font_file_exists(input)) {
        snprintf(out, out_size, "%s", input);
        return true;
    }

#ifdef __APPLE__
    return resolve_system_font_apple(input, size, out, out_size);
#else
    (void)size;
    return false;
#endif
}

// Font.init(nameOrPath, size)
static bool native_font_init(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t size       = as_int(pop(vm));
    ObjString* name_os = (ObjString*)as_obj(pop(vm));
    ObjInstance* self  = (ObjInstance*)as_obj(pop(vm));

    if (!ttf_initialized) {
        if (!TTF_Init()) {
            fprintf(stderr, "[Font Error] TTF_Init failed: %s\n", SDL_GetError());
            push(vm, make_nil());
            return false;
        }
        ttf_initialized = true;
    }

    const char* query = string_chars(name_os);
    char resolved_path[1024] = {0};

    if (!resolve_font_path(query, (float)size, resolved_path, sizeof(resolved_path))) {
        fprintf(stderr, "[Font Error] Could not resolve font: '%s'\n", query);
        push(vm, make_nil());
        return false;
    }

    TTF_Font* font = TTF_OpenFont(resolved_path, (float)size);
    if (!font) {
        fprintf(stderr, "[Font Error] TTF_OpenFont('%s' -> '%s') failed: %s\n",
                query, resolved_path, SDL_GetError());
        push(vm, make_nil());
        return false;
    }

    store_native_font(self, font);
    push(vm, make_obj((Obj*)self));
    return true;
}

static bool native_font_text_width(VM* vm, uint8_t argc) {
    (void)argc;
    ObjString* text   = (ObjString*)as_obj(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    TTF_Font* font    = get_native_font(self);

    int w = 0, h = 0;
    if (font && text && text->length > 0) {
        TTF_GetStringSize(font, string_chars(text), (size_t)text->length, &w, &h);
    }
    push(vm, make_int(w));
    return true;
}

static bool native_font_text_height(VM* vm, uint8_t argc) {
    (void)argc;
    ObjString* text   = (ObjString*)as_obj(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    TTF_Font* font    = get_native_font(self);

    int w = 0, h = 0;
    if (font && text) {
        if (text->length > 0) {
            TTF_GetStringSize(font, string_chars(text), (size_t)text->length, &w, &h);
        } else {
            TTF_GetStringSize(font, " ", 1, &w, &h);
        }
    }
    push(vm, make_int(h));
    return true;
}

static bool native_font_close(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    TTF_Font* font    = get_native_font(self);
    if (font) {
        TTF_CloseFont(font);
        store_native_font(self, NULL);
    }
    push(vm, make_nil());
    return true;
}

void register_font_natives(ObjClass* klass) {
    vm_define_native(klass, "init",       native_font_init);
    vm_define_native(klass, "textWidth",  native_font_text_width);
    vm_define_native(klass, "textHeight", native_font_text_height);
    vm_define_native(klass, "close",      native_font_close);
}
