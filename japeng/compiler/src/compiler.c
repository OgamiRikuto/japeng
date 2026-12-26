#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "compiler_internal.h"
#include "object.h"

static bool is_clause_msg(ASTNode* node, Symbol* sym)
{
    return (node != NULL && node->kind == AST_SEND &&
            node->send.message != NULL &&
            node->send.message->identifier.name != NULL &&
            node->send.message->identifier.name == sym);
}

static bool is_chain_clause(ASTNode* node)
{
    if (node == NULL) return false;
    if (node->kind == AST_SEND) {
        return is_clause_msg(node, sym_elif) || is_clause_msg(node, sym_else);
    }
    if (node->kind == AST_STMT) {
        return is_chain_clause(node->stmt.left);
    }
    return false;
}

static bool is_if_chain(ASTNode* node)
{
    if (node == NULL) return false;
    // 単体の if
    if (is_clause_msg(node, sym_if)) return true;

    // if から始まるチェイン (AST_STMT の左が if)
    if (node->kind == AST_STMT && is_clause_msg(node->stmt.left, sym_if)) {
        return is_chain_clause(node->stmt.right);
    }
    return false;
}

static void emit_with_cleanup(Compiler* c) 
{
    for (int i = c->with_depth - 1; i >= 0; i--) {
        emit_close_resource(c, c->with_slots[i]);
    }
}

void compile_statement_node(Compiler* c, ASTNode* node) 
{
    if (node == NULL) return;

    if (node->kind == AST_STMT) {
        compile(c, node);
        return;
    }

    int depth_before = c->stack_depth;
    int locals_before = c->local_count;
    c->last_expr_type = NULL;

    compile(c, node);

    // 式文の末尾処理（余分な戻り値を捨てる）
    if (node->kind == AST_SEND && node->send.message != NULL) {
        Symbol* msg = node->send.message->identifier.name;

        // 1. 宣言代入 (単数・複数) はスロットに値を残すため POP しない
        if (node->send.receiver != NULL && node->send.receiver->kind == AST_VAR_DECL) 
            return;

        // 2. 再代入 (x is 10; や a, b are ...) は内部で POP 済みのため POP しない
        if (msg == sym_assign || is_compound_operator(msg))
            return;

        // 3. 制御構文は自前でスタックを整合させているので POP しない
        if (msg == sym_if || msg == sym_repeat || 
            msg == sym_switch || msg == sym_each ||
            msg == sym_with) {
            return;
        }

        // 通常のメッセージ送信（式文: 10 println; など）のみ戻り値を破棄
        if (is_error_type(c, c->last_expr_type)) {
            emit_auto_error_handle(c);
        } else {
            emit_inst(c, OP_POP, 0);
        }
    }
#ifndef __EMSCRIPTEN__
    int expected_increase = c->local_count - locals_before;
    int actual_increase = c->stack_depth - depth_before;

    if (actual_increase != expected_increase) {
        fprintf(stderr, "\033[1;31m[スタック異常検知] %s:%d: "
                        "期待される増加: +%d, 実際の増加: +%d (スタック深さ: %d -> %d)\033[0m\n",
                node->loc.filename ? node->loc.filename : "unknown",
                node->loc.line, expected_increase, actual_increase,
                depth_before, c->stack_depth);
        assert(actual_increase == expected_increase && "文の実行後にスタックのリークまたは過剰POPが発生しました！");
    }
#endif
}       

void compile(Compiler* c, ASTNode* node)
{
    if (node == NULL) return;

    if (c->enclosing == NULL && c->class_bindings == NULL && c->filename != NULL) {
        c->class_bindings = new_table(16);
        import_same_directory_classes(c, c->filename);
    }
#if DEBUG_COMPILE_KIND
    fprintf(stderr, "[COMPILE] kind=%d\n", node->kind);
#endif

    switch(node->kind) {
        case AST_IMPORT:
            compile_import(c, node);
            break;
        // 値（式）
        case AST_LITERAL:
        case AST_IDENTIFIER:
        case AST_BLOCK:
            compile_expression(c, node);
            break;
        
        case AST_VAR_DECL:
            compile_var_decl(c, node);
            break;
        
        case AST_SEND: {
            if (is_if_chain(node)) {
                compile_if_chain(c, node);
                return;
            }
            Symbol* msg_sym = node->send.message->identifier.name;
            bool is_self = (node->send.receiver->kind == AST_IDENTIFIER &&
                            node->send.receiver->identifier.name == sym_self);

            if (compile_compound_assignment(c, node)) break;

            // AST_SEND 内の代入処理
            if (msg_sym == sym_assign) {
                compile_assignment(c, node);
                break;
            }
            /* if */
            if (is_self && msg_sym == sym_if) {
                compile_if(c, node);
                break;
            }
            /* repeat */
            if (msg_sym == sym_repeat) {
                compile_repeat(c, node);
                break;
            }
            /* switch */
            if (is_self && msg_sym == sym_switch) {
                compile_switch(c, node);
                break;
            }

            /* each */
            if (msg_sym == sym_each) {
                compile_each(c, node);
                break;
            }

            if (msg_sym == sym_with) {
                compile_with(c, node);
                break;
            }

            // ★ 通常のメッセージ送信（メソッド呼び出し、演算子、ローカル関数）
            compile_mesage_send(c, node, msg_sym);
            break;
        }

        case AST_BREAK:
            compile_break(c, node);
            break;

        case AST_CONTINUE:
            compile_continue(c, node);
            break;

        case AST_RETURN: {
            ASTNode* exprs[16];
            int expr_count = 0;

            if (node->ret.expr != NULL) {
                collect_args(node->ret.expr, exprs, &expr_count, 16);
            }

            // =========================================================
            // トップレベル (main.je 直下) の return: プロセスの終了コードを返す
            // =========================================================
            if (c->enclosing == NULL) {
                if (expr_count > 1) {
                    error_compile(node, ERR_ARITY_MISMATCH, 1, expr_count);
                    break;
                }

                if (expr_count == 1) {
                    TypeInfo* actual_type = compile_expression(c, exprs[0]);
                    TypeInfo* expected = new_type_info(sym_Integer, 0);

                    if (!is_assignable(c, expected, actual_type)) {
                        error_compile(exprs[0], ERR_RETURN_TYPE_MISMATCH,
                                      expected->name->chars, actual_type->name->chars);
                    }
                } else {
                    // 式なし return; は正常終了 0 扱い
                    emit_constant(c, make_int(0));
                }

                // トップレベル脱出前の with クリーンアップ
                emit_with_cleanup(c);

                emit_inst(c, OP_RETURN, 1);
                break;
            }

            // =========================================================
            // ブロック (関数) 内の厳格チェック
            // =========================================================
            if (c->expected_ret_count == 1 && c->expected_ret_types[0]->name == sym_Void) {
                if (expr_count > 0) {
                    TypeInfo* actual = compile_expression(c, exprs[0]);
                    error_compile(node, ERR_RETURN_VALUE_IN_VOID_FUNC, actual->name->chars);
                    emit_with_cleanup(c); // エラー時もスタック整合のためクリーンアップ
                    emit_inst(c, OP_RETURN, 0);
                    break;
                }
            } else if (c->expected_ret_count > 0 && expr_count == 0) {
                error_compile(node, ERR_RETURN_EMPTY_IN_VALUE_FUNC, c->expected_ret_types[0]->name->chars);
                emit_with_cleanup(c);
                emit_inst(c, OP_RETURN, 0);
                break;
            }

            if (expr_count == 0) {
                emit_with_cleanup(c);
                if (c->is_method) {
                    emit_inst(c, OP_GET_LOCAL, 0);
                } else {
                    emit_constant(c, make_nil());
                }
                emit_inst(c, OP_RETURN, 1);
            } else {
                // 戻り値式（1個または多値）をスタックに評価
                for (int i = 0; i < expr_count; i++) {
                    TypeInfo* actual_type = compile_expression(c, exprs[i]);
                    if (i < c->expected_ret_count) {
                        TypeInfo* expected = c->expected_ret_types[i];
                        if (expected != NULL && !is_assignable(c, expected, actual_type)) {
                            error_compile(exprs[i], ERR_RETURN_TYPE_MISMATCH,
                                          expected->name ? expected->name->chars : "unknown",
                                          actual_type ? actual_type->name->chars : "nil");
                        }
                    }
                }

                // 戻り値をスタックに積んだ状態で with クリーンアップを実行
                emit_with_cleanup(c);

                emit_inst(c, OP_RETURN, (uint32_t)expr_count);
            }
            break;
        }

        case AST_CLASS_DEF:
        case AST_ENUM_DEF:
            compile_class_def(c, node);
            break;

        case AST_STMT:
            if (is_if_chain(node)) {
                compile_if_chain(c, node);
                return;
            }
            if (node->stmt.left)  compile_statement_node(c, node->stmt.left);
            if (node->stmt.right) compile_statement_node(c, node->stmt.right);
            break;

        case AST_UNARY:
            compile_expression(c, node);
            break;
        default: 
            error_compile(node, ERR_UNHANDLED_AST_KIND, node->kind);
            break;
    }
}
