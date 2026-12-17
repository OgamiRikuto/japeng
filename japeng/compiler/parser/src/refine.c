#include "ast.h"
#include "common.h"
#include <string.h>
#include <stdbool.h>

// -----------------------------------------------------------------------------
// 1. 演算子シンボルから優先順位（数値が高いほど優先）を取得
// -----------------------------------------------------------------------------
static int get_binary_precedence(const Symbol* op) {
    if (!op) return 0;

    // 乗除・剰余
    if (op == sym_multi || op == sym_div || op == sym_rem) {
        return 60;
    }
    // 加減
    if (op == sym_plus || op == sym_minus) {
        return 50;
    }
    // ビットシフト
    if (op == sym_shl || op == sym_shr) {
        return 45;
    }
    // ★ ビット演算 (&, ^, |)
    if (op == sym_band) {
        return 40;
    }
    if (op == sym_bxor) {
        return 38;
    }
    if (op == sym_bor) {
        return 36;
    }
    // 大小比較
    if (op == sym_gt || op == sym_less || 
        op == sym_ngt || op == sym_nless) {
        return 30;
    }
    // 等値比較
    if (op == sym_equal || op == sym_nequal) {
        return 20;
    }
    if (op == sym_and) {
        return 16;
    }
    if (op == sym_or) {
        return 14;
    }
    // 代入系演算子
    if (op == sym_assign || 
        op == sym_plus_eq || op == sym_minus_eq ||
        op == sym_multi_eq || op == sym_div_eq ||
        op == sym_band_eq || op == sym_bor_eq ||
        op == sym_bxor_eq || op == sym_shl_eq || op == sym_shr_eq) {
        return 10;
    }

    return 0;
}

// ノードが二項演算子（単一引数を持つ演算子メッセージ送信）か判定
static bool is_binary_op_node(const ASTNode* node) {
    if (!node || node->kind != AST_SEND) return false;
    if (!node->send.receiver || !node->send.message || !node->send.args) return false;
    
    if (node->send.args->kind == AST_STMT) return false;
    if (node->send.message->kind != AST_IDENTIFIER) return false;

    // 優先度が 0 より大きい（登録された演算子である）こと
    Symbol* op = node->send.message->identifier.name;
    return get_binary_precedence(op) > 0;
}

// 括弧で保護されていない（親から回転可能な）二項演算ノードか判定
static bool is_unparenthesized_binary_op(const ASTNode* node) {
    if (!node || node->is_parenthesized) return false;
    return is_binary_op_node(node);
}

// -----------------------------------------------------------------------------
// 2. 木の回転と優先順位の補正
// -----------------------------------------------------------------------------
// 二項演算ノードの木を優先順位に従って回転・組み替えるコア関数
static ASTNode* rotate_binary_op(ASTNode* node) {
    if (!is_binary_op_node(node)) return node;

    // 左辺（receiver）が括弧なしの二項演算ノードの場合のチェック
    // 構造: (A op_left B) op_root C
    ASTNode* left = node->send.receiver;
    if (is_unparenthesized_binary_op(left)) {
        Symbol* op_root = node->send.message->identifier.name;
        Symbol* op_left = left->send.message->identifier.name;

        int prec_root = get_binary_precedence(op_root);
        int prec_left = get_binary_precedence(op_left);

        // 例: (1 + 2) * 3 のように、親（*）の方が左の子（+）よりも優先度が高い場合
        // 期待する構造: 1 + (2 * 3)
        if (prec_root > prec_left) {
            ASTNode* a = left->send.receiver;
            ASTNode* b = left->send.args;
            ASTNode* c = node->send.args;

            // 括弧フラグを新しいルート（left）へ引き継ぐ
            bool was_paren = node->is_parenthesized;
            node->is_parenthesized = false;
            left->is_parenthesized = was_paren;

            // node（*）のレシーバを B に、引数を C に付け替えて (B * C) を構成
            node->send.receiver = b;
            node->send.args = c;

            // left（+）のレシーバを A に、引数を (B * C) に付け替えて A + (B * C) を構成
            left->send.receiver = a;
            left->send.args = node;

            // 付け替えたサブツリーに対して再帰的にさらに回転が必要かチェック
            left->send.args = rotate_binary_op(left->send.args);
            return rotate_binary_op(left);
        }
    }

    ASTNode* right = node->send.args;
    if (is_unparenthesized_binary_op(right)) {
        Symbol* op_root = node->send.message->identifier.name;
        Symbol* op_right = right->send.message->identifier.name;

        int prec_root = get_binary_precedence(op_root);
        int prec_right = get_binary_precedence(op_right);

        // 親の優先度が高い、または同優先度で左結合（代入 10 以外）の場合に左回転
        bool should_rotate = (prec_root > prec_right) ||
                             (prec_root == prec_right && prec_root > 10);

        if (should_rotate) {
            ASTNode* a = node->send.receiver;
            ASTNode* b = right->send.receiver;
            ASTNode* c = right->send.args;

            // 括弧フラグを新しいルート（right）へ引き継ぐ
            bool was_paren = node->is_parenthesized;
            node->is_parenthesized = false;
            right->is_parenthesized = was_paren;

            // node を (A op_root B) に組み替え
            node->send.receiver = a;
            node->send.args = b;

            // right を ((A op_root B) op_right C) に組み替え
            right->send.receiver = node;
            right->send.args = c;

            // 付け替えた左サブツリーに対して再帰的に回転チェック
            right->send.receiver = rotate_binary_op(right->send.receiver);
            return rotate_binary_op(right);
        }
    }

    return node;
}

// -----------------------------------------------------------------------------
// 3. 全 AST ノードを巡回するメインエントリー
// -----------------------------------------------------------------------------
ASTNode* fix_precedence(ASTNode* node) 
{
    if (!node) return NULL;

    switch (node->kind) {
        case AST_STMT:
            node->stmt.left = fix_precedence(node->stmt.left);
            node->stmt.right = fix_precedence(node->stmt.right);
            break;

        case AST_SEND:
            // まず子ノードをすべて再帰的に補正
            node->send.receiver = fix_precedence(node->send.receiver);
            node->send.message  = fix_precedence(node->send.message);
            node->send.args     = fix_precedence(node->send.args);
            
            // node = rotate_unary_method_call(node);

            // 二項演算メッセージであれば回転ロジックを適用
            node = rotate_binary_op(node);
            break;

        case AST_BLOCK:
            node->block.args = fix_precedence(node->block.args);
            node->block.rets = fix_precedence(node->block.rets);
            node->block.body = fix_precedence(node->block.body);
            break;
        
        case AST_FUNC_TYPE:
            node->func_type.params = fix_precedence(node->func_type.params);
            node->func_type.rets   = fix_precedence(node->func_type.rets);
            break;

        case AST_CLASS_DEF:
            node->class_def.klass = fix_precedence(node->class_def.klass);
            node->class_def.super_class = fix_precedence(node->class_def.super_class);
            node->class_def.from_classes = fix_precedence(node->class_def.from_classes);
            node->class_def.interfaces = fix_precedence(node->class_def.interfaces);
            node->class_def.members = fix_precedence(node->class_def.members);
            break;

        case AST_FIELD_DECL:
            node->field_decl.identifier = fix_precedence(node->field_decl.identifier);
            node->field_decl.type = fix_precedence(node->field_decl.type);
            node->field_decl.from_class = fix_precedence(node->field_decl.from_class);
            node->field_decl.default_data = fix_precedence(node->field_decl.default_data);
            break;

        case AST_VAR_DECL:
            node->var_decl.identifier = fix_precedence(node->var_decl.identifier);
            node->var_decl.type = fix_precedence(node->var_decl.type);
            break;

        case AST_RETURN:
            node->ret.expr = fix_precedence(node->ret.expr);
            break;
            
        case AST_INDEX_ACCESS:
            node->index_access.target = fix_precedence(node->index_access.target);
            node->index_access.index  = fix_precedence(node->index_access.index);
            break;

        case AST_CONSTRUCT:
            node->construct.class_node = fix_precedence(node->construct.class_node);
            node->construct.args = fix_precedence(node->construct.args);
            break;
        
        case AST_UNARY:
            node->unary.operand = fix_precedence(node->unary.operand);
            break;

        // 葉ノード（リテラル、識別子、break/continue など）は何もしない
        case AST_LITERAL:
        case AST_IDENTIFIER:
        case AST_CLASS:
        case AST_BREAK:
        case AST_CONTINUE:
        default:
            break;
    }

    return node;
}

Value parse_ast_literal(ASTNode* node);

// 左右が両方とも整数リテラルの場合、コンパイル時に計算して 1 つのリテラルノードに潰す
static ASTNode* try_fold_int_binary(ASTNode* node) {
    if (!node || !node->send.receiver || !node->send.args || !node->send.message) {
        return node;
    }
    ASTNode* left  = node->send.receiver;
    ASTNode* right = node->send.args;

    if (node->send.message->kind != AST_IDENTIFIER) return node;

    Symbol* op  = node->send.message->identifier.name;

    // 両辺が TOKEN_INTEGER かチェック
    if (left->kind != AST_LITERAL || left->literal.kind != TOKEN_INTEGER) return node;
    if (right->kind != AST_LITERAL || right->literal.kind != TOKEN_INTEGER) return node;

    // 左右の値をパース
    Value v1 = parse_ast_literal(left);
    Value v2 = parse_ast_literal(right);

    // 左右が SmallInteger 同士の場合
    if (is_int(v1) && is_int(v2)) {
        int32_t a = as_int(v1);
        int32_t b = as_int(v2);
        int32_t res;
        bool overflow = false;

        if (op == sym_plus) {
            overflow = __builtin_add_overflow(a, b, &res);
        } else if (op == sym_minus) {
            overflow = __builtin_sub_overflow(a, b, &res);
        } else if (op == sym_multi) {
            overflow = __builtin_mul_overflow(a, b, &res);
        } else if (op == sym_div) {
            if (b == 0) return node; // ゼロ除算は畳み込まず実行時エラーに委ねる
            if (a == INT32_MIN && b == -1) overflow = true;
            else res = a / b;
        } else {
            return node; // 対象外演算子
        }

        // オーバーフローしなかった場合: 新しい文字列リテラルノードに差し替え
        if (!overflow) {
            char buf[64];
            int len = snprintf(buf, sizeof(buf), "%d", res);
            return create_literal_node(TOKEN_INTEGER, new_string(buf, len));
        }

        // オーバーフローした場合: 64bit で計算して BigInteger 文字列リテラルへ昇格！
        int64_t wide_res;
        if (op == sym_plus) wide_res = (int64_t)a + (int64_t)b;
        else if (op == sym_minus) wide_res = (int64_t)a - (int64_t)b;
        else if (op == sym_multi) wide_res = (int64_t)a * (int64_t)b;
        else wide_res = -(int64_t)INT32_MIN;

        char buf[64];
        int len = snprintf(buf, sizeof(buf), "%lld", wide_res);
        return create_literal_node(TOKEN_INTEGER, new_string(buf, len));
    }

    // 将来: 片方または両方が BigInteger だった場合も bi_add / bi_mul を呼んで畳み込み可能！
    return node;
}

ASTNode* fold_constants(ASTNode* node) 
{
    if (!node) return NULL;

    switch (node->kind) {
        case AST_STMT:
            node->stmt.left  = fold_constants(node->stmt.left);
            node->stmt.right = fold_constants(node->stmt.right);
            break;

        case AST_SEND:
            node->send.receiver = fold_constants(node->send.receiver);
            node->send.args     = fold_constants(node->send.args);

            // 二項演算メッセージであれば畳み込みを試行
            if (node->send.message && node->send.message->kind == AST_IDENTIFIER) {
                node = try_fold_int_binary(node);
            }
            break;

        case AST_BLOCK:
            node->block.body = fold_constants(node->block.body);
            break;

        case AST_RETURN:
            node->ret.expr = fold_constants(node->ret.expr);
            break;
        
        case AST_INDEX_ACCESS:
            node->index_access.target = fold_constants(node->index_access.target);
            node->index_access.index  = fold_constants(node->index_access.index);
            break;

        case AST_CONSTRUCT:
            node->construct.class_node = fold_constants(node->construct.class_node);
            node->construct.args = fold_constants(node->construct.args);
            break;

        case AST_UNARY: {
            node->unary.operand = fold_constants(node->unary.operand);
            ASTNode* opnd = node->unary.operand;
            if (node->unary.op == sym_minus && opnd != NULL && opnd->kind == AST_LITERAL &&
               (opnd->literal.kind == TOKEN_INTEGER || opnd->literal.kind == TOKEN_FLOAT)) {
                char buf[1024];
                snprintf(buf, sizeof(buf), "-%s", opnd->literal.raw->chars);
                Symbol* neg_raw = new_string(buf, (int)strlen(buf));
                ASTNode* lit = create_literal_node(opnd->literal.kind, neg_raw);
                lit->loc = node->loc;
                return lit;
            }
            break;
        }
            
        default:
            break;
    }

    return node;
}
