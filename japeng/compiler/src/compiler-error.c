#include "compiler-error.h"
#include "builtin_convert.h"
#include "preprocessor.h"
#include "utf8_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

OutputLang current_lang = LANG_EN;
OutputLang compile_lang = LANG_EN;

// =============================================================================
// 1. メッセージ・ラベル 二次元辞書テーブル
// =============================================================================
static const char* const error_table[ERR_COUNT][LANG_COUNT] = {
    // --- システム・CLI・通知メッセージ ---
    [MSG_FORMAT_OVERWRITTEN] = {
        [LANG_EN] = "Code formatted and overwritten: %s",
        [LANG_JA] = "整形上書き完了: %s"
    },
    [ERR_SYS_CANNOT_OPEN_FILE] = {
        [LANG_EN] = "Cannot open file '%s'",
        [LANG_JA] = "ファイル '%s' を開くことができません。"
    },
    [ERR_SYS_INVALID_SOURCE_FILE] = {
        [LANG_EN] = "'%s' is not a valid JapEng source file. Skipped.",
        [LANG_JA] = "'%s' は対象のソースファイルではありません。スキップしました。"
    },
    [ERR_SYS_TOO_MANY_FILES] = {
        [LANG_EN] = "Too many source files (exceeded limit: %s).",
        [LANG_JA] = "ファイル数が上限を超えました (%s)。"
    },
    [ERR_SYS_NO_TARGET_FILE] = {
        [LANG_EN] = "No target files provided.",
        [LANG_JA] = "対象ファイルが指定されていません。"
    },
    [MSG_CACHE_OUTDATED_RECOMPILE] = {
        [LANG_EN] = "Cache version mismatch for '%1$s' (v%2$u -> v%3$u); recompiling.",
        [LANG_JA] = "'%1$s' のキャッシュバージョンが古いため再コンパイルします (v%2$u -> v%3$u)。"
    },

    // --- 構文エラー ---
    [ERR_SYNTAX_GENERIC] = {
        [LANG_EN] = "syntax error: %s",
        [LANG_JA] = "構文エラー: %s"
    },
    [ERR_EXPECTED_SEMICOLON] = {
        [LANG_EN] = "expected ';' at end of statement.",
        [LANG_JA] = "文の末尾に ';' が必要です。"
    },
    [ERR_UNEXPECTED_TOKEN] = {
        [LANG_EN] = "unexpected token '%s'.",
        [LANG_JA] = "予期しないトークン '%s' です。"
    },
    [ERR_SYNTAX_UNEXPECTED] = {
        [LANG_EN] = "syntax error: unexpected %s.",
        [LANG_JA] = "構文エラー: 予期しない %s です。"
    },
    [ERR_SYNTAX_UNEXPECTED_EXPECTING] = {
        [LANG_EN] = "syntax error: unexpected %1$s, expecting %2$s.",
        [LANG_JA] = "構文エラー: 予期しない %1$s です (%2$s が必要です)。"
    },

    [ERR_SYNTAX_METHOD_CALL_PARENS_REQUIRED] = {
        [LANG_EN] = "method '%s' requires parentheses for arguments (e.g. '%s(...)').",
        [LANG_JA] = "メソッド '%s' の引数には括弧が必要です (例: '%s(...)')。"
    },
    [ERR_SYNTAX_UNCLOSED_BLOCK] = {
        [LANG_EN] = "unclosed block; opened at line %d with '[' but never closed with ']'.",
        [LANG_JA] = "ブロックが閉じられていません (第 %d 行で開いた '[' に対応する ']' がありません)。"
    },
    [ERR_SYNTAX_UNCLOSED_PAREN] = {
        [LANG_EN] = "unclosed parenthesis; opened at line %d with '(' but never closed with ')'.",
        [LANG_JA] = "丸括弧が閉じられていません (第 %d 行で開いた '(' に対応する ')' がありません)。"
    },
    [ERR_SYNTAX_MISSING_TYPE_COLON] = {
        [LANG_EN] = "missing ':' before type '%s' (e.g. 'name: %s').",
        [LANG_JA] = "型 '%s' の前に ':' が必要です (例: '変数名: %s')。"
    },
    [ERR_SYNTAX_INVALID_ASSIGN_OPERATOR] = {
        [LANG_EN] = "use 'is' or 'are' for assignment instead of '='.",
        [LANG_JA] = "代入には '=' ではなく 'is' または 'are' を使用してください。"
    },
    [ERR_SYNTAX_LOWERCASE_CLASS_NAME] = {
        [LANG_EN] = "class name '%s' must begin with an uppercase letter.",
        [LANG_JA] = "クラス名 '%s' は大文字で始まる必要があります。"
    },
    [ERR_SYNTAX_MISSING_CLASS_COLON] = {
        [LANG_EN] = "expected ':' after class declaration before member definitions.",
        [LANG_JA] = "クラス宣言の後、メンバー定義の前に ':' が必要です。"
    },
    [ERR_SYNTAX_INVALID_ARG_DECL] = {
        [LANG_EN] = "invalid parameter declaration in 'arg' section.",
        [LANG_JA] = "'arg' (引数) 節の引数宣言形式が不正です (例: 'arg a: Integer, b: String;')。"
    },
    [ERR_SYNTAX_UNEXPECTED_EOF] = {
        [LANG_EN] = "unexpected end of file while parsing.",
        [LANG_JA] = "構文解析中に予期しないファイルの終端に達しました。"
    },

    // モジュール辞書用
    [ERR_MODULE_NO_DICT_FOR_LANG] = {
        [LANG_EN] = "module '%1$s' does not support %2$s dictionary. Please use English or provide a dictionary file.",
        [LANG_JA] = "モジュール '%1$s' は %2$s 辞書に対応していません。英語名を使用するか辞書ファイルを作成してください。"
    },
    [ERR_DICT_ENTRY_NOT_FOUND] = {
        [LANG_EN] = "symbol '%1$s' not found in dictionary for module '%2$s'.",
        [LANG_JA] = "モジュール '%2$s' の辞書内に単語 '%1$s' の定義が見つかりません。"
    },

    // --- コンパイルエラー ---
    [ERR_UNDEFINED_VAR] = {
        [LANG_EN] = "Undefined variable '%s'.",
        [LANG_JA] = "未定義の変数 '%s' が参照されました。"
    },
    [ERR_ASSIGN_UNDEFINED_VAR] = {
        [LANG_EN] = "Assignment to undefined variable '%s'.",
        [LANG_JA] = "未定義の変数 '%s' への代入です。"
    },
    [ERR_UNDEFINED_VAR_OR_FIELD] = {
        [LANG_EN] = "Undefined variable or field '%s' for compound assignment.",
        [LANG_JA] = "複合代入の対象 '%s' (変数またはフィールド) が未定義です。"
    },
    [ERR_COMPOUND_ASSIGN_TARGET] = {
        [LANG_EN] = "Left side of compound assignment must be an identifier.",
        [LANG_JA] = "複合代入の左辺には識別子を指定してください。"
    },
    [ERR_TOO_MANY_LOCALS] = {
        [LANG_EN] = "Too many local variables in scope.",
        [LANG_JA] = "スコープ内のローカル変数宣言数が上限を超えました。"
    },
    [ERR_BREAK_OUTSIDE_LOOP] = {
        [LANG_EN] = "'break' outside of loop.",
        [LANG_JA] = "ループ外で 'break' を使用することはできません。"
    },
    [ERR_CONTINUE_OUTSIDE_LOOP] = {
        [LANG_EN] = "'continue' outside of loop.",
        [LANG_JA] = "ループ外で 'continue' を使用することはできません。"
    },
    [ERR_DELEGATE_CLASS_NOT_FOUND] = {
        [LANG_EN] = "Delegate class '%1$s' not found for field '%2$s'.",
        [LANG_JA] = "フィールド '%2$s' に指定された委譲元クラス '%1$s' が見つかりません。"
    },
    [ERR_DELEGATE_METHOD_NOT_FOUND] = {
        [LANG_EN] = "Method '%1$s' not found in delegate class '%2$s'.",
        [LANG_JA] = "委譲元クラス '%2$s' にメソッド '%1$s' が存在しません。"
    },
    [ERR_METHOD_NO_IMPL] = {
        [LANG_EN] = "Method '%s' must have an implementation or a delegate source.",
        [LANG_JA] = "メソッド '%s' には本体ブロックまたは委譲先クラスの指定が必要です。"
    },
    [ERR_CLASS_NOT_REGISTERED] = {
        [LANG_EN] = "Class '%s' not registered in skeleton pass.",
        [LANG_JA] = "クラス '%s' の骨格情報が登録されていません。"
    },
    [ERR_CYCLIC_INHERITANCE] = {
        [LANG_EN] = "Cyclic inheritance detected involving class '%s'.",
        [LANG_JA] = "クラス '%s' において循環継承が検出されました。"
    },
    [ERR_FIELD_INIT_MUST_BE_LITERAL] = {
        [LANG_EN] = "Field '%s' initial value must be a literal.",
        [LANG_JA] = "フィールド '%s' の初期値にはリテラルを指定してください。"
    },
    [ERR_UNHANDLED_AST_KIND] = {
        [LANG_EN] = "Unhandled ASTNode kind: %d.",
        [LANG_JA] = "未対応の AST ノード種別です: %d。"
    },
    [ERR_FLOAT_OVERFLOW] = {
        [LANG_EN] = "Float literal '%s' exceeds representable range.",
        [LANG_JA] = "浮動小数点数リテラル '%s' が表現範囲を超えています。"
    },
    [ERR_TYPE_MISMATCH] = {
        [LANG_EN] = "Type mismatch: expected '%1$s', got '%2$s'.",
        [LANG_JA] = "型の不一致です (期待される型: '%1$s', 実際の型: '%2$s')。"
    },
    [ERR_ASSIGN_TYPE_MISMATCH] = {
        [LANG_EN] = "Cannot assign value of type '%1$s' to variable '%2$s' of type '%3$s'.",
        [LANG_JA] = "型 '%3$s' の変数 '%2$s' に型 '%1$s' の値を代入することはできません。"
    },
    [ERR_ARG_TYPE_MISMATCH] = {
        [LANG_EN] = "Type mismatch in argument %1$d: expected '%2$s', got '%3$s'.",
        [LANG_JA] = "第 %1$d 引数の型が一致しません (期待される型: '%2$s', 実際の型: '%3$s')。"
    },
    [ERR_ARITY_MISMATCH] = {
        [LANG_EN] = "Arity mismatch: expected %1$d arguments, got %2$d.",
        [LANG_JA] = "引数の個数が一致しません (期待値: %1$d, 実際: %2$d)。"
    },
    [ERR_RETURN_TYPE_MISMATCH] = {
        [LANG_EN] = "Return type mismatch: expected '%1$s', got '%2$s'.",
        [LANG_JA] = "戻り値の型が一致しません (期待される型: '%1$s', 実際の型: '%2$s')。"
    },
    [ERR_NON_NUMERIC_OPERATION] = {
        [LANG_EN] = "Operator '%1$s' requires numeric operands, but got '%2$s'.",
        [LANG_JA] = "演算 '%1$s' には数値型が必要ですが、'%2$s' が渡されました。"
    },
    [ERR_DEFAULT_ARG_ORDER] = {
        [LANG_EN] = "Parameter without default value cannot follow parameter with default value.",
        [LANG_JA] = "デフォルト値を持つ引数の後にデフォルト値のない引数を配置することはできません。"
    },
    [ERR_ARITY_RANGE_MISMATCH] = {
        [LANG_EN] = "Arity mismatch: expected %1$d to %2$d arguments, got %3$d.",
        [LANG_JA] = "引数の個数が一致しません (期待値: %1$d〜%2$d, 実際: %3$d)。"
    },
    [ERR_ARG_INIT_MUST_BE_LITERAL] = {
        [LANG_EN] = "Default value for parameter '%s' must be a literal.",
        [LANG_JA] = "引数 '%s' のデフォルト値にはリテラルを指定してください。"
    },
    [ERR_FUNCTION_REQUIRES_SIGNATURE] = {
        [LANG_EN] = "Function declaration for '%s' requires a signature (e.g. 'Function(;)' or 'Function(Arg; Ret)').",
        [LANG_JA] = "'%s' の関数型宣言にはシグネチャの指定が必要です (例: 'Function(;)' や 'Function(引数型; 戻り値型)')。"
    },
    [ERR_BUILTIN_CACHE] = {
        [LANG_EN] = "Cache of builtin classes is not newest. Please remove the cache once, and re-compile.",
        [LANG_JA] = "組み込み関数のキャッシュが最新ではありません。一度キャッシュを削除してコンパイルし直してください。"
    },
    [ERR_IF_COND_NOT_BOOL] = {
        [LANG_EN] = "Condition of '%1$s' must be of Boolean type, but got '%2$s'.",
        [LANG_JA] = "'%1$s' の条件式には真偽値型 (Boolean) が必要ですが、'%2$s' が渡されました。"
    },
    [ERR_REPEAT_COND_NOT_BOOL] = {
        [LANG_EN] = "Condition of 'repeat' loop must be of Boolean type, but got '%s'.",
        [LANG_JA] = "条件ループ 'repeat' (繰り返す) の条件式には真偽値型 (Boolean) が必要ですが、'%s' が渡されました。"
    },
    [ERR_REPEAT_LIMIT_NOT_INT] = {
        [LANG_EN] = "Count limit for 'repeat' loop must be an Integer, but got '%s'.",
        [LANG_JA] = "回数指定ループ 'repeat' (繰り返す) の回数には整数型 (Integer) が必要ですが、'%s' が渡されました。"
    },
    [ERR_EACH_NOT_LIST] = {
        [LANG_EN] = "'each' can only be applied to a List, String, or Iterable, but got '%s'.",
        [LANG_JA] = "'each' (各々) はリスト型 (List)、文字列型 (String)、または Iterable を実装した型にのみ適用できますが、'%s' が渡されました。"
    },
    [ERR_EACH_ARITY] = {
        [LANG_EN] = "Block for 'each' must take 1 (element) or 2 (index, element) arguments, but got %d.",
        [LANG_JA] = "'each' (各々) のブロックには引数が 1 個 (要素) または 2 個 (添字, 要素) 必要ですが、%d 個指定されました。"
    },
    [ERR_EACH_INDEX_TYPE] = {
        [LANG_EN] = "First argument (index) of 'each' must be of type 'Integer', but got '%s'.",
        [LANG_JA] = "'each' (各々) の第 1 引数 (添字) には 'Integer' (整数型) が必要ですが、'%s' が指定されました。"
    },
    [ERR_EACH_ELEMENT_TYPE] = {
        [LANG_EN] = "Element argument of 'each' expects type '%1$s', but got '%2$s'.",
        [LANG_JA] = "'each' (各々) の要素引数には型 '%1$s' が必要ですが、'%2$s' が指定されました。"
    },
    [ERR_INDEX_KEY_NOT_INT] = {
        [LANG_EN] = "Index inside '[]' must be an Integer, but got '%s'.",
        [LANG_JA] = "添字 '[]' の中身には整数型 (Integer) を指定する必要がありますが、'%s' が渡されました。"
    },
    [ERR_INDEX_TARGET_INVALID] = {
        [LANG_EN] = "Cannot index into value of type '%s' (only List and String are supported).",
        [LANG_JA] = "型 '%s' に対するインデックスアクセス '[]' は無効です (List または String のみ対応)。"
    },
    [ERR_BITWISE_OP_TYPE] = {
        [LANG_EN] = "Bitwise operator '%1$s' requires Integer operands, but got '%2$s'.",
        [LANG_JA] = "ビット演算子 '%1$s' には整数型 (Integer) が必要ですが、'%2$s' が渡されました。"
    },
    [ERR_LOGICAL_OP_TYPE] = {
        [LANG_EN] = "Logical operator '%1$s' requires Boolean operands, but got '%2$s'.",
        [LANG_JA] = "論理演算子 '%1$s' には真偽値型 (Boolean) が必要ですが、'%2$s' が渡されました。"
    },
    [ERR_MULTI_ASSIGN_COUNT_MISMATCH] = {
        [LANG_EN] = "Multi-assignment mismatch: %1$d variable(s) on left, but %2$d value(s) on right.",
        [LANG_JA] = "複数代入の要素数が一致しません (左辺: %1$d 個の変数, 右辺: %2$d 個の値)。"
    },
    [ERR_BINARY_OP_TYPE_MISMATCH] = {
        [LANG_EN] = "Operator '%1$s' cannot be applied to different types: '%2$s' and '%3$s'.",
        [LANG_JA] = "演算子 '%1$s' の両辺の型が一致しません (左辺: '%2$s', 右辺: '%3$s')。"
    },
    [ERR_METHOD_ARITY_MISMATCH] = {
        [LANG_EN] = "Method '%1$s' expects %2$d argument(s), but got %3$d.",
        [LANG_JA] = "メソッド '%1$s' に渡された引数の個数が一致しません (期待値: %2$d 個, 実際: %3$d 個)。"
    },
    [ERR_METHOD_ARITY_RANGE] = {
        [LANG_EN] = "Method '%1$s' expects %2$d to %3$d arguments, but got %4$d.",
        [LANG_JA] = "メソッド '%1$s' に渡された引数の個数が一致しません (期待値: %2$d〜%3$d 個, 実際: %4$d 個)。"
    },
    [ERR_METHOD_ARG_TYPE_MISMATCH] = {
        [LANG_EN] = "Type mismatch in argument %2$d of method '%1$s': expected '%3$s', but got '%4$s'.",
        [LANG_JA] = "メソッド '%1$s' の第 %2$d 引数の型が一致しません (期待される型: '%3$s', 実際の型: '%4$s')。"
    },
    [ERR_FUNC_ARITY_MISMATCH] = {
        [LANG_EN] = "Function '%1$s' expects %2$d argument(s), but got %3$d.",
        [LANG_JA] = "関数 '%1$s' に渡された引数の個数が一致しません (期待値: %2$d 個, 実際: %3$d 個)。"
    },
    [ERR_FUNC_ARG_TYPE_MISMATCH] = {
        [LANG_EN] = "Type mismatch in argument %2$d of function '%1$s': expected '%3$s', but got '%4$s'.",
        [LANG_JA] = "関数 '%1$s' の第 %2$d 引数の型が一致しません (期待される型: '%3$s', 実際の型: '%4$s')。"
    },
    [ERR_RETURN_EMPTY_IN_VALUE_FUNC] = {
        [LANG_EN] = "Function declared to return '%s' must return a value, but 'return' is empty.",
        [LANG_JA] = "戻り値型 '%s' が宣言されている関数では値を返す必要がありますが、値が指定されていません。"
    },
    [ERR_RETURN_VALUE_IN_VOID_FUNC] = {
        [LANG_EN] = "Cannot return a value from a function with 'Void' return type (attempted to return '%s').",
        [LANG_JA] = "戻り値型が 'Void' (無型) の関数内では値を返せません ('%s' が返されました)。"
    },
    [ERR_CASE_TYPE_MISMATCH] = {
        [LANG_EN] = "Condition in 'case' must match target type '%1$s', but got '%2$s'.",
        [LANG_JA] = "'case' (場合) の条件式には対象と同じ型 '%1$s' が必要ですが、'%2$s' が渡されました。"
    },
    [ERR_INDEX_ASSIGN_TYPE_MISMATCH] = {
        [LANG_EN] = "Cannot assign value of type '%1$s' to element of type '%2$s'.",
        [LANG_JA] = "型 '%2$s' の要素に型 '%1$s' の値を代入することはできません。"
    },
    [ERR_INTERFACE_CANNOT_HAVE_FIELDS] = {
        [LANG_EN] = "Interface '%1$s' cannot define field '%2$s'.",
        [LANG_JA] = "インターフェース '%1$s' でフィールド '%2$s' を定義することはできません。"
    },
    [ERR_INTERFACE_METHOD_CANNOT_HAVE_BODY] = {
        [LANG_EN] = "Method '%1$s' in interface '%2$s' cannot have an implementation body.",
        [LANG_JA] = "インターフェース '%2$s' のメソッド '%1$s' に実装本体を持たせることはできません。"
    },
    [ERR_INTERFACE_NOT_IMPLEMENTED] = {
        [LANG_EN] = "Class '%1$s' does not implement method '%2$s' required by interface '%3$s'.",
        [LANG_JA] = "クラス '%1$s' はインターフェース '%3$s' で要求されるメソッド '%2$s' を実装していません。"
    },
    [ERR_INTERFACE_METHOD_CONFLICT] = {
        [LANG_EN] = "Conflicting signatures for method '%1$s' required by interface '%2$s' in class '%3$s'.",
        [LANG_JA] = "クラス '%3$s' において、インターフェース '%2$s' が要求するメソッド '%1$s' のシグネチャが一致しません。"
    },
    [ERR_CANNOT_INSTANTIATE_INTERFACE] = {
        [LANG_EN] = "Cannot instantiate interface '%s'.",
        [LANG_JA] = "インターフェース '%s' を直接インスタンス化することはできません。"
    },
    [ERR_WITH_REQUIRES_CLOSE] = {
        [LANG_EN] = "'with' target must implement 'Close' interface (missing 'close' method).",
        [LANG_JA] = "'with' の対象には 'Close' インターフェースの実装が必要です ('close' メソッドがありません)。"
    },
    [ERR_WITH_SYNTAX] = {
        [LANG_EN] = "'with' requires a resource expression and a block.",
        [LANG_JA] = "'with' にはリソース式と実行ブロックが必要です。"
    },
    [ERR_MODULE_NOT_FOUND] = {
        [LANG_EN] = "Module '%s' not found.",
        [LANG_JA] = "モジュール '%s' が見つかりません。"
    },
    [ERR_VAR_NAME_CONFLICTS_WITH_CLASS] = {
        [LANG_EN] = "Variable name '%s' conflicts with an existing class name.",
        [LANG_JA] = "変数名 '%s' は既存のクラス名と重複しているため宣言できません。"
    },
    [ERR_GENERIC_TYPE_ARG_COUNT_MISMATCH] = {
        [LANG_EN] = "Generic function '%1$s' expects %2$d type argument(s), but got %3$d.",
        [LANG_JA] = "ジェネリック関数 '%1$s' には %2$d 個の型引数が必要ですが、%3$d 個指定されました。"
    },
    [ERR_GENERIC_TYPE_INFERENCE_FAILED] = {
        [LANG_EN] = "Cannot infer type parameter '%1$s' for generic function '%2$s'; specify type arguments explicitly.",
        [LANG_JA] = "ジェネリック関数 '%2$s' の型パラメータ '%1$s' を推論できません。型引数を明示してください。"
    },
    [ERR_CANNOT_INSTANTIATE_ENUM] = {
        [LANG_EN] = "Cannot instantiate enum '%s'.",
        [LANG_JA] = "列挙型 '%s' をインスタンス化することはできません。"
    },
    [ERR_ENUM_MEMBER_NOT_FOUND] = {
        [LANG_EN] = "Enum '%1$s' has no member named '%2$s'.",
        [LANG_JA] = "列挙型 '%1$s' にメンバ '%2$s' は存在しません。"
    },

    // // --- 実行時エラー ---
    // [ERR_UNDEFINED_GLOBAL] = {
    //     [LANG_EN] = "Undefined global variable '%s'.",
    //     [LANG_JA] = "未定義のグローバル変数 '%s' です。"
    // },
    // [ERR_CANNOT_INSTANTIATE] = {
    //     [LANG_EN] = "Cannot instantiate non-class value.",
    //     [LANG_JA] = "クラス以外の値を new することはできません。"
    // },
    // [ERR_TYPE_OP_ADD] = {
    //     [LANG_EN] = "Type error in OP_ADD: Arguments must be numbers.",
    //     [LANG_JA] = "加算 (OP_ADD) の型エラー: 数値同士である必要があります。"
    // },
    // [ERR_TYPE_OP_SUB] = {
    //     [LANG_EN] = "Type error in OP_SUB: Arguments must be numbers.",
    //     [LANG_JA] = "減算 (OP_SUB) の型エラー: 数値同士である必要があります。"
    // },
    // [ERR_TYPE_OP_MUL] = {
    //     [LANG_EN] = "Type error in OP_MUL: Arguments must be numbers.",
    //     [LANG_JA] = "乗算 (OP_MUL) の型エラー: 数値同士である必要があります。"
    // },
    // [ERR_TYPE_OP_DIV] = {
    //     [LANG_EN] = "Type error in OP_DIV: Arguments must be numbers.",
    //     [LANG_JA] = "除算 (OP_DIV) の型エラー: 数値同士である必要があります。"
    // },
    // [ERR_DIVISION_BY_ZERO] = {
    //     [LANG_EN] = "Division by zero.",
    //     [LANG_JA] = "ゼロ除算エラー: 0 で割ることはできません。"
    // },
    // [ERR_TYPE_OP_LESS] = {
    //     [LANG_EN] = "Type error in OP_LESS: Cannot compare non-numeric values.",
    //     [LANG_JA] = "比較 (OP_LESS) の型エラー: 数値以外の値を比較することはできません。"
    // },
    // [ERR_TYPE_OP_GREAT] = {
    //     [LANG_EN] = "Type error in OP_GREAT: Cannot compare non-numeric values.",
    //     [LANG_JA] = "比較 (OP_GREAT) の型エラー: 数値以外の値を比較することはできません。"
    // },
    // [ERR_FELL_OFF_END] = {
    //     [LANG_EN] = "Execution fell off the end of chunk without OP_RETURN.",
    //     [LANG_JA] = "実行エラー: OP_RETURN なしでバイトコードの末尾に到達しました。"
    // },
    // [ERR_UNKNOWN_OPCODE] = {
    //     [LANG_EN] = "Unknown opcode: %d.",
    //     [LANG_JA] = "未知のオペコードです: %d。"
    // },
    [ERR_UNDEFINED_CLASS_METHOD] = {
        [LANG_EN] = "Undefined class method '%1$s' for '%2$s'.",
        [LANG_JA] = "クラス '%2$s' にクラスメソッド '%1$s' が定義されていません。"
    },
    [ERR_WRONG_ARG_COUNT] = {
        [LANG_EN] = "Expected %1$d arguments but got %2$d.",
        [LANG_JA] = "引数の個数が一致しません (期待値: %1$d, 実際: %2$d)。"
    },
    // [ERR_STACK_OVERFLOW] = {
    //     [LANG_EN] = "Stack overflow: frame limit exceeded.",
    //     [LANG_JA] = "スタックオーバーフロー: コールフレームの上限を超えました。"
    // },
    [ERR_UNDEFINED_MESSAGE] = {
        [LANG_EN] = "Undefined message '%1$s' for '%2$s'.",
        [LANG_JA] = "型 '%2$s' に未定義のメッセージ (メソッド) '%1$s' が送信されました。"
    },
    // [ERR_INDEX_OUT_OF_BOUNDS] = {
    //     [LANG_EN] = "Index out of bounds (index: %1$d, size: %2$d).",
    //     [LANG_JA] = "インデックスが範囲外です (インデックス: %1$d, サイズ: %2$d)。"
    // },
    // [ERR_PRINTLN_ARG_COUNT] = {
    //     [LANG_EN] = "'println' expects 0 or 1 argument.",
    //     [LANG_JA] = "'println' に渡せる引数は 0 個または 1 個のみです。"
    // },
    [ERR_CANNOT_ACCESS_FIELD_ON_CLASS] = {
        [LANG_EN] = "Cannot access instance field from an uninstantiated class.",
        [LANG_JA] = "インスタンス化されていないクラスからフィールドにアクセスすることはできません。"
    },
    // [ERR_NULL_REFERENCE] = {
    //     [LANG_EN] = "Null reference error: Attempted to access '%s' on null.",
    //     [LANG_JA] = "Null参照エラー: null に対する '%s' のアクセスまたは呼び出しです。"
    // },
    // [ERR_INVALID_VTABLE_ACCESS] = {
    //     [LANG_EN] = "Invalid virtual method table access (index: %d).",
    //     [LANG_JA] = "仮想関数テーブルへの不正なアクセスです (インデックス: %d)。"
    // },
    // [ERR_UNIMPLEMENTED_VIRTUAL_METHOD] = {
    //     [LANG_EN] = "Attempted to call an unimplemented virtual method (index: %d).",
    //     [LANG_JA] = "未実装の仮想メソッドが呼び出されました (インデックス: %d)。"
    // },
    // [ERR_NOT_CALLABLE] = {
    //     [LANG_EN] = "Target object is not callable.",
    //     [LANG_JA] = "呼び出し可能なオブジェクトではありません。"
    // }
};

typedef enum {
    LABEL_INFO,
    LABEL_WARNING,
    LABEL_ERROR,
    LABEL_SYNTAX_ERROR,
    LABEL_RUNTIME_ERROR,
    LABEL_COUNT
} LabelKind;

static const char* const label_table[LABEL_COUNT][LANG_COUNT] = {
    [LABEL_INFO]          = { [LANG_EN] = "info",          [LANG_JA] = "通知" },
    [LABEL_WARNING]       = { [LANG_EN] = "warning",       [LANG_JA] = "警告" },
    [LABEL_ERROR]         = { [LANG_EN] = "error",         [LANG_JA] = "エラー" },
    [LABEL_SYNTAX_ERROR]  = { [LANG_EN] = "syntax error",  [LANG_JA] = "構文エラー" },
    [LABEL_RUNTIME_ERROR] = { [LANG_EN] = "Runtime Error", [LANG_JA] = "実行時エラー" },
};

static const char* get_msg(ErrorCode code, OutputLang lang) {
    if (code >= ERR_COUNT) return "";
    const char* s = error_table[code][lang];
    if (!s || s[0] == '\0') s = error_table[code][LANG_EN];
    return s ? s : "";
}

static const char* get_label(LabelKind kind, OutputLang lang) {
    if (kind >= LABEL_COUNT) return "";
    const char* s = label_table[kind][lang];
    if (!s || s[0] == '\0') s = label_table[kind][LANG_EN];
    return s ? s : "";
}

// =============================================================================
// 2. システム通知・エラー出力 API
// =============================================================================
void report_info(ErrorCode code, ...) {
    const char* fmt = get_msg(code, current_lang);
    va_list args;
    va_start(args, code);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void report_warning(ErrorCode code, ...) {
    const char* label = get_label(LABEL_WARNING, current_lang);
    const char* fmt   = get_msg(code, current_lang);
    fprintf(stderr, "\033[1;33m%s:\033[0m ", label);
    va_list args;
    va_start(args, code);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void report_system_error(ErrorCode code, ...) {
    const char* label = get_label(LABEL_ERROR, current_lang);
    const char* fmt   = get_msg(code, current_lang);
    fprintf(stderr, "\033[1;31m%s:\033[0m ", label);
    va_list args;
    va_start(args, code);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

// =============================================================================
// 3. スニペット描画 & 構文・コンパイルエラー
// =============================================================================
// typedef struct {
//     const char* raw;
//     const char* en;
//     const char* ja;
// } TokenNameMap;

// static const TokenNameMap token_names[] = {
//     { "identifier",   "identifier",       "識別子" },
//     { "operator",     "operator",         "演算子" },
//     { "class name",   "class name",       "クラス名" },
//     { "integer",      "integer literal",  "整数リテラル" },
//     { "float",        "float literal",    "小数リテラル" },
//     { "fraction",     "fraction literal", "分数リテラル" },
//     { "string",       "string literal",   "文字列リテラル" },
//     { "self",         "'self'",           "'自身' (self)" },
//     { "class",        "'class'",          "'クラス' (class)" },
//     { "based",        "'based'",          "'基底' (based)" },
//     { "from",         "'from'",           "'委譲' (from)" },
//     { "arg",          "'arg'",            "'引数' (arg)" },
//     { "ret",          "'ret'",            "'返す型' (ret)" },
//     { "return",       "'return'",         "'返値は' (return)" },
//     { "break",        "'break'",          "'中断' (break)" },
//     { "continue",     "'continue'",       "'再開' (continue)" },
//     { "$end",         "end of file",      "ファイルの終端" },
//     { "end of file",  "end of file",      "ファイルの終端" },
//     { "$undefined",   "invalid token",    "無効なトークン" },
//     { ",",            "','",              "',' (読点)" },
//     { ".",            "'.'",              "'.' (中黒)" },
//     { ":",            "':'",              "':' (コロン)" },
//     { ";",            "';'",              "';' (句点)" },
//     { "(",            "'('",              "'(' (丸括弧)" },
//     { ")",            "')'",              "')' (丸括弧閉)" },
//     { "[",            "'['",              "'[' (括弧)" },
//     { "]",            "']'",              "']' (括弧閉)" },
//     { NULL, NULL, NULL }
// };

// static bool is_ignorable_line(const char* s) {
//     while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
//     if (*s == '\0') return true;
//     if (s[0] == '/' && s[1] == '/') return true;
//     return false;
// }

// static const char* translate_token(const char* raw, OutputLang lang) {
//     if (!raw) return "";
//     for (int i = 0; token_names[i].raw != NULL; i++) {
//         if (strcmp(raw, token_names[i].raw) == 0) {
//             return (lang == LANG_JA) ? token_names[i].ja : token_names[i].en;
//         }
//     }
//     return raw;
// }

// static void translate_expecting_list(const char* raw_expecting, char* out_buf, size_t out_size, OutputLang lang) {
//     char temp[512];
//     strncpy(temp, raw_expecting, sizeof(temp) - 1);
//     temp[sizeof(temp) - 1] = '\0';

//     out_buf[0] = '\0';
//     char* token = strtok(temp, " ");
//     bool first = true;

//     while (token != NULL) {
//         if (strcmp(token, "or") == 0) {
//             token = strtok(NULL, " ");
//             continue;
//         }
//         const char* trans = translate_token(token, lang);
//         if (!first) {
//             strncat(out_buf, (lang == LANG_JA) ? " または " : " or ", out_size - strlen(out_buf) - 1);
//         }
//         strncat(out_buf, trans, out_size - strlen(out_buf) - 1);
//         first = false;
//         token = strtok(NULL, " ");
//     }
// }

// static bool print_previous_line_missing_semicolon(const char* filename, int current_err_line) {
//     FILE* fp = fopen(filename, "r");
//     if (!fp) return false;

//     char lines[512][1024];
//     int line_count = 0;
//     while (line_count < 512 && fgets(lines[line_count], sizeof(lines[line_count]), fp)) {
//         line_count++;
//     }
//     fclose(fp);

//     for (int l = current_err_line - 1; l >= 1; l--) {
//         if (l <= line_count && !is_ignorable_line(lines[l - 1])) {
//             char* buf = lines[l - 1];
//             buf[strcspn(buf, "\r\n")] = '\0';

//             // ★ バイト数ではなく、表示幅で末尾カラムを計算する
//             int display_col = 1;
//             int last_non_space_col = 1;
//             int p = 0;
//             char last_char = '\0';

//             while (buf[p] != '\0') {
//                 if (buf[p] == '\t') {
//                     display_col += 4;
//                     last_non_space_col = display_col;
//                     p++;
//                 } else if (buf[p] == ' ') {
//                     display_col += 1;
//                     p++;
//                 } else {
//                     last_char = buf[p];
//                     unsigned char c = (unsigned char)buf[p];
//                     int w = (c < 0x80) ? 1 : 2;
//                     int clen = utf8_char_len(c);
//                     display_col += w;
//                     last_non_space_col = display_col;
//                     p += clen;
//                 }
//             }

//             if (last_char == ';' || last_char == '{' || last_char == '}' || 
//                 last_char == '[' || last_char == ']' || last_char == ':') {
//                 return false;
//             }

//             int caret_col = last_non_space_col;
//             const char* label = get_label(LABEL_SYNTAX_ERROR, current_lang);
//             const char* msg   = get_msg(ERR_EXPECTED_SEMICOLON, current_lang);

//             fprintf(stderr, "\033[1m%s:%d:%d: \033[1;31m%s:\033[0m\033[1m %s\033[0m\n",
//                     filename, l, caret_col, label, msg);

//             fprintf(stderr, " %4d | %s\n", l, buf);
//             fprintf(stderr, "      | ");
//             for (int i = 1; i < caret_col; i++) {
//                 fputc(' ', stderr);
//             }
//             fprintf(stderr, "\033[1;32m^\033[0m\n\n");
//             return true;
//         }
//     }
//     return false;
// }

static void print_snippet(const char* filename, int line, int col_start, int col_end) {
    if (!filename || filename[0] == '\0') return;
    FILE* f = fopen(filename, "r");
    if (!f) return;

    char buf[1024];
    int cur_line = 1;
    while (fgets(buf, sizeof(buf), f)) {
        if (cur_line == line) {
            buf[strcspn(buf, "\r\n")] = '\0';
            fprintf(stderr, " %4d | %s\n", line, buf);
            fprintf(stderr, "      | ");

            // 表示カラムに合わせてスペースを出力
            for (int i = 1; i < col_start; i++) {
                fputc(' ', stderr);
            }
            int width = (col_end >= col_start) ? (col_end - col_start + 1) : 1;
            fprintf(stderr, "\033[1;31m^");
            for (int i = 1; i < width; i++) fputc('~', stderr);
            fprintf(stderr, "\033[0m\n\n");
            break;
        }
        cur_line++;
    }
    fclose(f);
}

// void error_syntax(const char* filename, int line, int col_start, int col_end, const char* bison_msg) {
//     const char* fn = (filename && filename[0] != '\0') ? filename : "input";

//     int orig_line = line;
//     int orig_col_start = col_start;
//     int orig_col_end = col_end;
//     int dummy_l;
//     frontend_map_loc(line, col_start, &orig_line, &orig_col_start);
//     frontend_map_loc(line, col_end, &dummy_l, &orig_col_end);

//     bool is_semicolon_related = (strstr(bison_msg, "expecting ;") != NULL ||
//                                  strstr(bison_msg, "expecting . or ;") != NULL);
//     if (is_semicolon_related) {
//         if (print_previous_line_missing_semicolon(fn, orig_line)) {
//             return;
//         }
//     }

//     const char* label = get_label(LABEL_SYNTAX_ERROR, current_lang);
//     char formatted_msg[1024];

//     const char* unexpected_prefix = "unexpected ";
//     const char* expecting_prefix  = ", expecting ";
//     const char* unexp_pos = strstr(bison_msg, unexpected_prefix);

//     if (unexp_pos != NULL) {
//         unexp_pos += strlen(unexpected_prefix);
//         const char* exp_pos = strstr(unexp_pos, expecting_prefix);

//         char unexp_tok[128];
//         if (exp_pos != NULL) {
//             size_t len = exp_pos - unexp_pos;
//             if (len >= sizeof(unexp_tok)) len = sizeof(unexp_tok) - 1;
//             strncpy(unexp_tok, unexp_pos, len);
//             unexp_tok[len] = '\0';

//             const char* exp_tokens_raw = exp_pos + strlen(expecting_prefix);
//             char translated_exp[512];
//             translate_expecting_list(exp_tokens_raw, translated_exp, sizeof(translated_exp), current_lang);
//             const char* translated_unexp = translate_token(unexp_tok, current_lang);

//             snprintf(formatted_msg, sizeof(formatted_msg),
//                      get_msg(ERR_SYNTAX_UNEXPECTED_EXPECTING, current_lang),
//                      translated_unexp, translated_exp);
//         } else {
//             strncpy(unexp_tok, unexp_pos, sizeof(unexp_tok) - 1);
//             unexp_tok[sizeof(unexp_tok) - 1] = '\0';
//             const char* translated_unexp = translate_token(unexp_tok, current_lang);

//             snprintf(formatted_msg, sizeof(formatted_msg),
//                      get_msg(ERR_SYNTAX_UNEXPECTED, current_lang),
//                      translated_unexp);
//         }
//     } else {
//         snprintf(formatted_msg, sizeof(formatted_msg), "%s", bison_msg);
//     }

//     fprintf(stderr, "\033[1m%s:%d:%d: \033[1;31m%s:\033[0m\033[1m %s\033[0m\n", 
//             fn, orig_line, orig_col_start, label, formatted_msg);

//     print_snippet(fn, orig_line, orig_col_start, orig_col_end);
// }

int syntax_error_count = 0;

void error_syntax_at(Location loc, ErrorCode code, ...) {
    syntax_error_count++;

    int orig_line = loc.line;
    int orig_col_start = loc.column;
    int orig_col_end = loc.col_end;
    int dummy_l;
    frontend_map_loc(loc.line, loc.column, &orig_line, &orig_col_start);
    if (loc.col_end > loc.column) {
        frontend_map_loc(loc.line, loc.col_end, &dummy_l, &orig_col_end);
    } else {
        orig_col_end = orig_col_start;
    }

    const char* fn    = (loc.filename && loc.filename[0] != '\0') ? loc.filename : "input";
    const char* label = get_label(LABEL_SYNTAX_ERROR, current_lang);
    const char* fmt   = get_msg(code, current_lang);

    fprintf(stderr, "\033[1m%s:%d:%d: \033[1;31m%s:\033[0m\033[1m ", fn, orig_line, orig_col_start, label);

    va_list args;
    va_start(args, code);
    vfprintf(stderr, fmt, args);
    va_end(args);

    fprintf(stderr, "\033[0m\n");

    if (orig_line > 0) {
        print_snippet(fn, orig_line, orig_col_start, orig_col_end);
    }
}

bool had_compile_error = false;
int  compile_error_count = 0;

void error_at(Location loc, ErrorCode code, ...) {
    had_compile_error = true;
    compile_error_count++;

    int orig_line = loc.line;
    int orig_col_start = loc.column;
    int orig_col_end = loc.col_end;
    int dummy_l;
    frontend_map_loc(loc.line, loc.column, &orig_line, &orig_col_start);
    if (loc.col_end > loc.column) {
        frontend_map_loc(loc.line, loc.col_end, &dummy_l, &orig_col_end);
    } else {
        orig_col_end = orig_col_start;
    }

    const char* fn    = (loc.filename && loc.filename[0] != '\0') ? loc.filename : "input";
    const char* label = get_label(LABEL_ERROR, current_lang);
    const char* fmt   = get_msg(code, current_lang);

    fprintf(stderr, "\033[1m%s:%d:%d: \033[1;31m%s:\033[0m\033[1m ", fn, orig_line, orig_col_start, label);

    va_list args;
    va_start(args, code);
    vfprintf(stderr, fmt, args);
    va_end(args);

    fprintf(stderr, "\033[0m\n");
    
    if (orig_line > 0) {
        print_snippet(fn, orig_line, orig_col_start, orig_col_end);
    }
}

// void error_runtime(ErrorCode code, ...) {
//     const char* label = get_label(LABEL_RUNTIME_ERROR, current_lang);
//     const char* fmt   = get_msg(code, current_lang);

//     fprintf(stderr, "\033[1;31m%s:\033[0m ", label);

//     va_list args;
//     va_start(args, code);
//     vfprintf(stderr, fmt, args);
//     va_end(args);

//     fprintf(stderr, "\n");
// }

// void report_undefined_message(const char* type_name, const char* message_name) {
//     error_runtime(ERR_UNDEFINED_MESSAGE, 
//         builtin_from_canonical(message_name, current_lang),
//         builtin_from_canonical(type_name, current_lang));
// }
