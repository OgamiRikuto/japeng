#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <sys/stat.h>
#include "defs.h"
#include "common.h"
#include "parse.h"
#include "compiler.h"
#include "bcd_writer.h"

static Table* shared_classes = NULL;

void web_compiler_init(void) {
    shared_classes = new_table(32);

    const char* builtins[] = {
        "Object", "Integer", "Float", "Decimal", "String",
        "Boolean", "List", "Close", "Iterable", "Fraction", NULL
    };

    Chunk dummy;
    init_chunk(&dummy);
    Compiler c;
    init_compiler(&c, &dummy);
    c.defined_class = shared_classes;

    for (int i = 0; builtins[i] != NULL; i++) {
        char path[512];
        get_cache_filepath("./lib/builtin", builtins[i], "bcd", path, sizeof(path));
        ClassDef* loaded = load_class_type_from_bcd(&c, path);
        if (loaded != NULL && loaded->canonical_id != NULL) {
            table_set(shared_classes, loaded->canonical_id, make_obj((Obj*)loaded));
        }
    }
    free_chunk(&dummy);
}

bool web_compile_je(const char* source_code, int is_ja) {
    current_lang = LANG_JA;
    syntax_error_count = 0;
    had_compile_error = false;
    compile_error_count = 0;
    parsed_cd_count = 0;
    parsed_je_count = 0;

    mkdir("/tmp", 0777);
    const char* src_path = is_ja ? "/tmp/main.jje" : "/tmp/main.je";
    FILE* fp = fopen(src_path, "w");
    if (!fp) return false;
    fputs(source_code ? source_code : "", fp);
    fclose(fp);

    if (!parse_file(src_path) || syntax_error_count > 0) {
        return false;
    }

    // 初学者向けにクラス定義が書かれていたら弾く
    if (parsed_cd_count > 0) {
        fprintf(stderr, is_ja
            ? "エラー: Web版ではクラス定義は使用できません。手続き的な処理のみ記述してください。\n"
            : "Error: Class definitions are not supported in the web edition.\n");
        return false;
    }

    if (parsed_je_count == 0) return false;

    Chunk script_chunk;
    init_chunk(&script_chunk);

    Compiler script_compiler;
    init_compiler(&script_compiler, &script_chunk);
    script_compiler.filename = parsed_je[0]->loc.filename;
    script_compiler.project_dir = "/tmp";
    script_compiler.output_dir = "/tmp";
    script_compiler.defined_class = shared_classes;

    compile(&script_compiler, parsed_je[0]);
    emit_constant(&script_compiler, make_int(0));
    emit_inst(&script_compiler, OP_RETURN, 1);

    if (had_compile_error) {
        free_chunk(&script_chunk);
        return false;
    }

    bool ok = write_script_bje("/tmp", "main", &script_chunk);
    free_chunk(&script_chunk);
    return ok;
}
