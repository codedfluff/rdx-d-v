/* web/js_lib.c - JavaScript's built-in objects: Object, Function, Array,
   String, Number, Boolean, Math, JSON, Date, RegExp, Map, Set, Promise,
   Symbol, errors, console. Part of the browser. */

#define NATIVE(name) static int name(JsObj *self, Value this_v, Value *args, int argc, Value *ret)
#define ARG(i) arg(args, argc, i)
#define UNUSED (void)self, (void)this_v, (void)args, (void)argc

static int arg_number(Value *args, int argc, int i, double *out) { return to_number(arg(args, argc, i), out); }

static int arg_int(Value *args, int argc, int i, double fallback, double *out) {
    Value v = arg(args, argc, i);
    if (v.t == V_UNDEF) {
        *out = fallback;
        return C_NORMAL;
    }
    double d;
    TRY(to_number(v, &d));
    *out = is_nan(d) ? 0 : js_trunc(d);
    return C_NORMAL;
}

/* Clamp a relative index (negative counts from the end) into [0, len]. */
static int rel_index(double d, int len) {
    if (d < 0) d += len;
    if (d < 0) return 0;
    if (d > len) return len;
    return (int)d;
}

/* ================================================================ console */

static Buf console_text;
static int console_echo; /* print to standard output too (browser --dump) */

static void js_report(const char *what) {
    buf_c(&console_text, "error: ");
    buf_c(&console_text, what);
    buf_ch(&console_text, '\n');
    if (console_echo) printf("[script error] %s\n", what);
}

static int format_value(Value v, Buf *b, int depth);

NATIVE(console_log) {
    UNUSED;
    Buf line = {0};
    if (self->magic & 0xFFFF) buf_c(&line, (self->magic & 0xFFFF) == 1 ? "warning: " : "error: ");
    for (int i = 0; i < argc; i++) {
        if (i) buf_ch(&line, ' ');
        if (args[i].t == V_STR) buf_add(&line, args[i].u.s->s, args[i].u.s->len);
        else format_value(args[i], &line, 0);
    }
    if (line.p) {
        buf_add(&console_text, line.p, line.len);
        if (console_echo) printf("[console] %s\n", line.p);
    }
    buf_ch(&console_text, '\n');
    free(line.p);
    if (console_text.len > 65536) { /* keep the last part */
        memmove(console_text.p, console_text.p + console_text.len - 32768, 32768);
        console_text.len = 32768;
        console_text.p[32768] = 0;
    }
    *ret = v_undef();
    return C_NORMAL;
}

NATIVE(noop) {
    UNUSED;
    *ret = v_undef();
    return C_NORMAL;
}

/* For console.log: a readable rendering of any value. */
static JsStr *symbol_description(JsStr *key, int *has);

/* A TypeError from a built-in, saying where in the page's code it was called. */
static int throw_type_here(const char *message, const char *detail) {
    char where[48] = "";
    if (native_call_line > 0) {
        char t[16];
        strcpy(where, ", line ");
        number_to_text(native_call_line, t);
        strncat_safe(where, t, 12);
        strncat_safe(where, ", character ", 14);
        number_to_text(native_call_pos, t);
        strncat_safe(where, t, 12);
    }
    return throw_type(message, detail, where);
}

static int format_value(Value v, Buf *b, int depth) {
    if (v.t == V_SYM) {
        int has;
        JsStr *d = symbol_description(v.u.s, &has);
        buf_c(b, "Symbol(");
        if (has) buf_add(b, d->s, d->len);
        buf_ch(b, ')');
        return C_NORMAL;
    }
    if (v.t == V_STR) {
        buf_ch(b, '"');
        buf_add(b, v.u.s->s, v.u.s->len);
        buf_ch(b, '"');
        return C_NORMAL;
    }
    if (v.t == V_BIG) {
        JsStr *s = big_text(v.u.s, 10);
        buf_add(b, s->s, s->len);
        buf_ch(b, 'n');
        return C_NORMAL;
    }
    if (v.t != V_OBJ) {
        JsStr *s;
        if (to_string(v, &s) == C_NORMAL) buf_add(b, s->s, s->len);
        return C_NORMAL;
    }
    JsObj *o = v.u.o;
    if (o->cls == CL_FUNCTION) {
        Value name;
        get_value(v, S_name, &name);
        buf_c(b, "[Function");
        if (name.t == V_STR && name.u.s->len) {
            buf_ch(b, ' ');
            buf_add(b, name.u.s->s, name.u.s->len);
        }
        buf_ch(b, ']');
        return C_NORMAL;
    }
    if (o->cls == CL_ERROR || o->cls == CL_DATE || o->cls == CL_REGEXP || o->cls == CL_NODE) {
        JsStr *s;
        if (o->cls == CL_ERROR) {
            Value saved = js_exception;
            js_exception = v;
            char text[200];
            describe_exception(text, sizeof(text));
            js_exception = saved;
            buf_c(b, text);
        } else if (to_string(v, &s) == C_NORMAL) {
            buf_add(b, s->s, s->len);
        }
        return C_NORMAL;
    }
    if (depth > 2) {
        buf_c(b, o->cls == CL_ARRAY || is_typed(o) ? "[Array]" : "[Object]");
        return C_NORMAL;
    }
    if (o->cls == CL_ARRAY || is_typed(o)) {
        int n = is_typed(o) ? typed_len(o) : o->alen;
        buf_ch(b, '[');
        for (int i = 0; i < n && i < 100; i++) {
            if (i) buf_c(b, ", ");
            format_value(is_typed(o) ? typed_at(o, i) : o->arr[i], b, depth + 1);
        }
        if (n > 100) buf_c(b, ", ...");
        buf_ch(b, ']');
        return C_NORMAL;
    }
    buf_c(b, "{");
    int shown = 0;
    for (int i = 0; i < o->nprops && shown < 30; i++) {
        if (o->props[i].flags & P_HIDDEN) continue;
        buf_c(b, shown ? ", " : " ");
        buf_add(b, o->props[i].key->s, o->props[i].key->len);
        buf_c(b, ": ");
        if (o->props[i].flags & P_ACCESSOR) buf_c(b, "[Getter]");
        else format_value(o->props[i].v, b, depth + 1);
        shown++;
    }
    buf_c(b, shown ? " }" : "}");
    return C_NORMAL;
}

static JsStr *symbol_description(JsStr *key, int *has);
static JsObj *make_ctor(const char *name, Native fn, int nargs, int magic, JsObj *proto);
static int group_by(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int typed_this(Value v);
static int typed_species(JsObj *o, double n, Value *out);
static JsObj *typed_new(int kind, int length);
static JsObj *iter_result(Value v, int done);
#include "js_builtin.c"
#include "js_string.c"
#include "js_array.c"
#include "js_typed.c"

/* ================================================================ Number, Boolean, Math */

NATIVE(number_ctor) {
    UNUSED;
    double d = 0;
    Value a = ARG(0);
    if (a.t == V_OBJ) TRY(to_primitive(a, 'n', &a));
    if (a.t == V_BIG) {
        Big b;
        big_load(a.u.s, &b);
        d = big_to_double(&b);
        big_free(&b);
    } else if (argc) {
        TRY(to_number(a, &d));
    }
    if (native_new_target) {
        JsObj *o = obj_new_raw(CL_NUMBER, NumberProto);
        o->this_val = v_num(d);
        *ret = v_obj(o);
    } else {
        *ret = v_num(d);
    }
    return C_NORMAL;
}

static int this_number(Value v, double *out) {
    if (v.t == V_NUM) {
        *out = v.u.n;
        return C_NORMAL;
    }
    if (v.t == V_OBJ && v.u.o->cls == CL_NUMBER) {
        *out = v.u.o->this_val.u.n;
        return C_NORMAL;
    }
    return throw_type("Number.prototype method called on a non-number", NULL, NULL);
}

NATIVE(number_to_string) {
    UNUSED;
    double d;
    TRY(this_number(this_v, &d));
    double radix;
    TRY(arg_int(args, argc, 0, 10, &radix));
    if (radix < 2 || radix > 36) return throw_error(RangeErrorProto, "toString() radix must be between 2 and 36");
    if (radix == 10 || !is_finite(d)) {
        *ret = v_str(number_str(d));
        return C_NORMAL;
    }
    int r = (int)radix, neg = d < 0;
    if (neg) d = -d;
    double ip = js_floor(d), fp = d - ip;
    char digits[1100];
    int n = 0;
    do {
        double q = js_floor(ip / r);
        int dig = (int)(ip - q * r);
        digits[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[dig];
        ip = q;
    } while (ip > 0 && n < 1080);
    Buf b = {0};
    if (neg) buf_ch(&b, '-');
    while (n) buf_ch(&b, digits[--n]);
    if (fp > 0) {
        buf_ch(&b, '.');
        for (int i = 0; i < 20 && fp > 0; i++) {
            fp *= r;
            int dig = (int)fp;
            buf_ch(&b, "0123456789abcdefghijklmnopqrstuvwxyz"[dig]);
            fp -= dig;
        }
    }
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* Decimal text with exactly `places` digits after the point. */
static void fixed_text(double d, int places, Buf *b) {
    if (d < 0) {
        buf_ch(b, '-');
        d = -d;
    }
    char digits[160];
    int n = number_scaled(d, places, 1, digits, (int)sizeof(digits)); /* (d < 1e21, places <= 100) */
    for (int i = n <= places ? n - places - 1 : 0; i < n; i++) {
        buf_ch(b, i < 0 ? '0' : digits[i]);
        if (n - 1 - i == places && places > 0) buf_ch(b, '.');
    }
}

/* 1.25e+7 from its figures */
static void exponent_text(double d, const char *digits, int n, int e, Buf *b) {
    char t[8];
    if (d < 0) buf_ch(b, '-');
    buf_ch(b, digits[0]);
    if (n > 1) buf_ch(b, '.'), buf_add(b, digits + 1, n - 1);
    buf_c(b, e < 0 ? "e-" : "e+");
    number_to_text(e < 0 ? -e : e, t);
    buf_c(b, t);
}

NATIVE(number_to_exponential) {
    UNUSED;
    double d, places;
    char digits[120] = "0";
    int n = 1, e = 0;
    TRY(this_number(this_v, &d));
    TRY(arg_int(args, argc, 0, 0, &places));
    if (!is_finite(d)) {
        *ret = v_str(number_str(d));
        return C_NORMAL;
    }
    if (places < 0 || places > 100) return throw_error(RangeErrorProto, "toExponential() argument must be between 0 and 100");
    if (ARG(0).t != V_UNDEF) n = (int)places + 1;
    if (d == 0) memset(digits, '0', (size_t)n);
    else if (ARG(0).t == V_UNDEF) e = number_shortest(js_fabs(d), digits, &n) - 1;
    else e = number_rounded(js_fabs(d), n, 1, digits) - 1;
    Buf b = {0};
    exponent_text(d, digits, n, e, &b);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(number_to_fixed) {
    UNUSED;
    double d, places;
    TRY(this_number(this_v, &d));
    TRY(arg_int(args, argc, 0, 0, &places));
    if (places < 0 || places > 100) return throw_error(RangeErrorProto, "toFixed() digits argument must be between 0 and 100");
    if (!is_finite(d) || js_fabs(d) >= 1e21) {
        *ret = v_str(number_str(d));
        return C_NORMAL;
    }
    Buf b = {0};
    fixed_text(d, (int)places, &b);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(number_to_precision) {
    UNUSED;
    double d, p;
    TRY(this_number(this_v, &d));
    if (ARG(0).t == V_UNDEF || !is_finite(d)) {
        *ret = v_str(number_str(d));
        return C_NORMAL;
    }
    TRY(arg_int(args, argc, 0, 1, &p));
    if (p < 1 || p > 100) return throw_error(RangeErrorProto, "toPrecision() argument must be between 1 and 100");
    if (d == 0) {
        Buf b = {0};
        fixed_text(0, (int)p - 1, &b);
        *ret = v_str(buf_done(&b));
        return C_NORMAL;
    }
    char digits[120];
    int e = number_rounded(js_fabs(d), (int)p, 1, digits) - 1;
    Buf b = {0};
    if (e >= -6 && e < p) fixed_text(d, (int)p - 1 - e, &b);
    else exponent_text(d, digits, (int)p, e, &b);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(number_to_locale) {
    UNUSED;
    double d;
    TRY(this_number(this_v, &d));
    if (!is_finite(d)) {
        *ret = v_str(number_str(d));
        return C_NORMAL;
    }
    /* thousands separated by commas, at most 3 decimals */
    Buf raw = {0};
    fixed_text(d, 3, &raw);
    int len = raw.len;
    while (len > 0 && raw.p[len - 1] == '0') len--;
    if (len > 0 && raw.p[len - 1] == '.') len--;
    int start = raw.p[0] == '-' ? 1 : 0, dot = start;
    while (dot < len && raw.p[dot] != '.') dot++;
    Buf b = {0};
    if (start) buf_ch(&b, '-');
    for (int i = start; i < dot; i++) {
        buf_ch(&b, raw.p[i]);
        int left = dot - i - 1;
        if (left > 0 && left % 3 == 0) buf_ch(&b, ',');
    }
    buf_add(&b, raw.p + dot, len - dot);
    free(raw.p);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(number_value_of) {
    UNUSED;
    double d;
    TRY(this_number(this_v, &d));
    *ret = v_num(d);
    return C_NORMAL;
}

/* magic: 0 isNaN(global), 1 isFinite(global), 2 Number.isNaN, 3 Number.isFinite, 4 isInteger, 5 isSafeInteger */
NATIVE(number_test) {
    UNUSED;
    Value v = ARG(0);
    int mode = self->magic & 0xFFFF;
    double d;
    if (mode >= 2 && v.t != V_NUM) {
        *ret = v_bool(0);
        return C_NORMAL;
    }
    TRY(to_number(v, &d));
    int r = 0;
    switch (mode) {
    case 0: case 2: r = is_nan(d); break;
    case 1: case 3: r = is_finite(d); break;
    case 4: r = is_finite(d) && d == js_trunc(d); break;
    case 5: r = is_finite(d) && d == js_trunc(d) && js_fabs(d) <= 9007199254740991.0; break;
    }
    *ret = v_bool(r);
    return C_NORMAL;
}

NATIVE(parse_float) {
    UNUSED;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    int used;
    double d = parse_number(s->s, s->len, &used, 1);
    /* parseFloat does not take hex */
    int i = 0;
    while (i < s->len && is_js_space((unsigned char)s->s[i])) i++;
    if (i + 1 < s->len && s->s[i] == '0' && (s->s[i + 1] == 'x' || s->s[i + 1] == 'X')) d = 0;
    *ret = v_num(d);
    return C_NORMAL;
}

NATIVE(parse_int) {
    UNUSED;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    double radix_d;
    TRY(arg_int(args, argc, 1, 0, &radix_d));
    int radix = (int)radix_d, i = 0, neg = 0;
    while (i < s->len && is_js_space((unsigned char)s->s[i])) i++;
    if (i < s->len && (s->s[i] == '-' || s->s[i] == '+')) neg = s->s[i++] == '-';
    if ((radix == 0 || radix == 16) && i + 1 < s->len && s->s[i] == '0' && (s->s[i + 1] == 'x' || s->s[i + 1] == 'X')) {
        radix = 16;
        i += 2;
    }
    if (radix == 0) radix = 10;
    if (radix < 2 || radix > 36) {
        *ret = v_num(js_nan());
        return C_NORMAL;
    }
    double v = 0;
    int digits = 0;
    for (; i < s->len; i++) {
        char c = s->s[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 99;
        if (d >= radix) break;
        v = v * radix + d;
        digits++;
    }
    *ret = v_num(digits ? (neg ? -v : v) : js_nan());
    return C_NORMAL;
}

NATIVE(boolean_ctor) {
    UNUSED;
    int b = to_boolean(ARG(0));
    if (native_new_target) {
        JsObj *o = obj_new_raw(CL_BOOLEAN, BooleanProto);
        o->this_val = v_bool(b);
        *ret = v_obj(o);
    } else {
        *ret = v_bool(b);
    }
    return C_NORMAL;
}

NATIVE(boolean_to_string) {
    UNUSED;
    int b = this_v.t == V_BOOL ? this_v.u.b : this_v.t == V_OBJ && this_v.u.o->cls == CL_BOOLEAN ? this_v.u.o->this_val.u.b : 0;
    *ret = (self->magic & 0xFFFF) ? v_bool(b) : v_str(b ? S_true : S_false);
    return C_NORMAL;
}

/* Math functions of one argument. */
NATIVE(math_1) {
    UNUSED;
    double x;
    TRY(arg_number(args, argc, 0, &x));
    double r;
    switch (self->magic & 0xFFFF) {
    case 0: r = __builtin_fabs(x); break;
    case 1: r = x == 0 ? x : js_floor(x); break;
    case 2: r = x == 0 ? x : x < 0 && x > -1 ? -0.0 : js_ceil(x); break;
    case 3: r = is_finite(x) && js_fabs(x) < 4503599627370496.0 && x != 0 ? js_floor(x) + (x - js_floor(x) >= 0.5) : x; if (r == 0 && (x < 0 || 1 / x < 0)) r = -0.0; break; /* round */
    case 4: r = x == 0 ? x : x < 0 && x > -1 ? -0.0 : js_trunc(x); break;
    case 5: r = x > 0 ? 1 : x < 0 ? -1 : x; break;
    case 6: r = x < 0 ? js_nan() : js_sqrt(x); break;
    case 7: r = cbrt(x); break;
    case 8: r = js_exp(x); break;
    case 9: r = js_log(x); break;
    case 10: r = x > 0 && is_finite(x) ? log2(x) : js_log(x); break;
    case 11: r = x > 0 && is_finite(x) ? log10(x) : js_log(x); break;
    case 12: r = js_sin(x); break;
    case 13: r = js_cos(x); break;
    case 14: r = js_tan(x); break;
    case 15: r = js_asin(x); break;
    case 16: r = js_acos(x); break;
    case 17: r = js_atan(x); break;
    case 18: r = (double)(float)x; break; /* fround */
    case 19: { /* clz32 */
        unsigned u = to_uint32(x);
        int n = 0;
        while (n < 32 && !(u & 0x80000000u)) u <<= 1, n++;
        r = n;
        break;
    }
    case 20: r = log1p(x); break;
    case 21: r = expm1(x); break;
    case 22: r = sinh(x); break;
    case 23: r = is_finite(x) ? cosh(x) : is_nan(x) ? x : js_inf(); break;
    case 24: r = tanh(x); break;
    case 25: r = asinh(x); break;
    case 26: r = acosh(x); break;
    case 27: r = atanh(x); break;
    default: r = js_nan();
    }
    *ret = v_num(r);
    return C_NORMAL;
}

/* magic: 0 min, 1 max, 2 pow, 3 atan2, 4 hypot, 5 imul */
NATIVE(math_n) {
    UNUSED;
    int mode = self->magic & 0xFFFF;
    if (mode <= 1) {
        double r = mode ? -js_inf() : js_inf();
        for (int i = 0; i < argc; i++) {
            double d;
            TRY(to_number(args[i], &d));
            if (is_nan(d) || is_nan(r)) r = js_nan(); /* (the others are asked all the same) */
            else if (mode ? d > r : d < r) r = d;
            else if (d == 0 && r == 0 && (mode ? 1 / r < 0 : 1 / d < 0)) r = d;
        }
        *ret = v_num(r);
        return C_NORMAL;
    }
    if (mode == 4) {
        double sum = 0;
        for (int i = 0; i < argc; i++) {
            double d;
            TRY(to_number(args[i], &d));
            sum = !is_finite(d) && !is_nan(d) ? js_inf() : sum > 1e308 ? sum : hypot(sum, d);
        }
        *ret = v_num(sum);
        return C_NORMAL;
    }
    double a, b;
    TRY(arg_number(args, argc, 0, &a));
    TRY(arg_number(args, argc, 1, &b));
    *ret = v_num(mode == 2 ? js_pow(a, b) : mode == 3 ? js_atan2(a, b) : (double)(int)((unsigned)to_int32(a) * (unsigned)to_int32(b)));
    return C_NORMAL;
}

NATIVE(math_random) {
    UNUSED;
    *ret = v_num(js_random());
    return C_NORMAL;
}

/* ================================================================ JSON */

typedef struct {
    const char *s;
    int pos, len, depth;
} JsonIn;

static void json_space(JsonIn *J) {
    while (J->pos < J->len && (J->s[J->pos] == ' ' || J->s[J->pos] == '\n' || J->s[J->pos] == '\r' || J->s[J->pos] == '\t')) J->pos++;
}

static int json_error(JsonIn *J) {
    char msg[80] = "Unexpected token in JSON at position ";
    char d[12];
    int k = 0, v = J->pos;
    do d[k++] = (char)('0' + v % 10);
    while (v /= 10);
    int m = (int)strlen(msg);
    while (k) msg[m++] = d[--k];
    msg[m] = 0;
    return throw_error(SyntaxErrorProto, msg);
}

static int json_value(JsonIn *J, Value *out);

static int json_string(JsonIn *J, JsStr **out) {
    J->pos++; /* " */
    Buf b = {0};
    while (J->pos < J->len && J->s[J->pos] != '"') {
        char c = J->s[J->pos++];
        if ((unsigned char)c < 0x20) {
            free(b.p);
            J->pos--;
            return json_error(J);
        }
        if (c == '\\' && J->pos < J->len) {
            char e = J->s[J->pos++];
            switch (e) {
            case 'n': buf_ch(&b, '\n'); break;
            case 't': buf_ch(&b, '\t'); break;
            case 'r': buf_ch(&b, '\r'); break;
            case 'b': buf_ch(&b, '\b'); break;
            case 'f': buf_ch(&b, '\f'); break;
            case 'u': {
                unsigned v = 0;
                for (int i = 0; i < 4; i++)
                    if (J->pos + i >= J->len || hex_digit(J->s[J->pos + i]) < 0 || hex_digit(J->s[J->pos + i]) > 15) {
                        free(b.p);
                        return json_error(J);
                    }
                for (int i = 0; i < 4 && J->pos < J->len; i++) v = v * 16 + (unsigned)(hex_digit(J->s[J->pos++]) & 15);
                if (v >= 0xD800 && v < 0xDC00 && J->pos + 5 < J->len && J->s[J->pos] == '\\' && J->s[J->pos + 1] == 'u') {
                    unsigned lo = 0;
                    for (int i = 0; i < 4; i++) lo = lo * 16 + (unsigned)(hex_digit(J->s[J->pos + 2 + i]) & 15);
                    if (lo >= 0xDC00 && lo < 0xE000) {
                        v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                        J->pos += 6;
                    }
                }
                put_utf8(&b, v);
                break;
            }
            case '"': case '\\': case '/': buf_ch(&b, e); break;
            default:
                free(b.p);
                J->pos--;
                return json_error(J);
            }
        } else {
            buf_ch(&b, c);
        }
    }
    if (J->pos >= J->len) {
        free(b.p);
        return json_error(J);
    }
    J->pos++;
    *out = buf_done(&b);
    return C_NORMAL;
}

static int json_value(JsonIn *J, Value *out) {
    json_space(J);
    if (J->pos >= J->len) return json_error(J);
    if (++J->depth > 5000 || js_stack_base - (char *)&J > js_stack_room) return throw_error(RangeErrorProto, "JSON is nested too deeply");
    char c = J->s[J->pos];
    int r = C_NORMAL;
    if (c == '{') {
        J->pos++;
        JsObj *o = new_object();
        json_space(J);
        if (J->pos < J->len && J->s[J->pos] == '}') {
            J->pos++;
        } else {
            for (;;) {
                json_space(J);
                if (J->pos >= J->len || J->s[J->pos] != '"') return json_error(J);
                JsStr *key;
                TRY(json_string(J, &key));
                json_space(J);
                if (J->pos >= J->len || J->s[J->pos] != ':') return json_error(J);
                J->pos++;
                Value v;
                TRY(json_value(J, &v));
                JsStr *k = interned(key);
                if (k == intern_c("__proto__")) prop_set_raw(o, k, v, 0);
                else TRY(put_value(v_obj(o), k, v));
                json_space(J);
                if (J->pos < J->len && J->s[J->pos] == ',') {
                    J->pos++;
                    continue;
                }
                if (J->pos < J->len && J->s[J->pos] == '}') {
                    J->pos++;
                    break;
                }
                return json_error(J);
            }
        }
        *out = v_obj(o);
    } else if (c == '[') {
        J->pos++;
        JsObj *a = new_array(0);
        json_space(J);
        if (J->pos < J->len && J->s[J->pos] == ']') {
            J->pos++;
        } else {
            for (;;) {
                Value v;
                TRY(json_value(J, &v));
                arr_push(a, v);
                json_space(J);
                if (J->pos < J->len && J->s[J->pos] == ',') {
                    J->pos++;
                    continue;
                }
                if (J->pos < J->len && J->s[J->pos] == ']') {
                    J->pos++;
                    break;
                }
                return json_error(J);
            }
        }
        *out = v_obj(a);
    } else if (c == '"') {
        JsStr *s;
        TRY(json_string(J, &s));
        *out = v_str(s);
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        /* (no 0 in front, a figure on both sides of the point, no hex) */
        int at = J->pos + (c == '-'), used;
        const char *s = J->s;
#define FIGURE(k) ((k) < J->len && s[k] >= '0' && s[k] <= '9')
        if (!FIGURE(at) || (s[at] == '0' && FIGURE(at + 1))) return json_error(J);
        while (FIGURE(at)) at++;
        if (at < J->len && s[at] == '.') {
            if (!FIGURE(at + 1)) return json_error(J);
            for (at++; FIGURE(at);) at++;
        }
        if (at < J->len && (s[at] | 32) == 'e') {
            at++;
            if (at < J->len && (s[at] == '+' || s[at] == '-')) at++;
            if (!FIGURE(at)) return json_error(J);
            while (FIGURE(at)) at++;
        }
#undef FIGURE
        double d = number_from_text(s + J->pos, at - J->pos, &used);
        J->pos = at;
        *out = v_num(d);
    } else if (J->pos + 4 <= J->len && memcmp(J->s + J->pos, "true", 4) == 0) {
        J->pos += 4;
        *out = v_bool(1);
    } else if (J->pos + 5 <= J->len && memcmp(J->s + J->pos, "false", 5) == 0) {
        J->pos += 5;
        *out = v_bool(0);
    } else if (J->pos + 4 <= J->len && memcmp(J->s + J->pos, "null", 4) == 0) {
        J->pos += 4;
        *out = v_null();
    } else {
        r = json_error(J);
    }
    J->depth--;
    return r;
}

static int length_of(Value o, double *out);
static int is_array(Value v, int *yes);

/* JSON.parse(text, reviver): everything goes through it, the inner ones first */
static int json_revive(JsObj *reviver, Value holder, JsStr *key, Value *out) {
    Value v;
    int list;
    TRY(check_limits());
    if (js_stack_base - (char *)&v > js_stack_room) return throw_error(RangeErrorProto, "JSON is nested too deeply");
    TRY(get_value(holder, key, &v));
    TRY(is_array(v, &list));
    if (v.t == V_OBJ) {
        JsObj *keys = new_array(0);
        double len = 0;
        if (list) TRY(length_of(v, &len));
        else {
            TRY(enumerable_names(v.u.o, keys, 1));
            len = keys->alen;
        }
        for (double i = 0; i < len; i++) {
            JsStr *k;
            Value item;
            int ok;
            TRY(to_key(list ? v_num(i) : keys->arr[(int)i], &k));
            TRY(json_revive(reviver, v, k, &item));
            Desc d = {.has = D_ALL_DATA, .v = item};
            TRY(item.t == V_UNDEF ? delete_own(v.u.o, k, &ok) : define_own(v.u.o, k, &d, &ok));
        }
    }
    Value args[2] = {v_str(key), v};
    return call_function(reviver, holder, args, 2, out);
}

NATIVE(json_parse) {
    UNUSED;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    JsonIn J = {s->s, 0, s->len, 0};
    TRY(json_value(&J, ret));
    json_space(&J);
    if (J.pos < J.len) return json_error(&J);
    if (is_callable(ARG(1))) {
        JsObj *holder = new_object();
        prop_set_raw(holder, S_empty, *ret, 0);
        return json_revive(ARG(1).u.o, v_obj(holder), S_empty, ret);
    }
    return C_NORMAL;
}

static void json_quote(Buf *b, const JsStr *s) {
    buf_ch(b, '"');
    for (int i = 0; i < s->len; i++) {
        unsigned char c = (unsigned char)s->s[i];
        switch (c) {
        case '"': buf_c(b, "\\\""); break;
        case '\\': buf_c(b, "\\\\"); break;
        case '\n': buf_c(b, "\\n"); break;
        case '\r': buf_c(b, "\\r"); break;
        case '\t': buf_c(b, "\\t"); break;
        case '\b': buf_c(b, "\\b"); break;
        case '\f': buf_c(b, "\\f"); break;
        default:
            if (c < 0x20) {
                char t[8] = "\\u00";
                t[4] = "0123456789abcdef"[c >> 4];
                t[5] = "0123456789abcdef"[c & 15];
                t[6] = 0;
                buf_c(b, t);
            } else if (c == 0xED && i + 2 < s->len && (unsigned char)s->s[i + 1] >= 0xA0) { /* half a pair */
                unsigned u = 0xD000u | ((unsigned)s->s[i + 1] & 0x3F) << 6 | ((unsigned)s->s[i + 2] & 0x3F);
                buf_c(b, "\\u");
                for (int k = 12; k >= 0; k -= 4) buf_ch(b, "0123456789abcdef"[u >> k & 15]);
                i += 2;
            } else {
                buf_ch(b, (char)c);
            }
        }
    }
    buf_ch(b, '"');
}

typedef struct {
    Buf out;
    JsStr *indent;
    Value replacer;
    JsObj *keys;   /* a list of the only names wanted */
    struct JsonOpen { JsObj *o; struct JsonOpen *out; } *open; /* what is being written */
    int depth;
} JsonOut;

static void json_newline(JsonOut *J) {
    if (!J->indent || !J->indent->len) return;
    buf_ch(&J->out, '\n');
    for (int i = 0; i < J->depth; i++) buf_add(&J->out, J->indent->s, J->indent->len);
}

/* Write a value; *skip set for undefined / functions (left out of objects). */
static int json_write(JsonOut *J, Value holder, JsStr *key, Value v, int *skip) {
    *skip = 0;
    TRY(check_limits());
    if (v.t == V_OBJ || v.t == V_BIG) {
        Value to_json;
        TRY(get_value(v, S_toJSON, &to_json));
        if (is_callable(to_json)) {
            Value k = v_str(key);
            TRY(call_function(to_json.u.o, v, &k, 1, &v));
        }
    }
    if (is_callable(J->replacer)) {
        Value cb[2] = {v_str(key), v};
        TRY(call_function(J->replacer.u.o, holder, cb, 2, &v));
    }
    if (v.t == V_OBJ && (v.u.o->cls == CL_NUMBER || v.u.o->cls == CL_STRING || v.u.o->cls == CL_BOOLEAN)) {
        if (v.u.o->cls == CL_NUMBER) {
            double d;
            TRY(to_number(v, &d));
            v = v_num(d);
        } else if (v.u.o->cls == CL_STRING) {
            JsStr *t;
            TRY(to_string(v, &t));
            v = v_str(t);
        } else v = v.u.o->this_val;
    }
    if (v.t == V_OBJ && v.u.o->cls == CL_OBJECT && v.u.o->this_val.t == V_BIG) v = v.u.o->this_val;
    switch (v.t) {
    case V_UNDEF: case V_SYM: *skip = 1; return C_NORMAL;
    case V_NULL: buf_c(&J->out, "null"); return C_NORMAL;
    case V_BOOL: buf_c(&J->out, v.u.b ? "true" : "false"); return C_NORMAL;
    case V_NUM: {
        if (!is_finite(v.u.n)) buf_c(&J->out, "null");
        else {
            char t[40];
            number_to_text(v.u.n, t);
            buf_c(&J->out, t);
        }
        return C_NORMAL;
    }
    case V_STR: json_quote(&J->out, v.u.s); return C_NORMAL;
    case V_BIG: return throw_type("Do not know how to serialize a BigInt", NULL, NULL);
    }
    JsObj *o = v.u.o;
    if (is_callable(v)) {
        *skip = 1;
        return C_NORMAL;
    }
    for (struct JsonOpen *p = J->open; p; p = p->out)
        if (p->o == o) return throw_type("Converting circular structure to JSON", NULL, NULL);
    if (js_stack_base - (char *)&o > js_stack_room) return throw_error(RangeErrorProto, "JSON.stringify: too deeply nested");
    struct JsonOpen here = {o, J->open};
    int list;
    TRY(is_array(v, &list));
    J->open = &here;
    J->depth++;
    if (list) {
        double len;
        TRY(length_of(v, &len));
        buf_ch(&J->out, '[');
        for (double i = 0; i < len; i++) {
            Value item;
            TRY(get_index(v, v_num(i), &item));
            if (i) buf_ch(&J->out, ',');
            json_newline(J);
            int s;
            TRY(json_write(J, v, number_str(i), item, &s));
            if (s) buf_c(&J->out, "null");
        }
        J->depth--;
        J->open = here.out;
        if (len) json_newline(J);
        buf_ch(&J->out, ']');
        return C_NORMAL;
    }
    buf_ch(&J->out, '{');
    JsObj *keys = J->keys;
    if (!keys) TRY(enumerable_names(o, keys = new_array(0), 1));
    int written = 0;
    for (int i = 0; i < keys->alen; i++) {
        JsStr *k;
        TRY(to_key(keys->arr[i], &k));
        Value item;
        TRY(get_value(v, k, &item));
        int mark = J->out.len, s;
        if (written) buf_ch(&J->out, ',');
        json_newline(J);
        json_quote(&J->out, k);
        buf_ch(&J->out, ':');
        if (J->indent && J->indent->len) buf_ch(&J->out, ' ');
        TRY(json_write(J, v, k, item, &s));
        if (s) {
            J->out.len = mark; /* leave it out */
            if (J->out.p) J->out.p[mark] = 0;
        } else {
            written++;
        }
    }
    J->depth--;
    J->open = here.out;
    if (written) json_newline(J);
    buf_ch(&J->out, '}');
    return C_NORMAL;
}

NATIVE(json_stringify) {
    UNUSED;
    JsonOut J;
    memset(&J, 0, sizeof(J));
    J.replacer = ARG(1);
    Value space = ARG(2);
    int list = 0;
    if (J.replacer.t == V_OBJ && !is_callable(J.replacer)) TRY(is_array(J.replacer, &list));
    if (list) { /* only these names, each once */
        double len;
        TRY(length_of(J.replacer, &len));
        J.keys = new_array(0);
        for (double i = 0; i < len; i++) {
            Value item;
            TRY(get_index(J.replacer, v_num(i), &item));
            if (item.t != V_STR && item.t != V_NUM && !(item.t == V_OBJ && (item.u.o->cls == CL_STRING || item.u.o->cls == CL_NUMBER))) continue;
            JsStr *name;
            TRY(to_string(item, &name));
            name = interned(name);
            int k = 0;
            while (k < J.keys->alen && J.keys->arr[k].u.s != name) k++;
            if (k == J.keys->alen) arr_push(J.keys, v_str(name));
        }
    }
    if (space.t == V_OBJ && space.u.o->cls == CL_NUMBER) {
        double d;
        TRY(to_number(space, &d));
        space = v_num(d);
    } else if (space.t == V_OBJ && space.u.o->cls == CL_STRING) {
        JsStr *t;
        TRY(to_string(space, &t));
        space = v_str(t);
    }
    if (space.t == V_NUM) {
        int n = space.u.n > 10 ? 10 : space.u.n >= 1 ? (int)space.u.n : 0;
        char sp[11] = "          ";
        sp[n < 0 ? 0 : n] = 0;
        J.indent = intern_c(sp);
    } else if (space.t == V_STR) {
        J.indent = str_sub(space.u.s, 0, str_units(space.u.s) < 10 ? str_units(space.u.s) : 10);
    }
    JsObj *holder = new_object();
    int skip;
    int r = json_write(&J, v_obj(holder), S_empty, ARG(0), &skip);
    if (r != C_NORMAL) {
        free(J.out.p);
        return r;
    }
    if (skip) {
        free(J.out.p);
        *ret = v_undef();
        return C_NORMAL;
    }
    *ret = v_str(buf_done(&J.out));
    return C_NORMAL;
}

/* ================================================================ Date */

/* Milliseconds since 1970. The hardware clock only counts whole seconds,
   and it and the uptime counter are not in step: the date is read once,
   and from then on time goes forward with the uptime (never backwards). */
static double now_ms(void) {
    static double base;
    if (!base) base = (double)time_now() * 1000.0 - (double)uptime_ms();
    return base + (double)uptime_ms();
}

static double days_from_civil(double y, double m, double d) {
    /* m: 1..12 */
    y -= m <= 2;
    double era = js_floor(y / 400);
    double yoe = y - era * 400;
    double mp = m > 2 ? m - 3 : m + 9;
    double doy = js_floor((153 * mp + 2) / 5) + d - 1;
    double doe = yoe * 365 + js_floor(yoe / 4) - js_floor(yoe / 100) + doy;
    return era * 146097 + doe - 719468;
}

static double make_time(double y, double mon, double d, double h, double mi, double s, double ms) {
    /* mon: 0..11, may overflow */
    y += js_floor(mon / 12);
    mon = mon - js_floor(mon / 12) * 12;
    double days = days_from_civil(y, mon + 1, 1) + d - 1;
    return days * 86400000.0 + h * 3600000.0 + mi * 60000.0 + s * 1000.0 + ms;
}

typedef struct {
    double year, month, day, hours, minutes, seconds, ms, weekday;
} DateParts;

static DateParts date_parts(double t) {
    DateParts p;
    double days = js_floor(t / 86400000.0);
    double rem = t - days * 86400000.0;
    double z = days + 719468, era = js_floor(z / 146097), doe = z - era * 146097;
    double yoe = js_floor((doe - js_floor(doe / 1460) + js_floor(doe / 36524) - js_floor(doe / 146096)) / 365);
    double y = yoe + era * 400, doy = doe - (365 * yoe + js_floor(yoe / 4) - js_floor(yoe / 100));
    double mp = js_floor((5 * doy + 2) / 153);
    p.day = doy - js_floor((153 * mp + 2) / 5) + 1;
    p.month = mp < 10 ? mp + 2 : mp - 10; /* 0-based */
    p.year = y + (p.month <= 1);
    p.hours = js_floor(rem / 3600000.0);
    p.minutes = js_floor(js_fmod(rem, 3600000.0) / 60000.0);
    p.seconds = js_floor(js_fmod(rem, 60000.0) / 1000.0);
    p.ms = js_fmod(rem, 1000.0);
    p.weekday = js_fmod(days + 4, 7);
    if (p.weekday < 0) p.weekday += 7;
    return p;
}

/* "2024-03-05", "2024-03-05T10:20:30.123Z", and a few others. NaN if not understood. */
static double parse_date(const JsStr *s) {
    int v[7] = {0, 1, 1, 0, 0, 0, 0}, k = 0, i = 0;
    int neg_year = 0;
    if (s->len && s->s[0] == '-') {
        neg_year = 1;
        i++;
    }
    while (i < s->len && k < 7) {
        if (s->s[i] >= '0' && s->s[i] <= '9') {
            int n = 0, digits = 0;
            while (i < s->len && s->s[i] >= '0' && s->s[i] <= '9') {
                n = n * 10 + (s->s[i++] - '0');
                digits++;
            }
            if (k == 6) {
                while (digits < 3) n *= 10, digits++;
                while (digits > 3) n /= 10, digits--;
            }
            v[k++] = n;
            if (i < s->len && (s->s[i] == '-' || s->s[i] == ':' || s->s[i] == 'T' || s->s[i] == '.' || s->s[i] == ' ' || s->s[i] == '/')) i++;
            else break;
        } else {
            break;
        }
    }
    if (k < 1 || v[0] < 100) {
        /* "Mar 5 2024" style: month names */
        static const char *months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
        for (int m = 0; m < 12; m++) {
            for (int j = 0; j + 3 <= s->len; j++) {
                if (strncasecmp(s->s + j, months[m], 3) == 0) {
                    int nums[4] = {0, 0, 0, 0}, nn = 0;
                    for (int q = 0; q < s->len && nn < 4; q++) {
                        if (s->s[q] >= '0' && s->s[q] <= '9') {
                            int n = 0;
                            while (q < s->len && s->s[q] >= '0' && s->s[q] <= '9') n = n * 10 + (s->s[q++] - '0');
                            nums[nn++] = n;
                        }
                    }
                    if (nn >= 2) {
                        int day = nums[0] > 31 ? nums[1] : nums[0], year = nums[0] > 31 ? nums[0] : nums[1];
                        return make_time(year, m, day, 0, 0, 0, 0);
                    }
                }
            }
        }
        return js_nan();
    }
    double year = neg_year ? -v[0] : v[0];
    return make_time(year, v[1] - 1, v[2], v[3], v[4], v[5], v[6]);
}

NATIVE(date_ctor) {
    UNUSED;
    if (!native_new_target) { /* Date() as a function: a string */
        DateParts p = date_parts(now_ms());
        (void)p;
        JsObj *d = obj_new_raw(CL_DATE, DateProto);
        d->this_val = v_num(now_ms());
        Value s;
        TRY(get_value(v_obj(d), S_toString, &s));
        return call_function(s.u.o, v_obj(d), NULL, 0, ret);
    }
    double t;
    if (argc == 0) {
        t = now_ms();
    } else if (argc == 1) {
        Value a = args[0];
        if (a.t == V_OBJ && a.u.o->cls == CL_DATE) t = a.u.o->this_val.u.n;
        else if (a.t == V_STR) t = parse_date(a.u.s);
        else TRY(to_number(a, &t));
    } else {
        double f[7] = {0, 0, 1, 0, 0, 0, 0};
        for (int i = 0; i < argc && i < 7; i++) TRY(to_number(args[i], &f[i]));
        if (f[0] >= 0 && f[0] <= 99) f[0] += 1900;
        t = make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6]);
    }
    if (is_finite(t)) t = js_trunc(t);
    JsObj *d = obj_new_raw(CL_DATE, DateProto);
    d->this_val = v_num(is_finite(t) && js_fabs(t) <= 8.64e15 ? t : js_nan());
    *ret = v_obj(d);
    return C_NORMAL;
}

NATIVE(date_now) {
    UNUSED;
    *ret = v_num(js_floor(now_ms()));
    return C_NORMAL;
}

NATIVE(date_parse) {
    UNUSED;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    *ret = v_num(parse_date(s));
    return C_NORMAL;
}

NATIVE(date_utc) {
    UNUSED;
    double f[7] = {0, 0, 1, 0, 0, 0, 0};
    for (int i = 0; i < argc && i < 7; i++) TRY(to_number(args[i], &f[i]));
    *ret = v_num(make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6]));
    return C_NORMAL;
}

static int this_date(Value v, double *t) {
    if (v.t != V_OBJ || v.u.o->cls != CL_DATE) return throw_type("this is not a Date object.", NULL, NULL);
    *t = v.u.o->this_val.u.n;
    return C_NORMAL;
}

/* magic: 0 time, 1 year, 2 month, 3 date, 4 day, 5 hours, 6 minutes, 7 seconds, 8 ms, 9 tz offset */
NATIVE(date_get) {
    UNUSED;
    double t;
    TRY(this_date(this_v, &t));
    int mode = self->magic & 0xFFFF;
    if (mode == 9) {
        *ret = v_num(0);
        return C_NORMAL;
    }
    if (is_nan(t) || mode == 0) {
        *ret = v_num(t);
        return C_NORMAL;
    }
    DateParts p = date_parts(t);
    double r[] = {t, p.year, p.month, p.day, p.weekday, p.hours, p.minutes, p.seconds, p.ms};
    *ret = v_num(r[mode]);
    return C_NORMAL;
}

/* magic: 0 setTime, 1 setFullYear, 2 setMonth, 3 setDate, 5 setHours, 6 setMinutes, 7 setSeconds, 8 setMilliseconds */
NATIVE(date_set) {
    UNUSED;
    double t;
    TRY(this_date(this_v, &t));
    int mode = self->magic & 0xFFFF;
    double v;
    TRY(arg_number(args, argc, 0, &v));
    if (mode == 0) {
        t = v;
    } else {
        DateParts p = date_parts(is_nan(t) ? 0 : t);
        double f[9] = {0, p.year, p.month, p.day, 0, p.hours, p.minutes, p.seconds, p.ms};
        f[mode] = v;
        /* extra arguments: setHours(h, m, s, ms), setFullYear(y, m, d)... */
        for (int i = 1; i < argc && mode + i <= 8; i++) {
            int slot = mode + i == 4 ? 5 : mode + i;
            if (mode == 3) break;
            TRY(to_number(args[i], &f[slot]));
        }
        t = make_time(f[1], f[2], f[3], f[5], f[6], f[7], f[8]);
    }
    this_v.u.o->this_val = v_num(t);
    *ret = v_num(t);
    return C_NORMAL;
}

static void two(Buf *b, double v) {
    int n = (int)v;
    buf_ch(b, (char)('0' + n / 10 % 10));
    buf_ch(b, (char)('0' + n % 10));
}

/* magic: 0 toISOString, 1 toString, 2 toDateString, 3 toTimeString, 4 toLocaleDateString, 5 toLocaleTimeString, 6 toLocaleString, 7 toUTCString */
NATIVE(date_format) {
    UNUSED;
    double t;
    TRY(this_date(this_v, &t));
    int mode = self->magic & 0xFFFF;
    if (is_nan(t)) {
        if (mode == 0) return throw_error(RangeErrorProto, "Invalid time value");
        *ret = v_str(intern_c("Invalid Date"));
        return C_NORMAL;
    }
    DateParts p = date_parts(t);
    static const char *days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    Buf b = {0};
    char year[16];
    number_to_text(p.year, year);
    if (mode == 0) {
        buf_c(&b, year);
        buf_ch(&b, '-');
        two(&b, p.month + 1);
        buf_ch(&b, '-');
        two(&b, p.day);
        buf_ch(&b, 'T');
        two(&b, p.hours);
        buf_ch(&b, ':');
        two(&b, p.minutes);
        buf_ch(&b, ':');
        two(&b, p.seconds);
        buf_ch(&b, '.');
        buf_ch(&b, (char)('0' + (int)p.ms / 100));
        two(&b, js_fmod(p.ms, 100));
        buf_ch(&b, 'Z');
    } else if (mode == 4 || mode == 5 || mode == 6) {
        if (mode != 5) {
            char t2[8];
            number_to_text(p.month + 1, t2);
            buf_c(&b, t2);
            buf_ch(&b, '/');
            number_to_text(p.day, t2);
            buf_c(&b, t2);
            buf_ch(&b, '/');
            buf_c(&b, year);
        }
        if (mode == 6) buf_c(&b, ", ");
        if (mode != 4) {
            int h = (int)p.hours % 12;
            char t2[8];
            number_to_text(h ? h : 12, t2);
            buf_c(&b, t2);
            buf_ch(&b, ':');
            two(&b, p.minutes);
            buf_ch(&b, ':');
            two(&b, p.seconds);
            buf_c(&b, p.hours < 12 ? " AM" : " PM");
        }
    } else if (mode == 7) {
        buf_c(&b, days[(int)p.weekday]);
        buf_c(&b, ", ");
        two(&b, p.day);
        buf_ch(&b, ' ');
        buf_c(&b, months[(int)p.month]);
        buf_ch(&b, ' ');
        buf_c(&b, year);
        buf_ch(&b, ' ');
        two(&b, p.hours);
        buf_ch(&b, ':');
        two(&b, p.minutes);
        buf_ch(&b, ':');
        two(&b, p.seconds);
        buf_c(&b, " GMT");
    } else {
        if (mode != 3) {
            buf_c(&b, days[(int)p.weekday]);
            buf_ch(&b, ' ');
            buf_c(&b, months[(int)p.month]);
            buf_ch(&b, ' ');
            two(&b, p.day);
            buf_ch(&b, ' ');
            buf_c(&b, year);
        }
        if (mode == 1) buf_ch(&b, ' ');
        if (mode != 2) {
            two(&b, p.hours);
            buf_ch(&b, ':');
            two(&b, p.minutes);
            buf_ch(&b, ':');
            two(&b, p.seconds);
            buf_c(&b, " GMT+0000 (Coordinated Universal Time)");
        }
    }
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* ================================================================ Promise */

/* A promise: magic 0 pending, 1 fulfilled, 2 rejected; this_val its value;
   target: an array of reactions [onFulfilled, onRejected, child]. */
static JsObj *microtasks; /* an array of jobs: [kind, a, b, c] */

static void queue_job(int kind, Value a, Value b, Value c) {
    JsObj *job = new_array(4);
    arr_push(job, v_num(kind));
    arr_push(job, a);
    arr_push(job, b);
    arr_push(job, c);
    arr_push(microtasks, v_obj(job));
}

static JsObj *promise_new(void) {
    JsObj *p = obj_new_raw(CL_PROMISE, PromiseProto);
    p->target = new_array(0);
    return p;
}

/* Promises rejected with nothing listening (yet): reported once the jobs
   are done, unless someone listens by then (p->fn_kind: listened to). */
static JsObj *rejected;

static void promise_settle(JsObj *p, int state, Value v) {
    if (p->magic) return;
    p->magic = state;
    p->this_val = v;
    if (state == 2 && !p->fn_kind && rejected && rejected->alen < 1000) arr_push(rejected, v_obj(p));
    JsObj *reactions = p->target;
    for (int i = 0; reactions && i < reactions->alen; i++) {
        JsObj *r = reactions->arr[i].u.o;
        Value h = r->arr[state == 1 ? 0 : 1];
        if (is_callable(h)) queue_job(1, h, v, r->arr[2]);
        else queue_job(3, v_num(state), v, r->arr[2]); /* no handler: the outcome passes on */
    }
    p->target = NULL;
}

static JsObj *make_resolver(JsObj *p, int reject);

/* Resolve p with v: adopting v's state if it is a promise (or thenable). */
static void promise_resolve(JsObj *p, Value v) {
    if (p->magic) return;
    if (v.t == V_OBJ && v.u.o == p) {
        promise_settle(p, 2, v_obj(make_error(TypeErrorProto, "Chaining cycle detected for promise")));
        return;
    }
    if (v.t == V_OBJ) {
        Value then;
        if (get_value(v, S_then, &then) != C_NORMAL) {
            Value e = js_exception;
            js_exception = v_undef();
            promise_settle(p, 2, e);
            return;
        }
        if (is_callable(then)) {
            queue_job(2, then, v, v_obj(p)); /* call then(resolve, reject) later */
            return;
        }
    }
    promise_settle(p, 1, v);
}

NATIVE(resolver_call) {
    UNUSED;
    JsObj *p = self->target;
    JsObj *shared = self->home; /* an "already resolved" flag shared by the pair */
    if (shared && shared->magic) {
        *ret = v_undef();
        return C_NORMAL;
    }
    if (shared) shared->magic = 1;
    if ((self->magic & 0xFFFF) == 1) promise_settle(p, 2, ARG(0));
    else promise_resolve(p, ARG(0));
    *ret = v_undef();
    return C_NORMAL;
}

static JsObj *make_resolver(JsObj *p, int reject) {
    JsObj *f = make_native(NULL, resolver_call, 1, reject);
    f->target = p;
    return f;
}

static void make_resolver_pair(JsObj *p, JsObj **res, JsObj **rej) {
    JsObj *flag = new_object();
    *res = make_resolver(p, 0);
    *rej = make_resolver(p, 1);
    (*res)->home = flag;
    (*rej)->home = flag;
}

/* Run the queued promise jobs (after every script, event and timer). */
static void mutation_deliver(void); /* (js_elements.c) */

static void window_error(Value e, JsObj *promise); /* (js_dom.c) */

static void run_microtasks(void) {
    /* only with no script running (a script that ran inside another one
       leaves them for when the outer one is done, as browsers do) */
    if (js_run_depth > 0) return;
    for (int guard = 0; microtasks && microtasks->alen && guard < 100000; guard++) {
        Value jv = microtasks->arr[0];
        memmove(microtasks->arr, microtasks->arr + 1, sizeof(Value) * (size_t)(microtasks->alen - 1));
        microtasks->alen--;
        JsObj *job = jv.u.o;
        int kind = (int)job->arr[0].u.n;
        Value a = job->arr[1], b = job->arr[2], c = job->arr[3];
        char here;
        js_set_stack_base(&here);
        JsRun run;
        js_run_begin(&run, SCRIPT_MS);
        if (kind == 1) { /* a reaction: handler a, value b, child promise c (state in the reaction) */
            JsObj *child = c.t == V_OBJ ? c.u.o : NULL;
            Value r;
            int code;
            if (is_callable(a)) {
                code = call_function(a.u.o, v_undef(), &b, 1, &r);
                if (code == C_THROW) {
                    r = js_exception;
                    js_exception = v_undef();
                    if (js_abort) {
                        js_report("a promise handler ran too long and was stopped");
                        js_abort = 0;
                    }
                }
                if (child) {
                    if (code == C_THROW) promise_settle(child, 2, r);
                    else promise_resolve(child, r);
                }
            }
        } else if (kind == 3) { /* a pass-through: settle child c with state a, value b */
            JsObj *child = c.u.o;
            if ((int)a.u.n == 1) promise_resolve(child, b);
            else promise_settle(child, 2, b);
        } else if (kind == 2) { /* thenable: call a (then) on b with resolvers for c */
            JsObj *res, *rej;
            make_resolver_pair(c.u.o, &res, &rej);
            Value cb[2] = {v_obj(res), v_obj(rej)}, r;
            if (call_function(a.u.o, b, cb, 2, &r) == C_THROW) {
                Value e = js_exception;
                js_exception = v_undef();
                Value ignored;
                call_function(rej, v_undef(), &e, 1, &ignored);
            }
        } else if (kind == 5) { /* MutationObserver */
            mutation_deliver();
        } else if (kind == 4) { /* queueMicrotask(fn) */
            if (js_call_toplevel(a, v_undef(), NULL, 0, NULL) != 0) {
            }
        }
        js_run_end(&run);
    }
    if (!rejected || !rejected->alen) return;
    JsObj *list = rejected;
    rejected = new_array(0);
    for (int i = 0; i < list->alen; i++)
        if (!list->arr[i].u.o->fn_kind) window_error(list->arr[i].u.o->this_val, list->arr[i].u.o);
    if (microtasks->alen) run_microtasks();
}

NATIVE(promise_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Promise constructor cannot be invoked without 'new'", NULL, NULL);
    Value exec_fn = ARG(0);
    if (!is_callable(exec_fn)) return throw_type("Promise resolver is not a function", NULL, NULL);
    JsObj *p = promise_new();
    JsObj *res, *rej;
    make_resolver_pair(p, &res, &rej);
    Value cb[2] = {v_obj(res), v_obj(rej)}, r;
    if (call_function(exec_fn.u.o, v_undef(), cb, 2, &r) == C_THROW) {
        if (js_abort) return C_THROW;
        Value e = js_exception;
        js_exception = v_undef();
        Value ignored;
        TRY(call_function(rej, v_undef(), &e, 1, &ignored));
    }
    *ret = v_obj(p);
    return C_NORMAL;
}

/* p.then(onFulfilled, onRejected) */
static JsObj *promise_then(JsObj *p, Value on_ful, Value on_rej) {
    p->fn_kind = 1;
    JsObj *child = promise_new();
    /* without a handler, the outcome passes through: use pass-through jobs */
    if (p->magic == 0) {
        JsObj *r = new_array(4);
        arr_push(r, on_ful);
        arr_push(r, on_rej);
        arr_push(r, v_obj(child));
        arr_push(r, v_num(0));
        if (!is_callable(on_ful) || !is_callable(on_rej)) {
            /* store pass-through markers: handled when settled */
            if (!is_callable(on_ful)) r->arr[0] = v_null();
            if (!is_callable(on_rej)) r->arr[1] = v_null();
        }
        if (p->target) arr_push(p->target, v_obj(r));
    } else {
        Value h = p->magic == 1 ? on_ful : on_rej;
        if (is_callable(h)) queue_job(1, h, p->this_val, v_obj(child));
        else queue_job(3, v_num(p->magic), p->this_val, v_obj(child));
    }
    return child;
}

NATIVE(promise_then_native) {
    UNUSED;
    if (this_v.t != V_OBJ || this_v.u.o->cls != CL_PROMISE) return throw_type("Method Promise.prototype.then called on incompatible receiver", NULL, NULL);
    int mode = self->magic & 0xFFFF; /* 0 then, 1 catch, 2 finally */
    Value f = mode == 0 ? ARG(0) : v_undef(), r = mode == 0 ? ARG(1) : ARG(0);
    if (mode == 2) {
        /* finally(fn): fn runs either way, and the outcome passes through */
        Value fn = ARG(0);
        JsObj *p = this_v.u.o;
        if (is_callable(fn)) promise_then(p, fn, fn);
        *ret = v_obj(promise_then(p, v_undef(), v_undef()));
        return C_NORMAL;
    }
    *ret = v_obj(promise_then(this_v.u.o, f, r));
    return C_NORMAL;
}

/* magic: 0 resolve, 1 reject */
NATIVE(promise_static_resolve) {
    UNUSED;
    Value v = ARG(0);
    if ((self->magic & 0xFFFF) == 0 && v.t == V_OBJ && v.u.o->cls == CL_PROMISE) {
        *ret = v;
        return C_NORMAL;
    }
    JsObj *p = promise_new();
    if (self->magic & 0xFFFF) promise_settle(p, 2, v);
    else promise_resolve(p, v);
    *ret = v_obj(p);
    return C_NORMAL;
}

/* Promise.all / allSettled / race / any: magic 0 all, 1 allSettled, 2 race, 3 any.
   The combined promise is settled when the inputs settle, checked by an
   aggregator native per input. */
NATIVE(promise_aggregate_step) {
    UNUSED;
    /* self->target: the state object {result array, remaining, out promise, mode}; magic: index | rejected flag */
    JsObj *st = self->target;
    JsObj *results = st->arr[0].u.o, *out = st->arr[2].u.o;
    int mode = (int)st->arr[3].u.n, index = self->magic & 0x7FFF, rejected = (self->magic >> 15) & 1;
    Value v = ARG(0);
    *ret = v_undef();
    if (out->magic) return C_NORMAL;
    if (mode == 2) {
        promise_settle(out, rejected ? 2 : 1, v);
        return C_NORMAL;
    }
    if (mode == 0 && rejected) {
        promise_settle(out, 2, v);
        return C_NORMAL;
    }
    if (mode == 3 && !rejected) {
        promise_settle(out, 1, v);
        return C_NORMAL;
    }
    if (mode == 1) {
        JsObj *o = new_object();
        prop_set_raw(o, intern_c("status"), v_str(intern_c(rejected ? "rejected" : "fulfilled")), 0);
        prop_set_raw(o, intern_c(rejected ? "reason" : "value"), v, 0);
        v = v_obj(o);
    }
    if (index < results->alen) results->arr[index] = v;
    st->arr[1] = v_num(st->arr[1].u.n - 1);
    if (st->arr[1].u.n <= 0) {
        if (mode == 3) promise_settle(out, 2, v_obj(make_error(ErrorProto, "All promises were rejected")));
        else promise_settle(out, 1, v_obj(results));
    }
    return C_NORMAL;
}

NATIVE(promise_aggregate) {
    UNUSED;
    JsObj *items;
    TRY(iterate_to_array(ARG(0), &items));
    int mode = self->magic & 0xFFFF;
    JsObj *out = promise_new();
    JsObj *results = new_array(items->alen);
    arr_set_len(results, items->alen);
    JsObj *st = new_array(4);
    arr_push(st, v_obj(results));
    arr_push(st, v_num(items->alen));
    arr_push(st, v_obj(out));
    arr_push(st, v_num(mode));
    if (items->alen == 0) {
        if (mode == 3) promise_settle(out, 2, v_obj(make_error(ErrorProto, "All promises were rejected")));
        else if (mode != 2) promise_settle(out, 1, v_obj(results));
    }
    for (int i = 0; i < items->alen && i < 0x7FFF; i++) {
        Value item = items->arr[i];
        JsObj *p;
        if (item.t == V_OBJ && item.u.o->cls == CL_PROMISE) {
            p = item.u.o;
        } else {
            p = promise_new();
            promise_resolve(p, item);
        }
        JsObj *ok = make_native(NULL, promise_aggregate_step, 1, i);
        JsObj *bad = make_native(NULL, promise_aggregate_step, 1, i | 0x8000);
        ok->target = st;
        bad->target = st;
        promise_then(p, v_obj(ok), v_obj(bad));
    }
    *ret = v_obj(out);
    return C_NORMAL;
}

NATIVE(queue_microtask) {
    UNUSED;
    if (!is_callable(ARG(0))) return throw_type("queueMicrotask: argument is not a function", NULL, NULL);
    queue_job(4, ARG(0), v_undef(), v_undef());
    *ret = v_undef();
    return C_NORMAL;
}

/* ================================================================ errors, Symbol, globals */

NATIVE(error_ctor) {
    UNUSED;
    JsObj *proto = self->home ? self->home : ErrorProto;
    JsObj *e;
    if (native_new_target && this_v.t == V_OBJ) {
        e = this_v.u.o;
        e->cls = CL_ERROR;
    } else {
        e = obj_new_raw(CL_ERROR, proto);
    }
    Value msg = ARG(0);
    if (msg.t != V_UNDEF) {
        JsStr *s;
        TRY(to_string(msg, &s));
        prop_set_raw(e, S_message, v_str(s), P_HIDDEN);
    }
    Value opts = ARG(1);
    if (opts.t == V_OBJ) {
        Value cause;
        TRY(get_value(opts, intern_c("cause"), &cause));
        if (cause.t != V_UNDEF) prop_set_raw(e, intern_c("cause"), cause, P_HIDDEN);
    }
    prop_set_raw(e, S_stack, v_str(intern_c("    at <anonymous>")), P_HIDDEN);
    *ret = v_obj(e);
    return C_NORMAL;
}

NATIVE(error_to_string) {
    UNUSED;
    Value name, msg;
    TRY(get_value(this_v, S_name, &name));
    TRY(get_value(this_v, S_message, &msg));
    JsStr *n = intern_c("Error"), *m = S_empty;
    if (name.t != V_UNDEF) TRY(to_string(name, &n));
    if (msg.t != V_UNDEF) TRY(to_string(msg, &m));
    Buf b = {0};
    buf_add(&b, n->s, n->len);
    if (n->len && m->len) buf_c(&b, ": ");
    buf_add(&b, m->s, m->len);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* ---------------------------------------------------------------- BigInt */

/* ToBigInt for BigInt(): numbers must be whole */
static int to_bigint(Value v, int from_ctor, Value *out) {
    if (v.t == V_OBJ) TRY(to_primitive(v, 'n', &v));
    Big b = {0};
    switch (v.t) {
    case V_BIG: *out = v; return C_NORMAL;
    case V_BOOL: *out = v_big(big_small(v.u.b)); return C_NORMAL;
    case V_NUM:
        if (!from_ctor) return throw_type("Cannot convert a Number to a BigInt", NULL, NULL);
        if (!big_from_double(&b, v.u.n)) {
            big_free(&b);
            char t[40], m[96] = "The number ";
            number_to_text(v.u.n, t);
            strncat_safe(m, t, 40);
            strncat_safe(m, " cannot be converted to a BigInt because it is not an integer", 70);
            return throw_error(RangeErrorProto, m);
        }
        *out = v_big(big_store(&b));
        return C_NORMAL;
    case V_STR:
        if (!big_from_text(&b, v.u.s->s, v.u.s->len, 0)) {
            big_free(&b);
            return throw_error(SyntaxErrorProto, "Cannot convert string to a BigInt");
        }
        *out = v_big(big_store(&b));
        return C_NORMAL;
    }
    return throw_type("Cannot convert this value to a BigInt", NULL, NULL);
}

NATIVE(bigint_ctor) {
    UNUSED;
    if (native_new_target) return throw_type("BigInt is not a constructor", NULL, NULL);
    return to_bigint(ARG(0), 1, ret);
}

/* BigInt.asIntN (magic 1) / asUintN (0) */
NATIVE(bigint_as_n) {
    UNUSED;
    double bits;
    TRY(to_number(ARG(0), &bits));
    if (is_nan(bits) || bits < 0 || bits > 9007199254740991.0) return throw_error(RangeErrorProto, "Invalid value: not (convertible to) a safe integer");
    Value v;
    TRY(to_bigint(ARG(1), 0, &v));
    Big b;
    big_load(v.u.s, &b);
    big_as_n(&b, (unsigned long long)bits, self->magic & 1);
    *ret = v_big(big_store(&b));
    return C_NORMAL;
}

static int this_bigint(Value v, JsStr **out) {
    if (v.t == V_BIG) {
        *out = v.u.s;
        return C_NORMAL;
    }
    if (v.t == V_OBJ && v.u.o->this_val.t == V_BIG) {
        *out = v.u.o->this_val.u.s;
        return C_NORMAL;
    }
    return throw_type("BigInt.prototype method called on a value that is not a BigInt", NULL, NULL);
}

/* BigInt.prototype: magic 0 toString, 1 valueOf, 2 toLocaleString */
NATIVE(bigint_method) {
    UNUSED;
    JsStr *b;
    TRY(this_bigint(this_v, &b));
    int mode = self->magic & 0xFFFF;
    if (mode == 1) {
        *ret = v_big(b);
        return C_NORMAL;
    }
    double radix = 10;
    if (mode == 0 && ARG(0).t != V_UNDEF) TRY(to_number(ARG(0), &radix));
    if (radix < 2 || radix > 36) return throw_error(RangeErrorProto, "toString() radix must be between 2 and 36");
    *ret = v_str(big_text(b, (int)radix));
    return C_NORMAL;
}

static int symbol_counter;

NATIVE(symbol_ctor) {
    UNUSED;
    if (native_new_target) return throw_type("Symbol is not a constructor", NULL, NULL);
    Buf b = {0};
    char n[16];
    number_to_text(++symbol_counter, n);
    buf_c(&b, "@@symbol:");
    buf_c(&b, n);
    buf_ch(&b, ':');
    if (ARG(0).t != V_UNDEF) {
        JsStr *d;
        TRY(to_string(ARG(0), &d));
        buf_add(&b, d->s, d->len);
    }
    *ret = v_sym(interned(buf_done(&b)));
    return C_NORMAL;
}

NATIVE(symbol_for) {
    UNUSED;
    JsStr *d;
    TRY(to_string(ARG(0), &d));
    Buf b = {0};
    buf_c(&b, "@@symbol.for:");
    buf_add(&b, d->s, d->len);
    *ret = v_sym(interned(buf_done(&b)));
    return C_NORMAL;
}

/* A symbol's description, from its key. */
static JsStr *symbol_description(JsStr *key, int *has) {
    *has = 1;
    if (!strncmp(key->s, "@@symbol.for:", 13)) return str_new(key->s + 13, key->len - 13);
    if (!strncmp(key->s, "@@symbol:", 9)) {
        const char *colon = strchr(key->s + 9, ':');
        if (colon && colon - key->s + 1 < key->len) return str_new(colon + 1, key->len - (int)(colon - key->s) - 1);
        *has = colon && colon[1] == 0 && key->s[key->len - 1] == ':' ? 0 : 1;
        return S_empty;
    }
    Buf b = {0}; /* a well-known one: "@@iterator" is Symbol.iterator */
    buf_c(&b, "Symbol.");
    buf_add(&b, key->s + 2, key->len - 2);
    return buf_done(&b);
}

static int this_symbol(Value this_v, JsStr **key) {
    if (this_v.t == V_SYM) {
        *key = this_v.u.s;
        return C_NORMAL;
    }
    if (this_v.t == V_OBJ && this_v.u.o->this_val.t == V_SYM) {
        *key = this_v.u.o->this_val.u.s;
        return C_NORMAL;
    }
    return throw_type("not a symbol", NULL, NULL);
}

/* Symbol.prototype: magic 0 toString, 1 valueOf, 2 description */
NATIVE(symbol_method) {
    UNUSED;
    JsStr *key;
    TRY(this_symbol(this_v, &key));
    int has;
    JsStr *d = symbol_description(key, &has);
    switch (self->magic & 0xFFFF) {
    case 0: {
        Buf b = {0};
        buf_c(&b, "Symbol(");
        if (has) buf_add(&b, d->s, d->len);
        buf_ch(&b, ')');
        *ret = v_str(buf_done(&b));
        break;
    }
    case 1: *ret = v_sym(key); break;
    default: *ret = has ? v_str(d) : v_undef(); break;
    }
    return C_NORMAL;
}

NATIVE(symbol_key_for) {
    UNUSED;
    if (ARG(0).t != V_SYM) return throw_type("Symbol.keyFor: not a symbol", NULL, NULL);
    JsStr *k = ARG(0).u.s;
    *ret = !strncmp(k->s, "@@symbol.for:", 13) ? v_str(str_new(k->s + 13, k->len - 13)) : v_undef();
    return C_NORMAL;
}

/* encodeURIComponent (magic 0), encodeURI (1), decodeURIComponent (2), decodeURI (3), escape (4), unescape (5) */
NATIVE(uri_code) {
    UNUSED;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    int mode = self->magic & 0xFFFF;
    static const char HEX[] = "0123456789ABCDEF";
    Buf b = {0};
    if (mode == 0 || mode == 1) {
        const char *keep = mode == 0 ? "-_.!~*'()" : "-_.!~*'();/?:@&=+$,#";
        for (int i = 0; i < s->len; i++) {
            unsigned char c = (unsigned char)s->s[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr(keep, c))) {
                buf_ch(&b, (char)c);
                continue;
            }
            if (c == 0xED && i + 1 < s->len && (unsigned char)s->s[i + 1] >= 0xA0) goto malformed; /* half a surrogate pair */
            char t[4] = {'%', HEX[c >> 4], HEX[c & 15], 0};
            buf_c(&b, t);
        }
    } else if (mode == 4) {
        for (int i = 0; i < str_units(s); i++) {
            unsigned c = str_unit(s, i);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && c < 128 && strchr("@*_+-./", (int)c))) {
                buf_ch(&b, (char)c);
            } else if (c < 256) {
                char t[4] = {'%', HEX[c >> 4], HEX[c & 15], 0};
                buf_c(&b, t);
            } else {
                char t[7] = {'%', 'u', HEX[c >> 12], HEX[c >> 8 & 15], HEX[c >> 4 & 15], HEX[c & 15], 0};
                buf_c(&b, t);
            }
        }
    } else {
        for (int i = 0; i < s->len; i++) {
            if (s->s[i] != '%') {
                buf_ch(&b, s->s[i]);
                continue;
            }
            if (mode == 5) {
                int digits = i + 5 < s->len && s->s[i + 1] == 'u' ? 4 : 2, at = i + (digits == 4 ? 2 : 1), v = 0;
                for (int k = 0; k < digits && v >= 0; k++) v = at + k < s->len && hex_digit(s->s[at + k]) >= 0 ? v * 16 + hex_digit(s->s[at + k]) : -1;
                if (v < 0) {
                    buf_ch(&b, '%');
                } else {
                    put_utf8(&b, (unsigned)v);
                    i = at + digits - 1;
                }
                continue;
            }
            char t[4];
            int n = 0, want = 1, from = i;
            while (n < want) { /* a character's bytes, each written %XX */
                if (i + 2 >= s->len || s->s[i] != '%' || hex_digit(s->s[i + 1]) < 0 || hex_digit(s->s[i + 2]) < 0) goto malformed;
                t[n] = (char)(hex_digit(s->s[i + 1]) * 16 + hex_digit(s->s[i + 2]));
                if (!n) {
                    unsigned char c = (unsigned char)t[0];
                    want = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                }
                n++;
                i += 3;
            }
            i--;
            unsigned c;
            if (js_utf8_next(t, n, &c) != n || (c >= 0xD800 && c < 0xE000)) goto malformed;
            if (mode == 3 && c && c < 128 && strchr(";/?:@&=+$,#", (int)c)) buf_add(&b, s->s + from, 3);
            else buf_add(&b, t, n);
        }
    }
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
malformed:
    free(b.p);
    return throw_error(URIErrorProto, "URI malformed");
}

/* ================================================================ text and bytes */

/* Bytes from outside as text: what is not UTF-8 (or is half a surrogate
   pair) becomes U+FFFD, as browsers do: one for each piece of a character. */
static JsStr *utf8_clean(const char *p, int n) {
    int bad = 0;
    for (int i = 0; i < n && !bad;) {
        unsigned c;
        if (!(p[i] & 0x80)) {
            i++;
            continue;
        }
        int k = js_utf8_next(p + i, n - i, &c);
        bad = k == 1 || (c >= 0xD800 && c < 0xE000);
        i += k;
    }
    if (!bad) return str_new(p, n);
    Buf b = {0};
    for (int i = 0; i < n;) {
        unsigned c;
        int k = js_utf8_next(p + i, n - i, &c);
        if (c >= 0xD800 && c < 0xE000) c = 0xFFFD, k = 3;
        if (k == 1 && c == 0xFFFD) { /* skip what could have gone on to be a character */
            unsigned char lead = (unsigned char)p[i];
            int more = lead >= 0xC2 && lead < 0xE0 ? 1 : lead >= 0xE0 && lead < 0xF0 ? 2 : lead >= 0xF0 && lead < 0xF5 ? 3 : 0;
            for (int j = 1; j <= more && i + j < n; j++) {
                unsigned char t = (unsigned char)p[i + j];
                int lo = j > 1 ? 0x80 : lead == 0xE0 ? 0xA0 : lead == 0xF0 ? 0x90 : 0x80, hi = j > 1 ? 0xBF : lead == 0xED ? 0x9F : lead == 0xF4 ? 0x8F : 0xBF;
                if (t < lo || t > hi) break;
                k++;
            }
        }
        put_utf8(&b, c);
        i += k;
    }
    return buf_done(&b);
}

/* TextEncoder().encode(s): the UTF-8 bytes; TextDecoder().decode(bytes): the text */
NATIVE(text_encode) {
    UNUSED;
    JsStr *s = S_empty;
    if (ARG(0).t != V_UNDEF) TRY(to_string(ARG(0), &s));
    s = utf8_clean(s->s, s->len);
    JsObj *a = typed_new(2, s->len);
    if (typed_len(a) == s->len && s->len) memcpy(typed_bytes(a), s->s, (size_t)s->len);
    *ret = v_obj(a);
    return C_NORMAL;
}

NATIVE(text_decode) {
    UNUSED;
    Buf b = {0};
    if (ARG(0).t == V_OBJ && ARG(0).u.o->cls == CL_BUFFER) {
        buf_add(&b, ARG(0).u.o->extra, ARG(0).u.o->extra_len);
    } else if (ARG(0).t == V_OBJ && is_typed(ARG(0).u.o)) {
        JsObj *a = ARG(0).u.o;
        buf_add(&b, (char *)typed_bytes(a), typed_len(a) * TYPED_BYTES[a->fn_kind]);
    } else if (ARG(0).t == V_OBJ && ARG(0).u.o->cls == CL_DATAVIEW) {
        buf_add(&b, (char *)ARG(0).u.o->target->extra + ARG(0).u.o->magic, ARG(0).u.o->extra_len);
    } else if (ARG(0).t == V_OBJ) {
        JsObj *items;
        TRY(iterate_to_array(ARG(0), &items));
        for (int i = 0; i < items->alen; i++) {
            double d;
            TRY(to_number(items->arr[i], &d));
            buf_ch(&b, (char)(to_int32(d) & 255));
        }
    }
    *ret = v_str(utf8_clean(b.p ? b.p : "", b.len));
    free(b.p);
    return C_NORMAL;
}

static JsObj *TextEncoderProto, *TextDecoderProto;

NATIVE(coder_ctor) {
    UNUSED;
    JsObj *o = obj_new_raw(CL_OBJECT, (self->magic & 0xFFFF) == 0 ? TextEncoderProto : TextDecoderProto);
    prop_set_raw(o, intern_c("encoding"), v_str(intern_c("utf-8")), P_HIDDEN);
    if (self->magic & 0xFFFF) {
        Value opts = ARG(1), fatal = v_undef(), bom = v_undef();
        if (opts.t == V_OBJ) {
            TRY(get_value(opts, intern_c("fatal"), &fatal));
            TRY(get_value(opts, intern_c("ignoreBOM"), &bom));
        }
        prop_set_raw(o, intern_c("fatal"), v_bool(to_boolean(fatal)), P_HIDDEN);
        prop_set_raw(o, intern_c("ignoreBOM"), v_bool(to_boolean(bom)), P_HIDDEN);
    }
    *ret = v_obj(o);
    return C_NORMAL;
}

/* encoder.encodeInto(text, bytes): {read, written} */
NATIVE(text_encode_into) {
    UNUSED;
    JsStr *s = S_empty;
    if (ARG(0).t != V_UNDEF) TRY(to_string(ARG(0), &s));
    Value dest = ARG(1);
    if (dest.t != V_OBJ || !is_typed(dest.u.o) || dest.u.o->fn_kind != 2) return throw_type("encodeInto: not a Uint8Array", NULL, NULL);
    JsObj *a = dest.u.o;
    int n = s->len < typed_len(a) ? s->len : typed_len(a);
    while (n > 0 && n < s->len && ((unsigned char)s->s[n] & 0xC0) == 0x80) n--; /* (whole characters only) */
    if (n) memcpy(typed_bytes(a), s->s, (size_t)n);
    int chars = 0;
    for (int i = 0; i < n; i++)
        if (((unsigned char)s->s[i] & 0xC0) != 0x80) chars += ((unsigned char)s->s[i] >= 0xF0) ? 2 : 1;
    JsObj *r = new_object();
    prop_set_raw(r, intern_c("read"), v_num(chars), 0);
    prop_set_raw(r, intern_c("written"), v_num(n), 0);
    *ret = v_obj(r);
    return C_NORMAL;
}

NATIVE(get_random_values) {
    UNUSED;
    Value a = ARG(0);
    if (a.t != V_OBJ || !is_typed(a.u.o) || a.u.o->fn_kind == 8 || a.u.o->fn_kind == 9) return throw_type("getRandomValues: argument is not an array of whole numbers", NULL, NULL);
    unsigned char *p = typed_bytes(a.u.o);
    int n = typed_len(a.u.o) * TYPED_BYTES[a.u.o->fn_kind];
    if (n > 65536) return throw_error(RangeErrorProto, "getRandomValues: more than 65536 bytes at once");
    for (int i = 0; i < n; i += 256) getrandom(p + i, (size_t)(n - i < 256 ? n - i : 256));
    *ret = a;
    return C_NORMAL;
}

static void init_coders(void) {
    RegExpStringIteratorProto = obj_new_raw(CL_OBJECT, IteratorProto);
    define_method(RegExpStringIteratorProto, "next", regexp_iterator_next, 0, 0);
    define_tag(RegExpStringIteratorProto, "RegExp String Iterator");
    TextEncoderProto = obj_new_raw(CL_OBJECT, ObjectProto);
    TextDecoderProto = obj_new_raw(CL_OBJECT, ObjectProto);
    make_ctor("TextEncoder", coder_ctor, 0, 0, TextEncoderProto);
    make_ctor("TextDecoder", coder_ctor, 0, 1, TextDecoderProto);
    define_method(TextEncoderProto, "encode", text_encode, 1, 0);
    define_method(TextEncoderProto, "encodeInto", text_encode_into, 2, 0);
    define_method(TextDecoderProto, "decode", text_decode, 1, 0);
}

/* ================================================================ setting it all up */

static JsObj *make_ctor(const char *name, Native fn, int nargs, int magic, JsObj *proto) {
    JsObj *c = make_native(name, fn, nargs, magic);
    c->fn_kind = FN_NORMAL;
    if (!proto) proto = obj_new_raw(CL_OBJECT, ObjectProto); /* (every constructor has a prototype) */
    prop_set_raw(c, S_prototype, v_obj(proto), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(proto, S_constructor, v_obj(c), P_HIDDEN);
    define_hidden(global_obj, name, v_obj(c));
    return c;
}

static JsObj *error_type(const char *name, JsObj *proto) {
    JsObj *c = make_ctor(name, error_ctor, 1, 0, proto);
    c->home = proto;
    prop_set_raw(proto, S_name, v_str(intern_c(name)), P_HIDDEN);
    prop_set_raw(proto, S_message, v_str(S_empty), P_HIDDEN);
    return c;
}

static void js_init_builtins(void) {
    init_names();
    ObjectProto = obj_new_raw(CL_OBJECT, NULL);
    FunctionProto = obj_new_raw(CL_FUNCTION, ObjectProto);
    FunctionProto->native = noop;
    ArrayProto = obj_new_raw(CL_ARRAY, ObjectProto);
    StringProto = obj_new_raw(CL_STRING, ObjectProto);
    StringProto->this_val = v_str(S_empty);
    NumberProto = obj_new_raw(CL_NUMBER, ObjectProto);
    NumberProto->this_val = v_num(0);
    BooleanProto = obj_new_raw(CL_BOOLEAN, ObjectProto);
    BooleanProto->this_val = v_bool(0);
    ErrorProto = obj_new_raw(CL_OBJECT, ObjectProto);
    TypeErrorProto = obj_new_raw(CL_OBJECT, ErrorProto);
    RangeErrorProto = obj_new_raw(CL_OBJECT, ErrorProto);
    SyntaxErrorProto = obj_new_raw(CL_OBJECT, ErrorProto);
    ReferenceErrorProto = obj_new_raw(CL_OBJECT, ErrorProto);
    URIErrorProto = obj_new_raw(CL_OBJECT, ErrorProto);
    DateProto = obj_new_raw(CL_OBJECT, ObjectProto);
    RegExpProto = obj_new_raw(CL_OBJECT, ObjectProto);
    MapProto = obj_new_raw(CL_OBJECT, ObjectProto);
    SetProto = obj_new_raw(CL_OBJECT, ObjectProto);
    PromiseProto = obj_new_raw(CL_OBJECT, ObjectProto);
    global_obj = obj_new_raw(CL_OBJECT, ObjectProto);
    global_env = env_new(NULL);
    global_env->object = global_obj;
    global_lex = env_new(global_env);
    microtasks = new_array(0);
    rejected = new_array(0);

    init_objects();
    init_arrays();
    init_maps();
    init_typed_arrays();
    init_strings();

    /* Number, Boolean */
    JsObj *N = make_ctor("Number", number_ctor, 1, 0, NumberProto);
    define_method(NumberProto, "toString", number_to_string, 1, 0);
    define_method(NumberProto, "toFixed", number_to_fixed, 1, 0);
    define_method(NumberProto, "toPrecision", number_to_precision, 1, 0);
    define_method(NumberProto, "toExponential", number_to_exponential, 1, 0);
    define_method(NumberProto, "toLocaleString", number_to_locale, 0, 0);
    define_method(NumberProto, "valueOf", number_value_of, 0, 0);
    define_method(N, "isNaN", number_test, 1, 2);
    define_method(N, "isFinite", number_test, 1, 3);
    define_method(N, "isInteger", number_test, 1, 4);
    define_method(N, "isSafeInteger", number_test, 1, 5);
    define_method(N, "parseFloat", parse_float, 1, 0);
    define_method(N, "parseInt", parse_int, 2, 0);
    prop_set_raw(N, intern_c("MAX_SAFE_INTEGER"), v_num(9007199254740991.0), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("MIN_SAFE_INTEGER"), v_num(-9007199254740991.0), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("EPSILON"), v_num(2.220446049250313e-16), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("MAX_VALUE"), v_num(1.7976931348623157e308), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("MIN_VALUE"), v_num(5e-324), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("POSITIVE_INFINITY"), v_num(js_inf()), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("NEGATIVE_INFINITY"), v_num(-js_inf()), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(N, intern_c("NaN"), v_num(js_nan()), P_HIDDEN | P_READONLY | P_LOCKED);
    make_ctor("Boolean", boolean_ctor, 1, 0, BooleanProto);
    define_method(BooleanProto, "toString", boolean_to_string, 0, 0);
    define_method(BooleanProto, "valueOf", boolean_to_string, 0, 1);

    /* Math */
    JsObj *Mth = new_object();
    define_hidden(global_obj, "Math", v_obj(Mth));
    define_tag(Mth, "Math");
    static const char *m1[] = {"abs", "floor", "ceil", "round", "trunc", "sign", "sqrt", "cbrt", "exp", "log", "log2", "log10", "sin",
                               "cos", "tan", "asin", "acos", "atan", "fround", "clz32", "log1p", "expm1", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh"};
    for (int i = 0; i < 28; i++) define_method(Mth, m1[i], math_1, 1, i);
    define_method(Mth, "min", math_n, 2, 0);
    define_method(Mth, "max", math_n, 2, 1);
    define_method(Mth, "pow", math_n, 2, 2);
    define_method(Mth, "atan2", math_n, 2, 3);
    define_method(Mth, "hypot", math_n, 2, 4);
    define_method(Mth, "imul", math_n, 2, 5);
    define_method(Mth, "random", math_random, 0, 0);
    prop_set_raw(Mth, intern_c("PI"), v_num(PI), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("E"), v_num(2.718281828459045), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("LN2"), v_num(0.6931471805599453), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("LN10"), v_num(2.302585092994046), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("LOG2E"), v_num(1.4426950408889634), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("LOG10E"), v_num(0.4342944819032518), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("SQRT2"), v_num(1.4142135623730951), P_HIDDEN | P_READONLY | P_LOCKED);
    prop_set_raw(Mth, intern_c("SQRT1_2"), v_num(0.7071067811865476), P_HIDDEN | P_READONLY | P_LOCKED);

    /* JSON */
    JsObj *J = new_object();
    define_hidden(global_obj, "JSON", v_obj(J));
    define_tag(J, "JSON");
    define_method(J, "parse", json_parse, 2, 0);
    define_method(J, "stringify", json_stringify, 3, 0);

    /* Date */
    JsObj *D = make_ctor("Date", date_ctor, 7, 0, DateProto);
    define_method(D, "now", date_now, 0, 0);
    define_method(D, "parse", date_parse, 1, 0);
    define_method(D, "UTC", date_utc, 7, 0);
    static const char *getters[] = {"getTime", "getFullYear", "getMonth", "getDate", "getDay", "getHours", "getMinutes", "getSeconds", "getMilliseconds", "getTimezoneOffset"};
    static const char *utc_getters[] = {"valueOf", "getUTCFullYear", "getUTCMonth", "getUTCDate", "getUTCDay", "getUTCHours", "getUTCMinutes", "getUTCSeconds", "getUTCMilliseconds", NULL};
    for (int i = 0; i < 10; i++) {
        define_method(DateProto, getters[i], date_get, 0, i);
        if (utc_getters[i]) define_method(DateProto, utc_getters[i], date_get, 0, i);
    }
    define_method(DateProto, "getYear", date_get, 0, 1);
    static const char *setters[] = {"setTime", "setFullYear", "setMonth", "setDate", NULL, "setHours", "setMinutes", "setSeconds", "setMilliseconds"};
    static const char *utc_setters[] = {NULL, "setUTCFullYear", "setUTCMonth", "setUTCDate", NULL, "setUTCHours", "setUTCMinutes", "setUTCSeconds", "setUTCMilliseconds"};
    for (int i = 0; i < 9; i++) {
        if (setters[i]) define_method(DateProto, setters[i], date_set, 1, i);
        if (utc_setters[i]) define_method(DateProto, utc_setters[i], date_set, 1, i);
    }
    static const char *formats[] = {"toISOString", "toString", "toDateString", "toTimeString", "toLocaleDateString", "toLocaleTimeString", "toLocaleString", "toUTCString"};
    for (int i = 0; i < 8; i++) define_method(DateProto, formats[i], date_format, 0, i);
    define_method(DateProto, "toJSON", date_format, 0, 0);
    define_method(DateProto, "toGMTString", date_format, 0, 7);

    /* Promise */
    JsObj *P = make_ctor("Promise", promise_ctor, 1, 0, PromiseProto);
    define_tag(PromiseProto, "Promise");
    define_species(P);
    define_method(PromiseProto, "then", promise_then_native, 2, 0);
    define_method(PromiseProto, "catch", promise_then_native, 1, 1);
    define_method(PromiseProto, "finally", promise_then_native, 1, 2);
    define_method(P, "resolve", promise_static_resolve, 1, 0);
    define_method(P, "reject", promise_static_resolve, 1, 1);
    define_method(P, "all", promise_aggregate, 1, 0);
    define_method(P, "allSettled", promise_aggregate, 1, 1);
    define_method(P, "race", promise_aggregate, 1, 2);
    define_method(P, "any", promise_aggregate, 1, 3);
    define_method(global_obj, "queueMicrotask", queue_microtask, 1, 0);

    /* errors */
    error_type("Error", ErrorProto);
    define_method(ErrorProto, "toString", error_to_string, 0, 0);
    error_type("TypeError", TypeErrorProto);
    error_type("RangeError", RangeErrorProto);
    error_type("SyntaxError", SyntaxErrorProto);
    error_type("ReferenceError", ReferenceErrorProto);
    error_type("EvalError", obj_new_raw(CL_OBJECT, ErrorProto));
    error_type("URIError", URIErrorProto);

    /* Symbol */
    JsObj *Sym = make_native("Symbol", symbol_ctor, 0, 0);
    define_hidden(global_obj, "Symbol", v_obj(Sym));
    define_method(Sym, "for", symbol_for, 1, 0);
    define_method(Sym, "keyFor", symbol_key_for, 1, 0);
    static const char *well_known[] = {"iterator", "asyncIterator", "hasInstance", "toPrimitive", "toStringTag", "species",
                                       "isConcatSpreadable", "unscopables", "match", "matchAll", "replace", "search", "split", NULL};
    for (int i = 0; well_known[i]; i++) {
        char key[40] = "@@";
        strncat_safe(key, well_known[i], 30);
        prop_set_raw(Sym, intern_c(well_known[i]), v_sym(intern_c(key)), P_HIDDEN | P_READONLY);
    }
    SymbolProto = obj_new_raw(CL_OBJECT, ObjectProto);
    prop_set_raw(Sym, intern_c("prototype"), v_obj(SymbolProto), P_HIDDEN | P_READONLY);
    define_hidden(SymbolProto, "constructor", v_obj(Sym));
    define_method(SymbolProto, "toString", symbol_method, 0, 0);
    define_method(SymbolProto, "valueOf", symbol_method, 0, 1);
    define_getter(SymbolProto, "description", symbol_method, NULL, 2);
    define_hidden(SymbolProto, "@@toStringTag", v_str(intern_c("Symbol")));

    /* BigInt */
    JsObj *Big_ = make_native("BigInt", bigint_ctor, 1, 0);
    define_hidden(global_obj, "BigInt", v_obj(Big_));
    define_method(Big_, "asUintN", bigint_as_n, 2, 0);
    define_method(Big_, "asIntN", bigint_as_n, 2, 1);
    BigIntProto = obj_new_raw(CL_OBJECT, ObjectProto);
    prop_set_raw(Big_, intern_c("prototype"), v_obj(BigIntProto), P_HIDDEN | P_READONLY);
    define_hidden(BigIntProto, "constructor", v_obj(Big_));
    define_method(BigIntProto, "toString", bigint_method, 0, 0);
    define_method(BigIntProto, "valueOf", bigint_method, 0, 1);
    define_method(BigIntProto, "toLocaleString", bigint_method, 0, 2);
    define_hidden(BigIntProto, "@@toStringTag", v_str(intern_c("BigInt")));

    /* globals */
    define_hidden(global_obj, "NaN", v_num(js_nan()));
    define_hidden(global_obj, "Infinity", v_num(js_inf()));
    define_hidden(global_obj, "undefined", v_undef());
    define_hidden(global_obj, "globalThis", v_obj(global_obj));
    define_method(global_obj, "parseInt", parse_int, 2, 0);
    define_method(global_obj, "parseFloat", parse_float, 1, 0);
    define_method(global_obj, "isNaN", number_test, 1, 0);
    define_method(global_obj, "isFinite", number_test, 1, 1);
    define_method(global_obj, "encodeURIComponent", uri_code, 1, 0);
    define_method(global_obj, "encodeURI", uri_code, 1, 1);
    define_method(global_obj, "decodeURIComponent", uri_code, 1, 2);
    define_method(global_obj, "decodeURI", uri_code, 1, 3);
    define_method(global_obj, "escape", uri_code, 1, 4);
    define_method(global_obj, "unescape", uri_code, 1, 5);
    define_method(global_obj, "eval", global_eval, 1, 0);

    /* console */
    JsObj *con = new_object();
    define_hidden(global_obj, "console", v_obj(con));
    define_method(con, "log", console_log, 0, 0);
    define_method(con, "info", console_log, 0, 0);
    define_method(con, "debug", console_log, 0, 0);
    define_method(con, "trace", console_log, 0, 0);
    define_method(con, "dir", console_log, 0, 0);
    define_method(con, "table", console_log, 0, 0);
    define_method(con, "warn", console_log, 0, 1);
    define_method(con, "error", console_log, 0, 2);
    define_method(con, "assert", noop, 0, 0);
    define_method(con, "group", noop, 0, 0);
    define_method(con, "groupCollapsed", noop, 0, 0);
    define_method(con, "groupEnd", noop, 0, 0);
    define_method(con, "time", noop, 0, 0);
    define_method(con, "timeEnd", noop, 0, 0);
    define_method(con, "count", noop, 0, 0);
    init_coders();
    coro_init(global_obj);
}
