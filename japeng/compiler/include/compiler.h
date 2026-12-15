#ifndef COMPILER_H
#define COMPILER_H

#include <stdbool.h>
#include <stdint.h>
#include "ast.h"
#include "chunk.h"
#include "opcode.h"
#include "class.h"

#define MAX_TYPE_PARAMS 8
#define MAX_LOCALS 256
#define MAX_WITH_DEPTH 16

typedef struct loop {
    struct loop* enclosing;
    int start_pos;
    int break_jump;
    int continue_jump;
    int loop_local_count;
    int body_local_count;
} Loop;

typedef struct local {
    Symbol* name;
    TypeInfo* type;
    int depth;
} Local;

typedef struct upvalue {
    uint8_t index;
    bool is_local;
} CompilerUpvalue;

typedef struct {
    Symbol* params[MAX_TYPE_PARAMS];
    TypeInfo*  args[MAX_TYPE_PARAMS];
    int        count;
} TypeEnv;

typedef struct classBinding {
    Symbol*   local_name;
    Symbol*   canonical_id;
    ClassDef* klass;
} ClassBinding;

typedef struct compiler {
    const char* filename;
    const char* project_dir;
    Table*      class_bindings;
    Table*      imported_classes;
    Table*      dict_aliases;
    bool        builtin_dict_loaded;
    struct compiler* enclosing;
    Chunk* chunk;
    const char* output_dir;
    bool is_method;
    bool is_static_method;
    int stack_depth;

    TypeInfo* expected_ret_types[16];
    int expected_ret_count;

    Local locals[MAX_LOCALS];
    int local_count;
    int scope_depth;
    
    CompilerUpvalue upvalues[MAX_LOCALS];
    int upvalue_count;

    Loop* current_loop;
    ClassDef* current_class;
    Table* defined_class;
    int with_slots[MAX_WITH_DEPTH];
    int with_depth;

    Symbol* type_params[MAX_TYPE_PARAMS];
    int type_param_count;

    bool allow_multi_return;      // 複数変数代入 (a, b = expr) の右辺評価中か
    bool in_assign_rhs;           // 単一代入 (x = expr) の右辺トップレベル評価中か
    TypeInfo* last_expr_type;     // 直前に評価された式の型（式文の戻り値処理用）
} Compiler;

void init_compiler_symbols(void);
void init_compiler(Compiler* compiler, Chunk* chunk);
void compile(Compiler* compiler, ASTNode* node);
void emit_inst(Compiler* c, Opcode op, uint32_t operand);
void emit_constant(Compiler* c, Value val);

void declare_class_skeleton(Compiler* c, ASTNode* node);
void resolve_class_skeleton_relations(Compiler* c, ASTNode* node);
void declare_class_signatures(Compiler* c, ASTNode* node);
void compile_class_body(Compiler* c, ASTNode* node);
void compile_class_def(Compiler* c, ASTNode* node);
void compile_import(Compiler* c, ASTNode* node);
void import_same_directory_classes(Compiler* c, const char* cur_filepath);
void run_file_imports(Compiler* c, ASTNode* node);


#endif
