#ifndef COMPILER_INTERNAL_H
#define COMPILER_INTERNAL_H

#include "compiler.h"
#include "bcd_writer.h"
#include "module_loader.h"
#include "bigint.h"
#include "decimal.h"
#include "common.h"

#define DEBUG_CHUNK_WRITE 0
#define DEBUG_CLASS_WRITE 1
#define DEBUG_COMPILE_KIND 0
#define DEBUG_LOOP_WRITE 0

#ifndef MAX_ARGS
#define MAX_ARGS 16
#endif

#ifndef MAX_ELEMENTS
#define MAX_ELEMENTS 64
#endif

#define error_compile(node, code, ...) \
    error_at((node)->loc, (code), ##__VA_ARGS__)

#define MAX_FILES 100
extern ASTNode* current_parsed_ast;
extern ASTNode* parsed_cd[MAX_FILES];
extern int      parsed_cd_count;
extern ASTNode* parsed_je[MAX_FILES];
extern int      parsed_je_count;

// コード生成ヘルパー
int  emit_jump(Compiler* c, Opcode op);
void patch_jump(Compiler* c, int jump_inst_index);
void emit_loop(Compiler* c, int loop_start_index);

// 変数管理ヘルパー
int resolve_local(Compiler* c, Symbol* name);
int add_local(Compiler* c, Symbol* name, TypeInfo* type);
int add_anonymous_local(Compiler* c);
int add_upvalue(Compiler* compiler, uint8_t index, bool is_local);
int resolve_upvalue(Compiler* compiler, Symbol* name);
void emit_load_self(Compiler* c);
Symbol* get_type_name(Compiler* c, ASTNode* type_node);
bool is_integer_type(Symbol* name);
bool is_float_type(Symbol* name);
bool is_decimal_type(Symbol* name);
bool is_list_type(Symbol* name);
bool is_string_type(Symbol* name);
bool is_boolean_type(Symbol* name);
bool is_builtin(Symbol* name);
bool is_error_type(Compiler* c, TypeInfo* t);
bool is_collection_type(Symbol* name);
Value parse_ast_literal(ASTNode* node, TypeInfo** out_type);
Value parse_ast_literal_with_expected(ASTNode* node, TypeInfo* expected_type, TypeInfo** out_type);
void collect_args(ASTNode* node, ASTNode** list, int* count, int max);
void collect_ret_types_from_ast(Compiler* c, ASTNode* node, TypeInfo** list, int* count);
void collect_identifiers(ASTNode* node, ASTNode** list, int* count);
bool is_type_parameter(Compiler* c, Symbol* name);

// 基本構文コンパイル関数
bool compile_compound_assignment(Compiler* c, ASTNode* node);
void compile_identifier_load(Compiler* compiler, Symbol* name);
void compile_var_decl(Compiler* c, ASTNode* node);
TypeInfo* compile_assignment(Compiler* c, ASTNode* node);
void compile_mesage_send(Compiler* c, ASTNode* node, Symbol* msg);
void compile_statement_node(Compiler* c, ASTNode* node);

// 制御構文コンパイル関数
void compile_if(Compiler* c, ASTNode* node);
void compile_if_chain(Compiler* c, ASTNode* node);
void compile_repeat(Compiler* c, ASTNode* node);
void compile_break(Compiler* c, ASTNode* node);
void compile_continue(Compiler* c, ASTNode* node);
ObjFunction* compile_block(Compiler* parent, ASTNode* block_node);
void compile_switch(Compiler* c, ASTNode* node);
void compile_each(Compiler* c, ASTNode* node);
void emit_close_resource(Compiler* c, int slot);
void compile_with(Compiler* c, ASTNode* node);
ObjFunction* compile_block_with_type_params(Compiler* parent, ASTNode* block_node, Symbol** type_params, int type_param_count);

// クラスコンパイル関数
TypeInfo* build_type_info(Compiler* c, ASTNode* node);
void compile_class_def(Compiler* c, ASTNode* node);
int count_type_args(ASTNode* node);
void compile_enum_def(Compiler* c, ASTNode* node);
ClassDef* resolve_class(Compiler* c, Symbol* name);
ClassDef* resolve_class_from_type(Compiler* c, TypeInfo* type);
ClassDef* resolve_class_from_file(Compiler* c, const char* file_path);

// 型チェック関数
bool type_equals(TypeInfo* a, TypeInfo* b);
bool is_assignable(Compiler* c, TypeInfo* target, TypeInfo* source);
bool is_compound_operator(Symbol* op);
TypeInfo* resolve_upvalue_type(Compiler* c, Symbol* name);
TypeInfo* build_function_type_from_block(Compiler* c, ASTNode* block_node);
TypeInfo* compile_expression(Compiler* c, ASTNode* node);
TypeInfo* substitute_type(TypeInfo* formal, TypeEnv* env) ;
TypeInfo* resolve_method_call_type(Compiler* c, ASTNode* send_node, TypeInfo* rec_type);
char* type_to_string(TypeInfo* type);
TypeInfo* extract_iterable_element_type(Compiler* c, TypeInfo* rec_type);

// モジュール用
typedef struct AliasNode {
    Obj header;
    Symbol* canonical;
    struct AliasNode* next;
} AliasNode;

void register_dict_alias(Table** dict_table, const char* alias_str, const char* original_str);
void ensure_builtin_dicts_loaded(Compiler* c);
AliasNode* lookup_dict_alias_head(Compiler* c, Symbol* name);
Symbol* resolve_name_alias(Compiler* c, Symbol* name);
Symbol* resolve_member_alias(Compiler* c, ClassDef* klass, Symbol* raw_name, bool include_fields);
void emit_auto_error_handle(Compiler* c);


#endif
