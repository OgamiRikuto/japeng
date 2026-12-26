#include "compiler_internal.h"
#include "parse.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <limits.h>

static bool is_builtin_source_file(const char* filepath)
{
    if (filepath == NULL) return false;
    return (strstr(filepath, "/builtin/") != NULL || strncmp(filepath, "builtin/", 8) == 0);
}

static Symbol* get_class_name_from_node(ASTNode* node)
{
    if (node == NULL) return NULL;
    if (node->kind == AST_IDENTIFIER) return node->identifier.name;
    if (node->kind == AST_CLASS) return node->klass.classname->identifier.name;
    return NULL;
}

static ASTNode* find_class_in_node(ASTNode* node, Symbol* name)
{
    if (node == NULL) return NULL;
    if (node->kind == AST_STMT) {
        ASTNode* found = find_class_in_node(node->stmt.left, name);
        if (found != NULL) return found;
        return find_class_in_node(node->stmt.right, name);
    }
    if (node->kind == AST_CLASS_DEF) {
        ASTNode* class_node = node->class_def.klass;
        Symbol* class_name = class_node->klass.classname->identifier.name;
        if (class_name == name) return node;
    }
    if (node->kind == AST_ENUM_DEF && node->enum_def.name->klass.classname->identifier.name == name) return node;
    return NULL;
}

static ASTNode* find_class_in_node_by_cid(Compiler* c, ASTNode* node, const char* file, Symbol* target_cid)
{
    if (node == NULL || target_cid == NULL) return NULL;
    if (node->kind == AST_STMT) {
        ASTNode* found = find_class_in_node_by_cid(c, node->stmt.left, file, target_cid);
        if (found != NULL) return found;
        return find_class_in_node_by_cid(c, node->stmt.right, file, target_cid);
    }
    if (node->kind == AST_CLASS_DEF) {
        ASTNode* class_node = node->class_def.klass;
        Symbol* class_name = class_node->klass.classname->identifier.name;
        const char* src_file = node->loc.filename ? node->loc.filename : file;

        bool is_bi_class = is_builtin(class_name) || is_builtin_source_file(src_file);
        char cid_buf[PATH_MAX];
        make_canonical_id(c->project_dir, src_file, class_name->chars, is_bi_class, cid_buf, sizeof(cid_buf));
        if (intern_cstr(cid_buf) == target_cid) {
            return node;
        }
    }
    return NULL;
}

static ASTNode* find_class_ast(Compiler* c, ClassDef* target_klass)
{
    if (target_klass == NULL || target_klass->canonical_id == NULL) return NULL;
    for (int index = 0; index < parsed_cd_count; index++) {
        if (parsed_cd[index] == NULL) continue;
        ASTNode* found = find_class_in_node_by_cid(c, parsed_cd[index], parsed_cd[index]->loc.filename, target_klass->canonical_id);
        if (found != NULL) return found;
    }
    return NULL;
}

static ASTNode* find_file_ast_by_path(const char* filename)
{
    if (filename == NULL) return NULL;
    for (int i = 0; i < parsed_cd_count; i++) {
        if (parsed_cd[i] != NULL && parsed_cd[i]->loc.filename != NULL &&
            strcmp(parsed_cd[i]->loc.filename, filename) == 0) {
            return parsed_cd[i];
        }
    }
    return NULL;
}

static void get_dir_from_filename(const char* filepath, char* out_dir, size_t max_len)
{
    if (!filepath || filepath[0] == '\0') {
        if (out_dir != filepath) {
            strncpy(out_dir, ".", max_len - 1);
            out_dir[max_len - 1] = '\0';
        }
        return;
    }
    const char* slash = strrchr(filepath, '/');
    if (slash) {
        size_t len = (size_t)(slash - filepath);
        if (len >= max_len) len = max_len - 1;
        if (out_dir != filepath) {
            memcpy(out_dir, filepath, len);
        }
        out_dir[len] = '\0';
    } else {
        strncpy(out_dir, ".", max_len - 1);
        out_dir[max_len - 1] = '\0';
    }
}

// 別ファイルの AST を、そのファイル自身のローカル名前空間 (class_bindings) で 4 パスコンパイルする
static void compile_foreign_class_ast(Compiler* c, ASTNode* ast)
{
    if (ast == NULL) return;
    const char* target_file = ast->loc.filename;
    bool switch_context = (target_file != NULL &&
                           (c->filename == NULL || strcmp(c->filename, target_file) != 0));

    const char* saved_filename = c->filename;
    Table* saved_bindings      = c->class_bindings;

    if (switch_context) {
        c->filename       = target_file;
        c->class_bindings = new_table(16);
        import_same_directory_classes(c, target_file);

        ASTNode* file_ast = find_file_ast_by_path(target_file);
        if (file_ast != NULL) {
            run_file_imports(c, file_ast);
            declare_class_skeleton(c, file_ast);
        }
    }

    declare_class_skeleton(c, ast);
    resolve_class_skeleton_relations(c, ast);
    declare_class_signatures(c, ast);
    compile_class_body(c, ast);

    if (switch_context) {
        c->class_bindings = saved_bindings;
        c->filename       = saved_filename;
    }
}

// グローバル台帳 (defined_class) から戸籍IDで検索
static ClassDef* find_in_global_registry(Compiler* c, Symbol* canonical_id)
{
    if (c == NULL || canonical_id == NULL) return NULL;
    for (Compiler* comp = c; comp != NULL; comp = comp->enclosing) {
        if (comp->defined_class != NULL) {
            Value val;
            if (table_get(comp->defined_class, canonical_id, &val)) {
                return (ClassDef*)as_obj(val);
            }
        }
    }
    return NULL;
}

ClassDef* resolve_class(Compiler* c, Symbol* name)
{
    if (name == NULL) return NULL;

    // 0. すでに戸籍ID ("proj:...", "lib:...", "builtin::...") が渡された場合
    if (strstr(name->chars, "::") != NULL) {
        ClassDef* reg = find_in_global_registry(c, name);
        if (reg != NULL) return reg;

        char bcd_path[PATH_MAX];
        if (resolve_bcd_path_from_canonical_id(name->chars, c->project_dir, bcd_path, sizeof(bcd_path))) {
            char cache_dir[PATH_MAX], cache_parent[PATH_MAX];
            get_dir_from_filename(bcd_path, cache_dir, sizeof(cache_dir));
            get_dir_from_filename(cache_dir, cache_parent, sizeof(cache_parent));
            if (is_cache_fresh(bcd_path, cache_parent)) {
                ClassDef* loaded = load_class_type_from_bcd(c, bcd_path);
                if (loaded != NULL) {
                    if (loaded->canonical_id == NULL) loaded->canonical_id = name;
                    if (c->defined_class == NULL) c->defined_class = new_table(16);
                    table_set(c->defined_class, name, make_obj((Obj*)loaded));
                    return loaded;
                }
            }
        }
        return NULL;
    }

    // 1. 自ファイルの ClassBinding（import済み・同ディレクトリ暗黙バインド・自ファイル定義）
    ClassBinding* binding = find_class_binding(c, name);
    if (binding != NULL && binding->klass != NULL) {
        return binding->klass;
    }

    // 2. 辞書エイリアス（日本語名など）の候補を順に探索
    AliasNode* cand = lookup_dict_alias_head(c, name);
    if (cand != NULL) {
        for (AliasNode* n = cand; n != NULL; n = n->next) {
            Symbol* s = n->canonical;
            binding = find_class_binding(c, s);
            if (binding != NULL && binding->klass != NULL) {
                return binding->klass;
            }
            char cand_bcd[PATH_MAX], cand_dir[PATH_MAX];
            snprintf(cand_dir, sizeof(cand_dir), "%s/builtin", get_japeng_lib_dir());
            get_cache_filepath(cand_dir, s->chars, "bcd", cand_bcd, sizeof(cand_bcd));
            if (is_builtin(s) || is_cache_fresh(cand_bcd, cand_dir)) {
                name = s;
                break;
            }
        }
    }

    // 3. ビルトインクラス (Object, Integer, String, Iterable 等)
    char cid_buf[256];
    snprintf(cid_buf, sizeof(cid_buf), "builtin::%s", name->chars);
    Symbol* cid_sym = intern_cstr(cid_buf);

    ClassDef* reg = find_in_global_registry(c, cid_sym);
    if (reg != NULL) return reg;

    const char* stdlib_dir = get_japeng_lib_dir();
    char builtin_dir[PATH_MAX];
    snprintf(builtin_dir, sizeof(builtin_dir), "%s/builtin", stdlib_dir);
    char builtin_bcd[PATH_MAX];
    get_cache_filepath(builtin_dir, name->chars, "bcd", builtin_bcd, sizeof(builtin_bcd));
    if (is_cache_fresh(builtin_bcd, builtin_dir)) {
        ClassDef* loaded = load_class_type_from_bcd(c, builtin_bcd);
        if (loaded != NULL) {
            loaded->canonical_id = cid_sym;
            if (c->defined_class == NULL) c->defined_class = new_table(16);
            table_set(c->defined_class, cid_sym, make_obj((Obj*)loaded));
            return loaded;
        }
    }

    return NULL;
}

ClassDef* resolve_class_from_type(Compiler* c, TypeInfo* type)
{
    if (type == NULL) return NULL;
    if (type->canonical_id != NULL) {
        ClassDef* klass = resolve_class(c, type->canonical_id);
        if (klass != NULL) return klass;
    }
    return resolve_class(c, type->name);
}

static int count_classes(ASTNode* node)
{
    if (node == NULL) return 0;
    if (node->kind == AST_STMT) {
        return count_classes(node->stmt.left) + count_classes(node->stmt.right);
    }
    return 1;
}

static void collect_delegate_classes(Compiler* c, ASTNode* node, ClassDef** list, int* idx)
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        collect_delegate_classes(c, node->stmt.left, list, idx);
        collect_delegate_classes(c, node->stmt.right, list, idx);
        return;
    }
    Symbol* name = get_class_name_from_node(node);
    ClassDef* klass = resolve_class(c, name);
    if (klass != NULL) {
        list[(*idx)++] = klass;
    }
}

static int count_interfaces(ASTNode* node) {
    if (node == NULL) return 0;
    if (node->kind == AST_STMT) {
        return count_interfaces(node->stmt.left) + count_interfaces(node->stmt.right);
    }
    return 1;
}

static void collect_interfaces(Compiler* c, ASTNode* node, ClassDef** list, int* idx) {
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        collect_interfaces(c, node->stmt.left, list, idx);
        collect_interfaces(c, node->stmt.right, list, idx);
        return;
    }
    Symbol* name = get_class_name_from_node(node);
    ClassDef* iface = resolve_class(c, name);
    if (iface != NULL) {
        list[(*idx)++] = iface;
    } else {
        error_compile(node, ERR_CLASS_NOT_REGISTERED, name ? name->chars : "unknown");
    }
}

static void collect_interface_types(Compiler* c, ASTNode* node, TypeInfo** list, int* idx) {
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        collect_interface_types(c, node->stmt.left, list, idx);
        collect_interface_types(c, node->stmt.right, list, idx);
        return;
    }
    list[(*idx)++] = build_type_info(c, node);
}

static void collect_delegate_types(Compiler* c, ASTNode* node, TypeInfo** list, int* idx)
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        collect_delegate_types(c, node->stmt.left, list, idx);
        collect_delegate_types(c, node->stmt.right, list, idx);
        return;
    }
    list[(*idx)++] = build_type_info(c, node);
}

int count_type_args(ASTNode* node)
{
    if (node == NULL) return 0;
    if (node->kind == AST_STMT) {
        return count_type_args(node->stmt.left) +
               count_type_args(node->stmt.right);
    }
    return 1;
}

static void fill_type_args(Compiler* c, ASTNode* node, TypeInfo** args, int* index)
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        fill_type_args(c, node->stmt.left, args, index);
        fill_type_args(c, node->stmt.right, args, index);
        return;
    }
    args[(*index)++] = build_type_info(c, node);
}

static void add_interface_if_missing(ClassDef* target_class, ClassDef* iface, TypeInfo* iface_type) {
    if (iface == NULL) return;
    for (int i = 0; i < target_class->interface_count; i++) {
        if (target_class->interfaces[i] == iface) return;
    }
    target_class->interfaces = (ClassDef**)realloc(
        target_class->interfaces, sizeof(ClassDef*) * (target_class->interface_count + 1));
    target_class->interface_types = (TypeInfo**)realloc(
        target_class->interface_types, sizeof(TypeInfo*) * (target_class->interface_count + 1));

    target_class->interfaces[target_class->interface_count] = iface;
    target_class->interface_types[target_class->interface_count] = iface_type;
    target_class->interface_count++;
}

static void collect_all_ancestor_interfaces(ClassDef* target_class, ClassDef* iface, TypeInfo* concrete_iface_type) {
    if (iface == NULL) return;

    TypeEnv env;
    env.count = 0;
    if (iface->type != NULL && concrete_iface_type != NULL) {
        for (int i = 0; i < iface->type->type_arg_count && i < concrete_iface_type->type_arg_count; i++) {
            if (env.count < MAX_TYPE_PARAMS) {
                env.params[env.count] = iface->type->type_args[i]->name;
                env.args[env.count]   = concrete_iface_type->type_args[i];
                env.count++;
            }
        }
    }

    for (int i = 0; i < iface->interface_count; i++) {
        ClassDef* parent_iface = iface->interfaces[i];
        TypeInfo* raw_parent_type = iface->interface_types ? iface->interface_types[i] : NULL;
        TypeInfo* concrete_parent_type = (raw_parent_type && env.count > 0)
                                         ? substitute_type(raw_parent_type, &env)
                                         : raw_parent_type;
        if (parent_iface != NULL) {
            add_interface_if_missing(target_class, parent_iface, concrete_parent_type);
            collect_all_ancestor_interfaces(target_class, parent_iface, concrete_parent_type);
        }
    }
}

TypeInfo* build_type_info(Compiler* c, ASTNode* node)
{
    if (node == NULL) return NULL;

    if (node->kind == AST_CLASS) {
        Symbol* raw_name = node->klass.classname->identifier.name;
        ClassDef* resolved = resolve_class(c, raw_name);
        Symbol* name = resolved ? resolved->name : resolve_name_alias(c, raw_name);
        int arg_count = count_type_args(node->klass.types);

        TypeInfo* t_info = new_type_info(name, arg_count);
        if (resolved) t_info->canonical_id = resolved->canonical_id;
        if (arg_count > 0) {
            int idx = 0;
            fill_type_args(c, node->klass.types, t_info->type_args, &idx);
        }
        return t_info;
    }

    if (node->kind == AST_FUNC_TYPE) {
        TypeInfo* params[16]; int p_cnt = 0;
        TypeInfo* rets[16];   int r_cnt = 0;
        if (node->func_type.params) collect_ret_types_from_ast(c, node->func_type.params, params, &p_cnt);
        if (node->func_type.rets)   collect_ret_types_from_ast(c, node->func_type.rets, rets, &r_cnt);

        return new_func_type_info(p_cnt, params, r_cnt, rets);
    }

    if (node->kind == AST_IDENTIFIER) {
        Symbol* raw_name = node->identifier.name;
        ClassDef* resolved = resolve_class(c, raw_name);
        Symbol* name = resolved ? resolved->name : resolve_name_alias(c, raw_name);
        TypeInfo* t_info = new_type_info(name, 0);
        if (resolved) t_info->canonical_id = resolved->canonical_id;
        return t_info;
    }

    return NULL;
}

static Value get_implicit_default_value(Symbol* type_name)
{
    if (is_integer_type(type_name)) return make_int(0);
    if (is_float_type(type_name)) return make_float(0.0);
    if (is_decimal_type(type_name)) return make_obj((Obj*)new_decimal_from_i64(0));
    if (is_boolean_type(type_name)) return make_bool(false);
    return make_nil();
}

static ObjFunction* create_forwarding_wrapper(Compiler* c, ClassDef* klass, ClassDef* from_class, 
                                              Symbol* member_name, TypeInfo* method_type, ASTNode* node)
{
    Symbol* hidden_name = get_delegate_field_name(from_class);
    int del_field_idx = find_field_index(klass, hidden_name);
    if (del_field_idx == -1) {
        error_compile(node, ERR_DELEGATE_CLASS_NOT_FOUND,
                      from_class->name ? from_class->name->chars : "null",
                      member_name->chars);
        return NULL;
    }

    uint8_t arity = 0;
    if (method_type != NULL) {
        arity = (uint8_t)method_type->param_count;
    } else {
        Value val;
        if (find_method(from_class, member_name, &val) && is_obj_type(val, OBJ_FUNCTION)) {
            arity = ((ObjFunction*)as_obj(val))->arity;
        }
    }

    Chunk* chunk = (Chunk*)malloc(sizeof(Chunk));
    init_chunk(chunk);

    write_chunk(chunk, make_inst(OP_GET_LOCAL, 0));
    write_chunk(chunk, make_inst(OP_GET_FIELD, (uint32_t)del_field_idx));

    for (uint8_t i = 1; i <= arity; i++) {
        write_chunk(chunk, make_inst(OP_GET_LOCAL, (uint32_t)i));
    }

    int vtable_idx = get_vtable_index(from_class, member_name);
    write_chunk(chunk, make_virtual_call_inst(arity, (uint16_t)vtable_idx));

    int ret_count = 1;
    if (method_type != NULL && method_type->type_arg_count > method_type->param_count) {
        ret_count = method_type->type_arg_count - method_type->param_count;
    }
    write_chunk(chunk, make_inst(OP_RETURN, (uint32_t)ret_count));

    ObjFunction* wrapper = new_function(chunk, arity);
    wrapper->upvalue_count = 0;
    wrapper->upvalues = NULL;
    return wrapper;
}

static ObjFunction* create_default_init_function(Compiler* c, ClassDef* klass)
{
    Chunk* chunk = (Chunk*)malloc(sizeof(Chunk));
    init_chunk(chunk);

    if (klass->superclass != NULL) {
        int vtable_idx = get_vtable_index(klass->superclass, sym_init);
        if (vtable_idx != -1) {
            write_chunk(chunk, make_inst(OP_GET_LOCAL, 0));
            Symbol* super_cid = klass->superclass->canonical_id ? klass->superclass->canonical_id : klass->superclass->name;
            ObjCallSite* cs = new_call_site(klass->superclass->name, super_cid, (uint16_t)vtable_idx);
            uint32_t cs_const = add_constant(chunk, make_obj((Obj*)cs));
            write_chunk(chunk, make_super_call_inst(0, (uint16_t)cs_const));
            write_chunk(chunk, make_inst(OP_POP, 0));
        }
    }

    write_chunk(chunk, make_inst(OP_GET_LOCAL, 0));
    write_chunk(chunk, make_inst(OP_RETURN, 1));

    ObjFunction* fn = new_function(chunk, 0);
    fn->upvalue_count = 0;
    fn->upvalues = NULL;
    return fn;
}

static ObjFunction* create_default_destroy_function(Compiler* c, ClassDef* klass)
{
    Chunk* chunk = (Chunk*)malloc(sizeof(Chunk));
    init_chunk(chunk);

    if (klass->superclass != NULL) {
        int vtable_idx = get_vtable_index(klass->superclass, sym_destroy);
        if (vtable_idx != -1) {
            write_chunk(chunk, make_inst(OP_GET_LOCAL, 0));
            Symbol* super_cid = klass->superclass->canonical_id ? klass->superclass->canonical_id : klass->superclass->name;
            ObjCallSite* cs = new_call_site(klass->superclass->name, super_cid, (uint16_t)vtable_idx);
            uint32_t cs_const = add_constant(chunk, make_obj((Obj*)cs));
            write_chunk(chunk, make_super_call_inst(0, (uint16_t)cs_const));
            write_chunk(chunk, make_inst(OP_POP, 0));
        }
    }

    write_chunk(chunk, make_inst(OP_RETURN, 0));

    ObjFunction* fn = new_function(chunk, 0);
    fn->upvalue_count = 0;
    fn->upvalues = NULL;
    return fn;
}

static void reserve_class_vtable_slots(Compiler* c, ClassDef* klass, ASTNode* node)
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        reserve_class_vtable_slots(c, klass, node->stmt.left);
        reserve_class_vtable_slots(c, klass, node->stmt.right);
        return;
    }

    if (node->kind == AST_SEND) {
        ASTNode* receiver = node->send.receiver;
        ASTNode* args = node->send.args;
        Symbol* target_name = NULL;
        bool is_static = false;
        if (receiver->kind == AST_IDENTIFIER) target_name = receiver->identifier.name;
        else if (receiver->kind == AST_FIELD_DECL || receiver->kind == AST_VAR_DECL) {
            target_name = receiver->var_decl.identifier->identifier.name;
            is_static = receiver->var_decl.is_static;
        }
        if (!is_static && target_name && args && args->kind == AST_BLOCK) {
            target_name = resolve_name_alias(c, target_name); // ★ 追加
            add_or_override_vtable_slot(klass, target_name, make_nil());
        }
        return;
    }

    if (node->kind == AST_FIELD_DECL) {
        if (node->field_decl.is_static) return;
        Symbol* member_name = resolve_name_alias(c, node->field_decl.identifier->identifier.name); // ★ 変更
        TypeInfo* member_type = build_type_info(c, node->field_decl.type);
        if (member_type && member_type->name == sym_Function) {
            if (node->field_decl.default_data && node->field_decl.default_data->kind == AST_SEND) {
                ASTNode* send_node = node->field_decl.default_data;
                if (send_node->send.args && send_node->send.args->kind == AST_BLOCK) {
                    add_or_override_vtable_slot(klass, member_name, make_nil());
                }
            } else if (node->field_decl.from_class != NULL) {
                add_or_override_vtable_slot(klass, member_name, make_nil());
            }
        }
    }
}

static TypeInfo* build_method_type_with_params(Compiler* c, ASTNode* block_node, ASTNode* type_params_node)
{
    Symbol* tparams[MAX_TYPE_PARAMS];
    int tp_count = 0;
    if (type_params_node != NULL) {
        ASTNode* tp_nodes[MAX_TYPE_PARAMS];
        collect_identifiers(type_params_node, tp_nodes, &tp_count);
        for (int i = 0; i < tp_count; i++) {
            tparams[i] = tp_nodes[i]->identifier.name;
        }
    }

    int prev_tp_count = c->type_param_count;
    for (int i = 0; i < tp_count && c->type_param_count < MAX_TYPE_PARAMS; i++) {
        c->type_params[c->type_param_count++] = tparams[i];
    }

    TypeInfo* fn_type = build_function_type_from_block(c, block_node);
    c->type_param_count = prev_tp_count;

    fn_type->func_type_param_count = tp_count;
    for (int i = 0; i < tp_count; i++) {
        fn_type->func_type_params[i] = tparams[i];
    }
    return fn_type;
}

static void compile_class_members(Compiler* c, ClassDef* klass, ASTNode* node)
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        compile_class_members(c, klass, node->stmt.left);
        compile_class_members(c, klass, node->stmt.right);
        return;
    }

    if (node->kind == AST_FIELD_DECL) {
        Symbol* member_name = resolve_name_alias(c, node->field_decl.identifier->identifier.name);
        TypeInfo*  member_type = build_type_info(c, node->field_decl.type);
        ASTNode*   from_node   = node->field_decl.from_class;
        bool       is_static   = node->field_decl.is_static;

        if (member_type != NULL && member_type->name == sym_Function &&
            node->field_decl.type->kind != AST_FUNC_TYPE &&
            node->field_decl.default_data == NULL &&
            from_node == NULL) {
            
            error_compile(node, ERR_FUNCTION_REQUIRES_SIGNATURE, member_name->chars);
        }

        ClassDef* from_class = NULL;
        if (from_node != NULL) {
            Symbol* from_name = get_class_name_from_node(from_node);
            from_class = resolve_class(c, from_name);
            if (from_class == NULL) {
                error_compile(node, ERR_DELEGATE_CLASS_NOT_FOUND,
                        from_name ? from_name->chars : "null", member_name->chars );
            }

            if (from_class && from_class->state != CLASS_STATE_COMPILED) {
                ASTNode* from_ast = find_class_ast(c, from_class);
                if (from_ast != NULL) {
                    compile_foreign_class_ast(c, from_ast);
                }
            }
        }

        bool is_function = (member_type != NULL && member_type->name != NULL &&
                            member_type->name == sym_Function);
        
        if (is_function) {
            if (klass->is_interface) {
                add_or_override_vtable_slot(klass, member_name, make_nil());
                return;
            }
            if (node->field_decl.default_data != NULL &&
                node->field_decl.default_data->kind == AST_SEND) {
                ASTNode* send_node = node->field_decl.default_data;
                if (send_node->send.args && send_node->send.args->kind == AST_BLOCK) {
                    c->current_class = klass;
                    c->is_method = true;
                    c->is_static_method = is_static;
                    ObjFunction* method_fn = compile_block(c, send_node->send.args);
                    c->current_class = NULL;
                    c->is_method = false;
                    c->is_static_method = false;
    
                    if (is_static) {
                        add_static_method(klass, member_name, make_obj((Obj*)method_fn));
                        add_method_type(klass, member_name, build_function_type_from_block(c, send_node->send.args));
                        return;
                    }

                    add_method(klass, member_name, make_obj((Obj*)method_fn));
                    add_method_type(klass, member_name, build_function_type_from_block(c, send_node->send.args));
                    if (from_class != NULL) {
                        add_method_from(klass, member_name, from_class);
                    }
                    add_or_override_vtable_slot(klass, member_name, make_obj((Obj*)method_fn));
                    return;
                }
            }

            if (from_class != NULL) {
                Value method_val;
                if (find_method(from_class, member_name, &method_val)) {
                    TypeInfo* m_type = find_method_type(from_class, member_name);
                    ObjFunction* wrapper = create_forwarding_wrapper(c, klass, from_class, member_name, m_type, node);
                    if (wrapper != NULL) {
                        add_method(klass, member_name, make_obj((Obj*)wrapper));
                        if (m_type != NULL) {
                            add_method_type(klass, member_name, m_type);
                        }
                        add_method_from(klass, member_name, from_class);
                        add_or_override_vtable_slot(klass, member_name, make_obj((Obj*)wrapper));
                    }
                    return;
                } else {
                    error_compile(node, ERR_DELEGATE_METHOD_NOT_FOUND, 
                            member_name->chars, from_class->name->chars);
                }
            } else {
                error_compile(node, ERR_METHOD_NO_IMPL, member_name->chars);
            }
        }

        FieldInfo f_info = new_field_info(member_name, member_type, from_class, is_static);
        Value init_val = make_nil();
        bool has_list_literal = false;

        if (node->field_decl.default_data != NULL) {
            if (node->field_decl.default_data->kind == AST_LITERAL) {
                TypeInfo* actual_type = NULL;
                init_val = parse_ast_literal_with_expected(node->field_decl.default_data, member_type, &actual_type);
                
                if (!is_assignable(c, member_type, actual_type)) {
                    error_compile(node, ERR_TYPE_MISMATCH,
                                  member_type ? member_type->name->chars : "unknown",
                                  actual_type ? actual_type->name->chars : "nil");
                }
            } else if (node->field_decl.default_data->kind == AST_LIST_LITERAL) {
                if (!is_static) error_compile(node, ERR_FIELD_INIT_MUST_BE_LITERAL, member_name->chars);
                init_val = make_nil();
                has_list_literal = true;
            } 
            else {
                error_compile(node, ERR_FIELD_INIT_MUST_BE_LITERAL, member_name->chars);
                init_val = get_implicit_default_value(member_type ? member_type->name : NULL);
            }
        } else {
            init_val = get_implicit_default_value(member_type ? member_type->name : NULL);
        }

        if (is_static) {
            int static_idx = find_static_field_index(klass, member_name);
            if (static_idx != -1) {
                klass->static_default_values[static_idx] = init_val;
            } else {
                add_static_field(klass, f_info, init_val);
                static_idx = find_static_field_index(klass, member_name);
            }

            if (has_list_literal) {
                uint32_t class_const_idx = add_constant(c->chunk, make_obj((Obj*)klass));
                emit_inst(c, OP_CONSTANT, class_const_idx);

                TypeInfo* actual_type = compile_expression(c, node->field_decl.default_data);
                if (!is_assignable(c, member_type, actual_type)) {
                    error_compile(node->field_decl.default_data, ERR_TYPE_MISMATCH,
                                  member_type ? member_type->name->chars : "unknown",
                                  actual_type ? actual_type->name->chars : "nil");
                }

                emit_inst(c, OP_SET_STATIC, (uint32_t)static_idx);
                emit_inst(c, OP_POP, 0);
            }
        } else {
            int field_idx = find_field_index(klass, member_name);
            if (field_idx != -1) {
                klass->default_values[field_idx] = init_val;
            } else {
                add_field(klass, f_info, init_val);
            }
        }
    }

    if (node->kind == AST_SEND) {
        Symbol* msg_sym = node->send.message->identifier.name;
        if (msg_sym != sym_assign) return;

        ASTNode* receiver = node->send.receiver;
        ASTNode* args = node->send.args;
    
        Symbol* target_name = NULL;
        ASTNode* type_node   = NULL;
        ASTNode* from_node   = NULL;
        ASTNode* type_params_node = NULL;
        bool is_static       = false;

        if (receiver->kind == AST_FIELD_DECL) {
            target_name = receiver->var_decl.identifier->identifier.name;
            type_node   = receiver->var_decl.type;
            from_node   = receiver->field_decl.from_class;
            is_static   = receiver->var_decl.is_static;
        } else if (receiver->kind == AST_VAR_DECL) {
            target_name      = receiver->var_decl.identifier->identifier.name;
            type_node        = receiver->var_decl.type;
            type_params_node = receiver->var_decl.type_params;
            is_static        = receiver->var_decl.is_static;
        } else if (receiver->kind == AST_IDENTIFIER) {
            target_name = receiver->identifier.name;
        }
        
        if (target_name == NULL) return;
        target_name = resolve_name_alias(c, target_name);
        
        ClassDef* from_class = NULL;
        if (from_node != NULL) {
            Symbol* from_name = get_class_name_from_node(from_node);
            from_class = resolve_class(c, from_name);
            if (from_class == NULL) {
                error_compile(node, ERR_DELEGATE_CLASS_NOT_FOUND,
                        from_name ? from_name->chars : "null", target_name->chars );
            }

            if (from_class && from_class->state != CLASS_STATE_COMPILED) {
                ASTNode* from_ast = find_class_ast(c, from_class);
                if (from_ast != NULL) {
                    compile_foreign_class_ast(c, from_ast);
                }
            }
        }

        if (args && args->kind == AST_BLOCK) {
            add_method_type(klass, target_name, build_method_type_with_params(c, args, type_params_node));

            if (args->block.body != NULL || !is_builtin(klass->name)) {
                Symbol* tparams[MAX_TYPE_PARAMS];
                int tp_count = 0;
                if (type_params_node != NULL) {
                    ASTNode* tp_nodes[MAX_TYPE_PARAMS];
                    collect_identifiers(type_params_node, tp_nodes, &tp_count);
                    for (int i = 0; i < tp_count; i++) {
                        tparams[i] = tp_nodes[i]->identifier.name;
                    }
                }

                c->current_class = klass;
                c->is_method = true;
                c->is_static_method = is_static;
                ObjFunction* method_fn = compile_block_with_type_params(c, args, tparams, tp_count);
                c->current_class = NULL;
                c->is_method = false;
                c->is_static_method = false;
                
                if (is_static) {
                    add_static_method(klass, target_name, make_obj((Obj*)method_fn));
                    return;
                }

                add_method(klass, target_name, make_obj((Obj*)method_fn));
                if (from_class != NULL) {
                    add_method_from(klass, target_name, from_class);
                }
                add_or_override_vtable_slot(klass, target_name, make_obj((Obj*)method_fn));
            } else {
                if (!is_static) {
                    add_or_override_vtable_slot(klass, target_name, make_nil());
                }
            }
            return;
        }
    
        TypeInfo* t_info = build_type_info(c, type_node);
        FieldInfo f_info = new_field_info(target_name, t_info, from_class, is_static);
        bool has_list_literal = false;
    
        Value init_val = make_nil();
        if (args != NULL) {
            if (args->kind == AST_LITERAL) {
                TypeInfo* actual_type = NULL;
                init_val = parse_ast_literal_with_expected(args, t_info, &actual_type);

                if (!is_assignable(c, t_info, actual_type)) {
                    error_compile(node, ERR_TYPE_MISMATCH,
                                  t_info ? t_info->name->chars : "unknown",
                                  actual_type ? actual_type->name->chars : "nil");
                }
            } else if (args->kind == AST_LIST_LITERAL){
                if (!is_static) {
                    error_compile(node, ERR_FIELD_INIT_MUST_BE_LITERAL, target_name->chars);
                }
                init_val = make_nil();
                has_list_literal = true;
            } else {
                error_compile(node, ERR_FIELD_INIT_MUST_BE_LITERAL, target_name->chars);
                init_val = get_implicit_default_value(t_info ? t_info->name : NULL);
            }
        } else {
            init_val = get_implicit_default_value(t_info ? t_info->name : NULL);
        }
    
        if (is_static) {
            int static_idx = find_static_field_index(klass, target_name);
            if (static_idx != -1) {
                klass->static_default_values[static_idx] = init_val;
            } else {
                add_static_field(klass, f_info, init_val);
                static_idx = find_static_field_index(klass, target_name);
            }

            if (has_list_literal) {
                uint32_t class_const_idx = add_constant(c->chunk, make_obj((Obj*)klass));
                emit_inst(c, OP_CONSTANT, class_const_idx);

                TypeInfo* actual_type = compile_expression(c, args);
                if (!is_assignable(c, t_info, actual_type)) {
                    error_compile(args, ERR_TYPE_MISMATCH,
                                  t_info ? t_info->name->chars : "unknown",
                                  actual_type ? actual_type->name->chars : "nil");
                }

                emit_inst(c, OP_SET_STATIC, (uint32_t)static_idx);
                emit_inst(c, OP_POP, 0);
            }
        } else {
            int field_idx = find_field_index(klass, target_name);
            if (field_idx != -1) {
                klass->default_values[field_idx] = init_val;
            } else {
                add_field(klass, f_info, init_val);
            }
        }
        return;
    }
}

void compile_enum_def(Compiler* c, ASTNode* node)
{
    if (node == NULL || node->kind != AST_ENUM_DEF) return;

    ASTNode* class_node = node->enum_def.name;
    Symbol* enum_name = class_node->klass.classname->identifier.name;

    const char* src_file = node->loc.filename ? node->loc.filename : c->filename;
    bool is_bi_class = is_builtin(enum_name) || is_builtin_source_file(src_file);
    char cid_buf[PATH_MAX];
    make_canonical_id(c->project_dir, src_file, enum_name->chars, is_bi_class, cid_buf, sizeof(cid_buf));
    Symbol* cid_sym = intern_cstr(cid_buf);

    ClassDef* existing = find_in_global_registry(c, cid_sym);
    if (existing != NULL) {
        register_class_binding(c, enum_name, cid_sym, existing);
        return;
    }

    TypeInfo* enum_type = build_type_info(c, class_node);
    ClassDef* klass = new_class(enum_name, enum_type, NULL, NULL, 0);
    klass->canonical_id   = cid_sym;
    if (klass->type != NULL) klass->type->canonical_id = cid_sym;
    klass->is_enum        = true;
    klass->is_native_enum = node->enum_def.is_native;
    klass->state          = CLASS_STATE_COMPILED;

    if (c->defined_class == NULL) {
        c->defined_class = new_table(16);
    }
    table_set(c->defined_class, cid_sym, make_obj((Obj*)klass));
    register_class_binding(c, enum_name, cid_sym, klass);

    // 各メンバを static フィールドとして登録（型は EnumName 自身）
    for (int i = 0; i < node->enum_def.member_count; i++) {
        EnumMember* m = &node->enum_def.members[i];
        TypeInfo* member_type = new_type_info(enum_name, 0);
        member_type->canonical_id = cid_sym;

        FieldInfo f_info = new_field_info(m->name, member_type, NULL, true);
        Value init_val = node->enum_def.is_native ? make_int(0) : make_int(m->value);
        add_static_field(klass, f_info, init_val);
    }

    if (had_compile_error) return;

    // native enum は VM 側で C ネイティブ関数が静的フィールドに値を注入するためグローバルへ登録
    if (klass->is_native_enum && !is_bi_class) {
        uint32_t class_const_idx = add_constant(c->chunk, make_obj((Obj*)klass));
        uint32_t name_sym_idx    = add_constant(c->chunk, make_obj((Obj*)cid_sym));
        emit_inst(c, OP_CONSTANT, class_const_idx);
        emit_inst(c, OP_SET_GLOBAL, name_sym_idx);
        emit_inst(c, OP_POP, 0);
    }

    // .bcd キャッシュ書き出し（import / jpenc -d 対応）
    char target_cache_dir[1024];
    get_dir_from_filename(src_file, target_cache_dir, sizeof(target_cache_dir));
    bool is_building_lib = (strstr(target_cache_dir, "lib") != NULL);

    if (!is_bi_class || is_building_lib) {
        const char* fn_only = src_file ? strrchr(src_file, '/') : NULL;
        fn_only = fn_only ? fn_only + 1 : (src_file ? src_file : "unknown.cd");
        write_class_bcd(target_cache_dir, klass, fn_only);
    }
}

void declare_class_skeleton(Compiler* c, ASTNode* node)
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        declare_class_skeleton(c, node->stmt.left);
        declare_class_skeleton(c, node->stmt.right);
        return;
    }

    if (node->kind == AST_ENUM_DEF) {compile_enum_def(c, node); return; }

    if (node->kind != AST_CLASS_DEF) return;

    ASTNode* class_node = node->class_def.klass;
    Symbol* class_name = class_node->klass.classname->identifier.name;

    const char* src_file = node->loc.filename ? node->loc.filename : c->filename;
    bool is_bi_class = is_builtin(class_name) || is_builtin_source_file(src_file);
    char cid_buf[PATH_MAX];
    make_canonical_id(c->project_dir, src_file, class_name->chars, is_bi_class, cid_buf, sizeof(cid_buf));
    Symbol* cid_sym = intern_cstr(cid_buf);

    // すでに同じ戸籍IDがグローバル台帳にあれば、ローカルバインディングだけ張って戻る
    ClassDef* existing = find_in_global_registry(c, cid_sym);
    if (existing != NULL) {
        register_class_binding(c, class_name, cid_sym, existing);
        return;
    }

    TypeInfo* class_type = build_type_info(c, class_node);

    ClassDef* klass = new_class(class_name, class_type, NULL, NULL, 0);
    klass->canonical_id = cid_sym;
    if (klass->type != NULL) klass->type->canonical_id = cid_sym;
    klass->is_interface = node->class_def.is_interface;

    if (c->defined_class == NULL) {
        c->defined_class = new_table(16);
    }
    table_set(c->defined_class, cid_sym, make_obj((Obj*)klass));
    register_class_binding(c, class_name, cid_sym, klass);
}

void resolve_class_skeleton_relations(Compiler* c, ASTNode* node)
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        resolve_class_skeleton_relations(c, node->stmt.left);
        resolve_class_skeleton_relations(c, node->stmt.right);
        return;
    }

    if (node->kind != AST_CLASS_DEF) return;

    ASTNode* class_node = node->class_def.klass;
    Symbol* class_name = class_node->klass.classname->identifier.name;
    ClassDef* klass = resolve_class(c, class_name);
    if (klass == NULL) return;

    if (klass->is_interface) {
        klass->superclass = NULL;
        klass->superclass_type = NULL;

        if (node->class_def.super_class != NULL) {
            int iface_count = count_interfaces(node->class_def.super_class);
            if (iface_count > 0) {
                klass->interfaces = (ClassDef**)malloc(sizeof(ClassDef*) * iface_count);
                klass->interface_types = (TypeInfo**)malloc(sizeof(TypeInfo*) * iface_count);

                int idx = 0;
                collect_interfaces(c, node->class_def.super_class, klass->interfaces, &idx);
                klass->interface_count = idx;

                int type_idx = 0;
                collect_interface_types(c, node->class_def.super_class, klass->interface_types, &type_idx);
            }
        }
        return;
    }

    // 1. スーパークラス (based) の接続
    Symbol* super_name = NULL;
    if (node->class_def.super_class != NULL) {
        super_name = get_class_name_from_node(node->class_def.super_class);
    }

    if (super_name != NULL) {
        klass->superclass = resolve_class(c, super_name);
        klass->superclass_type = build_type_info(c, node->class_def.super_class);
    } else if (klass->name != sym_Object) {
        klass->superclass = resolve_class(c, sym_Object);
        klass->superclass_type = new_type_info(sym_Object, 0);
    }

    // 2. 委譲元 (from) の接続
    int delegate_count = count_classes(node->class_def.from_classes);
    if (delegate_count > 0) {
        klass->delegates = (ClassDef**)malloc(sizeof(ClassDef*) * delegate_count);
        klass->delegate_types = (TypeInfo**)malloc(sizeof(TypeInfo*) * delegate_count);

        int idx = 0;
        collect_delegate_classes(c, node->class_def.from_classes, klass->delegates, &idx);
        klass->delegate_count = idx;

        int type_idx = 0;
        collect_delegate_types(c, node->class_def.from_classes, klass->delegate_types, &type_idx);
    }

    // 3. インターフェース
    if (node->class_def.interfaces != NULL) {
        int iface_count = count_interfaces(node->class_def.interfaces);
        if (iface_count > 0) {
            klass->interfaces = (ClassDef**)malloc(sizeof(ClassDef*) * iface_count);
            klass->interface_types = (TypeInfo**)malloc(sizeof(TypeInfo*) * iface_count);

            int idx = 0;
            collect_interfaces(c, node->class_def.interfaces, klass->interfaces, &idx);
            klass->interface_count = idx;

            int type_idx = 0;
            collect_interface_types(c, node->class_def.interfaces, klass->interface_types, &type_idx);
        }
    }
}

static void declare_class_member_signatures(Compiler* c, ClassDef* klass, ASTNode* node)
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        declare_class_member_signatures(c, klass, node->stmt.left);
        declare_class_member_signatures(c, klass, node->stmt.right);
        return;
    }

    if (node->kind == AST_SEND) {
        ASTNode* receiver = node->send.receiver;
        ASTNode* args = node->send.args;
        Symbol* target_name = NULL;
        ASTNode* type_node = NULL;
        ASTNode* type_params_node = NULL;
        bool is_static = false;

        if (receiver->kind == AST_IDENTIFIER) target_name = receiver->identifier.name;
        else if (receiver->kind == AST_FIELD_DECL) {
            target_name = receiver->var_decl.identifier->identifier.name;
            type_node   = receiver->var_decl.type;
            is_static   = receiver->var_decl.is_static;
        } else if (receiver->kind == AST_VAR_DECL) {
            target_name      = receiver->var_decl.identifier->identifier.name;
            type_node        = receiver->var_decl.type;
            type_params_node = receiver->var_decl.type_params;
            is_static        = receiver->var_decl.is_static;
        }
        if (target_name) target_name = resolve_name_alias(c, target_name);

        // メソッドの場合
        if (target_name && args && args->kind == AST_BLOCK) {
            add_method_type(klass, target_name, build_method_type_with_params(c, args, type_params_node));
            if (is_static) {
                add_static_method(klass, target_name, make_nil());
            }
            return;
        }

        // フィールド初期化代入の登録
        if (target_name && type_node) {
            TypeInfo* f_type = build_type_info(c, type_node);
            FieldInfo f_info = new_field_info(target_name, f_type, NULL, is_static);
            if (is_static) {
                if (find_static_field_index(klass, target_name) == -1) {
                    add_static_field(klass, f_info, make_nil());
                }
            } else {
                if (find_field_index(klass, target_name) == -1) {
                    add_field(klass, f_info, make_nil());
                }
            }
        }
        return;
    }

    if (node->kind == AST_FIELD_DECL) {
        Symbol* member_name = resolve_name_alias(c, node->field_decl.identifier->identifier.name);
        TypeInfo* member_type = build_type_info(c, node->field_decl.type);
        bool is_static = node->field_decl.is_static;

        if (klass->is_interface) {
            if (member_type == NULL || member_type->name != sym_Function) {
                error_compile(node, ERR_INTERFACE_CANNOT_HAVE_FIELDS, klass->name->chars, member_name->chars);
                return;
            }
            add_method_type(klass, member_name, member_type);
            add_or_override_vtable_slot(klass, member_name, make_nil());
            return;
        }

        if (member_type && member_type->name == sym_Function) {
            // 関数フィールドのシグネチャ登録
            if (node->field_decl.default_data && node->field_decl.default_data->kind == AST_SEND) {
                ASTNode* send_node = node->field_decl.default_data;
                if (send_node->send.args && send_node->send.args->kind == AST_BLOCK) {
                    add_method_type(klass, member_name, build_function_type_from_block(c, send_node->send.args));
                    if (is_static) {
                        add_static_method(klass, member_name, make_nil());
                    }   
                }
            }
            return;
        }

        // 通常フィールドの登録
        FieldInfo f_info = new_field_info(member_name, member_type, NULL, is_static);
        if (is_static) {
            if (find_static_field_index(klass, member_name) == -1) {
                add_static_field(klass, f_info, make_nil());
            }
        } else {
            if (find_field_index(klass, member_name) == -1) {
                add_field(klass, f_info, make_nil());
            }
        }
    }
}

void declare_class_signatures(Compiler* c, ASTNode* node)
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        declare_class_signatures(c, node->stmt.left);
        declare_class_signatures(c, node->stmt.right);
        return;
    }

    if (node->kind != AST_CLASS_DEF) return;

    ASTNode* class_node = node->class_def.klass;
    Symbol* class_name = class_node->klass.classname->identifier.name;
    ClassDef* klass = resolve_class(c, class_name);
    if (klass == NULL) return;

    // すでに第3パス完了済み（vtable構築済み）ならスキップ
    if (klass->vtable_count > 0) return;

    // 1. 親クラスがまだ第3パス未完了なら先に実行してレイアウトを確定させる
    if (klass->superclass != NULL && klass->superclass->vtable_count == 0) {
        ASTNode* super_ast = find_class_ast(c, klass->superclass);
        if (super_ast != NULL) {
            declare_class_signatures(c, super_ast);
        }
    }

    // 2. インターフェース・委譲元も第3パス未完了なら先に確定させる
    for (int i = 0; i < klass->interface_count; i++) {
        ClassDef* iface = klass->interfaces[i];
        if (iface != NULL && iface->vtable_count == 0) {
            ASTNode* iface_ast = find_class_ast(c, iface);
            if (iface_ast != NULL) declare_class_signatures(c, iface_ast);
        }
    }
    for (int i = 0; i < klass->delegate_count; i++) {
        ClassDef* del_klass = klass->delegates[i];
        if (del_klass != NULL && del_klass->vtable_count == 0) {
            ASTNode* del_ast = find_class_ast(c, del_klass);
            if (del_ast != NULL) declare_class_signatures(c, del_ast);
        }
    }

    // 3. 親クラスのフィールドを先頭スロットに引き継ぐ
    if (klass->superclass != NULL) {
        for (int i = 0; i < klass->superclass->field_count; i++) {
            Symbol* s_fname = klass->superclass->field_infos[i].name;
            if (find_field_index(klass, s_fname) == -1) {
                add_field(klass, klass->superclass->field_infos[i], klass->superclass->default_values[i]);
            }
        }
    }

    // 4. 親クラスの vtable スロットを引き継ぐ
    if (!klass->is_interface) {
        init_class_vtable_from_super(klass);
    }

    // 5. 委譲インスタンス用の隠しフィールドを確保
    for (int i = 0; i < klass->delegate_count; i++) {
        ClassDef* del_klass = klass->delegates[i];
        if (del_klass == NULL) continue;
        Symbol* hidden_name = get_delegate_field_name(del_klass);
        if (find_field_index(klass, hidden_name) == -1) {
            TypeInfo* del_type = (klass->delegate_types && klass->delegate_types[i]) 
                ? klass->delegate_types[i] 
                : new_type_info(del_klass->name, 0);
            FieldInfo f_info = {
                .name = hidden_name,
                .type = del_type,
                .from_class = del_klass,
                .is_static = false,
                .is_delegate_instance = true
            };
            add_field(klass, f_info, make_nil());
        }
    }

    // 6. 自クラスの vtable スロットを予約
    reserve_class_vtable_slots(c, klass, node->class_def.members);

    // 7. 自クラスのシグネチャとフィールド枠を登録
    ClassDef* enclosing_class = c->current_class;
    c->current_class = klass;

    declare_class_member_signatures(c, klass, node->class_def.members);

    c->current_class = enclosing_class;

    // 8. インターフェースの親インターフェースからのシグネチャ＆vtable引き継ぎ
    if (klass->is_interface && klass->interface_count > 0) {
        for (int i = 0; i < klass->interface_count; i++) {
            ClassDef* parent_iface = klass->interfaces[i];
            if (parent_iface == NULL) continue;

            for (int m = 0; m < parent_iface->vtable_count; m++) {
                Symbol* mname = parent_iface->vtable_names[m];
                TypeInfo* mtype = find_method_type(parent_iface, mname);
                if (find_method_type(klass, mname) == NULL) {
                    add_method_type(klass, mname, mtype);
                    add_or_override_vtable_slot(klass, mname, make_nil());
                }
            }
        }
    }
}

void compile_class_body(Compiler* c, ASTNode* node)
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        compile_class_body(c, node->stmt.left);
        compile_class_body(c, node->stmt.right);
        return;
    }

    if (node->kind != AST_CLASS_DEF) return;
    ASTNode* class_node = node->class_def.klass;
    Symbol* class_name = class_node->klass.classname->identifier.name;

    ClassDef* klass = resolve_class(c, class_name);
    if (klass == NULL) {
        error_compile(node, ERR_CLASS_NOT_REGISTERED, class_name->chars);
        return;
    }

    if (klass->state == CLASS_STATE_COMPILED) return;
    if (klass->state == CLASS_STATE_COMPILING) {
        error_compile(node, ERR_CYCLIC_INHERITANCE, class_name->chars);
        return;
    }

    klass->state = CLASS_STATE_COMPILING;

    if (klass->superclass != NULL && klass->superclass->state != CLASS_STATE_COMPILED) {
        ASTNode* super_ast = find_class_ast(c, klass->superclass);
        if (super_ast != NULL) {
            compile_foreign_class_ast(c, super_ast);
        }
    }

    for (int i = 0; i < klass->interface_count; i++) {
        ClassDef* iface = klass->interfaces[i];
        if (iface == NULL) continue;
        if (iface->state != CLASS_STATE_COMPILED) {
            ASTNode* iface_ast = find_class_ast(c, iface);
            if (iface_ast != NULL) {
                compile_foreign_class_ast(c, iface_ast);
            }
        }
    }

    if (klass->superclass != NULL && klass->superclass->interface_count > 0) {
        ClassDef* super = klass->superclass;
        for (int i = 0; i < super->interface_count; i++) {
            ClassDef* parent_iface = super->interfaces[i];
            TypeInfo* parent_iface_type = super->interface_types ? super->interface_types[i] : NULL;
            if (parent_iface == NULL) continue;

            bool already_has = false;
            for (int j = 0; j < klass->interface_count; j++) {
                if (klass->interfaces[j] == parent_iface) {
                    already_has = true;
                    break;
                }
            }

            if (!already_has) {
                klass->interfaces = (ClassDef**)realloc(
                    klass->interfaces, sizeof(ClassDef*) * (klass->interface_count + 1));
                klass->interface_types = (TypeInfo**)realloc(
                    klass->interface_types, sizeof(TypeInfo*) * (klass->interface_count + 1));

                klass->interfaces[klass->interface_count] = parent_iface;
                klass->interface_types[klass->interface_count] = parent_iface_type;
                klass->interface_count++;
            }
        }
    }

    if (klass->superclass != NULL) {
        for (int i = 0; i < klass->superclass->field_count; i++) {
            Symbol* s_fname = klass->superclass->field_infos[i].name;
            int f_idx = find_field_index(klass, s_fname);
            if (f_idx != -1) {
                klass->default_values[f_idx] = klass->superclass->default_values[i];
            } else {
                add_field(klass, klass->superclass->field_infos[i], klass->superclass->default_values[i]);
            }
        }
    }

    if (!klass->is_interface) {
        if (klass->vtable_count == 0) {
            init_class_vtable_from_super(klass);
        } else if (klass->superclass != NULL) {
            for (int i = 0; i < klass->superclass->vtable_count && i < klass->vtable_count; i++) {
                klass->vtable[i] = klass->superclass->vtable[i];
            }
        }
    }
    
    for (int i = 0; i < klass->delegate_count; i++) {
        ClassDef* del_klass = klass->delegates[i];
        if (del_klass == NULL) continue;
        
        if (del_klass->state != CLASS_STATE_COMPILED) {
            ASTNode* del_ast = find_class_ast(c, del_klass);
            if (del_ast != NULL) {
                compile_foreign_class_ast(c, del_ast);
            }
        }
        
        Symbol* hidden_name = get_delegate_field_name(del_klass);
        if (find_field_index(klass, hidden_name) == -1) {
            TypeInfo* del_type = (klass->delegate_types && klass->delegate_types[i]) 
            ? klass->delegate_types[i] 
            : new_type_info(del_klass->name, 0);
            FieldInfo f_info = {
                .name = hidden_name,
                .type = del_type,
                .from_class = del_klass,
                .is_static = false,
                .is_delegate_instance = true
            };
            add_field(klass, f_info, make_nil());
        }
    }
    reserve_class_vtable_slots(c, klass, node->class_def.members);
    
    ClassDef* enclosing_class = c->current_class;
    c->current_class = klass;

    declare_class_member_signatures(c, klass, node->class_def.members);
    compile_class_members(c, klass, node->class_def.members);

    if (!is_builtin(klass->name) && !klass->is_interface) {
        Value dummy;
        if (!find_method(klass, sym_init, &dummy) && !find_method_type(klass, sym_init)) {
            ObjFunction* def_init = create_default_init_function(c, klass);
            add_method(klass, sym_init, make_obj((Obj*)def_init));
            TypeInfo* rets[1] = { klass->type ? klass->type : new_type_info(klass->name, 0) };
            TypeInfo* init_type = new_func_type_info(0, NULL, 1, rets);
            add_method_type(klass, sym_init, init_type);
            add_or_override_vtable_slot(klass, sym_init, make_obj((Obj*)def_init));
        }
        
        bool has_own_destroy = (klass->methods != NULL && table_get(klass->methods, sym_destroy, &dummy));
        if (!has_own_destroy) {
            if (!find_method(klass, sym_destroy, &dummy) && !find_method_type(klass, sym_destroy)) {
                ObjFunction* def_destroy = create_default_destroy_function(c, klass);
                add_method(klass, sym_destroy, make_obj((Obj*)def_destroy));
                TypeInfo* destroy_type = new_func_type_info(0, NULL, 0, NULL);
                add_method_type(klass, sym_destroy, destroy_type);
                add_or_override_vtable_slot(klass, sym_destroy, make_obj((Obj*)def_destroy));
            }
            klass->has_custom_destroy = (klass->superclass != NULL && klass->superclass->has_custom_destroy);
        } else {
            klass->has_custom_destroy = true;
        }
    } else if (!klass->is_interface) {
        if (klass->name == sym_Object) {
            klass->has_custom_destroy = false;
        } else {
            Value dummy;
            bool own_destroy = (klass->methods != NULL && table_get(klass->methods, sym_destroy, &dummy));
            klass->has_custom_destroy = own_destroy || (klass->superclass != NULL && klass->superclass->has_custom_destroy);
        }
    }

    c->current_class = enclosing_class;

    if (klass->is_interface && klass->interface_count > 0) {
        for (int i = 0; i < klass->interface_count; i++) {
            ClassDef* parent_iface = klass->interfaces[i];
            if (parent_iface == NULL) continue;

            for (int m = 0; m < parent_iface->vtable_count; m++) {
                Symbol* mname = parent_iface->vtable_names[m];
                TypeInfo* mtype = find_method_type(parent_iface, mname);
                if (find_method_type(klass, mname) == NULL) {
                    add_method_type(klass, mname, mtype);
                    add_or_override_vtable_slot(klass, mname, make_nil());
                }
            }
        }
    }

    if (!klass->is_interface && klass->interface_count > 0) {
        int initial_count = klass->interface_count;
        for (int i = 0; i < initial_count; i++) {
            TypeInfo* iface_type = klass->interface_types ? klass->interface_types[i] : NULL;
            collect_all_ancestor_interfaces(klass, klass->interfaces[i], iface_type);
        }
    }

    if (!klass->is_interface && klass->interface_count > 0) {
        for (int i = 0; i < klass->interface_count; i++) {
            ClassDef* iface = klass->interfaces[i];
            if (iface == NULL || iface->method_types == NULL) continue;

            TypeEnv env;
            env.count = 0;
            TypeInfo* impl_iface_type = (klass->interface_types) ? klass->interface_types[i] : NULL;
            if (iface->type != NULL && impl_iface_type != NULL) {
                for (int t = 0; t < iface->type->type_arg_count && t < impl_iface_type->type_arg_count; t++) {
                    if (env.count < MAX_TYPE_PARAMS) {
                        env.params[env.count] = iface->type->type_args[t]->name;
                        env.args[env.count]   = impl_iface_type->type_args[t];
                        env.count++;
                    }
                }
            }

            for (int k = 0; k < iface->method_types->capacity; k++) {
                HashEntry* entry = &iface->method_types->entries[k];
                if (entry->status != OCCUPIED || entry->key == NULL) continue;

                Symbol* req_method_name = entry->key;
                TypeInfo* raw_req_type = (TypeInfo*)as_obj(entry->value);
                TypeInfo* req_type = (env.count > 0) ? substitute_type(raw_req_type, &env) : raw_req_type;

                TypeInfo* actual_type = find_method_type(klass, req_method_name);
                if (actual_type == NULL) {
                    error_compile(node, ERR_INTERFACE_NOT_IMPLEMENTED,
                                  klass->name->chars, req_method_name->chars, iface->name->chars);
                    continue;
                }

                if (!is_assignable(c, req_type, actual_type)) {
                    error_compile(node, ERR_INTERFACE_METHOD_CONFLICT,
                                  req_method_name->chars, iface->name->chars, klass->name->chars);
                }
            }
        }
    }

    klass->state = CLASS_STATE_COMPILED;

    if (had_compile_error) return;

    bool is_bi_class = is_builtin(class_name) || is_builtin_source_file(node->loc.filename);
    if (!is_bi_class) {
        Symbol* global_sym = klass->canonical_id ? klass->canonical_id : class_name;
        uint32_t class_const_idx = add_constant(c->chunk, make_obj((Obj*)klass));
        uint32_t name_sym_idx = add_constant(c->chunk, make_obj((Obj*)global_sym));
        
        emit_inst(c, OP_CONSTANT, class_const_idx);
        emit_inst(c, OP_SET_GLOBAL, name_sym_idx);
        emit_inst(c, OP_POP, 0);
    } 

    // 出力先を「そのファイルがある親ディレクトリ」に決定
    char target_cache_dir[1024];
    get_dir_from_filename(node->loc.filename, target_cache_dir, sizeof(target_cache_dir));

    bool is_building_lib = (strstr(target_cache_dir, "lib") != NULL);

    if (!is_bi_class || is_building_lib) {
        const char* src_file = node->loc.filename;
        const char* fn_only = src_file ? strrchr(src_file, '/') : NULL;
        fn_only = fn_only ? fn_only + 1 : (src_file ? src_file : "unknown.cd");

        write_class_bcd(target_cache_dir, klass, fn_only);
    }
}

void compile_class_def(Compiler* c, ASTNode* node) 
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        compile_class_def(c, node->stmt.left);
        compile_class_def(c, node->stmt.right);
        return;
    }

    if (node->kind == AST_ENUM_DEF) {compile_enum_def(c, node); return; }

    if (node->kind != AST_CLASS_DEF) return;

    ASTNode* class_node = node->class_def.klass;
    Symbol* class_name = class_node->klass.classname->identifier.name;

    const char* src_file = node->loc.filename ? node->loc.filename : c->filename;
    bool is_bi_class = is_builtin(class_name) || is_builtin_source_file(src_file);
    char cid_buf[PATH_MAX];
    make_canonical_id(c->project_dir, src_file, class_name->chars, is_bi_class, cid_buf, sizeof(cid_buf));
    Symbol* cid_sym = intern_cstr(cid_buf);

    ClassDef* existing = find_in_global_registry(c, cid_sym);
    if (existing != NULL && existing->state == CLASS_STATE_COMPILED) {
        register_class_binding(c, class_name, cid_sym, existing);
        return;
    }

    if (existing == NULL) {
        declare_class_skeleton(c, node);
        resolve_class_skeleton_relations(c, node);
        declare_class_signatures(c, node);
    }

    compile_class_body(c, node);
}

void run_file_imports(Compiler* c, ASTNode* node)
{
    if (node == NULL) return;
    if (node->kind == AST_IMPORT) {
        compile_import(c, node);
    } else if (node->kind == AST_STMT) {
        run_file_imports(c, node->stmt.left);
        run_file_imports(c, node->stmt.right);
    }
}

ClassDef* resolve_class_from_file(Compiler* c, const char* file_path)
{
    if (!file_path) return NULL;

    const char* slash = strrchr(file_path, '/');
    const char* base_name = slash ? slash + 1 : file_path;
    char class_name_buf[128];
    strncpy(class_name_buf, base_name, sizeof(class_name_buf) - 1);
    class_name_buf[sizeof(class_name_buf) - 1] = '\0';
    char* dot = strrchr(class_name_buf, '.');
    if (dot) *dot = '\0';
    Symbol* class_sym = intern_cstr(class_name_buf);

    bool is_bi_class = is_builtin(class_sym) || is_builtin_source_file(file_path);
    char cid_buf[PATH_MAX];
    make_canonical_id(c->project_dir, file_path, class_sym->chars, is_bi_class, cid_buf, sizeof(cid_buf));
    Symbol* cid_sym = intern_cstr(cid_buf);

    // 1. すでにグローバル台帳にロード済みなら即返却
    ClassDef* already = find_in_global_registry(c, cid_sym);
    if (already != NULL) {
        return already;
    }

    char file_dir[PATH_MAX];
    get_dir_from_filename(file_path, file_dir, sizeof(file_dir));

    // 2. .bcd キャッシュチェック
    char bcd_path[PATH_MAX];
    get_cache_filepath(file_dir, class_sym->chars, "bcd", bcd_path, sizeof(bcd_path));
    if (is_cache_fresh(bcd_path, file_dir)) {
        ClassDef* loaded = load_class_type_from_bcd(c, bcd_path);
        if (loaded != NULL) {
            loaded->canonical_id = cid_sym;
            if (c->defined_class == NULL) c->defined_class = new_table(16);
            table_set(c->defined_class, cid_sym, make_obj((Obj*)loaded));
            return loaded;
        }
    }

    // 3. キャッシュが無ければソースをパースしてファイル専用スコープでコンパイル
    ASTNode* file_ast = find_file_ast_by_path(file_path);
    if (file_ast == NULL) {
        if (!parse_file(file_path)) {
            return NULL;
        }
        file_ast = (parsed_cd_count > 0) ? parsed_cd[parsed_cd_count - 1] : NULL;
    }

    ASTNode* ast = find_class_in_node(file_ast, class_sym);
    if (ast) {
        const char* saved_filename = c->filename;
        Table* saved_bindings      = c->class_bindings;

        c->filename       = file_path;
        c->class_bindings = new_table(16);

        // 先に自ファイルの骨格をグローバル台帳に登録しておく（相互参照での無限再帰防止）
        declare_class_skeleton(c, file_ast ? file_ast : ast);

        import_same_directory_classes(c, file_path);
        run_file_imports(c, file_ast);

        resolve_class_skeleton_relations(c, ast);
        declare_class_signatures(c, ast);
        compile_class_body(c, ast);

        ClassDef* result = find_in_global_registry(c, cid_sym);

        c->class_bindings = saved_bindings;
        c->filename       = saved_filename;
        return result;
    }
    return NULL;
}
