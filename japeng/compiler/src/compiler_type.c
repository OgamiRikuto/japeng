#include "compiler_internal.h"
#include "builtin_convert.h"
#include <stdio.h>
#include <stdlib.h>

// 実引数を配列にフラットに集めるヘルパー
void collect_args(ASTNode* node, ASTNode** list, int* count, int max)
{
    if (node == NULL || *count >= max) return;
    if (node->kind == AST_STMT) {
        collect_args(node->stmt.left, list, count, max);
        collect_args(node->stmt.right, list, count, max);
        return;
    }
    list[(*count)++] = node;
}

// 外側のスコープを遡って変数の型を特定する
TypeInfo* resolve_upvalue_type(Compiler* c, Symbol* name)
{
    if (c->enclosing == NULL) return new_type_info(sym_Poison, 0);

    int local = resolve_local(c->enclosing, name);
    if (local != -1) {
        return c->enclosing->locals[local].type; // 外側で宣言された真の型！
    }
    return resolve_upvalue_type(c->enclosing, name); // さらに外側へ
}

static bool is_compare_operator(Symbol* op)
{
    return  op == sym_equal || op == sym_nequal ||
            op == sym_gt || op == sym_ngt ||
            op == sym_less || op == sym_nless;
}

static bool is_calc_operator(Symbol* op)
{
    return  op == sym_plus || op == sym_minus ||
            op == sym_multi || op == sym_div ||
            op == sym_rem;
}

bool is_compound_operator(Symbol* op)
{
    return  op == sym_plus_eq || op == sym_minus_eq ||
            op == sym_multi_eq || op == sym_div_eq  ||
            op == sym_band_eq  || op == sym_bor_eq  ||
            op == sym_bxor_eq  || op == sym_shl_eq  || op == sym_shr_eq;
}

static bool is_bitwise_operator(Symbol* op)
{
    return op == sym_shl || op == sym_shr ||
           op == sym_band  || op == sym_bor   ||
           op == sym_bxor;
}

static bool is_raw_numeric_literal(ASTNode* node) {
    if (!node || node->kind != AST_LITERAL) return false;
    return (node->literal.kind == TOKEN_FLOAT || node->literal.kind == TOKEN_INTEGER ||
            node->literal.kind == TOKEN_BINARY || node->literal.kind == TOKEN_HEX);
}

static TypeInfo* peek_identifier_type(Compiler* c, ASTNode* node) {
    if (!node || node->kind != AST_IDENTIFIER) return NULL;

    int slot = resolve_local(c, node->identifier.name);
    if (slot != -1) return c->locals[slot].type;

    int upval = resolve_upvalue(c, node->identifier.name);
    if (upval != -1) return resolve_upvalue_type(c, node->identifier.name);

    if (c->current_class != NULL) {
        int static_idx = find_static_field_index(c->current_class, node->identifier.name);
        if (static_idx != -1) return c->current_class->static_field_infos[static_idx].type;

        int field_idx = find_field_index(c->current_class, node->identifier.name);
        if (field_idx != -1) return c->current_class->field_infos[field_idx].type;
    }

    return NULL;
}

// 2つの型が完全一致しているか判定
bool type_equals(TypeInfo* a, TypeInfo* b) {
    if (a == NULL || b == NULL) return false;
    if (a == b) return true;

    if (a->canonical_id != NULL && b->canonical_id != NULL) {
        if (a->canonical_id != b->canonical_id) return false;
    } else if (a->name != b->name) {
        return false;
    }

    if (a->type_arg_count != b->type_arg_count) return false;

    for (int i = 0; i < a->type_arg_count; i++) {
        if (!type_equals(a->type_args[i], b->type_args[i])) return false;
    }
    return true;
}

static bool check_interface_assignable_rec(Compiler* c, ClassDef* curr_def, TypeInfo* curr_type, TypeInfo* target_iface_type) 
{
    while (curr_def != NULL) {
        TypeEnv env;
        env.count = 0;
        if (curr_def->type != NULL && curr_type != NULL) {
            for (int i = 0; i < curr_def->type->type_arg_count && i < curr_type->type_arg_count; i++) {
                if (env.count < MAX_TYPE_PARAMS) {
                    env.params[env.count] = curr_def->type->type_args[i]->name;
                    env.args[env.count]   = curr_type->type_args[i];
                    env.count++;
                }
            }
        }

        for (int i = 0; i < curr_def->interface_count; i++) {
            ClassDef* iface = curr_def->interfaces[i];
            if (iface == NULL) continue;

            TypeInfo* raw_iface_type = (curr_def->interface_types && curr_def->interface_types[i])
                                       ? curr_def->interface_types[i]
                                       : new_type_info(iface->name, 0);
            TypeInfo* concrete_iface_type = (env.count > 0)
                                            ? substitute_type(raw_iface_type, &env)
                                            : raw_iface_type;

            if (iface->name == target_iface_type->name) {
                if (target_iface_type->type_arg_count == 0) return true;
                if (is_assignable(c, target_iface_type, concrete_iface_type)) return true;
            }

            if (check_interface_assignable_rec(c, iface, concrete_iface_type, target_iface_type)) {
                return true;
            }
        }

        if (curr_def->superclass != NULL) {
            TypeInfo* raw_super = curr_def->superclass_type
                                  ? curr_def->superclass_type
                                  : new_type_info(curr_def->superclass->name, 0);
            curr_type = (env.count > 0) ? substitute_type(raw_super, &env) : raw_super;
        }
        curr_def = curr_def->superclass;
    }
    return false;
}

TypeInfo* extract_iterable_element_type(Compiler* c, TypeInfo* rec_type)
{
    if (rec_type == NULL) return NULL;
    Symbol* sym_Iterable = intern_cstr("Iterable");

    // 1. レシーバの型自体が Iterable<T> インターフェースの場合
    if (rec_type->name == sym_Iterable) {
        return (rec_type->type_arg_count > 0)
               ? rec_type->type_args[0]
               : new_type_info(sym_Auto, 0);
    }

    // 2. 具象クラスや別インターフェースが Iterable<T> を実装している場合
    ClassDef* curr_def = resolve_class_from_type(c, rec_type);
    TypeInfo* curr_type = rec_type;

    while (curr_def != NULL) {
        TypeEnv env;
        env.count = 0;
        if (curr_def->type != NULL && curr_type != NULL) {
            for (int i = 0; i < curr_def->type->type_arg_count && i < curr_type->type_arg_count; i++) {
                if (env.count < MAX_TYPE_PARAMS) {
                    env.params[env.count] = curr_def->type->type_args[i]->name;
                    env.args[env.count]   = curr_type->type_args[i];
                    env.count++;
                }
            }
        }

        for (int i = 0; i < curr_def->interface_count; i++) {
            ClassDef* iface = curr_def->interfaces[i];
            if (iface == NULL) continue;

            TypeInfo* raw_iface_type = (curr_def->interface_types && curr_def->interface_types[i])
                                       ? curr_def->interface_types[i]
                                       : new_type_info(iface->name, 0);
            TypeInfo* concrete_iface_type = (env.count > 0)
                                            ? substitute_type(raw_iface_type, &env)
                                            : raw_iface_type;

            if (iface->name == sym_Iterable) {
                return (concrete_iface_type->type_arg_count > 0)
                       ? concrete_iface_type->type_args[0]
                       : new_type_info(sym_Auto, 0);
            }

            // 親インターフェース経由で Iterable<T> を継承している場合も再帰探索
            TypeInfo* found = extract_iterable_element_type(c, concrete_iface_type);
            if (found != NULL) return found;
        }

        if (curr_def->superclass != NULL) {
            TypeInfo* raw_super = curr_def->superclass_type
                                  ? curr_def->superclass_type
                                  : new_type_info(curr_def->superclass->name, 0);
            curr_type = (env.count > 0) ? substitute_type(raw_super, &env) : raw_super;
        }
        curr_def = curr_def->superclass;
    }

    return NULL;
}

// target 型に source 型を代入できるか判定
bool is_assignable(Compiler* c, TypeInfo* target, TypeInfo* source) {
    if (target == NULL || source == NULL) return false;

    if (target->name == sym_Poison || source->name == sym_Poison) return true;

    // 1. auto なら無条件で代入可能
    if (target->name == sym_Auto || source->name == sym_Auto) return true;

    if (source->name == sym_Null) {
        if (!is_integer_type(target->name) &&
            !is_float_type(target->name) &&
            !is_decimal_type(target->name) &&
            !is_boolean_type(target->name)) {
            return true;
        }
        return false;
    }

    // 2. Object 型へのアップキャスト
    if (target->name == sym_Object) return true;

    // 3. ★ 高階関数の静的型照合
    if (target->name == sym_Function && source->name == sym_Function) {
        // シグネチャ指定なしの素の Function なら互いに代入可能
        if (target->type_arg_count == 0 || source->type_arg_count == 0) return true;

        // --- A. 引数型の照合 ---
        // target 側の第1引数が "..." (sym_ellipsis) の場合、引数チェックは全パス（可変長・不定）
        bool target_varargs = (target->param_count > 0 && 
                               target->type_args[0]->name == sym_ellipsis);

        if (!target_varargs) {
            // 引数の個数が一致しているか
            if (target->param_count != source->param_count) return false;

            // 各引数の型が一致しているか (source の引数が target に代入可能か)
            for (int i = 0; i < target->param_count; i++) {
                if (target->type_args[i]->name == sym_ellipsis) break; // 可変長突入
                if (!type_equals(target->type_args[i], source->type_args[i])) {
                    return false;
                }
            }
        }

        // --- B. 戻り値型の照合 ---
        int target_ret_cnt = target->type_arg_count - target->param_count;
        int source_ret_cnt = source->type_arg_count - source->param_count;

        // target 側の戻り値が "..." の場合、戻り値チェックは全パス
        bool target_ret_varargs = (target_ret_cnt > 0 && 
                                   target->type_args[target->param_count]->name == sym_ellipsis);

        if (!target_ret_varargs) {
            if (target_ret_cnt != source_ret_cnt) return false;

            for (int i = 0; i < target_ret_cnt; i++) {
                TypeInfo* t_ret = target->type_args[target->param_count + i];
                TypeInfo* s_ret = source->type_args[source->param_count + i];
                if (!is_assignable(c, t_ret, s_ret)) {
                    return false;
                }
            }
        }

        return true;
    }

    // 4. 型の完全一致
    if (type_equals(target, source)) return true;

    if (target->name == source->name && 
        target->type_arg_count > 0 && 
        target->type_arg_count == source->type_arg_count) {
        
        bool all_match = true;
        for (int i = 0; i < target->type_arg_count; i++) {
            TypeInfo* t_arg = target->type_args[i];
            TypeInfo* s_arg = source->type_args[i];

            // どちらかが Auto なら互換とする
            if (t_arg->name == sym_Auto || s_arg->name == sym_Auto) {
                continue;
            }

            if (!is_assignable(c, t_arg, s_arg)) {
                all_match = false;
                break;
            }
        }
        if (all_match) return true;
    }

    // 5. 継承関係チェック
    ClassDef* src_class = resolve_class_from_type(c, source);
    ClassDef* curr = src_class;
    while (curr != NULL && curr->superclass != NULL) {
        if (curr->superclass->name == target->name) return true;
        curr = curr->superclass;
    }

    // 6. インターフェース実装チェック
    ClassDef* tgt_class = resolve_class_from_type(c, target);
    if (tgt_class != NULL && tgt_class->is_interface) {
        if (check_interface_assignable_rec(c, src_class, source, target)) {
            return true;
        }
    }

    return false;
}

static void collect_block_arg_info(Compiler* c, ASTNode* node, 
                                   TypeInfo** param_types, Value* default_vals, 
                                   int* param_count, int* min_param_count) 
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        collect_block_arg_info(c, node->stmt.left, param_types, default_vals, param_count, min_param_count);
        collect_block_arg_info(c, node->stmt.right, param_types, default_vals, param_count, min_param_count);
        return;
    }
    if (node->kind == AST_VAR_DECL) {
        int idx = (*param_count)++;

        TypeInfo* t = build_type_info(c, node->var_decl.type);
        if (t != NULL && t->name == sym_Function && node->var_decl.type->kind != AST_FUNC_TYPE) {
            Symbol* arg_name = node->var_decl.identifier ? node->var_decl.identifier->identifier.name : sym_Function;
            error_compile(node, ERR_FUNCTION_REQUIRES_SIGNATURE, arg_name->chars);
        }

        param_types[idx] = t;
        if (node->var_decl.default_val != NULL) {
            // ★ リテラル限定チェック（式やオブジェクト生成をここで弾く！）
            if (node->var_decl.default_val->kind != AST_LITERAL) {
                Symbol* name = node->var_decl.identifier ? node->var_decl.identifier->identifier.name : sym_Function;
                error_compile(node->var_decl.default_val, ERR_ARG_INIT_MUST_BE_LITERAL, name->chars);
                default_vals[idx] = make_nil();
            } else {
                TypeInfo* actual_type = NULL;
                default_vals[idx] = parse_ast_literal_with_expected(node->var_decl.default_val, t, &actual_type);
                if (!is_assignable(c, t, actual_type)) {
                    error_compile(node->var_decl.default_val, ERR_TYPE_MISMATCH,
                                  type_to_string(t), type_to_string(actual_type));
                }
            }
        } else {
            // デフォルト値なし引数
            // if (*min_param_count < idx) {
            //     // デフォルト値あり引数の後ろにデフォルト値なし引数が配置された！
            //     error_compile(node, ERR_DEFAULT_ARG_ORDER);
            // }
            default_vals[idx] = make_nil();
            if (t != NULL && t->name == sym_ellipsis) {
                // 可変長部分は 0 個以上で良いため据え置き
            } else {
                if (*min_param_count < idx) {
                    error_compile(node, ERR_DEFAULT_ARG_ORDER);
                }
                (*min_param_count)++;
            }
            // (*min_param_count)++;
        }
    }
}

// 型情報の中の target_sym (sym_Auto) を replacement (具象型) に再帰置換する汎用関数
static TypeInfo* replace_type_param(TypeInfo* type, Symbol* target_sym, TypeInfo* replacement)
{
    if (type == NULL || replacement == NULL) return type;

    // 1. 自身が置換対象 (例: Auto 単体)
    if (type->name == target_sym) {
        return replacement;
    }

    // 2. ジェネリクス型や Function 型の場合、型引数を再帰置換
    if (type->type_arg_count > 0) {
        TypeInfo* new_t = new_type_info(type->name, type->type_arg_count);
        new_t->canonical_id = type->canonical_id;
        for (int i = 0; i < type->type_arg_count; i++) {
            new_t->type_args[i] = replace_type_param(type->type_args[i], target_sym, replacement);
        }
        new_t->param_count     = type->param_count;
        new_t->min_param_count = type->min_param_count;
        for (int i = 0; i < type->param_count; i++) {
            new_t->default_values[i] = type->default_values[i];
        }
        return new_t;
    }

    return type;
}

// 実引数（ブロック等）の戻り値から、Auto を置き換えるべき具象型を抽出する
static TypeInfo* infer_auto_from_args(Compiler* c, TypeInfo* concrete_fn_type, ASTNode** args, int actual_argc)
{
    for (int i = 0; i < actual_argc && i < concrete_fn_type->param_count; i++) {
        TypeInfo* formal_param = concrete_fn_type->type_args[i];

        // 仮引数が Function 型で、その戻り値に Auto が指定されている場合
        if (formal_param != NULL && formal_param->name == sym_Function && 
            formal_param->type_arg_count > formal_param->param_count) {
            
            TypeInfo* formal_ret = formal_param->type_args[formal_param->param_count];
            if (formal_ret != NULL && formal_ret->name == sym_Auto) {
                // 実引数がブロックで、明示的な戻り値型 (rets) を持っている場合
                if (args[i]->kind == AST_BLOCK && args[i]->block.rets != NULL) {
                    TypeInfo* block_rets[MAX_ARGS];
                    int b_rcnt = 0;
                    collect_ret_types_from_ast(c, args[i]->block.rets, block_rets, &b_rcnt);
                    if (b_rcnt > 0 && block_rets[0] != NULL && 
                        block_rets[0]->name != sym_Auto && block_rets[0]->name != sym_Void) {
                        return block_rets[0]; // 呼び出し時に確定した真の型！
                    }
                }
            }
        }
    }
    return NULL;
}

// rets の AST_STMT ツリーからすべての型を配列に集めるヘルパー
void collect_ret_types_from_ast(Compiler* c, ASTNode* node, TypeInfo** list, int* count) 
{
    if (node == NULL) return;
    if (node->kind == AST_STMT) {
        collect_ret_types_from_ast(c, node->stmt.left, list, count);
        collect_ret_types_from_ast(c, node->stmt.right, list, count);
        return;
    }
    list[(*count)++] = build_type_info(c, node);
}

// ブロックから詳細な Function 型 [引数1, 引数2, ..., 戻り値] を構築
TypeInfo* build_function_type_from_block(Compiler* c, ASTNode* block_node) 
{
    TypeInfo* params[16];
    Value default_vals[16];
    int param_count = 0;
    int min_param_count = 0;

    collect_block_arg_info(c, block_node->block.args, params, default_vals, &param_count, &min_param_count);

    TypeInfo* rets[16]; int r_cnt = 0;
    if (block_node->block.rets) collect_ret_types_from_ast(c, block_node->block.rets, rets, &r_cnt);

    TypeInfo* fn_type = new_func_type_info(param_count, params, r_cnt, rets);
    fn_type->min_param_count = min_param_count;
    for (int i = 0; i < param_count; i++) {
        fn_type->default_values[i] = default_vals[i];
    }

    return fn_type;
}

static bool is_func_type_param(TypeInfo* fn_type, Symbol* sym) 
{
    for (int i = 0; i < fn_type->func_type_param_count; i++) {
        if (fn_type->func_type_params[i] == sym) return true;
    }
    return false;
}

static void bind_inferred_type(TypeEnv* env, Symbol* param, TypeInfo* actual) 
{
    if (actual == NULL || actual->name == sym_Auto || actual->name == sym_Poison) return;
    for (int i = 0; i < env->count; i++) {
        if (env->params[i] == param) return; // 既にバインド済みなら維持
    }
    if (env->count < MAX_TYPE_PARAMS) {
        env->params[env->count] = param;
        env->args[env->count]   = actual;
        env->count++;
    }
}

// 仮引数型 (formal) と実引数型 (actual) を再帰照合して TypeEnv に型引数を推論登録する
static void infer_func_type_env(TypeInfo* fn_type, TypeInfo* formal, TypeInfo* actual, TypeEnv* env) 
{
    if (formal == NULL || actual == NULL) return;

    if (is_func_type_param(fn_type, formal->name)) {
        bind_inferred_type(env, formal->name, actual);
        return;
    }

    if (formal->name == actual->name && formal->type_arg_count > 0 &&
        formal->type_arg_count == actual->type_arg_count) {
        for (int i = 0; i < formal->type_arg_count; i++) {
            infer_func_type_env(fn_type, formal->type_args[i], actual->type_args[i], env);
        }
    }
}

// ASTやシグネチャ内の型変数を、実型に再帰置換する (上部に配置)
TypeInfo* substitute_type(TypeInfo* formal, TypeEnv* env) 
{
    if (formal == NULL) return new_type_info(sym_Poison, 0);

    // 1. 型パラメータの置換
    for (int i = 0; i < env->count; i++) {
        if (formal->name == env->params[i]) {
            return env->args[i];
        }
    }

    // 2. ジェネリクス型 / Function 型の中身を再帰置換
    if (formal->type_arg_count > 0) {
        TypeInfo* new_t = new_type_info(formal->name, formal->type_arg_count);
        new_t->canonical_id = formal->canonical_id;
        for (int i = 0; i < formal->type_arg_count; i++) {
            new_t->type_args[i] = substitute_type(formal->type_args[i], env);
        }

        // ★ Function 型の場合、消えてしまっていたメタデータを復元・継承！
        if (formal->name == sym_Function) {
            new_t->param_count     = formal->param_count;
            new_t->min_param_count = formal->min_param_count;
            for (int i = 0; i < formal->param_count; i++) {
                new_t->default_values[i] = formal->default_values[i];
            }
        }

        return new_t;
    }

    // 3. 通常の具象型
    return formal;
}

// メソッド呼び出しの型解決・引数チェック・コード生成
TypeInfo* resolve_method_call_type(Compiler* c, ASTNode* send_node, TypeInfo* rec_type) 
{
    if (send_node == NULL || rec_type == NULL) return new_type_info(sym_Poison, 0);

    Symbol* raw_msg = send_node->send.message->identifier.name;
    Symbol* msg = resolve_name_alias(c, send_node->send.message->identifier.name);

    // 1. すでにエラーが出ている場合は、連鎖エラーを出さずに黙って Error を返す
    if (rec_type->name == sym_Poison) {
        return new_type_info(sym_Poison, 0);
    }

    // 2. Void に対するメソッド呼び出しは専用のエラーを出す
    if (rec_type->name == sym_Void || rec_type->name == sym_Null) {
        error_compile(send_node, ERR_UNDEFINED_MESSAGE, 
                      send_node->send.message->identifier.name->chars, 
                      rec_type->name->chars);
        return new_type_info(sym_Poison, 0);
    }

    if (rec_type->name == sym___multi__) {
        error_compile(send_node, ERR_UNDEFINED_MESSAGE, 
                      send_node->send.message->identifier.name->chars, 
                      "複数戻り値 (多値)");
        return new_type_info(sym_Poison, 0);
    }

    if (is_type_parameter(c, rec_type->name)) {
        ASTNode* args[16];
        int actual_argc = 0;
        collect_args(send_node->send.args, args, &actual_argc, 16);

        for (int i = 0; i < actual_argc; i++) {
            compile_expression(c, args[i]);
        }

        uint32_t sym_idx = add_constant(c->chunk, make_obj((Obj*)msg));
        emit_inst(c, OP_SEND, make_call_operand((uint8_t)actual_argc, (uint16_t)sym_idx));
        return new_type_info(sym_Auto, 0);
    }

    // 1. クラスの取得
    ClassDef* klass = resolve_class_from_type(c, rec_type);
    if (klass == NULL) {
        error_compile(send_node, ERR_CLASS_NOT_REGISTERED, rec_type->name->chars);
        return new_type_info(sym_Poison, 0);
    }

    msg = resolve_member_alias(c, klass, raw_msg, true);

    if (klass->is_enum) {
        if (msg == intern_cstr("toInteger") && send_node->send.args == NULL) {
            return new_type_info(sym_Integer, 0);
        }
        error_compile(send_node, ERR_UNDEFINED_MESSAGE, msg->chars, klass->name->chars);
        return new_type_info(sym_Poison, 0);
    }

    bool is_class_receiver = false;
    if (send_node->send.receiver->kind == AST_IDENTIFIER) {
        Symbol* rec_sym = send_node->send.receiver->identifier.name;
        if (rec_sym == sym_self && c->is_static_method) {
            is_class_receiver = true;
        } else if (resolve_local(c, rec_sym) == -1 && 
                   resolve_upvalue(c, rec_sym) == -1 && 
                   resolve_class(c, rec_sym) != NULL) {
            is_class_receiver = true;
        }
    }
    if (send_node->send.args == NULL) {
        // クラスからの静的フィールドアクセス
        if (is_class_receiver) {
            int static_idx = find_static_field_index(klass, msg);
            if (static_idx != -1) {
                emit_inst(c, OP_GET_STATIC, (uint32_t)static_idx);
                return klass->static_field_infos[static_idx].type;
            }
            if (find_field_index(klass, msg) != -1) {
                error_compile(send_node, ERR_CANNOT_ACCESS_FIELD_ON_CLASS);
                return new_type_info(sym_Poison, 0);
            }
        } else {
            // 通常のインスタンスフィールド
            int field_idx = find_field_index(klass, msg);
            if (field_idx != -1) {
                emit_inst(c, OP_GET_FIELD, (uint32_t)field_idx);
                return klass->field_infos[field_idx].type;
            }
        }
    }

    if (is_class_receiver) {
        if (!is_static_method(klass, msg)) {
            if (find_method(klass, msg, &(Value){0})) {
                error_compile(send_node, ERR_UNDEFINED_CLASS_METHOD, msg->chars, klass->name->chars);
            } else {
                error_compile(send_node, ERR_UNDEFINED_MESSAGE, msg->chars, klass->name->chars);
            }
            return new_type_info(sym_Poison, 0);
        }
    }

    // 2. メソッドのシグネチャ取得
    TypeInfo* formal_fn_type = find_method_type(klass, msg);
    if (formal_fn_type == NULL) {
        error_compile(send_node, ERR_UNDEFINED_MESSAGE, msg->chars, rec_type->name->chars);
        return new_type_info(sym_Poison, 0);
    }

    // 3. 型環境のバインド (クラスの仮型引数 -> 実型引数)
    TypeEnv env;
    env.count = 0;
    if (klass->type != NULL) {
        for (int i = 0; i < klass->type->type_arg_count && i < rec_type->type_arg_count; i++) {
            env.params[env.count] = klass->type->type_args[i]->name;
            env.args[env.count]   = rec_type->type_args[i];
            env.count++;
        }
    }

    // 4. 引数の個数チェック
    int min_argc = formal_fn_type->min_param_count;
    int max_argc = formal_fn_type->param_count;

    ASTNode* args[16];
    int actual_argc = 0;
    collect_args(send_node->send.args, args, &actual_argc, 16);

    if (actual_argc < min_argc || actual_argc > max_argc) {
        if (min_argc == max_argc) {
            error_compile(send_node, ERR_METHOD_ARITY_MISMATCH, msg->chars, max_argc, actual_argc);
        } else {
            error_compile(send_node, ERR_METHOD_ARITY_RANGE, msg->chars, min_argc, max_argc, actual_argc);
        }
        return new_type_info(sym_Poison, 0);
    }

    // 5. 実引数の評価と型収集
    TypeInfo* arg_types[16] = {0};
    for (int i = 0; i < actual_argc; i++) {
        arg_types[i] = compile_expression(c, args[i]);
    }

    // 5.5 メソッド固有の型パラメータ解決 (例: list.map<String>[...] または list.map[...])
    if (formal_fn_type->func_type_param_count > 0) {
        if (send_node->send.type_args != NULL) {
            ASTNode* targ_nodes[MAX_TYPE_PARAMS];
            int targ_count = 0;
            collect_args(send_node->send.type_args, targ_nodes, &targ_count, MAX_TYPE_PARAMS);

            if (targ_count != formal_fn_type->func_type_param_count) {
                error_compile(send_node, ERR_GENERIC_TYPE_ARG_COUNT_MISMATCH,
                              msg->chars, formal_fn_type->func_type_param_count, targ_count);
            } else {
                for (int k = 0; k < targ_count; k++) {
                    env.params[env.count] = formal_fn_type->func_type_params[k];
                    env.args[env.count]   = build_type_info(c, targ_nodes[k]);
                    env.count++;
                }
            }
        } else {
            // 型引数省略時：実引数の型から推論
            for (int i = 0; i < actual_argc && i < formal_fn_type->param_count; i++) {
                infer_func_type_env(formal_fn_type, formal_fn_type->type_args[i], arg_types[i], &env);
            }
            for (int k = 0; k < formal_fn_type->func_type_param_count; k++) {
                Symbol* tp = formal_fn_type->func_type_params[k];
                bool found = false;
                for (int e = 0; e < env.count; e++) {
                    if (env.params[e] == tp) { found = true; break; }
                }
                if (!found) {
                    error_compile(send_node, ERR_GENERIC_TYPE_INFERENCE_FAILED, tp->chars, msg->chars);
                }
            }
        }
    }

    // 6. シグネチャの完全置換と実引数の型チェック
    TypeInfo* concrete_fn_type = substitute_type(formal_fn_type, &env);

    for (int i = 0; i < actual_argc; i++) {
        TypeInfo* expected_arg_type = concrete_fn_type->type_args[i];
        if (expected_arg_type == NULL || !is_assignable(c, expected_arg_type, arg_types[i])) {
            error_compile(args[i], ERR_METHOD_ARG_TYPE_MISMATCH, msg->chars, i + 1,
                          type_to_string(expected_arg_type),
                          type_to_string(arg_types[i]));
        }
    }

    // 7. 省略されたデフォルト引数をスタックに補完する！
    for (int i = actual_argc; i < max_argc; i++) {
        emit_constant(c, concrete_fn_type->default_values[i]);
    }

    // 8. 最大引数数 (max_argc) で OP_SEND 発行！
    ClassDef* rec_class = resolve_class_from_type(c, rec_type);

    if (is_class_receiver) {
       int static_slot = get_static_method_index(klass, msg);
        if (static_slot == -1) {
            error_compile(send_node, ERR_UNDEFINED_CLASS_METHOD, msg->chars, klass->name->chars);
            return new_type_info(sym_Poison, 0);
        }

        uint32_t operand = make_call_operand((uint8_t)max_argc, (uint16_t)static_slot);
        emit_inst(c, OP_STATIC_CALL, operand);

    } else if (rec_class != NULL && rec_class->is_interface) {
        // 1. インターフェース内でのメソッド番号を取得 (0, 1, 2...)
        int iface_method_idx = get_vtable_index(rec_class, msg);
        if (iface_method_idx == -1) {
            error_compile(send_node, ERR_UNDEFINED_MESSAGE, msg->chars, rec_class->name->chars);
            return new_type_info(sym_Poison, 0);
        }

        ObjCallSite* cs = new_call_site(rec_class->name, rec_class->canonical_id, (uint16_t)iface_method_idx);
        uint32_t cs_const_idx = add_constant(c->chunk, make_obj((Obj*)cs));

        emit_inst(c, OP_IMPL_SEND, make_call_operand((uint8_t)actual_argc, (uint16_t)cs_const_idx));
    } else {
        // 通常のクラス呼び出し
        int vtable_idx = get_vtable_index(rec_class, msg);
        if (vtable_idx == -1) {
            error_compile(send_node, ERR_UNDEFINED_MESSAGE, msg->chars, rec_class ? rec_class->name->chars : "unknown");
            return new_type_info(sym_Poison, 0);
        }

        uint32_t operand = make_call_operand((uint8_t)max_argc, vtable_idx);
        emit_inst(c, OP_INVOKE_VIRTUAL, operand);
    }

    // 8. 戻り値型を返す（param_count 以降が戻り値型）
    int ret_count = concrete_fn_type->type_arg_count - concrete_fn_type->param_count;
    if (ret_count <= 0) {
        return new_type_info(sym_Void, 0);
    }

    TypeInfo* ret_type = concrete_fn_type->type_args[concrete_fn_type->param_count];

    // 実引数（ブロック等）の戻り値型から Auto を具象型に推論し、汎用的に置換！
    // (ret_type が単体の Auto でも、List Auto でも、Map Key Auto でも等しく具象化される)
    TypeInfo* inferred = infer_auto_from_args(c, concrete_fn_type, args, actual_argc);
    if (inferred != NULL) {
        ret_type = replace_type_param(ret_type, sym_Auto, inferred);
    }

    if (ret_count == 1) {
        return ret_type;
    }

    // 多値戻り値 (__multi__)
    TypeInfo* multi_ret = new_type_info(sym___multi__, ret_count);
    for (int i = 0; i < ret_count; i++) {
        multi_ret->type_args[i] = concrete_fn_type->type_args[concrete_fn_type->param_count + i];
    }
    c->stack_depth += (ret_count - 1);

    // 複数変数受け取り文脈でない場合、末尾が Error なら自動で handle して 1 値化
    if (!c->allow_multi_return && is_error_type(c, multi_ret->type_args[ret_count - 1])) {
        emit_auto_error_handle(c);
        if (ret_count == 2) {
            return multi_ret->type_args[0];
        }
        TypeInfo* trimmed = new_type_info(sym___multi__, ret_count - 1);
        for (int i = 0; i < ret_count - 1; i++) {
            trimmed->type_args[i] = multi_ret->type_args[i];
        }
        return trimmed;
    }

    return multi_ret;
}

static void compile_binary_operands(Compiler* c, ASTNode* node, TypeInfo** out_lhs, TypeInfo** out_rhs)
{
    ASTNode* left_node  = node->send.receiver;
    ASTNode* right_node = node->send.args;

    // パターン B: 左が生リテラル ＆ 右が Decimal 変数 (例: 0.1 + d, 1.0 = d)
    if (is_raw_numeric_literal(left_node)) {
        TypeInfo* peek_r = peek_identifier_type(c, right_node);
        if (peek_r && peek_r->name == sym_Decimal) {
            TypeInfo* expected = new_type_info(sym_Decimal, 0);
            Value val = parse_ast_literal_with_expected(left_node, expected, out_lhs);
            emit_constant(c, val);

            *out_rhs = compile_expression(c, right_node);
            return;
        }
    }

    // パターン A または通常: まず左辺を評価
    *out_lhs = compile_expression(c, left_node);

    // パターン A: 左辺が Decimal ＆ 右辺が生リテラル (例: d + 0.1, d = 1.0)
    if (*out_lhs && (*out_lhs)->name == sym_Decimal && is_raw_numeric_literal(right_node)) {
        TypeInfo* expected = new_type_info(sym_Decimal, 0);
        Value val = parse_ast_literal_with_expected(right_node, expected, out_rhs);
        emit_constant(c, val);
        return;
    }

    // 通常パターン (変数同士など)
    *out_rhs = compile_expression(c, right_node);
}

// 式をコンパイルしつつ、その式の型 (TypeInfo*) を返す
TypeInfo* compile_expression(Compiler* c, ASTNode* node) {
    if (node == NULL) return new_type_info(sym_Poison, 0);

    switch (node->kind) {
        case AST_LITERAL: {
            TypeInfo* lit_type = NULL;
            Value val = parse_ast_literal_with_expected(node, NULL, &lit_type);
            emit_constant(c, val);
            return lit_type;
        }

        case AST_IDENTIFIER: {
            int slot = resolve_local(c, node->identifier.name);
            if (slot != -1) {
                emit_inst(c, OP_GET_LOCAL, (uint32_t)slot);
                return c->locals[slot].type;
            }
            int upval = resolve_upvalue(c, node->identifier.name);
            if (upval != -1) {
                emit_inst(c, OP_GET_UPVALUE, (uint32_t)upval);
                return resolve_upvalue_type(c, node->identifier.name);
            }
            if (c->current_class != NULL) {
                // 1. 静的フィールドを優先検索 
                int static_idx = find_static_field_index(c->current_class, node->identifier.name);
                if (static_idx != -1) {
                    Symbol* global_sym = c->current_class->canonical_id ? c->current_class->canonical_id : c->current_class->name;
                    uint32_t class_sym_idx = add_constant(c->chunk, make_obj((Obj*)global_sym));
                    emit_inst(c, OP_GET_GLOBAL, class_sym_idx);
                    emit_inst(c, OP_GET_STATIC, (uint32_t)static_idx);
                    return c->current_class->static_field_infos[static_idx].type;
                }

                // 2. 通常のインスタンスフィールド
                int field_idx = find_field_index(c->current_class, node->identifier.name);
                if (field_idx != -1) {
                    if (c->is_static_method) {
                        error_compile(node, ERR_CANNOT_ACCESS_FIELD_ON_CLASS);
                        emit_constant(c, make_nil());
                        return new_type_info(sym_Poison, 0);
                    }

                    if (c->is_method) {
                        emit_inst(c, OP_GET_SELF_FIELD, (uint32_t)field_idx);
                    } else {
                        emit_load_self(c);
                        emit_inst(c, OP_GET_FIELD, (uint32_t)field_idx);
                    }
                    return c->current_class->field_infos[field_idx].type;
                }
            }
            // Symbol* class_name = resolve_name_alias(c, node->identifier.name);
            ClassDef* klass = resolve_class(c, node->identifier.name);
            if (klass != NULL) {
                // クラスオブジェクトそのものをスタックに積む
                uint32_t const_idx = add_constant(c->chunk, make_obj((Obj*)klass));
                emit_inst(c, OP_CONSTANT, const_idx);

                // 型としてそのクラス自身を返す
                TypeInfo* t = new_type_info(klass->name, 0);
                t->canonical_id = klass->canonical_id;
                return t;
            }
            error_compile(node, ERR_UNDEFINED_VAR, node->identifier.name->chars);
            emit_constant(c, make_nil());
            return new_type_info(sym_Poison, 0);
        }

        case AST_BLOCK: {
            ObjFunction* fn = compile_block(c, node);
            uint32_t fn_idx = add_constant(c->chunk, make_obj((Obj*)fn));
            emit_inst(c, (fn->upvalue_count > 0) ? OP_CLOSURE : OP_CONSTANT, fn_idx);
            return build_function_type_from_block(c, node);
        }

        case AST_SEND: {
            Symbol* msg = node->send.message->identifier.name;

            bool is_self = (node->send.receiver->kind == AST_IDENTIFIER &&
                            node->send.receiver->identifier.name == sym_self);

            if (is_self) {
                int var_slot = resolve_local(c, msg);
                int upval_slot = (var_slot == -1) ? resolve_upvalue(c, msg) : -1;

                if (var_slot != -1 || upval_slot != -1) {
                    TypeInfo* fn_type = (var_slot != -1) ? c->locals[var_slot].type : NULL;
                    if (fn_type == NULL && upval_slot != -1) {
                        fn_type = resolve_upvalue_type(c, msg);
                    }

                    // 引数を集める
                    ASTNode* args[16];
                    int actual_argc = 0;
                    collect_args(node->send.args, args, &actual_argc, 16);

                    if (fn_type != NULL && fn_type->name == sym_Function && fn_type->type_arg_count > 0) {
                        bool has_ellipsis = false;
                        for (int k = 0; k < fn_type->param_count; k++) {
                            if (fn_type->type_args[k]->name == sym_ellipsis) {
                                has_ellipsis = true;
                                break;
                            }
                        }

                        int min_argc = fn_type->min_param_count;
                        int max_argc = fn_type->param_count;

                        if (!has_ellipsis && (actual_argc < min_argc || actual_argc > max_argc)) {
                            error_compile(node, ERR_FUNC_ARITY_MISMATCH, msg->chars, max_argc, actual_argc);
                            emit_constant(c, make_nil());
                            return new_type_info(sym_Poison, 0);
                        }
                    }

                    // 関数オブジェクトをスタックに積む
                    if (var_slot != -1) emit_inst(c, OP_GET_LOCAL, (uint32_t)var_slot);
                    else emit_inst(c, OP_GET_UPVALUE, (uint32_t)upval_slot);

                    // 実引数を評価してスタックに積みつつ、型を記録する
                    TypeInfo* arg_types[16] = {0};
                    for (int i = 0; i < actual_argc; i++) {
                        arg_types[i] = compile_expression(c, args[i]);
                    }

                    // 関数ジェネリクスの型引数解決（明示指定または実引数からの型推論
                    TypeInfo* concrete_fn_type = fn_type;
                    if (fn_type != NULL && fn_type->func_type_param_count > 0) {
                        TypeEnv env;
                        env.count = 0;

                        if (node->send.type_args != NULL) {
                            ASTNode* targ_nodes[MAX_TYPE_PARAMS];
                            int targ_count = 0;
                            collect_args(node->send.type_args, targ_nodes, &targ_count, MAX_TYPE_PARAMS);

                            if (targ_count != fn_type->func_type_param_count) {
                                error_compile(node, ERR_GENERIC_TYPE_ARG_COUNT_MISMATCH,
                                              msg->chars, fn_type->func_type_param_count, targ_count);
                            } else {
                                for (int k = 0; k < targ_count; k++) {
                                    env.params[env.count] = fn_type->func_type_params[k];
                                    env.args[env.count]   = build_type_info(c, targ_nodes[k]);
                                    env.count++;
                                }
                            }
                        } else {
                            // 型引数省略時：実引数型から仮引数型へ照合して自動推論
                            for (int i = 0; i < actual_argc && i < fn_type->param_count; i++) {
                                infer_func_type_env(fn_type, fn_type->type_args[i], arg_types[i], &env);
                            }
                            // 推論できなかった型パラメータがあればエラー
                            for (int k = 0; k < fn_type->func_type_param_count; k++) {
                                Symbol* tp = fn_type->func_type_params[k];
                                bool found = false;
                                for (int e = 0; e < env.count; e++) {
                                    if (env.params[e] == tp) { found = true; break; }
                                }
                                if (!found) {
                                    error_compile(node, ERR_GENERIC_TYPE_INFERENCE_FAILED, tp->chars, msg->chars);
                                }
                            }
                        }

                        if (env.count > 0) {
                            concrete_fn_type = substitute_type(fn_type, &env);
                        }
                    }

                    // 実引数の型チェック（具象化済みシグネチャで照合）
                    if (concrete_fn_type != NULL && concrete_fn_type->name == sym_Function && concrete_fn_type->type_arg_count > 0) {
                        int expected_argc = concrete_fn_type->param_count;
                        for (int i = 0; i < actual_argc && i < expected_argc; i++) {
                            TypeInfo* expected_arg_type = concrete_fn_type->type_args[i];
                            if (expected_arg_type != NULL && expected_arg_type->name != sym_ellipsis &&
                                !is_assignable(c, expected_arg_type, arg_types[i])) {
                                error_compile(args[i], ERR_FUNC_ARG_TYPE_MISMATCH, msg->chars, i + 1,
                                              type_to_string(expected_arg_type),
                                              type_to_string(arg_types[i]));
                            }
                        }
                    }

                    if (concrete_fn_type != NULL && concrete_fn_type->name == sym_Function) {
                        for (int i = actual_argc; i < concrete_fn_type->param_count; i++) {
                            emit_constant(c, concrete_fn_type->default_values[i]);
                        }
                    }

                    int call_argc = (concrete_fn_type && concrete_fn_type->name == sym_Function && concrete_fn_type->param_count > actual_argc)
                                    ? concrete_fn_type->param_count : actual_argc;
                    emit_inst(c, OP_CALL, (uint32_t)call_argc);

                    // 関数の戻り値型を返す
                    if (concrete_fn_type != NULL && concrete_fn_type->type_arg_count > 0) {
                        int ret_count = concrete_fn_type->type_arg_count - concrete_fn_type->param_count;
                        if (ret_count == 1) {
                            return concrete_fn_type->type_args[concrete_fn_type->param_count];
                        } else if (ret_count > 1) {
                            TypeInfo* multi_ret = new_type_info(sym___multi__, ret_count);
                            for (int i = 0; i < ret_count; i++) {
                                multi_ret->type_args[i] = concrete_fn_type->type_args[concrete_fn_type->param_count + i];
                            }
                            c->stack_depth += (ret_count - 1);

                            if (!c->allow_multi_return && is_error_type(c, multi_ret->type_args[ret_count - 1])) {
                                emit_auto_error_handle(c);
                                if (ret_count == 2) {
                                    return multi_ret->type_args[0];
                                }
                                TypeInfo* trimmed = new_type_info(sym___multi__, ret_count - 1);
                                for (int i = 0; i < ret_count - 1; i++) {
                                    trimmed->type_args[i] = multi_ret->type_args[i];
                                }
                                return trimmed;
                            }
                            return multi_ret;
                        }
                    }
                    return new_type_info(sym_Auto, 0);
                }
            }

            if (msg == sym_bnot && node->send.args == NULL) {
                TypeInfo* rec_type = compile_expression(c, node->send.receiver);
                if (!is_integer_type(rec_type->name)) {
                    error_compile(node, ERR_TYPE_MISMATCH, sym_Integer->chars, rec_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }
                emit_inst(c, OP_BNOT, 0);
                return rec_type;
            }

            // ビット・シフト二項演算 (<<, >>, &, |, ^)
            if (is_bitwise_operator(msg)) {
                TypeInfo* lhs = NULL;
                TypeInfo* rhs = NULL;
                compile_binary_operands(c, node, &lhs, &rhs);

                if (!is_integer_type(lhs->name) || !is_integer_type(rhs->name)) {
                    Symbol* bad_sym = !is_integer_type(lhs->name) ? lhs->name : rhs->name;
                    error_compile(node, ERR_BITWISE_OP_TYPE, msg->chars, bad_sym->chars);
                    return new_type_info(sym_Poison, 0);
                }

                if (msg == sym_shl)     emit_inst(c, OP_SHL, 0);
                else if (msg == sym_shr) emit_inst(c, OP_SHR, 0);
                else if (msg == sym_band)  emit_inst(c, OP_BAND, 0);
                else if (msg == sym_bor)   emit_inst(c, OP_BOR, 0);
                else if (msg == sym_bxor)  emit_inst(c, OP_BXOR, 0);

                return lhs; // Integer
            }
            // 短絡論理積
            if (msg == sym_and) {
                // 1. 左辺の評価
                TypeInfo* lhs_type = compile_expression(c, node->send.receiver);
                if (!is_boolean_type(lhs_type->name) && lhs_type->name != sym_Auto && lhs_type->name != sym_Poison) {
                    error_compile(node->send.receiver, ERR_LOGICAL_OP_TYPE, msg->chars, lhs_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 2. 偽なら右辺を評価せず終了地点へジャンプ (スタック上の lhs はそのまま残す)
                int false_jump = emit_jump(c, OP_JUMP_IF_FALSE);

                // 3. 真のパス: スタック上の真値を捨てて、右辺を評価
                emit_inst(c, OP_POP, 0);
                TypeInfo* rhs_type = compile_expression(c, node->send.args);
                if (!is_boolean_type(rhs_type->name) && rhs_type->name != sym_Auto && rhs_type->name != sym_Poison) {
                    error_compile(node->send.receiver, ERR_LOGICAL_OP_TYPE, msg->chars, rhs_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 4. ジャンプ先をパッチ (左辺が偽だった場合はここに着地し、左辺値がスタックトップに残る)
                patch_jump(c, false_jump);
                return new_type_info(sym_Boolean, 0);
            }

            // 短絡論理和 (or)
            if (msg == sym_or) {
                // 1. 左辺の評価
                TypeInfo* lhs_type = compile_expression(c, node->send.receiver);
                if (!is_boolean_type(lhs_type->name) && lhs_type->name != sym_Auto && lhs_type->name != sym_Poison) {
                    error_compile(node->send.receiver, ERR_LOGICAL_OP_TYPE, msg->chars, lhs_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 2. 偽なら右辺を評価する場所へジャンプ
                int eval_rhs_jump = emit_jump(c, OP_JUMP_IF_FALSE);

                // 3. 真のパス: 右辺を評価せず式末尾へ脱出 (真値がスタックに残る)
                int exit_jump = emit_jump(c, OP_JUMP);

                // 4. 偽のパス: 偽値を捨てて右辺を評価
                patch_jump(c, eval_rhs_jump);
                emit_inst(c, OP_POP, 0);

                TypeInfo* rhs_type = compile_expression(c, node->send.args);
                if (!is_boolean_type(rhs_type->name) && rhs_type->name != sym_Auto && rhs_type->name != sym_Poison) {
                    error_compile(node->send.receiver, ERR_LOGICAL_OP_TYPE, msg->chars, rhs_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 5. 式末尾へのジャンプ先をパッチ
                patch_jump(c, exit_jump);
                return new_type_info(sym_Boolean, 0);
            }
            // 単項論理否定 
            if (msg == sym_not && node->send.args == NULL) {
                TypeInfo* rec_type = compile_expression(c, node->send.receiver);
                if (!is_boolean_type(rec_type->name) && rec_type->name != sym_Auto && rec_type->name != sym_Poison) {
                    error_compile(node, ERR_LOGICAL_OP_TYPE, "!", rec_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }
                emit_inst(c, OP_NOT, 0);
                return rec_type; // Boolean
            }

            // 算術二項演算 (+, -, *, /, %)
            if (is_calc_operator(msg)) {
                TypeInfo* lhs = NULL;
                TypeInfo* rhs = NULL;
                compile_binary_operands(c, node, &lhs, &rhs);

                if (lhs == NULL || rhs == NULL || lhs->name == sym_Poison || rhs->name == sym_Poison) {
                    return new_type_info(sym_Poison, 0);
                }
                
                if (is_type_parameter(c, lhs->name) || is_type_parameter(c, rhs->name)) {
                    if (!type_equals(lhs, rhs)) {
                        error_compile(node, ERR_BINARY_OP_TYPE_MISMATCH, msg->chars, lhs->name->chars, rhs->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }
                    uint32_t sym_idx = add_constant(c->chunk, make_obj((Obj*)msg));
                    emit_inst(c, OP_SEND, make_call_operand(1, (uint16_t)sym_idx));
                    return lhs;
                }

                // 文字列の結合 (+)
                if (is_string_type(lhs->name)) {
                    if (msg == sym_plus) {
                        if (!is_string_type(rhs->name)) {
                            error_compile(node, ERR_TYPE_MISMATCH, sym_String->chars, rhs->name->chars);
                            return new_type_info(sym_Poison, 0);
                        }
                        emit_inst(c, OP_CONCAT, 0);
                        return lhs;
                    }
                    error_compile(node, ERR_NON_NUMERIC_OPERATION, msg->chars, lhs->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 組み込み数値型 (Integer, Float, Decimal) の同型判定とインライン命令発行
                if (is_integer_type(lhs->name) || is_float_type(lhs->name) || is_decimal_type(lhs->name)) {
                    if (!type_equals(lhs, rhs)) {
                        error_compile(node, ERR_BINARY_OP_TYPE_MISMATCH, msg->chars, lhs->name->chars, rhs->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }

                    // 1-A. 整数同士
                    if (is_integer_type(lhs->name)) {
                        if (msg == sym_plus)       emit_inst(c, OP_ADD_INT, 0);
                        else if (msg == sym_minus) emit_inst(c, OP_SUB_INT, 0);
                        else if (msg == sym_multi) emit_inst(c, OP_MUL_INT, 0);
                        else if (msg == sym_div)   emit_inst(c, OP_DIV_INT, 0);
                        else if (msg == sym_rem)   emit_inst(c, OP_REM_INT, 0);
                        return lhs;
                    }

                    // 1-B. Float 同士
                    if (is_float_type(lhs->name)) {
                        if (msg == sym_rem) {
                            error_compile(node, ERR_NON_NUMERIC_OPERATION, msg->chars, lhs->name->chars);
                            return new_type_info(sym_Poison, 0);
                        }
                        if (msg == sym_plus)       emit_inst(c, OP_ADD_FLOAT, 0);
                        else if (msg == sym_minus) emit_inst(c, OP_SUB_FLOAT, 0);
                        else if (msg == sym_multi) emit_inst(c, OP_MUL_FLOAT, 0);
                        else if (msg == sym_div)   emit_inst(c, OP_DIV_FLOAT, 0);
                        return lhs;
                    }

                    // 1-C. Decimal 同士
                    if (is_decimal_type(lhs->name)) {
                        if (msg == sym_rem) {
                            error_compile(node, ERR_NON_NUMERIC_OPERATION, msg->chars, lhs->name->chars);
                            return new_type_info(sym_Poison, 0);
                        }
                        if (msg == sym_plus)       emit_inst(c, OP_ADD_DEC, 0);
                        else if (msg == sym_minus) emit_inst(c, OP_SUB_DEC, 0);
                        else if (msg == sym_multi) emit_inst(c, OP_MUL_DEC, 0);
                        else if (msg == sym_div)   emit_inst(c, OP_DIV_DEC, 0);
                        return lhs;
                    }
                }

                // 自作クラス (Fraction 等) の演算子オーバーロード
                ClassDef* klass = resolve_class_from_type(c, lhs);
                if (klass == NULL) {
                    error_compile(node, ERR_CLASS_NOT_REGISTERED, lhs->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                TypeInfo* method_type = find_method_type(klass, msg);
                if (method_type == NULL) {
                    error_compile(node, ERR_UNDEFINED_MESSAGE, msg->chars, klass->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 型チェック (rhs が引数型と一致するか)
                if (method_type->type_arg_count < 2 || !is_assignable(c, method_type->type_args[0], rhs)) {
                    error_compile(node, ERR_ARG_TYPE_MISMATCH, 1,
                                  type_to_string(method_type->type_args[0]),
                                  type_to_string(rhs));
                    return new_type_info(sym_Poison, 0);
                }

                // vtable インデックスを取得して、argc: 1 で直接呼び出し命令を発行！
                int vtable_idx = get_vtable_index(klass, msg);
                if (vtable_idx == -1) {
                    error_compile(node, ERR_UNDEFINED_CLASS_METHOD, klass->name->chars, msg->chars);
                    return new_type_info(sym_Poison, 0);
                }
                emit_inst(c, OP_INVOKE_VIRTUAL, make_call_operand(1, vtable_idx));

                // 戻り値型を返却
                return method_type->type_args[1];
            }

            // 比較二項演算 (==, !=, <, >, <=, >=)
            if (is_compare_operator(msg)) {
                TypeInfo* lhs = NULL;
                TypeInfo* rhs = NULL;
                compile_binary_operands(c, node, &lhs, &rhs);

                if (lhs == NULL || rhs == NULL || lhs->name == sym_Poison || rhs->name == sym_Poison) {
                    return new_type_info(sym_Poison, 0);
                }

                if (is_type_parameter(c, lhs->name) || is_type_parameter(c, rhs->name)) {
                    if (!type_equals(lhs, rhs)) {
                        error_compile(node, ERR_BINARY_OP_TYPE_MISMATCH, msg->chars, lhs->name->chars, rhs->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }
                    uint32_t sym_idx = add_constant(c->chunk, make_obj((Obj*)msg));
                    emit_inst(c, OP_SEND, make_call_operand(1, (uint16_t)sym_idx));
                    return new_type_info(sym_Boolean, 0);
                }

                bool is_equality = (msg == sym_equal || msg == sym_nequal);
                bool has_null = (lhs->name == sym_Null || rhs->name == sym_Null);

                if (is_equality && has_null) {
                    TypeInfo* non_null = (lhs->name == sym_Null) ? rhs : lhs;
                    if (is_integer_type(non_null->name) ||
                        is_float_type(non_null->name) ||
                        is_decimal_type(non_null->name) ||
                        is_boolean_type(non_null->name)) {
                        error_compile(node, ERR_TYPE_MISMATCH, non_null->name->chars, sym_Null->chars);
                        return new_type_info(sym_Poison, 0);
                    }

                    if (msg == sym_equal)  emit_inst(c, OP_EQUAL, 0);
                    if (msg == sym_nequal) emit_inst(c, OP_NEQUAL, 0);
                    return new_type_info(sym_Boolean, 0);
                }

                // 組み込み基本型 (Integer, Float, Decimal, String) の同型判定
                if (is_integer_type(lhs->name) || is_float_type(lhs->name) ||
                    is_decimal_type(lhs->name) || is_string_type(lhs->name) ||
                    is_boolean_type(lhs->name)) {
                    if (!type_equals(lhs, rhs)) {
                        error_compile(node, ERR_BINARY_OP_TYPE_MISMATCH, msg->chars, lhs->name->chars, rhs->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }
                    if (is_boolean_type(lhs->name) && !is_equality) {
                        error_compile(node, ERR_UNDEFINED_MESSAGE, msg->chars, lhs->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }

                    // 1. 整数型同士
                    if (is_integer_type(lhs->name)) {
                        if (msg == sym_equal)       emit_inst(c, OP_EQUAL_INT, 0);
                        else if (msg == sym_nequal) emit_inst(c, OP_NEQUAL_INT, 0);
                        else if (msg == sym_less)   emit_inst(c, OP_LESS_INT, 0);
                        else if (msg == sym_gt)     emit_inst(c, OP_GREAT_INT, 0);
                        else if (msg == sym_nless)  emit_inst(c, OP_NLESS_INT, 0);
                        else if (msg == sym_ngt)    emit_inst(c, OP_NGREAT_INT, 0);
                        return new_type_info(sym_Boolean, 0);
                    }

                    // 2. Float 同士
                    if (is_float_type(lhs->name)) {
                        if (msg == sym_equal)       emit_inst(c, OP_EQUAL_FLOAT, 0);
                        else if (msg == sym_nequal) emit_inst(c, OP_NEQUAL_FLOAT, 0);
                        else if (msg == sym_less)   emit_inst(c, OP_LESS_FLOAT, 0);
                        else if (msg == sym_gt)     emit_inst(c, OP_GREAT_FLOAT, 0);
                        else if (msg == sym_nless)  emit_inst(c, OP_NLESS_FLOAT, 0);
                        else if (msg == sym_ngt)    emit_inst(c, OP_NGREAT_FLOAT, 0);
                        return new_type_info(sym_Boolean, 0);
                    }

                    // 3. Decimal / String
                    if (msg == sym_equal)       emit_inst(c, OP_EQUAL, 0);
                    else if (msg == sym_nequal) emit_inst(c, OP_NEQUAL, 0);
                    else if (msg == sym_less)   emit_inst(c, OP_LESS, 0);
                    else if (msg == sym_gt)     emit_inst(c, OP_GREAT, 0);
                    else if (msg == sym_nless)  emit_inst(c, OP_NLESS, 0);
                    else if (msg == sym_ngt)    emit_inst(c, OP_NGREAT, 0);
                    return new_type_info(sym_Boolean, 0);
                }

                // 自作クラスの比較演算子オーバーロード
                ClassDef* klass = resolve_class_from_type(c, lhs);
                if (klass == NULL) {
                    error_compile(node, ERR_CLASS_NOT_REGISTERED, lhs->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                if (klass->is_enum) {
                    if (!is_equality) {
                        error_compile(node, ERR_UNDEFINED_MESSAGE, msg->chars, klass->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }
                    if (!type_equals(lhs, rhs)) {
                        error_compile(node, ERR_BINARY_OP_TYPE_MISMATCH, msg->chars, lhs->name->chars, rhs->name->chars);
                        return new_type_info(sym_Poison, 0);
                    }
                    if (msg == sym_equal)       emit_inst(c, OP_EQUAL_INT, 0);
                    else if (msg == sym_nequal) emit_inst(c, OP_NEQUAL_INT, 0);
                    return new_type_info(sym_Boolean, 0);
                }

                TypeInfo* method_type = find_method_type(klass, msg);
                if (method_type == NULL) {
                    error_compile(node, ERR_UNDEFINED_MESSAGE, msg->chars, klass->name->chars);
                    return new_type_info(sym_Poison, 0);
                }

                // 型チェック (rhs が引数型と一致するか)
                if (method_type->type_arg_count < 2 || !is_assignable(c, method_type->type_args[0], rhs)) {
                    error_compile(node, ERR_ARG_TYPE_MISMATCH, 1,
                                  type_to_string(method_type->type_args[0]),
                                  type_to_string(rhs));
                    return new_type_info(sym_Poison, 0);
                }

                // vtable インデックスを取得して、argc: 1 で直接呼び出し命令を発行！
                int vtable_idx = get_vtable_index(klass, msg);
                if (vtable_idx == -1) {
                    error_compile(node, ERR_UNDEFINED_CLASS_METHOD, klass->name->chars, msg->chars);
                    return new_type_info(sym_Poison, 0);
                }
                emit_inst(c, OP_INVOKE_VIRTUAL, make_call_operand(1, vtable_idx));

                return method_type->type_args[1];
            }

            if (msg == sym_assign) {
                return compile_assignment(c, node);
            }

            if (is_self && c->is_method && !c->is_static_method &&
                c->current_class != NULL && node->send.args == NULL) {
                Symbol* fmsg = resolve_member_alias(c, c->current_class, msg, true);
                int field_idx = find_field_index(c->current_class, fmsg);
                if (field_idx != -1) {
                    emit_inst(c, OP_GET_SELF_FIELD, (uint32_t)field_idx);
                    return c->current_class->field_infos[field_idx].type;
                }
            }

            if (node->send.receiver->kind == AST_IDENTIFIER) {
                Symbol* rec_sym = node->send.receiver->identifier.name;
                if (resolve_local(c, rec_sym) == -1 && resolve_upvalue(c, rec_sym) == -1) {
                    ClassDef* enum_klass = resolve_class(c, rec_sym);
                    if (enum_klass != NULL && enum_klass->is_enum) {
                        if (node->send.args != NULL) {
                            error_compile(node, ERR_UNDEFINED_CLASS_METHOD, msg->chars, enum_klass->name->chars);
                            return new_type_info(sym_Poison, 0);
                        }
                        int static_idx = find_static_field_index(enum_klass, msg);
                        if (static_idx == -1) {
                            error_compile(node, ERR_ENUM_MEMBER_NOT_FOUND, enum_klass->name->chars, msg->chars);
                            return new_type_info(sym_Poison, 0);
                        }

                        if (enum_klass->is_native_enum) {
                            Symbol* global_sym = enum_klass->canonical_id ? enum_klass->canonical_id : enum_klass->name;
                            uint32_t class_sym_idx = add_constant(c->chunk, make_obj((Obj*)global_sym));
                            emit_inst(c, OP_GET_GLOBAL, class_sym_idx);
                            emit_inst(c, OP_GET_STATIC, (uint32_t)static_idx);
                        } else {
                            emit_constant(c, enum_klass->static_default_values[static_idx]);
                        }
                        return enum_klass->static_field_infos[static_idx].type;
                    }
                }
            }

            // インスタンスメソッド呼び出し (レシーバを push してから型解決へ)
            bool saved_multi = c->allow_multi_return;
            bool saved_rhs   = c->in_assign_rhs;
            c->allow_multi_return = false;
            c->in_assign_rhs      = false;

            TypeInfo* rec_type = compile_expression(c, node->send.receiver);

            c->allow_multi_return = saved_multi;
            c->in_assign_rhs      = saved_rhs;

            return resolve_method_call_type(c, node, rec_type);
        }

        case AST_INDEX_ACCESS: {
            TypeInfo* target_type = compile_expression(c, node->index_access.target);
            TypeInfo* index_type  = compile_expression(c, node->index_access.index);

            if (target_type->name == sym_Poison || index_type->name == sym_Poison) {
                return new_type_info(sym_Poison, 0);
            }

            if (!is_list_type(target_type->name) && !is_string_type(target_type->name) &&
                target_type->name != sym_Auto) {
                error_compile(node->index_access.target, ERR_INDEX_TARGET_INVALID, target_type->name->chars);
                return new_type_info(sym_Poison, 0);
            }

            // 添字は整数型でなければならない
            if (!is_integer_type(index_type->name) && index_type->name != sym_Auto) {
                error_compile(node->index_access.index, ERR_INDEX_KEY_NOT_INT, index_type->name->chars);
                return new_type_info(sym_Poison, 0);
            }

            emit_inst(c, OP_INDEX_GET, 0);

            // 型推論: List<T> なら T、String なら String を返す
            if (is_list_type(target_type->name)) {
                if (target_type->type_arg_count > 0 && target_type->type_args[0] != NULL) {
                    return target_type->type_args[0];
                }
                return new_type_info(sym_Auto, 0);
            } else if (is_string_type(target_type->name)) {
                return new_type_info(sym_String, 0);
            }

            return new_type_info(sym_Auto, 0);
        }
        case AST_CONSTRUCT: {
            // 1. クラス名の取得 (単体識別子 or ジェネリクス付き AST_CLASS)
            Symbol* class_name = NULL;
            if (node->construct.class_node->kind == AST_IDENTIFIER) {
                class_name = node->construct.class_node->identifier.name;
            } else if (node->construct.class_node->kind == AST_CLASS) {
                class_name = node->construct.class_node->klass.classname->identifier.name;
            }

            ClassDef* klass = resolve_class(c, class_name);
            if (klass == NULL) {
                error_compile(node, ERR_CLASS_NOT_REGISTERED, class_name ? class_name->chars : "unknown");
                emit_constant(c, make_nil());
                return new_type_info(sym_Poison, 0);
            }
            Symbol* name = klass->name;
            if (klass->is_interface) {
                error_compile(node, ERR_CANNOT_INSTANTIATE_INTERFACE, class_name->chars);
                emit_constant(c, make_nil());
                return new_type_info(sym_Poison, 0);
            }
            if (klass->is_enum) {
                error_compile(node, ERR_CANNOT_INSTANTIATE_ENUM, class_name->chars);
                emit_constant(c, make_nil());
                return new_type_info(sym_Poison, 0);
            }
            // 2. ジェネリクスを反映した具象型の構築 
            TypeInfo* target_type = build_type_info(c, node->construct.class_node);

            if (name == sym_List) {
                ASTNode* args[MAX_ARGS];
                int actual_argc = 0;
                collect_args(node->construct.args, args, &actual_argc, MAX_ARGS);

                TypeInfo* elem_type = (target_type && target_type->type_arg_count > 0)
                                      ? target_type->type_args[0]
                                      : NULL;
        
                for (int i = 0; i < actual_argc; i++) {
                    TypeInfo* arg_t = compile_expression(c, args[i]);

                    if (elem_type == NULL)  elem_type = arg_t;
                    else {
                        // 期待される要素型との不一致をチェック
                        if (!is_assignable(c, elem_type, arg_t)) {
                            error_compile(args[i], ERR_TYPE_MISMATCH,
                                          type_to_string(elem_type),
                                          type_to_string(arg_t));
                        }
                    }
                }
        
                // 最速の OP_BUILD_LIST を発行 
                emit_inst(c, OP_BUILD_LIST, (uint32_t)actual_argc);
        
                // 推論された要素型を持つ List<T> を構築して返す
                TypeInfo* list_type = new_type_info(sym_List, 1);
                list_type->type_args[0] = elem_type ? elem_type : new_type_info(sym_Auto, 0);
                return list_type;
            }
                
            // 3. init のシグネチャ取得
            TypeInfo* formal_init_type = find_method_type(klass, sym_init);

            // 4. 実引数の収集
            ASTNode* args[16];
            int actual_argc = 0;
            collect_args(node->construct.args, args, &actual_argc, 16);

            int min_argc = formal_init_type ? formal_init_type->min_param_count : 0;
            int max_argc = formal_init_type ? formal_init_type->param_count : 0;
            
            // 可変長引数 (...) を持っているか判定
            bool has_ellipsis = (formal_init_type && max_argc > 0 && 
                                 formal_init_type->type_args[max_argc - 1]->name == sym_ellipsis);

            // 5. 引数の個数チェック
            if (has_ellipsis) {
                if (actual_argc < min_argc) {
                    error_compile(node, ERR_METHOD_ARITY_RANGE, "init", min_argc, max_argc, actual_argc);
                    emit_constant(c, make_nil());
                    return new_type_info(sym_Poison, 0);
                }
            } else {
                if (actual_argc < min_argc || actual_argc > max_argc) {
                    if (min_argc == max_argc) {
                        error_compile(node, ERR_METHOD_ARITY_MISMATCH, "init", max_argc, actual_argc);
                    } else {
                        error_compile(node, ERR_METHOD_ARITY_RANGE, "init", min_argc, max_argc, actual_argc);
                    }
                    emit_constant(c, make_nil());
                    return new_type_info(sym_Poison, 0);
                }
            }

            // 6. クラスオブジェクトのロード & インスタンス生成
            Symbol* global_sym = klass->canonical_id ? klass->canonical_id : klass->name;
            uint32_t class_sym_idx = add_constant(c->chunk, make_obj((Obj*)global_sym));
            emit_inst(c, OP_GET_GLOBAL, class_sym_idx);
            emit_inst(c, OP_NEW_INSTANCE, 0);

            // 7. インスタンスの複製 (1つは戻り値、1つは init のレシーバ用)
            emit_inst(c, OP_DUP, 0);

            // 8. 各実引数の評価 & 型チェック
            for (int i = 0; i < actual_argc; i++) {
                TypeInfo* arg_type = compile_expression(c, args[i]);
                TypeInfo* expected_type = NULL;

                if (formal_init_type) {
                    if (i < max_argc && formal_init_type->type_args[i]->name != sym_ellipsis) {
                        expected_type = formal_init_type->type_args[i];
                    } else if (has_ellipsis) {
                        // 可変長引数の場合: 
                        // target_type (例: List Integer) に型引数があればそれを期待型にする！
                        if (target_type != NULL && target_type->type_arg_count > 0) {
                            expected_type = target_type->type_args[0];
                        } else {
                            expected_type = formal_init_type->type_args[max_argc - 1];
                        }
                    }
                }

                // expected_type が sym_ellipsis (型指定なし) 以外なら厳格に型チェック！
                if (expected_type != NULL && expected_type->name != sym_ellipsis && 
                    !is_assignable(c, expected_type, arg_type)) {
                    error_compile(args[i], ERR_METHOD_ARG_TYPE_MISMATCH, sym_init->chars, i + 1,
                                  type_to_string(expected_type),
                                  type_to_string(arg_type));
                }
            }

            // 9. デフォルト引数の補完 (可変長でない場合のみ)
            if (!has_ellipsis) {
                for (int i = actual_argc; i < max_argc; i++) {
                    emit_constant(c, formal_init_type->default_values[i]);
                }
            }

            // 10. init (vtable スロット 0) を呼び出し
            int emit_argc = has_ellipsis ? actual_argc : max_argc;
            emit_inst(c, OP_INVOKE_VIRTUAL, make_call_operand((uint8_t)emit_argc, 0));

            // 11. init の戻り値を破棄
            emit_inst(c, OP_POP, 0);

            // 12. 式の評価結果として、ジェネリクスを反映した具象型を返す！
            return target_type ? target_type : (klass->type ? klass->type : new_type_info(class_name, 0));
        }
        case AST_LIST_LITERAL: {
            // 1. カンマ区切りの AST_STMT ツリーを配列に展開
            ASTNode* elems[MAX_ELEMENTS];
            int elem_count = 0;
            collect_args(node->list_literal.elements, elems, &elem_count, MAX_ELEMENTS);
        
            TypeInfo* elem_type = NULL;
        
            // 2. 各要素式を評価してスタックへ push
            for (int i = 0; i < elem_count; i++) {
                TypeInfo* t = compile_expression(c, elems[i]);
                if (elem_type == NULL && t != NULL) {
                    elem_type = t;
                }
            }
        
            // 3. VM の OP_BUILD_LIST を発行 (引数は要素数)
            emit_inst(c, OP_BUILD_LIST, (uint32_t)elem_count);
        
            // 4. 型推論: List<elem_type>
            TypeInfo* list_type = new_type_info(sym_List, 1);
            list_type->type_args[0] = (elem_type != NULL) ? elem_type : new_type_info(sym_Auto, 0);
            return list_type;
        }

        case AST_UNARY: {
            Symbol* op = node->unary.op;

            if (op == sym_minus) {
                // リテラルは fold_constants で処理済み。変数・式の場合は型を先に推論 or 0 を積む
                // まず 0 をスタックに積む（Decimal の場合だけ 0.0d に差し替え）
                ASTNode* opnd = node->unary.operand;
                TypeInfo* peek_t = (opnd->kind == AST_IDENTIFIER) ? peek_identifier_type(c, opnd) : NULL;

                if (peek_t && is_decimal_type(peek_t->name)) {
                    ASTNode* zero_lit = create_literal_node(TOKEN_FLOAT, new_string("0.0", 3));
                    TypeInfo* dummy = NULL;
                    Value z_dec = parse_ast_literal_with_expected(zero_lit, peek_t, &dummy);
                    emit_constant(c, z_dec);
                    TypeInfo* t = compile_expression(c, opnd);
                    if (t->name == sym_Poison) return t;
                    emit_inst(c, OP_SUB_DEC, 0);
                    return t;
                }

                // Integer / Float の場合: 一旦 dummy の int(0) を積んでから operand を評価し、
                // operand が Float ならパッチまたは Float の 0.0 で計算する
                int zero_inst_idx = c->chunk->count;
                emit_constant(c, make_int(0));

                TypeInfo* t = compile_expression(c, opnd);
                if (t == NULL || t->name == sym_Poison) return new_type_info(sym_Poison, 0);

                if (is_integer_type(t->name)) {
                    emit_inst(c, OP_SUB_INT, 0);
                    return t;
                }
                if (is_float_type(t->name)) {
                    // 先に積んだ定数を 0.0 (Float) に差し替える！
                    uint32_t fzero_idx = add_constant(c->chunk, make_float(0.0));
                    c->chunk->code[zero_inst_idx] = make_inst(OP_CONSTANT, fzero_idx);
                    emit_inst(c, OP_SUB_FLOAT, 0);
                    return t;
                }
                if (is_decimal_type(t->name)) {
                    // (a + b) のような式で Decimal が返った場合用
                    ASTNode* zero_lit = create_literal_node(TOKEN_FLOAT, new_string("0.0", 3));
                    TypeInfo* dummy = NULL;
                    Value z_dec = parse_ast_literal_with_expected(zero_lit, t, &dummy);
                    uint32_t dzero_idx = add_constant(c->chunk, z_dec);
                    c->chunk->code[zero_inst_idx] = make_inst(OP_CONSTANT, dzero_idx);
                    emit_inst(c, OP_SUB_DEC, 0);
                    return t;
                }

                error_compile(node, ERR_NON_NUMERIC_OPERATION, "-", t->name->chars);
                return new_type_info(sym_Poison, 0);
            }

            // op == sym_not / sym_bnot
            TypeInfo* operand_type = compile_expression(c, node->unary.operand);
            if (operand_type == NULL || operand_type->name == sym_Poison) {
                return new_type_info(sym_Poison, 0);
            }

            if (op == sym_not) {
                if (!is_boolean_type(operand_type->name) && operand_type->name != sym_Auto) {
                    error_compile(node, ERR_LOGICAL_OP_TYPE, "!", operand_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }
                emit_inst(c, OP_NOT, 0);
                return new_type_info(sym_Boolean, 0);
            }

            if (op == sym_bnot) {
                if (!is_integer_type(operand_type->name)) {
                    error_compile(node, ERR_TYPE_MISMATCH, sym_Integer->chars, operand_type->name->chars);
                    return new_type_info(sym_Poison, 0);
                }
                emit_inst(c, OP_BNOT, 0);
                return operand_type;
            }
            return new_type_info(sym_Poison, 0);
        }

            
        default:
            compile(c, node);
            return new_type_info(sym_Poison, 0);
    }
}

static void type_to_string_rec(TypeInfo* type, char* out, size_t max_len) 
{
    if (type == NULL) {
        strncat(out, "unknown", max_len - strlen(out) - 1);
        return;
    }
    if (type->name == sym_Auto) {
        strncat(out, builtin_from_canonical("Auto", current_lang), max_len - strlen(out) - 1);
        return;
    }

    // 1. 高階関数の場合: Function(引数...; 戻り値...)
    if (type->name == sym_Function) {
        strncat(out, builtin_from_canonical("Function", current_lang), max_len - strlen(out) - 1);
        strncat(out, "(", max_len - strlen(out) - 1);

        // 引数リスト (0個なら何も出力されない)
        for (int i = 0; i < type->param_count; i++) {
            if (i > 0) strncat(out, ", ", max_len - strlen(out) - 1);
            type_to_string_rec(type->type_args[i], out, max_len);
        }

        // 必ずセミコロンを出力
        strncat(out, ";", max_len - strlen(out) - 1);

        // 戻り値リスト (0個なら何も出力されない)
        int ret_count = type->type_arg_count - type->param_count;
        if (ret_count > 0) {
            strncat(out, " ", max_len - strlen(out) - 1);
            for (int i = 0; i < ret_count; i++) {
                if (i > 0) strncat(out, ", ", max_len - strlen(out) - 1);
                type_to_string_rec(type->type_args[type->param_count + i], out, max_len);
            }
        }

        strncat(out, ")", max_len - strlen(out) - 1);
        return;
    }

    // 2. ジェネリクス・クラス型の場合 (例: List Integer)
    if (type->type_arg_count > 0) {
        const char* disp = type->name ? builtin_from_canonical(type->name->chars, current_lang) : "unknown";
        strncat(out, disp, max_len - strlen(out) - 1);
        strncat(out, "<", max_len - strlen(out) - 1);
        for (int i = 0; i < type->type_arg_count; i++) {
            if (i > 0) strncat(out, ", ", max_len - strlen(out) - 1);
            type_to_string_rec(type->type_args[i], out, max_len);
        }
        strncat(out, ">", max_len - strlen(out) - 1);
        return;
    }

    // 3. 通常クラス・基本型
    const char* disp = type->name ? builtin_from_canonical(type->name->chars, current_lang) : "unknown";
    strncat(out, disp, max_len - strlen(out) - 1);
}

char* type_to_string(TypeInfo* type) 
{
    static char bufs[4][256];
    static int buf_idx = 0;

    // 呼ぶたびに bufs[0] -> bufs[1] -> bufs[2] -> bufs[3] と切り替わる！
    char* buf = bufs[buf_idx];
    buf_idx = (buf_idx + 1) % 4;

    buf[0] = '\0';
    type_to_string_rec(type, buf, 256);
    return buf;
}
