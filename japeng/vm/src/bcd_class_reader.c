#include "vm.h"
#include "bcd_class_reader.h"
#include "bcd.h"
#include "chunk.h"
#include "vm_class.h"
#include "vm_bigint.h"
#include "vm_decimal.h"
#include "table.h"
#include "gc_heap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>

Value vm_read_value(FILE* fp, Symbol** pool, VM* vm);
static Value read_value_with_count(FILE* fp, Symbol** pool, uint32_t pool_count, VM* vm);
static bool  read_chunk_data_with_count(FILE* fp, Chunk* chunk, Symbol** pool, uint32_t pool_count, VM* vm);

static inline Symbol* pool_get(Symbol** pool, uint32_t pool_count, uint32_t id) {
    if (pool == NULL || id == 0xFFFFFFFF || id >= pool_count) return NULL;
    return pool[id];
}

static Symbol** load_string_pool(FILE* fp, uint32_t* out_count) {
    uint32_t count;
    if (fread(&count, sizeof(uint32_t), 1, fp) != 1) return NULL;

    Symbol** pool = (Symbol**)malloc(sizeof(Symbol*) * count);
    for (uint32_t i = 0; i < count; i++) {
        uint16_t len;
        fread(&len, sizeof(uint16_t), 1, fp);
        char* buf = (char*)malloc(len + 1);
        fread(buf, 1, len, fp);
        buf[len] = '\0';
        pool[i] = intern_string(buf, len);
        free(buf);
    }
    *out_count = count;
    return pool;
}

static bool read_chunk_data_with_count(FILE* fp, Chunk* chunk, Symbol** pool, uint32_t pool_count, VM* vm) {
    uint32_t code_count;
    if (fread(&code_count, sizeof(uint32_t), 1, fp) != 1) return false;

    chunk->count = chunk->capacity = (int)code_count;
    chunk->code = (uint32_t*)malloc(sizeof(uint32_t) * code_count);
    if (code_count > 0 && fread(chunk->code, sizeof(uint32_t), code_count, fp) != code_count) return false;

    uint32_t const_count;
    if (fread(&const_count, sizeof(uint32_t), 1, fp) != 1) return false;

    chunk->constant_count = chunk->constant_capacity = (int)const_count;
    chunk->constants = (Value*)malloc(sizeof(Value) * const_count);
    for (uint32_t i = 0; i < const_count; i++) {
        chunk->constants[i] = read_value_with_count(fp, pool, pool_count, vm);
    }
    return true;
}

bool vm_read_chunk_data(FILE* fp, Chunk* chunk, Symbol** pool, VM* vm) {
    return read_chunk_data_with_count(fp, chunk, pool, 0xFFFFFFFF, vm);
}

static ObjFunction* read_function(FILE* fp, Symbol** pool, uint32_t pool_count, VM* vm) {
    uint8_t arity;
    uint16_t up_count;
    fread(&arity, sizeof(uint8_t), 1, fp);
    fread(&up_count, sizeof(uint16_t), 1, fp);

    Chunk* chunk = (Chunk*)malloc(sizeof(Chunk));
    init_chunk(chunk);

    ObjFunction* fn = new_function(chunk, arity);
    fn->upvalue_count = (int)up_count;
    if (up_count > 0) {
        fn->upvalues = (UpvalueInfo*)malloc(sizeof(UpvalueInfo) * up_count);
        for (int i = 0; i < up_count; i++) {
            fread(&fn->upvalues[i].index, sizeof(uint8_t), 1, fp);
            uint8_t is_loc;
            fread(&is_loc, sizeof(uint8_t), 1, fp);
            fn->upvalues[i].is_local = (is_loc != 0);
        }
    } else {
        fn->upvalues = NULL;
    }

    read_chunk_data_with_count(fp, chunk, pool, pool_count, vm);
    return fn;
}

static Value read_value_with_count(FILE* fp, Symbol** pool, uint32_t pool_count, VM* vm) 
{
    uint8_t tag;
    if (fread(&tag, sizeof(uint8_t), 1, fp) != 1) return make_nil();

    switch (tag) {
        case BCD_VAL_NIL:       return make_nil();
        case BCD_VAL_BOOL:      { uint8_t b; fread(&b, 1, 1, fp); return make_bool(b != 0); }
        case BCD_VAL_INT:       { int32_t i; fread(&i, sizeof(int32_t), 1, fp); return make_int(i); }
        case BCD_VAL_FLOAT:     { double d; fread(&d, sizeof(double), 1, fp); return make_float(d); }
        case BCD_VAL_STRING: {
            uint32_t id;
            fread(&id, sizeof(uint32_t), 1, fp);
            Symbol* s = pool_get(pool, pool_count, id);
            if (s == NULL) return make_nil();
            return make_obj((Obj*)new_static_string(s->chars, s->length));
        }
        case BCD_VAL_CLASS_REF: {
            uint32_t id;
            fread(&id, sizeof(uint32_t), 1, fp);
            Symbol* cname = pool_get(pool, pool_count, id);
            if (cname == NULL) return make_nil();
            ObjClass* klass = vm_resolve_class(vm, cname);
            return make_obj((Obj*)klass);
        }
        case BCD_VAL_BIGINT: {
            uint32_t id;
            fread(&id, sizeof(uint32_t), 1, fp);
            Symbol* s = pool_get(pool, pool_count, id);
            if (s == NULL) return make_nil();
            return make_obj((Obj*)new_static_bigint(s->chars, s->length));
        }
        case BCD_VAL_DECIMAL: {
            uint32_t id; int32_t scale;
            fread(&id, sizeof(uint32_t), 1, fp);
            fread(&scale, sizeof(int32_t), 1, fp);
            Symbol* s = pool_get(pool, pool_count, id);
            if (s == NULL) return make_nil();
            return make_obj((Obj*)new_static_decimal(s->chars, s->length, scale));
        }
        case BCD_VAL_FUNCTION: {
            ObjFunction* fn = read_function(fp, pool, pool_count, vm);
            return make_obj((Obj*)fn);
        }
        case BCD_VAL_CALL_SITE: {
            uint32_t name_id, cid_id;
            uint16_t method_idx;
            fread(&name_id, sizeof(uint32_t), 1, fp);
            fread(&cid_id, sizeof(uint32_t), 1, fp);
            fread(&method_idx, sizeof(uint16_t), 1, fp);
            ObjCallSite* cs = new_call_site(
                pool_get(pool, pool_count, name_id),
                pool_get(pool, pool_count, cid_id),
                method_idx
            );
            return make_obj((Obj*)cs);
        }
        default: return make_nil();
    }
}

Value vm_read_value(FILE* fp, Symbol** pool, VM* vm)
{
    return read_value_with_count(fp, pool, 0xFFFFFFFF, vm);
}

static ObjClass* vm_load_class_bcd_impl(VM* vm, const char* bcd_path, Symbol* canonical_id)
{
    FILE* fp = fopen(bcd_path, "rb");
    if (!fp) return NULL;

    BcdHeader header;
    if (fread(&header, sizeof(BcdHeader), 1, fp) != 1 ||
        memcmp(header.magic, BCD_MAGIC, 4) != 0 || 
        header.file_type != BCD_TYPE_CLASS) {
        fclose(fp);
        return NULL;
    }

    uint32_t pool_count = 0;
    Symbol** pool = load_string_pool(fp, &pool_count);
    if (!pool) { fclose(fp); return NULL; }

    uint32_t name_id, super_id;
    fread(&name_id, sizeof(uint32_t), 1, fp);
    fread(&super_id, sizeof(uint32_t), 1, fp);

    Symbol* class_name = pool_get(pool, pool_count, name_id);
    Symbol* super_name = pool_get(pool, pool_count, super_id);
    if (class_name == NULL) { free(pool); fclose(fp); return NULL; }

    ObjClass* superclass = NULL;
    if (super_name != NULL && vm != NULL) {
        Value super_val;
        if (table_get(vm->globals, super_name, &super_val)) {
            superclass = (ObjClass*)as_obj(super_val);
        } else {
            superclass = vm_resolve_class(vm, super_name);
        }
    }
    if (superclass == NULL && vm != NULL && class_name != sym_Object) {
        superclass = vm->class_object;
    }

    // 委譲リスト
    uint16_t del_count = 0;
    fread(&del_count, sizeof(uint16_t), 1, fp);
    Symbol** temp_del_cids = NULL;
    if (del_count > 0) {
        temp_del_cids = (Symbol**)malloc(sizeof(Symbol*) * del_count);
        for (int i = 0; i < del_count; i++) {
            uint32_t did = 0xFFFFFFFF;
            fread(&did, sizeof(uint32_t), 1, fp);
            temp_del_cids[i] = pool_get(pool, pool_count, did);
        }
    }

    // フィールド読み込み
    uint16_t f_count;
    fread(&f_count, sizeof(uint16_t), 1, fp);

    Symbol** temp_field_names = NULL;
    Value*   temp_default_values = NULL;
    if (f_count > 0) {
        temp_field_names    = (Symbol**)malloc(sizeof(Symbol*) * f_count);
        temp_default_values = (Value*)malloc(sizeof(Value) * f_count);
        for (int i = 0; i < f_count; i++) {
            uint32_t fn_id;
            uint8_t flags;
            fread(&fn_id, sizeof(uint32_t), 1, fp);
            fread(&flags, sizeof(uint8_t), 1, fp);
            temp_field_names[i]    = pool_get(pool, pool_count, fn_id);
            temp_default_values[i] = read_value_with_count(fp, pool, pool_count, vm);
        }
    }

    // クラスインスタンス化
    ObjClass* klass = vm_new_class(class_name, superclass);
    if (canonical_id != NULL) {
        klass->canonical_id = canonical_id;
    }
    if (del_count > 0) {
        uint16_t base_del = klass->delegate_count;
        uint16_t total_del = base_del + del_count;
        klass->delegate_cids = (Symbol**)realloc(klass->delegate_cids, sizeof(Symbol*) * total_del);
        for (uint16_t i = 0; i < del_count; i++) {
            klass->delegate_cids[base_del + i] = temp_del_cids[i];
        }
        klass->delegate_count = total_del;
        free(temp_del_cids);
    }

    // vtable を読む前に先行登録（自己参照・循環参照による無限ロード防止）
    if (vm != NULL) {
        if (canonical_id != NULL) {
            table_set(vm->globals, canonical_id, make_obj((Obj*)klass));
        }
        Value existing;
        if (!table_get(vm->globals, class_name, &existing)) {
            table_set(vm->globals, class_name, make_obj((Obj*)klass));
        }
    }

    if (f_count > 0) {
        klass->field_count    = f_count;
        klass->field_names    = (Symbol**)realloc(klass->field_names, sizeof(Symbol*) * f_count);
        klass->default_values = (Value*)realloc(klass->default_values, sizeof(Value) * f_count);
        memcpy(klass->field_names, temp_field_names, sizeof(Symbol*) * f_count);
        memcpy(klass->default_values, temp_default_values, sizeof(Value) * f_count);
        free(temp_field_names);
        free(temp_default_values);
    }

    // vtable 読み込み
    uint16_t vt_count;
    fread(&vt_count, sizeof(uint16_t), 1, fp);

    if (vt_count > klass->vtable_count) {
        klass->vtable_capacity = vt_count;
        klass->vtable       = (Value*)realloc(klass->vtable, sizeof(Value) * vt_count);
        klass->vtable_names = (Symbol**)realloc(klass->vtable_names, sizeof(Symbol*) * vt_count);
        for (uint16_t i = klass->vtable_count; i < vt_count; i++) {
            klass->vtable[i]       = make_nil();
            klass->vtable_names[i] = NULL;
        }
        klass->vtable_count = vt_count;
    }

    for (int i = 0; i < vt_count; i++) {
        uint32_t mname_id;
        uint8_t kind;
        fread(&mname_id, sizeof(uint32_t), 1, fp);
        fread(&kind, sizeof(uint8_t), 1, fp);

        klass->vtable_names[i] = pool_get(pool, pool_count, mname_id);
        if (kind == 1) {
            ObjFunction* fn = read_function(fp, pool, pool_count, vm);
            klass->vtable[i] = make_obj((Obj*)fn);
        } else if (superclass != NULL && i < superclass->vtable_count) {
            klass->vtable[i] = superclass->vtable[i];
        }
    }

    uint8_t is_iface = 0;
    uint8_t has_destroy = 0;
    fread(&is_iface, sizeof(uint8_t), 1, fp);
    fread(&has_destroy, sizeof(uint8_t), 1, fp);
    klass->is_interface = (is_iface != 0);
    klass->has_custom_destroy = (has_destroy != 0) || (superclass != NULL && superclass->has_custom_destroy);

    uint16_t iface_cnt = 0;
    fread(&iface_cnt, sizeof(uint16_t), 1, fp);
    klass->interface_count = iface_cnt;
    klass->interface_table = NULL;

    if (iface_cnt > 0) {
        uint16_t cap = 4;
        while (cap < iface_cnt * 2) cap *= 2;
        klass->interface_capacity = cap;
        klass->interface_mask = cap - 1;

        klass->interface_table = (InterfaceMap*)calloc(cap, sizeof(InterfaceMap));

        for (uint16_t i = 0; i < iface_cnt; i++) {
            uint32_t iface_name_id;
            fread(&iface_name_id, sizeof(uint32_t), 1, fp);
            Symbol* iface_name = pool_get(pool, pool_count, iface_name_id);

            uint16_t m_cnt;
            fread(&m_cnt, sizeof(uint16_t), 1, fp);
            uint16_t* slots = (uint16_t*)malloc(sizeof(uint16_t) * m_cnt);
            fread(slots, sizeof(uint16_t), m_cnt, fp);

            if (iface_name != NULL) {
                uint32_t idx = iface_name->hash & klass->interface_mask;
                while (klass->interface_table[idx].interface_name != NULL) {
                    idx = (idx + 1) & klass->interface_mask;
                }

                klass->interface_table[idx].interface_name = iface_name;
                klass->interface_table[idx].method_count = m_cnt;
                klass->interface_table[idx].vtable_slots = slots;
            } else {
                free(slots);
            }
        }
    }
    
    uint16_t sf_count = 0;
    if (fread(&sf_count, sizeof(uint16_t), 1, fp) == 1 && sf_count > 0) {
        klass->static_field_count = sf_count;
        klass->static_fields      = (Value*)malloc(sizeof(Value) * sf_count);
        klass->static_field_names = (Symbol**)malloc(sizeof(Symbol*) * sf_count);

        for (int i = 0; i < sf_count; i++) {
            uint32_t sfn_id;
            fread(&sfn_id, sizeof(uint32_t), 1, fp);
            klass->static_field_names[i] = pool_get(pool, pool_count, sfn_id);
            klass->static_fields[i]      = read_value_with_count(fp, pool, pool_count, vm);
        }
    } else {
        klass->static_field_count = 0;
        klass->static_fields      = NULL;
        klass->static_field_names = NULL;
    }

    uint16_t sm_count = 0;
    if (fread(&sm_count, sizeof(uint16_t), 1, fp) == 1 && sm_count > 0) {
        klass->static_method_count    = sm_count;
        klass->static_method_capacity = sm_count;
        klass->static_methods         = (Value*)malloc(sizeof(Value) * sm_count);
        klass->static_method_names    = (Symbol**)malloc(sizeof(Symbol*) * sm_count);

        for (int i = 0; i < sm_count; i++) {
            uint32_t smname_id;
            uint8_t kind;
            fread(&smname_id, sizeof(uint32_t), 1, fp);
            fread(&kind, sizeof(uint8_t), 1, fp);

            klass->static_method_names[i] = pool_get(pool, pool_count, smname_id);
            if (kind == 1) {
                ObjFunction* fn = read_function(fp, pool, pool_count, vm);
                klass->static_methods[i] = make_obj((Obj*)fn);
            } else {
                klass->static_methods[i] = make_nil();
            }
        }
    } else {
        klass->static_method_count    = 0;
        klass->static_method_capacity = 0;
        klass->static_methods         = NULL;
        klass->static_method_names    = NULL;
    }

    free(pool);
    fclose(fp);

    bind_native_class_if_needed(klass);

    return klass;
}

static ObjClass* vm_load_class_bcd_with_cid(VM* vm, const char* bcd_path, Symbol* canonical_id)
{
     bool prev_gc_enabled = (vm != NULL) ? gc_is_enabled(&vm->heap) : false;
    if (vm != NULL) gc_set_enabled(&vm->heap, false);
    ObjClass* loadedClass = vm_load_class_bcd_impl(vm, bcd_path, canonical_id);
    if (vm != NULL) gc_set_enabled(&vm->heap, prev_gc_enabled);
    return loadedClass;
}

ObjClass* vm_load_class_bcd(VM* vm, const char* bcd_path)
{
    return vm_load_class_bcd_with_cid(vm, bcd_path, NULL);
}

static bool bcd_file_exists(const char* path) {
    struct stat st;
    return (stat(path, &st) == 0 && !S_ISDIR(st.st_mode));
}

// ディレクトリ配下を再帰的に探索して .je_cache/<ClassName>.bcd を見つける（フォールバック用）
static bool find_bcd_recursive(const char* dir_path, const char* class_name, char* out_path, size_t max_len) {
    get_cache_filepath(dir_path, class_name, "bcd", out_path, max_len);
    if (bcd_file_exists(out_path)) {
        return true;
    }

    DIR* dir = opendir(dir_path);
    if (!dir) return false;

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        if (strcmp(entry->d_name, "dict") == 0) continue;

        char sub_path[1024];
        snprintf(sub_path, sizeof(sub_path), "%s/%s", dir_path, entry->d_name);

        struct stat st;
        if (stat(sub_path, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (find_bcd_recursive(sub_path, class_name, out_path, max_len)) {
                closedir(dir);
                return true;
            }
        }
    }

    closedir(dir);
    return false;
}

ObjClass* vm_resolve_class(VM* vm, Symbol* class_name) 
{
    if (vm == NULL || class_name == NULL) return NULL;

    // 1. すでに globals にロード済みならそれを返す（短い名前・戸籍IDの両方に対応）
    Value existing_val;
    if (table_get(vm->globals, class_name, &existing_val)) {
        return (ObjClass*)as_obj(existing_val);
    }

    char bcd_path[1024];

    // 2. 戸籍ID ("proj:...", "lib:...", "pkg:...", "builtin::...") が渡された場合は一発特定
    if (strstr(class_name->chars, "::") != NULL) {
        // 起動時に vm->globals へ登録済みの組み込みクラス (List, String, Integer 等) を優先
        if (strncmp(class_name->chars, "builtin::", 9) == 0) {
            Symbol* short_sym = intern_cstr(class_name->chars + 9);
            if (table_get(vm->globals, short_sym, &existing_val)) {
                ObjClass* builtin_cls = (ObjClass*)as_obj(existing_val);
                if (builtin_cls != NULL) {
                    builtin_cls->canonical_id = class_name;
                    table_set(vm->globals, class_name, existing_val);
                    return builtin_cls;
                }
            }
        }

        if (resolve_bcd_path_from_canonical_id(class_name->chars, vm->project_dir, bcd_path, sizeof(bcd_path))) {
            if (bcd_file_exists(bcd_path)) {
                ObjClass* loaded = vm_load_class_bcd_with_cid(vm, bcd_path, class_name);
                if (loaded != NULL) {
                    loaded->canonical_id = class_name;
                    table_set(vm->globals, class_name, make_obj((Obj*)loaded));
                }
                return loaded;
            }
        }
        if (strncmp(class_name->chars, "proj:", 5) == 0 && vm->project_dir != NULL) {
            const char* sep = strstr(class_name->chars, "::");
            if (sep != NULL && sep[2] != '\0') {
                size_t rel_len = (size_t)(sep - (class_name->chars + 5));
                char expected_suffix[512];
                snprintf(expected_suffix, sizeof(expected_suffix), "/%.*s.bcd", (int)rel_len, class_name->chars + 5);
                if (find_bcd_recursive(vm->project_dir, sep + 2, bcd_path, sizeof(bcd_path)) &&
                    strstr(bcd_path, expected_suffix) != NULL) {
                    return vm_load_class_bcd_with_cid(vm, bcd_path, class_name);
                }
            }
        }
        return NULL;
    }

    // 3. レガシーフォールバック（短いクラス名で呼ばれた場合）
    if (vm->project_dir != NULL) {
        if (find_bcd_recursive(vm->project_dir, class_name->chars, bcd_path, sizeof(bcd_path))) {
            return vm_load_class_bcd(vm, bcd_path);
        }
    }

    const char* stdlib_dir = get_japeng_lib_dir();
    if (stdlib_dir != NULL) {
        if (find_bcd_recursive(stdlib_dir, class_name->chars, bcd_path, sizeof(bcd_path))) {
            return vm_load_class_bcd(vm, bcd_path);
        }
    }
    if (find_bcd_recursive("./lib", class_name->chars, bcd_path, sizeof(bcd_path))) {
        return vm_load_class_bcd(vm, bcd_path);
    }

    const char* home = getenv("HOME");
    if (home != NULL) {
        char pkg_dir[1024];
        snprintf(pkg_dir, sizeof(pkg_dir), "%s/.japeng/packages", home);
        if (find_bcd_recursive(pkg_dir, class_name->chars, bcd_path, sizeof(bcd_path))) {
            return vm_load_class_bcd(vm, bcd_path);
        }
    }

    return NULL;
}
