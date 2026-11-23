#include <stdio.h>
#include <stdbool.h>
#include "common.h"
#include "vm.h"
#include "bje_loader.h"

int web_run_bje(int is_ja) {
    current_lang = LANG_JA;

    VM vm;
    init_vm(&vm);
    vm.project_dir = "/tmp";

    Chunk main_chunk;
    if (!load_script_bje(&vm, "/tmp", "main", &main_chunk)) {
        free_vm(&vm);
        return 1;
    }

    InterpretResult result = interpret(&vm, &main_chunk);

    free_chunk(&main_chunk);
    free_vm(&vm);
    return (result == INTERPRET_OK) ? 0 : 1;
}
