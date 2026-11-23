#include <emscripten.h>
#include <stdio.h>
#include <stdbool.h>
#include "common.h"

extern void web_compiler_init(void);
extern bool web_compile_je(const char* source_code, int is_ja);
extern int  web_run_bje(int is_ja);

static bool initialized = false;

EMSCRIPTEN_KEEPALIVE
void init_runtime(void) {
    if (initialized) return;
    init_symbols();
    web_compiler_init();
    initialized = true;
}

EMSCRIPTEN_KEEPALIVE
int run_code(const char* source_code, int is_ja) {
    if (!initialized) init_runtime();

    if (!web_compile_je(source_code, is_ja)) {
        fflush(stderr);
        return 1;
    }
    int res = web_run_bje(is_ja);
    fflush(stdout);
    fflush(stderr);
    return res;
}
