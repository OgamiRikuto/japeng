#include "module_loader.h"
#include "preprocessor.h"
#include "builtin_convert.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <limits.h>

static bool file_exists(const char* path)
{
    struct stat st;
    return (stat(path, &st) == 0 && !S_ISDIR(st.st_mode));
}

static bool dir_exists(const char* path)
{
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
}

static Symbol* extract_import_symbol(ASTNode* node)
{
    if (node == NULL) return NULL;
    if (node->kind == AST_IDENTIFIER) return node->identifier.name;
    if (node->kind == AST_CLASS && node->klass.classname != NULL) {
        return node->klass.classname->identifier.name;
    }
    return NULL;
}

// -----------------------------------------------------------------------------
// 1. ClassBinding（ファイル単位のローカル名前空間）管理
// -----------------------------------------------------------------------------

ClassBinding* find_class_binding(Compiler* c, Symbol* local_name)
{
    if (c == NULL || local_name == NULL) return NULL;
    for (Compiler* comp = c; comp != NULL; comp = comp->enclosing) {
        if (comp->class_bindings != NULL) {
            Value val;
            if (table_get(comp->class_bindings, local_name, &val)) {
                return (ClassBinding*)as_obj(val);
            }
        }
    }
    return NULL;
}

ClassBinding* register_class_binding(Compiler* c, Symbol* local_name, Symbol* canonical_id, ClassDef* klass)
{
    if (c == NULL || local_name == NULL || klass == NULL) return NULL;

    if (c->class_bindings == NULL) {
        c->class_bindings = new_table(16);
    }

    Value existing_val;
    if (table_get(c->class_bindings, local_name, &existing_val)) {
        ClassBinding* existing = (ClassBinding*)as_obj(existing_val);
        // すでに同じ戸籍IDでバインド済みならそのまま返す
        if (existing != NULL && existing->canonical_id == canonical_id) {
            return existing;
        }
    }

    ClassBinding* binding = (ClassBinding*)malloc(sizeof(ClassBinding));
    binding->local_name   = local_name;
    binding->canonical_id = canonical_id;
    binding->klass        = klass;

    table_set(c->class_bindings, local_name, make_obj((Obj*)binding));
    return binding;
}

// -----------------------------------------------------------------------------
// 2. 辞書ロード (.dict.<lang>)
// -----------------------------------------------------------------------------

void register_dict_alias(Table** dict_table, const char* alias_str, const char* original_str)
{
    if (*dict_table == NULL) *dict_table = new_table(16);

    Symbol* sym_alias    = intern_cstr(alias_str);
    Symbol* sym_original = intern_cstr(original_str);

    AliasNode* head = NULL;
    Value existing;
    if (table_get(*dict_table, sym_alias, &existing)) {
        head = (AliasNode*)as_obj(existing);
        for (AliasNode* n = head; n != NULL; n = n->next) {
            if (n->canonical == sym_original) return;
        }
    }

    AliasNode* node = (AliasNode*)malloc(sizeof(AliasNode));
    node->header.type = 0;
    node->canonical   = sym_original;
    node->next        = head;

    table_set(*dict_table, sym_alias, make_obj((Obj*)node));
}

static void register_module_alias_cb(const char* alias_str, const char* original_str, void* user_data)
{
    Compiler* c = (Compiler*)user_data;
    register_dict_alias(&c->dict_aliases, alias_str, original_str);
}

// ルートコンパイラに対して1回だけ lib/builtin/dict/*.dict.<lang> を読み込む
void ensure_builtin_dicts_loaded(Compiler* c)
{
    if (c == NULL) return;
    Compiler* root = c;
    while (root->enclosing != NULL) root = root->enclosing;

    if (root->builtin_dict_loaded) return;
    if (root->filename == NULL) return;

    const char* lang = get_lang_code_from_filename(root->filename);
    if (strcmp(lang, "en") == 0) {
        root->builtin_dict_loaded = true;
        return;
    }

    root->builtin_dict_loaded = true;

    char lib_dir[PATH_MAX];
    get_japeng_lib_dir_buf(lib_dir, sizeof(lib_dir));

    char dict_dir[PATH_MAX];
    snprintf(dict_dir, sizeof(dict_dir), "%s/builtin/dict", lib_dir);
    if (!dir_exists(dict_dir)) {
        snprintf(dict_dir, sizeof(dict_dir), "%s/builtins/dict", lib_dir);
    }

    DIR* dir = opendir(dict_dir);
    if (!dir) return;

    char suffix[64];
    snprintf(suffix, sizeof(suffix), ".dict.%s", lang);
    size_t suffix_len = strlen(suffix);

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        size_t name_len = strlen(entry->d_name);
        if (name_len > suffix_len &&
            strcmp(entry->d_name + name_len - suffix_len, suffix) == 0) {
            char full_path[PATH_MAX];
            snprintf(full_path, sizeof(full_path), "%s/%s", dict_dir, entry->d_name);
            parse_dict_file(full_path, register_module_alias_cb, root);
        }
    }
    closedir(dir);
}

void load_module_dict(Compiler* c, const char* target_file, const char* cur_filename)
{
    const char* cur_lang    = get_lang_code_from_filename(cur_filename);
    const char* target_lang = get_lang_code_from_filename(target_file);
    if (strcmp(cur_lang, target_lang) == 0) return;

    char dir_part[PATH_MAX];
    strncpy(dir_part, target_file, sizeof(dir_part) - 1);
    dir_part[sizeof(dir_part) - 1] = '\0';
    char* slash = strrchr(dir_part, '/');
    const char* file_part = slash ? slash + 1 : target_file;
    if (slash) *slash = '\0';

    char base_name[128];
    strncpy(base_name, file_part, sizeof(base_name) - 1);
    base_name[sizeof(base_name) - 1] = '\0';
    char* dot = strrchr(base_name, '.');
    if (dot) *dot = '\0';

    char dict_path[PATH_MAX];
    if (slash) {
        snprintf(dict_path, sizeof(dict_path), "%s/dict/%s.dict.%s", dir_part, base_name, cur_lang);
        if (parse_dict_file(dict_path, register_module_alias_cb, c)) return;
    }

    snprintf(dict_path, sizeof(dict_path), "%s/%s.dict.%s", dir_part, base_name, cur_lang);
    parse_dict_file(dict_path, register_module_alias_cb, c);
}

// -----------------------------------------------------------------------------
// 3. モジュール探索（4階層共通: project -> project/modules -> ~/.japeng/packages -> lib）
// -----------------------------------------------------------------------------

static int collect_search_bases(Compiler* c, char bases[4][PATH_MAX])
{
    int count = 0;
    const char* proj = (c && c->project_dir) ? c->project_dir : ".";

    // 1. プロジェクトルート
    snprintf(bases[count++], PATH_MAX, "%s", proj);

    // 2. プロジェクトローカルパッケージ (<project_dir>/modules)
    snprintf(bases[count++], PATH_MAX, "%s/modules", proj);

    // 3. ユーザー共通パッケージ (~/.japeng/packages)
    const char* home = getenv("HOME");
    if (home && home[0] != '\0') {
        snprintf(bases[count++], PATH_MAX, "%s/.japeng/packages", home);
    }

    // 4. 標準ライブラリ (<bin>/../lib)
    get_japeng_lib_dir_buf(bases[count++], PATH_MAX);

    return count;
}

static bool find_class_file_in_dir(const char* dir_path, const char* stem, const char* pref_ext,
                                   char* out_path, size_t max_len)
{
    if (pref_ext && pref_ext[0] != '\0') {
        snprintf(out_path, max_len, "%s/%s.%s", dir_path, stem, pref_ext);
        if (file_exists(out_path)) return true;
    }
    snprintf(out_path, max_len, "%s/%s.cd", dir_path, stem);
    if (file_exists(out_path)) return true;

    snprintf(out_path, max_len, "%s/%s.jcd", dir_path, stem);
    if (file_exists(out_path)) return true;

    return false;
}

// 単体ファイル (.cd/.jcd) またはディレクトリを 4 階層から解決する
static bool resolve_import_target(Compiler* c, const char* mod_path, char* out_path, size_t max_len, bool* out_is_dir)
{
    LanguageFrontend* fe = find_frontend_by_filename(c ? c->filename : NULL);
    const char* ext = fe ? fe->ext_class : "cd";

    char bases[4][PATH_MAX];
    int base_count = collect_search_bases(c, bases);

    for (int i = 0; i < base_count; i++) {
        // 1. 単体ファイル優先 (例: "gui/Graphics/Rectangle" -> "<base>/gui/Graphics/Rectangle.cd")
        if (find_class_file_in_dir(bases[i], mod_path, ext, out_path, max_len)) {
            *out_is_dir = false;
            return true;
        }
        // 2. ディレクトリ (例: "gui/Input" -> "<base>/gui/Input")
        snprintf(out_path, max_len, "%s/%s", bases[i], mod_path);
        if (dir_exists(out_path)) {
            *out_is_dir = true;
            return true;
        }
    }
    return false;
}

const char* resolve_module_file_path(const char* mod_name_arg, const char* cur_filename)
{
    static char resolved[PATH_MAX];
    Compiler dummy = {0};
    dummy.filename = cur_filename;
    dummy.project_dir = ".";
    bool is_dir = false;
    if (resolve_import_target(&dummy, mod_name_arg, resolved, sizeof(resolved), &is_dir)) {
        return resolved;
    }
    return NULL;
}

// 指定ファイルをロードし、ファイル内の特定クラスを現在の ClassBinding に登録する
static bool bind_specific_class_from_file(Compiler* c, const char* file_path,
                                          Symbol* target_class_sym, Symbol* bind_name)
{
    load_module_dict(c, file_path, c->filename);
    ClassDef* primary = resolve_class_from_file(c, file_path);
    if (!primary) return false;

    Symbol* target_sym = target_class_sym ? target_class_sym : primary->name;

    char cid_buf[PATH_MAX];
    make_canonical_id(c->project_dir, file_path, target_sym->chars, is_builtin(target_sym), cid_buf, sizeof(cid_buf));
    Symbol* cid_sym = intern_cstr(cid_buf);

    ClassDef* target_klass = (primary->name == target_sym) ? primary : resolve_class(c, cid_sym);
    if (!target_klass) return false;

    if (target_klass->canonical_id == NULL) target_klass->canonical_id = cid_sym;
    Symbol* effective_bind = bind_name ? bind_name : target_sym;
    register_class_binding(c, effective_bind, cid_sym, target_klass);
    return true;
}

// 指定ディレクトリから単一クラスをロードし、ClassBinding に登録する（複数クラス同居ファイルにも対応）
static bool load_single_class_from_dir(Compiler* c, const char* dir_path,
                                       Symbol* class_sym, Symbol* bind_name)
{
    LanguageFrontend* fe = find_frontend_by_filename(c ? c->filename : NULL);
    const char* ext = fe ? fe->ext_class : "cd";

    char file_path[PATH_MAX];
    if (find_class_file_in_dir(dir_path, class_sym->chars, ext, file_path, sizeof(file_path))) {
        return bind_specific_class_from_file(c, file_path, class_sym, bind_name);
    }

    // 同名ファイルが無い場合、ディレクトリ内の複数クラス同居ファイル（Config.cd 等）も探索
    DIR* dir = opendir(dir_path);
    if (!dir) return false;

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        const char* dot = strrchr(entry->d_name, '.');
        if (!dot || (strcmp(dot, ".cd") != 0 && strcmp(dot, ".jcd") != 0)) continue;

        snprintf(file_path, sizeof(file_path), "%s/%s", dir_path, entry->d_name);
        if (bind_specific_class_from_file(c, file_path, class_sym, bind_name)) {
            closedir(dir);
            return true;
        }
    }
    closedir(dir);
    return false;
}

// 指定ディレクトリ内の全クラスを一括インポートする
static bool import_all_classes_in_dir(Compiler* c, const char* dir_path,
                                      const char* exclude_filename, bool overwrite_existing)
{
    DIR* dir = opendir(dir_path);
    if (!dir) return false;

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        if (exclude_filename != NULL && strcmp(entry->d_name, exclude_filename) == 0) continue;

        const char* dot = strrchr(entry->d_name, '.');
        if (!dot) continue;

        if (strcmp(dot, ".cd") == 0 || strcmp(dot, ".jcd") == 0) {
            char file_buf[PATH_MAX];
            snprintf(file_buf, sizeof(file_buf), "%s/%s", dir_path, entry->d_name);

            char class_name_buf[128];
            strncpy(class_name_buf, entry->d_name, sizeof(class_name_buf) - 1);
            class_name_buf[sizeof(class_name_buf) - 1] = '\0';
            char* cdot = strrchr(class_name_buf, '.');
            if (cdot) *cdot = '\0';

            Symbol* local_sym = intern_cstr(class_name_buf);
            if (!overwrite_existing && find_class_binding(c, local_sym) != NULL) {
                continue;
            }

            load_module_dict(c, file_buf, c->filename);
            ClassDef* klass = resolve_class_from_file(c, file_buf);
            if (klass != NULL) {
                char cid_buf[PATH_MAX];
                make_canonical_id(c->project_dir, file_buf, klass->name->chars, is_builtin(klass->name), cid_buf, sizeof(cid_buf));
                Symbol* cid_sym = intern_cstr(cid_buf);
                if (klass->canonical_id == NULL) klass->canonical_id = cid_sym;

                register_class_binding(c, local_sym, cid_sym, klass);
            }

            // 同じ .cd ファイル内の追加クラス（SRS, Color, Scene 等）もすべて登録
            extern ASTNode* parsed_cd[];
            extern int parsed_cd_count;
            for (int p = 0; p < parsed_cd_count; p++) {
                if (parsed_cd[p] && parsed_cd[p]->loc.filename &&
                    strcmp(parsed_cd[p]->loc.filename, file_buf) == 0) {
                    ASTNode* stack[32];
                    int sp = 0;
                    stack[sp++] = parsed_cd[p];
                    while (sp > 0) {
                        ASTNode* cur = stack[--sp];
                        if (!cur) continue;
                        if (cur->kind == AST_STMT) {
                            if (cur->stmt.right) stack[sp++] = cur->stmt.right;
                            if (cur->stmt.left)  stack[sp++] = cur->stmt.left;
                        } else if (cur->kind == AST_CLASS_DEF) {
                            Symbol* extra_name = cur->class_def.klass->klass.classname->identifier.name;
                            if (!overwrite_existing && find_class_binding(c, extra_name) != NULL) continue;
                            char ecid_buf[PATH_MAX];
                            make_canonical_id(c->project_dir, file_buf, extra_name->chars, is_builtin(extra_name), ecid_buf, sizeof(ecid_buf));
                            Symbol* ecid = intern_cstr(ecid_buf);
                            ClassDef* extra_klass = resolve_class(c, ecid);
                            if (extra_klass != NULL) {
                                register_class_binding(c, extra_name, ecid, extra_klass);
                            }
                        }
                    }
                }
            }
        }
    }
    closedir(dir);
    return true;
}

// -----------------------------------------------------------------------------
// 4. 同一ディレクトリ内のクラスを暗黙バインドする
// -----------------------------------------------------------------------------

void import_same_directory_classes(Compiler* c, const char* cur_filepath)
{
    if (c == NULL || cur_filepath == NULL || cur_filepath[0] == '\0') return;

    char dir_path[PATH_MAX];
    const char* slash = strrchr(cur_filepath, '/');
    const char* file_only = slash ? slash + 1 : cur_filepath;

    if (slash) {
        size_t len = (size_t)(slash - cur_filepath);
        if (len >= sizeof(dir_path)) len = sizeof(dir_path) - 1;
        memcpy(dir_path, cur_filepath, len);
        dir_path[len] = '\0';
    } else {
        strncpy(dir_path, c->project_dir ? c->project_dir : ".", sizeof(dir_path) - 1);
        dir_path[sizeof(dir_path) - 1] = '\0';
    }

    if (!dir_exists(dir_path)) return;
    import_all_classes_in_dir(c, dir_path, file_only, false);
}

// -----------------------------------------------------------------------------
// 5. compile_import 本体（3つのルール・4階層共通探索）
// -----------------------------------------------------------------------------

void compile_import(Compiler* c, ASTNode* node)
{
    if (!node || node->kind != AST_IMPORT) return;

    Symbol* path_sym  = node->import_stmt.path;
    Symbol* name_sym  = extract_import_symbol(node->import_stmt.name);
    Symbol* alias_sym = extract_import_symbol(node->import_stmt.alias);

    // ルール 1: from "ディレクトリまたはファイルパス" import クラス名 (as 別名);
    if (path_sym != NULL && name_sym != NULL) {
        char resolved_path[PATH_MAX];
        bool is_dir = false;
        if (!resolve_import_target(c, path_sym->chars, resolved_path, sizeof(resolved_path), &is_dir)) {
            error_compile(node, ERR_CLASS_NOT_REGISTERED, path_sym->chars);
            return;
        }

        Symbol* bind_name = alias_sym ? alias_sym : name_sym;
        bool ok = is_dir
            ? load_single_class_from_dir(c, resolved_path, name_sym, bind_name)
            : bind_specific_class_from_file(c, resolved_path, name_sym, bind_name);

        if (!ok) {
            error_compile(node, ERR_CLASS_NOT_REGISTERED, name_sym->chars);
        }
        return;
    }

    // ルール 2: import "パス" (as 別名); — 単体ファイルならそのクラスのみ、ディレクトリなら一括
    if (path_sym != NULL && name_sym == NULL) {
        char resolved_path[PATH_MAX];
        bool is_dir = false;
        if (!resolve_import_target(c, path_sym->chars, resolved_path, sizeof(resolved_path), &is_dir)) {
            error_compile(node, ERR_CLASS_NOT_REGISTERED, path_sym->chars);
            return;
        }

        if (is_dir) {
            if (alias_sym != NULL) {
                error_compile(node, ERR_CLASS_NOT_REGISTERED, path_sym->chars);
                return;
            }
            import_all_classes_in_dir(c, resolved_path, NULL, true);
        } else {
            if (!bind_specific_class_from_file(c, resolved_path, NULL, alias_sym)) {
                error_compile(node, ERR_CLASS_NOT_REGISTERED, path_sym->chars);
                return;
            }
            // alias_sym が NULL のときは bind_specific_class_from_file 内で primary->name を登録する形にする
        }
        return;
    }

    // ルール 3: import モジュール名 (as 別名); — 4階層すべてから <Name>.cd / <Name>/<Name>.cd / <cat>/<Name>/<Name>.cd を探索
    if (path_sym == NULL && name_sym != NULL) {
        LanguageFrontend* fe = find_frontend_by_filename(c ? c->filename : NULL);
        const char* ext = fe ? fe->ext_class : "cd";
        Symbol* bind_name = alias_sym ? alias_sym : name_sym;

        char bases[4][PATH_MAX];
        int base_count = collect_search_bases(c, bases);
        char file_path[PATH_MAX];

        for (int i = 0; i < base_count; i++) {
            // (a) <base>/<Name>.cd
            if (find_class_file_in_dir(bases[i], name_sym->chars, ext, file_path, sizeof(file_path)) &&
                bind_specific_class_from_file(c, file_path, name_sym, bind_name)) {
                return;
            }

            // (b) <base>/<Name>/<Name>.cd 
            char sub_dir[PATH_MAX];
            snprintf(sub_dir, sizeof(sub_dir), "%s/%s", bases[i], name_sym->chars);
            if (dir_exists(sub_dir) &&
                find_class_file_in_dir(sub_dir, name_sym->chars, ext, file_path, sizeof(file_path)) &&
                bind_specific_class_from_file(c, file_path, name_sym, bind_name)) {
                return;
            }

            // (c) <base>/<cat>/<Name>/<Name>.cd
            DIR* dir = opendir(bases[i]);
            if (dir != NULL) {
                struct dirent* entry;
                while ((entry = readdir(dir)) != NULL) {
                    if (entry->d_name[0] == '.' || strcmp(entry->d_name, "builtin") == 0) continue;

                    snprintf(sub_dir, sizeof(sub_dir), "%s/%s/%s", bases[i], entry->d_name, name_sym->chars);
                    if (dir_exists(sub_dir) &&
                        find_class_file_in_dir(sub_dir, name_sym->chars, ext, file_path, sizeof(file_path)) &&
                        bind_specific_class_from_file(c, file_path, name_sym, bind_name)) {
                        closedir(dir);
                        return;
                    }
                }
                closedir(dir);
            }
        }

        error_compile(node, ERR_CLASS_NOT_REGISTERED, name_sym->chars);
        return;
    }
}
