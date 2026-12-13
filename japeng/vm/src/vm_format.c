#include "vm_format.h"
#include "common.h"
#include "builtin_convert.h"
#include "vm_bigint.h"
#include "vm_decimal.h"
#include "utf8_util.h"
#include "gc_heap.h"
#include "gc_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>
#include <math.h>

#define FMT_MAX_WIDTH 4096
#define FMT_MAX_PREC  1024

typedef struct {
    bool left_align;   // '-'
    bool force_plus;   // '+'
    bool space_sign;   // ' '
    bool zero_pad;     // '0'
    int  width;        // 最小表示幅
    bool has_prec;     // '.' の指定があるか
    int  prec;         // 精度
    char type;         // '\0' または d,x,X,o,b,f,e,E,g,G,s
} FormatSpec;

static const char* localized_type_name(const char* canonical_en)
{
    return builtin_from_canonical(canonical_en, current_lang);
}

static const char* localized_value_type_name(VM* vm, Value v)
{
    if (is_nil(v)) return localized_type_name("Null");
    ObjClass* k = get_class_for_value(vm, v);
    if (k != NULL && k->name != NULL) {
        return localized_type_name(k->name->chars);
    }
    return localized_type_name("Object");
}

// =============================================================================
// 1. 書式指定子パーサー: [flags][width][.precision][type]
// =============================================================================
static bool parse_format_spec(const char* s, size_t len, FormatSpec* out)
{
    memset(out, 0, sizeof(FormatSpec));
    size_t i = 0;

    // 1. フラグ
    while (i < len) {
        if (s[i] == '-')      { out->left_align = true; i++; }
        else if (s[i] == '+') { out->force_plus = true; i++; }
        else if (s[i] == ' ') { out->space_sign = true; i++; }
        else if (s[i] == '0') { out->zero_pad   = true; i++; }
        else break;
    }

    // 2. 最小幅
    if (i < len && s[i] >= '0' && s[i] <= '9') {
        long w = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            w = w * 10 + (s[i] - '0');
            if (w > FMT_MAX_WIDTH) return false;
            i++;
        }
        out->width = (int)w;
    }

    // 3. 精度 (.N)
    if (i < len && s[i] == '.') {
        i++;
        if (i >= len || s[i] < '0' || s[i] > '9') return false; // ".f" 等はエラー
        long p = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            p = p * 10 + (s[i] - '0');
            if (p > FMT_MAX_PREC) return false;
            i++;
        }
        out->has_prec = true;
        out->prec = (int)p;
    }

    // 4. 型文字 (任意・1文字)
    if (i < len) {
        char t = s[i];
        if (t == 'd' || t == 'x' || t == 'X' || t == 'o' || t == 'b' ||
            t == 'f' || t == 'e' || t == 'E' || t == 'g' || t == 'G' ||
            t == 's') {
            out->type = t;
            i++;
        } else {
            return false;
        }
    }

    if (i != len) return false; // 余計な文字が残っていたら不正

    // '-' と '0' が同時指定された場合は左寄せ優先でゼロ埋め無効
    if (out->left_align) out->zero_pad = false;
    // '+' と ' ' が同時指定された場合は '+' 優先
    if (out->force_plus) out->space_sign = false;

    return true;
}

// =============================================================================
// 2. 共通パディングヘルパー
// =============================================================================

// 数値用パディング (符号と本体を分けてゼロ埋め位置を正しく制御: "-0042" 等)
static char* pad_numeric(char sign_char, const char* body, size_t body_len,
                         const FormatSpec* spec, size_t* out_len)
{
    size_t sign_len = (sign_char != '\0') ? 1 : 0;
    size_t total_raw = sign_len + body_len;
    size_t pad = ((size_t)spec->width > total_raw) ? ((size_t)spec->width - total_raw) : 0;
    size_t final_len = total_raw + pad;

    char* buf = (char*)malloc(final_len + 1);
    size_t pos = 0;

    if (spec->left_align) {
        if (sign_len) buf[pos++] = sign_char;
        memcpy(buf + pos, body, body_len); pos += body_len;
        memset(buf + pos, ' ', pad);       pos += pad;
    } else if (spec->zero_pad) {
        if (sign_len) buf[pos++] = sign_char;
        memset(buf + pos, '0', pad);       pos += pad;
        memcpy(buf + pos, body, body_len); pos += body_len;
    } else {
        memset(buf + pos, ' ', pad);       pos += pad;
        if (sign_len) buf[pos++] = sign_char;
        memcpy(buf + pos, body, body_len); pos += body_len;
    }

    buf[pos] = '\0';
    *out_len = pos;
    return buf;
}

// UTF-8 文字列の表示幅パディング (ASCII=1, 非ASCII=2) + 精度による最大文字数切り詰め
static bool format_utf8_string(VM* vm, const char* src, size_t src_len,
                               const FormatSpec* spec, const char* raw_spec,
                               const char* type_label)
{
    if (spec->type != '\0' && spec->type != 's') {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_spec, localized_type_name(type_label));
        return false;
    }
    if (spec->force_plus || spec->space_sign || spec->zero_pad) {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_spec, localized_type_name(type_label));
        return false;
    }

    // 1. 精度指定があれば UTF-8 文字数で切り詰め位置を決定しつつ、表示幅を計測
    size_t cut_bytes = 0;
    int char_count = 0;
    int disp_width = 0;

    while (cut_bytes < src_len) {
        if (spec->has_prec && char_count >= spec->prec) break;
        unsigned char c = (unsigned char)src[cut_bytes];
        int clen = utf8_char_len(c);
        if (cut_bytes + (size_t)clen > src_len) clen = (int)(src_len - cut_bytes);
        disp_width += (c < 0x80) ? 1 : 2;
        cut_bytes += (size_t)clen;
        char_count++;
    }

    int pad = (spec->width > disp_width) ? (spec->width - disp_width) : 0;
    size_t final_len = cut_bytes + (size_t)pad;

    char* buf = (char*)malloc(final_len + 1);
    size_t pos = 0;

    if (spec->left_align) {
        memcpy(buf + pos, src, cut_bytes); pos += cut_bytes;
        memset(buf + pos, ' ', (size_t)pad); pos += (size_t)pad;
    } else {
        memset(buf + pos, ' ', (size_t)pad); pos += (size_t)pad;
        memcpy(buf + pos, src, cut_bytes); pos += cut_bytes;
    }
    buf[pos] = '\0';

    ObjString* res = gc_new_string(&vm->heap, buf, (int)pos);
    free(buf);
    push(vm, make_obj((Obj*)res));
    return true;
}

// =============================================================================
// 3. Float フォーマットヘルパー (C snprintf 経由: IEEE 754 最近接偶数丸め)
// =============================================================================
static char* format_double_buf(double d, const FormatSpec* spec, size_t* out_len)
{
    char conv = spec->type;
    if (conv == '\0') {
        conv = spec->has_prec ? 'f' : 'g';
    }

    // 安全な書式文字列を組み立てる (ユーザー入力は直接渡さない)
    char fmt[64];
    int fi = 0;
    fmt[fi++] = '%';
    if (spec->left_align) fmt[fi++] = '-';
    if (spec->force_plus) fmt[fi++] = '+';
    if (spec->space_sign) fmt[fi++] = ' ';
    if (spec->zero_pad)   fmt[fi++] = '0';
    if (spec->width > 0)  fi += snprintf(fmt + fi, sizeof(fmt) - (size_t)fi, "%d", spec->width);
    if (spec->has_prec)   fi += snprintf(fmt + fi, sizeof(fmt) - (size_t)fi, ".%d", spec->prec);
    fmt[fi++] = conv;
    fmt[fi]   = '\0';

    int needed = snprintf(NULL, 0, fmt, d);
    if (needed < 0) needed = 0;
    char* buf = (char*)malloc((size_t)needed + 1);
    snprintf(buf, (size_t)needed + 1, fmt, d);
    *out_len = (size_t)needed;
    return buf;
}

// =============================================================================
// 4. Decimal 固定小数フォーマット (最近接偶数丸め / Half-Even)
// =============================================================================
static char* format_decimal_fixed(const char* raw, size_t raw_len,
                                  const FormatSpec* spec, size_t* out_len)
{
    bool neg = false;
    size_t idx = 0;
    if (idx < raw_len && raw[idx] == '-') { neg = true; idx++; }

    const char* dot = memchr(raw + idx, '.', raw_len - idx);
    const char* int_ptr = raw + idx;
    size_t int_len = dot ? (size_t)(dot - int_ptr) : (raw_len - idx);
    const char* frac_ptr = dot ? (dot + 1) : "";
    size_t frac_len = dot ? (raw_len - (size_t)(frac_ptr - raw)) : 0;

    // 精度省略かつ型文字省略の場合は、元の Decimal 文字列をそのまま使う
    if (spec->type == '\0' && !spec->has_prec) {
        char sign_char = neg ? '-' : (spec->force_plus ? '+' : (spec->space_sign ? ' ' : '\0'));
        return pad_numeric(sign_char, raw + idx, raw_len - idx, spec, out_len);
    }

    int target_prec = spec->has_prec ? spec->prec : 6; // 'f' 明示・精度省略時は C と同じく 6 桁

    // 整数部 + 目標小数部を丸め用バッファに格納 (先頭に繰り上がり用 1 バイト余白)
    size_t total_digits = int_len + (size_t)target_prec;
    char* digits = (char*)malloc(total_digits + 2);
    digits[0] = '0'; // 繰り上がり用予備桁
    memcpy(digits + 1, int_ptr, int_len);

    size_t copy_frac = (frac_len < (size_t)target_prec) ? frac_len : (size_t)target_prec;
    if (copy_frac > 0) {
        memcpy(digits + 1 + int_len, frac_ptr, copy_frac);
    }
    if ((size_t)target_prec > copy_frac) {
        memset(digits + 1 + int_len + copy_frac, '0', (size_t)target_prec - copy_frac);
    }

    // 最近接偶数丸め (Half-Even) の繰り上げ判定
    bool round_up = false;
    if (frac_len > (size_t)target_prec) {
        char next_d = frac_ptr[target_prec];
        if (next_d > '5') {
            round_up = true;
        } else if (next_d == '5') {
            bool has_nonzero_after = false;
            for (size_t k = (size_t)target_prec + 1; k < frac_len; k++) {
                if (frac_ptr[k] != '0') { has_nonzero_after = true; break; }
            }
            if (has_nonzero_after) {
                round_up = true;
            } else {
                // ちょうど中間: 直前の桁が奇数なら切り上げ、偶数なら切り捨て
                char last_kept = digits[total_digits];
                if (((last_kept - '0') & 1) != 0) {
                    round_up = true;
                }
            }
        }
    }

    // 繰り上げの伝播
    if (round_up) {
        for (size_t k = total_digits; ; k--) {
            if (digits[k] < '9') {
                digits[k]++;
                break;
            }
            digits[k] = '0';
            if (k == 0) break;
        }
    }

    size_t start_d = (digits[0] == '1') ? 0 : 1;
    size_t final_int_len = (1 + int_len) - start_d;

    // 結果がすべて '0' なら負号を落とす (-0.0 回避)
    bool all_zero = true;
    for (size_t k = start_d; k <= total_digits; k++) {
        if (digits[k] != '0') { all_zero = false; break; }
    }
    if (all_zero) neg = false;

    size_t body_len = final_int_len + ((target_prec > 0) ? (1 + (size_t)target_prec) : 0);
    char* body = (char*)malloc(body_len + 1);
    memcpy(body, digits + start_d, final_int_len);
    if (target_prec > 0) {
        body[final_int_len] = '.';
        memcpy(body + final_int_len + 1, digits + 1 + int_len, (size_t)target_prec);
    }
    body[body_len] = '\0';
    free(digits);

    char sign_char = neg ? '-' : (spec->force_plus ? '+' : (spec->space_sign ? ' ' : '\0'));
    char* res = pad_numeric(sign_char, body, body_len, spec, out_len);
    free(body);
    return res;
}

// =============================================================================
// 5. Integer 基数変換ヘルパー (SmallInt / BigInt 両対応: 2, 8, 16進)
// =============================================================================
static int bigint_get_bit(const ObjBigInt* bi, size_t bit_idx)
{
    size_t word = bit_idx / 32;
    size_t off  = bit_idx % 32;
    if (word >= bi->length) return 0;
    return (int)((bi->digits[word] >> off) & 1U);
}

static size_t bigint_bit_length(const ObjBigInt* bi)
{
    size_t top = bi->length;
    while (top > 0 && bi->digits[top - 1] == 0) top--;
    if (top == 0) return 0;
    uint32_t w = bi->digits[top - 1];
    size_t bits = (top - 1) * 32;
    while (w > 0) { bits++; w >>= 1; }
    return bits;
}

static char* bigint_to_radix(const ObjBigInt* bi, int shift, bool upper, size_t* out_len)
{
    const char* hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t total_bits = bigint_bit_length(bi);
    if (total_bits == 0) {
        char* z = (char*)malloc(2);
        z[0] = '0'; z[1] = '\0';
        *out_len = 1;
        return z;
    }

    size_t num_digits = (total_bits + (size_t)shift - 1) / (size_t)shift;
    char* buf = (char*)malloc(num_digits + 1);
    for (size_t d = 0; d < num_digits; d++) {
        size_t group_idx = num_digits - 1 - d;
        size_t base_bit = group_idx * (size_t)shift;
        unsigned int val = 0;
        for (int b = shift - 1; b >= 0; b--) {
            val = (val << 1) | (unsigned int)bigint_get_bit(bi, base_bit + (size_t)b);
        }
        buf[d] = hex[val];
    }
    buf[num_digits] = '\0';
    *out_len = num_digits;
    return buf;
}

static char* u64_to_radix(uint64_t mag, int base, bool upper, size_t* out_len)
{
    const char* hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[68];
    size_t n = 0;
    if (mag == 0) {
        tmp[n++] = '0';
    } else {
        while (mag > 0) {
            tmp[n++] = hex[mag % (uint64_t)base];
            mag /= (uint64_t)base;
        }
    }
    char* buf = (char*)malloc(n + 1);
    for (size_t i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
    buf[n] = '\0';
    *out_len = n;
    return buf;
}

// =============================================================================
// 6. ネイティブメソッド本体
// =============================================================================

static bool pop_format_args(VM* vm, uint8_t arg_count, Value* out_rec,
                            FormatSpec* out_spec, char* raw_buf, size_t raw_cap,
                            const char* type_label)
{
    if (arg_count != 1) {
        error_runtime(ERR_WRONG_ARG_COUNT, 1, arg_count);
        return false;
    }
    Value spec_val = pop(vm);
    *out_rec = pop(vm);

    if (!is_obj_type(spec_val, OBJ_STRING)) {
    error_runtime(ERR_TYPE_MISMATCH,
                  localized_type_name("String"),
                  localized_value_type_name(vm, spec_val));
    return false;
}

    ObjString* spec_str = (ObjString*)as_obj(spec_val);
    const char* s = string_chars(spec_str);
    size_t slen = spec_str->length;

    size_t copy_len = (slen < raw_cap - 1) ? slen : (raw_cap - 1);
    memcpy(raw_buf, s, copy_len);
    raw_buf[copy_len] = '\0';

    if (!parse_format_spec(s, slen, out_spec)) {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_buf, localized_type_name(type_label));
        return false;
    }
    return true;
}

bool native_int_format(VM* vm, uint8_t arg_count)
{
    Value receiver;
    FormatSpec spec;
    char raw_spec[128];
    if (!pop_format_args(vm, arg_count, &receiver, &spec, raw_spec, sizeof(raw_spec), "Integer")) {
        return false;
    }

    // 省略時: 精度指定あり -> 'f', なし -> 'd'
    char t = spec.type;
    if (t == '\0') t = spec.has_prec ? 'f' : 'd';

    // 許可しない型文字 (s 等)
    if (t == 's') {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_spec, localized_type_name("Integer"));
        return false;
    }

    // 整数型指定 (d, x, X, o, b) に小数精度指定は不可
    if ((t == 'd' || t == 'x' || t == 'X' || t == 'o' || t == 'b') && spec.has_prec) {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_spec, localized_type_name("Integer"));
        return false;
    }

    // 浮動小数・指数・有効数字フォーマット (Integer -> Float/Decimal の安全な拡大)
    if (t == 'f' || t == 'e' || t == 'E' || t == 'g' || t == 'G') {
        size_t res_len = 0;
        char* res_buf = NULL;

        if (t == 'f') {
            char* dec_raw = NULL;
            size_t dec_len = 0;
            if (is_int(receiver)) {
                dec_raw = (char*)malloc(32);
                dec_len = (size_t)snprintf(dec_raw, 32, "%d", as_int(receiver));
            } else {
                dec_raw = vm_bi_to_string((ObjBigInt*)as_obj(receiver), &dec_len);
            }
            FormatSpec fspec = spec;
            fspec.type = 'f';
            res_buf = format_decimal_fixed(dec_raw, dec_len, &fspec, &res_len);
            free(dec_raw);
        } else {
            double d = 0.0;
            if (is_int(receiver)) {
                d = (double)as_int(receiver);
            } else {
                ObjBigInt* bi = (ObjBigInt*)as_obj(receiver);
                for (int i = (int)bi->length - 1; i >= 0; i--) {
                    d = d * 4294967296.0 + (double)bi->digits[i];
                    if (isinf(d)) break;
                }
                if (!bi->sign && d != 0.0) d = -d;
            }
            FormatSpec fspec = spec;
            fspec.type = t;
            res_buf = format_double_buf(d, &fspec, &res_len);
        }

        ObjString* out = gc_new_string(&vm->heap, res_buf, (int)res_len);
        free(res_buf);
        push(vm, make_obj((Obj*)out));
        return true;
    }

    // 整数フォーマット (d, x, X, o, b)
    bool neg = false;
    char* body = NULL;
    size_t body_len = 0;

    if (is_int(receiver)) {
        int64_t v = (int64_t)as_int(receiver);
        neg = (v < 0);
        uint64_t mag = neg ? (uint64_t)(-v) : (uint64_t)v;
        if (t == 'd')      body = u64_to_radix(mag, 10, false, &body_len);
        else if (t == 'x') body = u64_to_radix(mag, 16, false, &body_len);
        else if (t == 'X') body = u64_to_radix(mag, 16, true,  &body_len);
        else if (t == 'o') body = u64_to_radix(mag, 8,  false, &body_len);
        else               body = u64_to_radix(mag, 2,  false, &body_len);
    } else {
        ObjBigInt* bi = (ObjBigInt*)as_obj(receiver);
        bool is_zero = (bigint_bit_length(bi) == 0);
        neg = (!bi->sign && !is_zero);
        if (t == 'd') {
            char* full = vm_bi_to_string(bi, &body_len);
            if (body_len > 0 && full[0] == '-') {
                body_len--;
                body = (char*)malloc(body_len + 1);
                memcpy(body, full + 1, body_len + 1);
                free(full);
            } else {
                body = full;
            }
        } else if (t == 'x') body = bigint_to_radix(bi, 4, false, &body_len);
        else if (t == 'X')   body = bigint_to_radix(bi, 4, true,  &body_len);
        else if (t == 'o')   body = bigint_to_radix(bi, 3, false, &body_len);
        else                 body = bigint_to_radix(bi, 1, false, &body_len);
    }

    char sign_char = neg ? '-' : (spec.force_plus ? '+' : (spec.space_sign ? ' ' : '\0'));
    size_t res_len = 0;
    char* res_buf = pad_numeric(sign_char, body, body_len, &spec, &res_len);
    free(body);

    ObjString* out = gc_new_string(&vm->heap, res_buf, (int)res_len);
    free(res_buf);
    push(vm, make_obj((Obj*)out));
    return true;
}

bool native_float_format(VM* vm, uint8_t arg_count)
{
    Value receiver;
    FormatSpec spec;
    char raw_spec[128];
    if (!pop_format_args(vm, arg_count, &receiver, &spec, raw_spec, sizeof(raw_spec), "Float")) {
        return false;
    }

    char t = spec.type;
    if (t != '\0' && t != 'f' && t != 'e' && t != 'E' && t != 'g' && t != 'G') {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_spec, localized_type_name("Float"));
        return false;
    }

    double d = as_float(receiver);
    size_t res_len = 0;
    char* res_buf = format_double_buf(d, &spec, &res_len);

    ObjString* out = gc_new_string(&vm->heap, res_buf, (int)res_len);
    free(res_buf);
    push(vm, make_obj((Obj*)out));
    return true;
}

bool native_decimal_format(VM* vm, uint8_t arg_count)
{
    Value receiver;
    FormatSpec spec;
    char raw_spec[128];
    if (!pop_format_args(vm, arg_count, &receiver, &spec, raw_spec, sizeof(raw_spec), "Decimal")) {
        return false;
    }

    char t = spec.type;
    if (t != '\0' && t != 'f' && t != 'e' && t != 'E' && t != 'g' && t != 'G') {
        error_runtime(ERR_INVALID_FORMAT_SPEC, raw_spec, localized_type_name("Decimal"));
        return false;
    }

    ObjDecimal* dec = (ObjDecimal*)as_obj(receiver);
    size_t raw_len = 0;
    char* raw_str = vm_dec_to_string(dec, &raw_len);

    size_t res_len = 0;
    char* res_buf = NULL;

    if (t == '\0' || t == 'f') {
        res_buf = format_decimal_fixed(raw_str, raw_len, &spec, &res_len);
    } else {
        double d = strtod(raw_str, NULL);
        res_buf = format_double_buf(d, &spec, &res_len);
    }
    free(raw_str);

    ObjString* out = gc_new_string(&vm->heap, res_buf, (int)res_len);
    free(res_buf);
    push(vm, make_obj((Obj*)out));
    return true;
}

bool native_string_format(VM* vm, uint8_t arg_count)
{
    Value receiver;
    FormatSpec spec;
    char raw_spec[128];
    if (!pop_format_args(vm, arg_count, &receiver, &spec, raw_spec, sizeof(raw_spec), "String")) {
        return false;
    }

    ObjString* str = (ObjString*)as_obj(receiver);
    size_t len = str->length;
    char* copy = (char*)malloc(len + 1);
    memcpy(copy, string_chars(str), len);
    copy[len] = '\0';

    bool ok = format_utf8_string(vm, copy, len, &spec, raw_spec, "String");
    free(copy);
    return ok;
}

