/* web/js_eval.c - running JavaScript: evaluating the syntax tree.
   Part of the browser. */

/* How a statement finished. Expressions return C_NORMAL or C_THROW. */
enum { C_NORMAL, C_RETURN, C_BREAK, C_CONTINUE, C_THROW };

static Value js_exception;      /* what was thrown */
static int js_abort;            /* stop everything (time limit, out of memory): not catchable */
static long js_steps, js_step_limit = 1000000000;
/* The functions running, innermost last (for messages about a script
   that ran too long: where it was). */
#define JS_FRAMES 64
static Ast *js_frames[JS_FRAMES];
static int js_frame_depth;

static int js_exec_line, js_call_pos; /* the line of the statement running, where the last call was (for messages) */
static u64 js_deadline;          /* uptime (ms) when the running script must stop; 0: none */

/* A run of script code (a script, an event handler, a timer, a promise
   job), allowed `ms` milliseconds. Runs nest: a script can insert a
   script that runs at once, or fire an event. A nested run has a budget
   of its own; when it ends, the run it was in carries on with its own
   (not counting the time the nested one took). */
typedef struct {
    u64 deadline, started;
    long steps;
    int frame_depth;
} JsRun;
static int js_run_depth; /* runs in progress */

static void js_run_begin(JsRun *r, int ms) {
    r->deadline = js_deadline;
    r->steps = js_steps;
    r->frame_depth = js_frame_depth;
    r->started = uptime_ms();
    js_run_depth++;
    js_steps = 0;
    js_abort = 0;
    js_deadline = r->started + (u64)ms;
}

static void js_run_end(JsRun *r) {
    if (js_run_depth > 0) js_run_depth--;
    if (js_run_depth > 0) { /* back in the run this one was in */
        js_deadline = r->deadline ? r->deadline + (uptime_ms() - r->started) : 0;
        js_steps = r->steps;
        js_frame_depth = r->frame_depth;
    }
}
static char *js_stack_base;
static char *js_stack_floor; /* on a coroutine's stack: built-ins that recurse must stay above this */
/* (js_stack_room, declared in js_parse.c: how deep scripts may go from js_stack_base; less on a coroutine's stack) */

/* js_coro.c: generators and async functions */
typedef struct Coro Coro;
static JsObj *GeneratorProto, *AsyncGeneratorProto;
static int coro_make_generator(JsObj *fo, Value this_v, Value *args, int argc, Value *ret);
static int coro_run_async(JsObj *fo, Value this_v, Value *args, int argc, Value *ret);
static int coro_await(Value v, Value *out);
static void coro_init(JsObj *global);
static JsStr *jump_label;       /* the label of a break / continue in flight */
static int optional_short;      /* an optional chain met null or undefined */
static JsObj *native_new_target; /* set while a built-in runs as a constructor */
static int native_call_line, native_call_pos; /* where the last built-in was called from */

typedef struct {
    Env *env;        /* the current scope */
    Env *var_env;    /* where var declarations go */
    Value this_v;
    JsObj *func;     /* the function running (NULL at the top level) */
    JsObj *home;     /* for super */
    JsObj *new_target;
    Value *args;
    int argc;
    int strict;      /* strict mode: this is not replaced by the global object */
    int derived;     /* in a derived class's constructor: `this` is in the scope (super() puts it there) */
} Frame;

static int coro_yield(Ast *n, Frame *f, Value *out); /* (js_coro.c) */

/* The global object (window) and the prototypes of the built-in types. */
static JsObj *global_obj, *ObjectProto, *FunctionProto, *ArrayProto, *StringProto, *NumberProto, *BooleanProto,
    *ErrorProto, *TypeErrorProto, *RangeErrorProto, *SyntaxErrorProto, *ReferenceErrorProto, *URIErrorProto, *DateProto, *RegExpProto,
    *MapProto, *SetProto, *PromiseProto, *NodeProto, *EventProto;
static Env *global_env, *global_lex;

/* Names used by the engine itself. */
static JsStr *S_length, *S_prototype, *S_constructor, *S_name, *S_message, *S_toString, *S_valueOf, *S_arguments,
    *S_undefined, *S_null, *S_true, *S_false, *S_get, *S_set, *S_value, *S_then, *S_stack, *S_object,
    *S_function, *S_number, *S_string, *S_boolean, *S_index, *S_input, *S_done, *S_lastIndex, *S_enumerable,
    *S_writable, *S_configurable, *S_toJSON, *S_handleEvent, *S_proto, *S_iterator, *S_this, *S_super, *S_callee;

static JsStr *S_next, *S_return;
static void init_names(void) {
    S_length = intern_c("length");
    S_prototype = intern_c("prototype");
    S_constructor = intern_c("constructor");
    S_name = intern_c("name");
    S_message = intern_c("message");
    S_toString = intern_c("toString");
    S_valueOf = intern_c("valueOf");
    S_arguments = intern_c("arguments");
    S_undefined = intern_c("undefined");
    S_null = intern_c("null");
    S_true = intern_c("true");
    S_false = intern_c("false");
    S_get = intern_c("get");
    S_set = intern_c("set");
    S_value = intern_c("value");
    S_then = intern_c("then");
    S_stack = intern_c("stack");
    S_empty = intern_c("");
    S_object = intern_c("object");
    S_function = intern_c("function");
    S_number = intern_c("number");
    S_string = intern_c("string");
    S_boolean = intern_c("boolean");
    S_index = intern_c("index");
    S_input = intern_c("input");
    S_done = intern_c("done");
    S_lastIndex = intern_c("lastIndex");
    S_enumerable = intern_c("enumerable");
    S_writable = intern_c("writable");
    S_configurable = intern_c("configurable");
    S_toJSON = intern_c("toJSON");
    S_handleEvent = intern_c("handleEvent");
    S_proto = intern_c("__proto__");
    S_iterator = intern_c("@@iterator");
    S_next = intern_c("next");
    S_return = intern_c("return");
    S_this = intern_c("this");
    S_super = intern_c("super");
    S_callee = intern_c("callee");
}

static int dom_get(JsObj *o, JsStr *key, Value *out, int *handled);
static int dom_set(JsObj *o, JsStr *key, Value v, int *handled);
static int dom_delete(JsObj *o, JsStr *key, int *handled);
static int dom_keys(JsObj *o, JsObj *out);
static JsObj *regexp_new(JsStr *pattern, JsStr *flags, char *error);
static JsObj *to_object_or_null(Value v);

/* ---------------------------------------------------------------- errors */

/* 2 if a surrogate pair starts at unit i, else 1 */
static int str_pair_at(JsStr *s, int i) {
    if (str_is_ascii(s)) return 1;
    const unsigned short *w = str_wide(s);
    return w[i] >= 0xD800 && w[i] < 0xDC00 && i + 1 < str_units(s) && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000 ? 2 : 1;
}

static Value arg(Value *args, int argc, int i) { return i < argc ? args[i] : v_undef(); }

static JsObj *make_error(JsObj *proto, const char *msg) {
    JsObj *e = obj_new_raw(CL_ERROR, proto);
    prop_set_raw(e, S_message, v_str(str_c(msg)), P_HIDDEN);
    prop_set_raw(e, S_stack, v_str(str_c(msg)), P_HIDDEN);
    return e;
}

static void describe_exception(char *out, int max);
static int js_trace_throws; /* BROWSER_TRACE=1: print every error when it is thrown */

static void trace_throw(const char *msg);

static int throw_error(JsObj *proto, const char *msg) {
    if (js_trace_throws) trace_throw(msg);
    js_exception = v_obj(make_error(proto, msg));
    return C_THROW;
}

/* Where the stack was when script code was entered: limits are measured
   from here. Code entered again from inside a script (an inserted
   <script>, an event a script fired, a body parsed on first call) must not
   move it deeper, or the limits would stop protecting the real stack. */
static void js_set_stack_base(char *here) {
    if (!js_stack_base || here > js_stack_base) js_stack_base = here;
}

static int throw_type(const char *a, const char *b, const char *c) {
    Buf m = {0};
    buf_c(&m, a);
    if (b) buf_c(&m, b);
    if (c) buf_c(&m, c);
    int r = throw_error(TypeErrorProto, m.p ? m.p : "");
    free(m.p);
    return r;
}

#define TRY(x)                      \
    do {                            \
        int r_ = (x);               \
        if (r_ != C_NORMAL) return r_; \
    } while (0)

/* ---------------------------------------------------------------- conversions */

static int is_callable(Value v) { return v.t == V_OBJ && v.u.o->cls == CL_FUNCTION; }
static int is_nullish(Value v) { return v.t == V_UNDEF || v.t == V_NULL; }

static int call_function(JsObj *fo, Value this_v, Value *args, int argc, Value *ret);
static int construct(JsObj *fo, Value *args, int argc, JsObj *new_target, Value *out);
static int get_value(Value obj, JsStr *key, Value *out);
static int stack_exhausted(void);
static int check_limits(void);
static JsObj *new_object(void);
static JsObj *new_array(int n);

/* document.all: an object that passes for undefined (typeof, ==, if), as
   the web expects of it. */
static JsObj *html_all;

static int to_boolean(Value v) {
    switch (v.t) {
    case V_BOOL: return v.u.b;
    case V_NUM: return !(v.u.n == 0 || is_nan(v.u.n));
    case V_STR: return v.u.s->len > 0;
    case V_OBJ: return v.u.o != html_all;
    case V_SYM: return 1;
    case V_BIG: return !big_is_zero(v.u.s);
    }
    return 0;
}

/* ToPrimitive: hint 's' string, 'n' number, 'd' either. */
static int to_primitive(Value v, int hint, Value *out) {
    if (v.t != V_OBJ) {
        *out = v;
        return C_NORMAL;
    }
    static JsStr *key;
    if (!key) key = intern_c("@@toPrimitive");
    Value own;
    TRY(get_value(v, key, &own));
    if (!is_nullish(own)) {
        if (!is_callable(own)) return throw_type("Symbol.toPrimitive is not a function", NULL, NULL);
        Value h = v_str(intern_c(hint == 's' ? "string" : hint == 'n' ? "number" : "default"));
        TRY(call_function(own.u.o, v, &h, 1, out));
        if (out->t == V_OBJ) return throw_type("Cannot convert object to primitive value", NULL, NULL);
        return C_NORMAL;
    }
    JsStr *order[2] = {hint == 's' ? S_toString : S_valueOf, hint == 's' ? S_valueOf : S_toString};
    for (int i = 0; i < 2; i++) {
        Value f;
        TRY(get_value(v, order[i], &f));
        if (is_callable(f)) {
            Value r;
            TRY(call_function(f.u.o, v, NULL, 0, &r));
            if (r.t != V_OBJ) {
                *out = r;
                return C_NORMAL;
            }
        }
    }
    return throw_type("Cannot convert object to primitive value", NULL, NULL);
}

static double str_to_number(const JsStr *s) {
    int from = 0, to = s->len;
    while (from < to) { /* (white space of any kind around it does not count) */
        unsigned c;
        int n = utf8_next(s->s + from, to - from, &c);
        if (!is_js_space(c)) break;
        from += n;
    }
    while (to > from) {
        unsigned c;
        int at = to - 1;
        while (at > from && to - at < 4 && ((unsigned char)s->s[at] & 0xC0) == 0x80) at--;
        utf8_next(s->s + at, to - at, &c);
        if (!is_js_space(c)) break;
        to = at;
    }
    return parse_number(s->s + from, to - from, NULL, 0);
}

static int to_number(Value v, double *out) {
    switch (v.t) {
    case V_UNDEF: *out = js_nan(); return C_NORMAL;
    case V_NULL: *out = 0; return C_NORMAL;
    case V_BOOL: *out = v.u.b; return C_NORMAL;
    case V_NUM: *out = v.u.n; return C_NORMAL;
    case V_STR: *out = str_to_number(v.u.s); return C_NORMAL;
    case V_SYM: return throw_type("Cannot convert a Symbol value to a number", NULL, NULL);
    case V_BIG: return throw_type("Cannot convert a BigInt value to a number", NULL, NULL);
    }
    Value p;
    TRY(to_primitive(v, 'n', &p));
    return to_number(p, out);
}

static JsStr *number_str(double d) {
    char text[40];
    number_to_text(d, text);
    return str_c(text);
}

static int to_string(Value v, JsStr **out) {
    switch (v.t) {
    case V_UNDEF: *out = S_undefined; return C_NORMAL;
    case V_NULL: *out = S_null; return C_NORMAL;
    case V_BOOL: *out = v.u.b ? S_true : S_false; return C_NORMAL;
    case V_NUM: *out = number_str(v.u.n); return C_NORMAL;
    case V_STR: *out = v.u.s; return C_NORMAL;
    case V_SYM: return throw_type("Cannot convert a Symbol value to a string", NULL, NULL);
    case V_BIG: *out = big_text(v.u.s, 10); return C_NORMAL;
    }
    Value p;
    TRY(to_primitive(v, 's', &p));
    return to_string(p, out);
}

/* A property key from any value. */
static int to_key(Value v, JsStr **out) {
    if (v.t == V_SYM) {
        *out = v.u.s;
        return C_NORMAL;
    }
    if (v.t == V_NUM && v.u.n >= 0 && v.u.n < 1e9 && v.u.n == js_trunc(v.u.n)) {
        char text[16];
        number_to_text(v.u.n, text);
        *out = intern_c(text);
        return C_NORMAL;
    }
    JsStr *s;
    TRY(to_string(v, &s));
    *out = interned(s);
    return C_NORMAL;
}

static JsStr *type_of(Value v) {
    switch (v.t) {
    case V_UNDEF: return S_undefined;
    case V_NULL: return S_object;
    case V_BOOL: return S_boolean;
    case V_NUM: return S_number;
    case V_STR: return S_string;
    case V_SYM: return intern_c("symbol");
    case V_BIG: return intern_c("bigint");
    }
    return v.u.o->cls == CL_FUNCTION ? S_function : v.u.o == html_all ? S_undefined : S_object;
}

static int strict_equals(Value a, Value b) {
    if (a.t != b.t) return 0;
    switch (a.t) {
    case V_UNDEF: case V_NULL: return 1;
    case V_BOOL: return a.u.b == b.u.b;
    case V_NUM: return a.u.n == b.u.n;
    case V_STR: return str_eq(a.u.s, b.u.s);
    case V_SYM: return a.u.s == b.u.s;
    case V_BIG: return str_eq(a.u.s, b.u.s);
    }
    return a.u.o == b.u.o;
}

/* SameValueZero: like === but NaN equals NaN (for includes, Map, Set). */
static int same_value_zero(Value a, Value b) {
    if (a.t == V_NUM && b.t == V_NUM && is_nan(a.u.n) && is_nan(b.u.n)) return 1;
    return strict_equals(a, b);
}

static int same_value(Value a, Value b) {
    if (a.t == V_NUM && b.t == V_NUM && a.u.n == 0 && b.u.n == 0) return (1 / a.u.n < 0) == (1 / b.u.n < 0);
    return same_value_zero(a, b);
}

static int loose_equals(Value a, Value b, int *result) {
    for (;;) {
        if (a.t == b.t) {
            *result = strict_equals(a, b);
            return C_NORMAL;
        }
        if (is_nullish(a) && is_nullish(b)) {
            *result = 1;
            return C_NORMAL;
        }
        if (is_nullish(a) || is_nullish(b)) {
            Value o = is_nullish(a) ? b : a;
            *result = html_all && o.t == V_OBJ && o.u.o == html_all;
            return C_NORMAL;
        }
        if (a.t == V_NUM && b.t == V_STR) {
            b = v_num(str_to_number(b.u.s));
            continue;
        }
        if (a.t == V_STR && b.t == V_NUM) {
            a = v_num(str_to_number(a.u.s));
            continue;
        }
        if (a.t == V_BOOL) {
            a = v_num(a.u.b);
            continue;
        }
        if (b.t == V_BOOL) {
            b = v_num(b.u.b);
            continue;
        }
        if (a.t == V_SYM || b.t == V_SYM) break;
        if (a.t == V_BIG && b.t == V_STR) {
            Big t = {0};
            int ok = big_from_text(&t, b.u.s->s, b.u.s->len, 0);
            *result = ok && str_eq(a.u.s, big_store(&t));
            big_free(&t);
            return C_NORMAL;
        }
        if (a.t == V_STR && b.t == V_BIG) {
            Value x = a;
            a = b;
            b = x;
            continue;
        }
        if (a.t == V_BIG && b.t == V_NUM) {
            *result = big_compare_number(a.u.s, b.u.n) == 0;
            return C_NORMAL;
        }
        if (a.t == V_NUM && b.t == V_BIG) {
            *result = big_compare_number(b.u.s, a.u.n) == 0;
            return C_NORMAL;
        }
        if (a.t == V_OBJ) {
            TRY(to_primitive(a, 'd', &a));
            continue;
        }
        if (b.t == V_OBJ) {
            TRY(to_primitive(b, 'd', &b));
            continue;
        }
        *result = 0;
        return C_NORMAL;
    }
    *result = 0; /* (a symbol equals only itself) */
    return C_NORMAL;
}

/* ---------------------------------------------------------------- properties */

static JsObj *SymbolProto, *BigIntProto;

/* Is a property key a symbol's? (those are left out of keys, for...in, JSON) */
static int is_symbol_key(const JsStr *k) { return k->len >= 2 && k->s[0] == '@' && k->s[1] == '@'; }

static JsObj *proto_of_primitive(Value v) {
    switch (v.t) {
    case V_SYM: return SymbolProto;
    case V_BIG: return BigIntProto;
    case V_STR: return StringProto;
    case V_NUM: return NumberProto;
    case V_BOOL: return BooleanProto;
    }
    return NULL;
}

static JsObj *make_function_proto(JsObj *f);

/* Typed arrays are arrays whose fn_kind says what their elements are:
   1 Int8 2 Uint8 3 Uint8Clamped 4 Int16 5 Uint16 6 Int32 7 Uint32 8 Float32 9 Float64. */
static double typed_coerce(int kind, double d) {
    switch (kind) {
    case 1: return (signed char)to_int32(d);
    case 2: return (unsigned char)to_int32(d);
    case 3: return is_nan(d) ? 0 : d < 0 ? 0 : d > 255 ? 255 : js_floor(d + 0.5);
    case 4: return (short)to_int32(d);
    case 5: return (unsigned short)to_int32(d);
    case 6: return to_int32(d);
    case 7: return to_uint32(d);
    case 8: return (double)(float)d;
    }
    return d;
}

/* ArrayBuffers (CL_BUFFER) hold bytes: extra, extra_len of them. A typed
   array made over one is a view of it: target is the buffer and magic the
   byte offset, and the buffer lists its views in bound/nbound (extra_cap
   slots; the collector drops views that died). A view keeps its elements
   in arr like any array, so reading is as quick as ever; writing an
   element writes its bytes too and refreshes the other views over them. */
static const int TYPED_BYTES[12] = {0, 1, 1, 1, 2, 2, 4, 4, 4, 8, 8, 8};
static int buffers_made; /* (the collector has views to prune) */

static int to_bigint(Value v, int from_ctor, Value *out);
static int big_kind(int kind) { return kind >= 10; } /* BigInt64, BigUint64 */
static Value big_from_u64(unsigned long long u, int is_signed) {
    Big b = {0};
    int neg = is_signed && (u >> 63);
    big_set_u64(&b, neg ? ~u + 1 : u);
    b.neg = neg;
    return v_big(big_store(&b));
}
static unsigned long long big_to_u64(Value v) {
    Big b;
    big_load(v.u.s, &b);
    big_as_n(&b, 64, 0);
    unsigned long long u = (b.n > 0 ? b.d[0] : 0) | (unsigned long long)(b.n > 1 ? b.d[1] : 0) << 32;
    big_free(&b);
    return u;
}

/* v as an element of such an array */
static int typed_value(int kind, Value v, Value *out) {
    if (big_kind(kind)) {
        TRY(to_bigint(v, 0, out));
        *out = big_from_u64(big_to_u64(*out), kind == 10);
        return C_NORMAL;
    }
    double d;
    TRY(to_number(v, &d));
    *out = v_num(typed_coerce(kind, d));
    return C_NORMAL;
}

static double typed_decode(int kind, const unsigned char *p) {
    switch (kind) {
    case 1: return (signed char)p[0];
    case 2: case 3: return p[0];
    case 4: { short v; memcpy(&v, p, 2); return v; }
    case 5: { unsigned short v; memcpy(&v, p, 2); return v; }
    case 6: { int v; memcpy(&v, p, 4); return v; }
    case 7: { unsigned v; memcpy(&v, p, 4); return v; }
    case 8: { float v; memcpy(&v, p, 4); return v; }
    }
    double v;
    memcpy(&v, p, 8);
    return v;
}

/* d already coerced to the kind */
static void typed_encode(int kind, double d, unsigned char *p) {
    switch (kind) {
    case 1: case 2: case 3: p[0] = (unsigned char)(int)d; return;
    case 4: case 5: { unsigned short v = (unsigned short)(int)d; memcpy(p, &v, 2); return; }
    case 6: { int v = (int)d; memcpy(p, &v, 4); return; }
    case 7: { unsigned v = (unsigned)d; memcpy(p, &v, 4); return; }
    case 8: { float v = (float)d; memcpy(p, &v, 4); return; }
    }
    memcpy(p, &d, 8);
}

static Value typed_read(int kind, const unsigned char *p) {
    if (!big_kind(kind)) return v_num(typed_decode(kind, p));
    unsigned long long u;
    memcpy(&u, p, 8);
    return big_from_u64(u, kind == 10);
}

static int is_view(JsObj *a) { return a->cls == CL_ARRAY && a->fn_kind && a->target && a->target->cls == CL_BUFFER; }

/* Bytes [from, to) of a buffer changed: re-read them into its views. */
static void buffer_changed(JsObj *buf, int from, int to, JsObj *except) {
    const unsigned char *bytes = buf->extra;
    for (int i = 0; i < buf->nbound; i++) {
        JsObj *v = buf->bound[i].u.o;
        if (v == except || !v->fn_kind) continue;
        int size = TYPED_BYTES[v->fn_kind], off = v->magic;
        int end = off + v->alen * size;
        if (to <= off || from >= end) continue;
        int first = from > off ? (from - off) / size : 0;
        int last = (to - off + size - 1) / size;
        if (last > v->alen) last = v->alen;
        for (int k = first; k < last; k++) {
            if (off + (k + 1) * size > buf->extra_len) break;
            v->arr[k] = typed_read(v->fn_kind, bytes + off + k * size);
        }
    }
}

/* Elements [from, to) of view a changed: write their bytes, tell the others. */
static void view_wrote(JsObj *a, int from, int to) {
    JsObj *buf = a->target;
    int size = TYPED_BYTES[a->fn_kind];
    if (to > a->alen) to = a->alen;
    for (int k = from; k < to; k++) {
        int at = a->magic + k * size;
        if (at + size > buf->extra_len) break;
        if (big_kind(a->fn_kind)) {
            unsigned long long u = a->arr[k].t == V_BIG ? big_to_u64(a->arr[k]) : 0;
            memcpy((unsigned char *)buf->extra + at, &u, 8);
            continue;
        }
        double d = a->arr[k].t == V_NUM ? a->arr[k].u.n : js_nan();
        d = typed_coerce(a->fn_kind, d);
        a->arr[k] = v_num(d);
        typed_encode(a->fn_kind, d, (unsigned char *)buf->extra + at);
    }
    buffer_changed(buf, a->magic + from * size, a->magic + to * size, a);
}

/* after a built-in rewrote a typed array's elements in place */
static void typed_touched(Value v) {
    if (v.t == V_OBJ && is_view(v.u.o)) view_wrote(v.u.o, 0, v.u.o->alen);
}

static int typed_put(JsObj *a, int index, Value v) {
    TRY(typed_value(a->fn_kind, v, &v)); /* (asked for even if there is no such element) */
    if (index < 0 || index >= a->alen) return C_NORMAL; /* fixed length */
    a->arr[index] = v;
    if (is_view(a)) view_wrote(a, index, index + 1);
    return C_NORMAL;
}

/* BROWSER_MISSING: report (once each) properties scripts look for and do
   not find on the browser's own objects (window, navigator, prototypes,
   elements): features the browser lacks. */
static int missing_on;
static JsObj *missing_document;
static char *missing_seen[1024];
static int missing_count;

static void note_missing(JsObj *o, JsStr *key, const char *how) {
    if (!missing_on || is_symbol_key(key) || key->index >= 0) return;
    int element = o->cls == CL_NODE && o->node && o != missing_document;
    if (!o->gc.builtin && !element) return;
    char what[96] = "";
    if (o == global_obj) strcpy(what, "window");
    else if (o == missing_document) strcpy(what, "document");
    else if (element) strcpy(what, "an element");
    else {
        Prop *own = own_prop(o, S_constructor), *n = NULL;
        if (o->cls == CL_FUNCTION) n = own_prop(o, S_name);
        else if (own && own->v.t == V_OBJ) n = own_prop(own->v.u.o, S_name);
        if (n && n->v.t == V_STR) {
            strncat_safe(what, n->v.u.s->s, 60);
            if (o->cls != CL_FUNCTION) strncat_safe(what, ".prototype", 12);
        } else {
            for (JsObj *p = o->proto; p && !n; p = p->proto) {
                Prop *c = own_prop(p, S_constructor);
                if (c && c->v.t == V_OBJ) n = own_prop(c->v.u.o, S_name);
            }
            strcpy(what, "a built-in ");
            strncat_safe(what, n && n->v.t == V_STR ? n->v.u.s->s : "object", 60);
        }
    }
    char line[200] = "";
    strncat_safe(line, what, 96);
    strncat_safe(line, ".", 2);
    strncat_safe(line, key->s, 90);
    for (int i = 0; i < missing_count; i++)
        if (!strcmp(missing_seen[i], line)) return;
    if (missing_count < 1024) {
        missing_seen[missing_count] = malloc(strlen(line) + 1);
        if (missing_seen[missing_count]) strcpy(missing_seen[missing_count++], line);
    }
    printf("[missing] %s (%s)\n", line, how);
}

static JsObj *make_function_proto(JsObj *f);
#include "js_object.c"

static void define_hidden(JsObj *o, const char *name, Value v) { prop_set_raw(o, intern_c(name), v, P_HIDDEN); }

static JsObj *new_object(void) { return obj_new_raw(CL_OBJECT, ObjectProto); }

static JsObj *new_array(int n) {
    JsObj *a = obj_new_raw(CL_ARRAY, ArrayProto);
    if (n) arr_reserve(a, n);
    return a;
}

static JsObj *GeneratorFunctionProto, *AsyncFunctionProto, *AsyncGeneratorFunctionProto;

static JsObj *make_function_proto(JsObj *f) {
    int generator = f->fn && (f->fn->flags & F_GENERATOR);
    JsObj *p = new_object();
    if (generator) p->proto = f->fn->flags & F_ASYNC ? AsyncGeneratorProto : GeneratorProto;
    else prop_set_raw(p, S_constructor, v_obj(f), P_HIDDEN);
    prop_set_raw(f, S_prototype, v_obj(p), P_HIDDEN | P_LOCKED);
    return p;
}

/* A function's length, name and prototype are made when first read (most
   functions never are). Anything looking at its own properties as such
   ("prototype" in f, hasOwnProperty, getOwnPropertyNames ...) makes them
   real first. */
static void function_own_props(JsObj *f) {
    if (!f || f->cls != CL_FUNCTION || (f->frozen & OF_NAMED) || f->proxy) return;
    Value v;
    if (!own_prop(f, S_length) && get_value(v_obj(f), S_length, &v) == C_NORMAL) prop_set_raw(f, S_length, v, P_HIDDEN | P_READONLY);
    if (!own_prop(f, S_name) && get_value(v_obj(f), S_name, &v) == C_NORMAL) prop_set_raw(f, S_name, v, P_HIDDEN | P_READONLY);
    if (f->fn && (f->fn_kind == FN_NORMAL || f->fn_kind >= FN_CLASS || (f->fn->flags & F_GENERATOR)) && !own_prop(f, S_prototype) && !(f->fn->flags & F_ASYNC && !(f->fn->flags & F_GENERATOR)))
        make_function_proto(f);
    f->frozen |= OF_NAMED;
}

/* A function's name, from the key it is kept under ("get " and so on before it). */
static JsStr *name_of_key(JsStr *key, const char *prefix) {
    if (!prefix && !is_symbol_key(key)) return key;
    Buf b = {0};
    if (prefix) buf_c(&b, prefix);
    if (is_private_key(key)) {
        const char *p = strchr(key->s + 3, '#');
        buf_c(&b, p ? p : "");
    } else if (is_symbol_key(key)) {
        int has;
        JsStr *d = symbol_description(key, &has);
        if (has) {
            buf_ch(&b, '[');
            buf_add(&b, d->s, d->len);
            buf_ch(&b, ']');
        }
    } else buf_add(&b, key->s, key->len);
    return buf_done(&b);
}

static void set_name(JsObj *f, JsStr *key, const char *prefix) { prop_set_raw(f, S_name, v_str(name_of_key(key, prefix)), P_HIDDEN | P_READONLY); }

static JsObj *make_native(const char *name, Native fn, int nargs, int magic) {
    JsObj *f = obj_new_raw(CL_FUNCTION, FunctionProto);
    f->native = fn;
    f->magic = magic | nargs << 16;
    f->fn_kind = FN_NONE;
    if (name) {
        prop_set_raw(f, S_length, v_num(nargs), P_HIDDEN | P_READONLY);
        prop_set_raw(f, S_name, v_str(intern_c(name)), P_HIDDEN | P_READONLY);
        f->frozen = OF_NAMED;
    }
    return f;
}

static JsObj *define_method(JsObj *o, const char *name, Native fn, int nargs, int magic) {
    JsObj *f = make_native(name, fn, nargs, magic);
    prop_set_raw(o, intern_c(name), v_obj(f), P_HIDDEN);
    return f;
}

static void define_getter(JsObj *o, const char *name, Native get, Native set, int magic) {
    char full[48] = "get ";
    int symbol = name[0] == '@' && name[1] == '@';
    strncat_safe(full, symbol ? "[Symbol." : "", 10);
    strncat_safe(full, symbol ? name + 2 : name, 30);
    strncat_safe(full, symbol ? "]" : "", 2);
    Prop *p = prop_add(o, intern_c(name));
    p->flags = P_ACCESSOR | P_HIDDEN;
    JsObj *g = make_native(full, get, 0, magic), *s = NULL;
    if (set) {
        full[0] = 's';
        s = make_native(full, set, 1, magic);
    }
    p = own_prop(o, intern_c(name));
    p->get = g;
    p->set = s;
}

#include "js_iterate.c"

/* ---------------------------------------------------------------- functions */

/* What a function needs to know before running its body: the names of
   its var declarations, and whether it uses `arguments`. */
typedef struct {
    JsStr **vars;
    int nvars;
    int uses_arguments;
    int strict;      /* its body starts with "use strict" */
    int hoists;      /* its body declares functions */
    int room;        /* how many variables its scope had, at the most */
    Ast *body;       /* (while collecting, in sloppy mode) */
} FnInfo;

static void collect_pattern_names(Ast *t, FnInfo *info);

static void add_var_name(FnInfo *info, JsStr *name) {
    for (int i = 0; i < info->nvars; i++) {
        if (info->vars[i] == name) return;
    }
    JsStr **v = realloc(info->vars, sizeof(JsStr *) * (size_t)(info->nvars + 1));
    if (!v) return;
    info->vars = v;
    info->vars[info->nvars++] = name;
}

static void collect_pattern_names(Ast *t, FnInfo *info) {
    if (!t) return;
    switch (t->type) {
    case N_IDENT: add_var_name(info, t->str); break;
    case N_ASSIGN: collect_pattern_names(t->a, info); break;
    case N_SPREAD: collect_pattern_names(t->a, info); break;
    case N_ARRAY:
        for (Ast *e = t->list; e; e = e->next) collect_pattern_names(e, info);
        break;
    case N_OBJECT:
        for (Ast *p = t->list; p; p = p->next) collect_pattern_names(p->b, info);
        break;
    }
}

static void scan_uses_arguments(Ast *n, FnInfo *info) {
    if (!n || info->uses_arguments) return;
    if (n->type == N_IDENT && n->str == S_arguments) {
        info->uses_arguments = 1;
        return;
    }
    if (n->type == N_FUNC && !(n->flags & F_ARROW)) return;
    if (n->type == N_FUNC && (n->flags & F_LAZY_ARGS)) { /* an arrow function's unparsed body uses it */
        info->uses_arguments = 1;
        return;
    }
    if (n->type == N_CLASS) { /* (what it extends and its computed names belong to this function) */
        scan_uses_arguments(n->a, info);
        for (Ast *m = n->list; m; m = m->next)
            if (m->flags & F_COMPUTED) scan_uses_arguments(m->a, info);
        return;
    }
    scan_uses_arguments(n->a, info);
    scan_uses_arguments(n->b, info);
    scan_uses_arguments(n->c, info);
    scan_uses_arguments(n->d, info);
    for (Ast *c = n->list; c; c = c->next) scan_uses_arguments(c, info);
}

/* A statement list directly declares `name` with let, const or class. */
static int declares_lexically(Ast *first, JsStr *name) {
    for (Ast *s = first; s; s = s->next) {
        if (s->type == N_CLASSDECL && s->a && s->a->str == name) return 1;
        if (s->type != N_VAR || s->op == 'v') continue;
        for (Ast *d = s->list; d; d = d->next)
            if (d->a && d->a->type == N_IDENT && d->a->str == name) return 1;
    }
    return 0;
}

static void collect_vars(Ast *n, FnInfo *info) {
    if (!n) return;
    switch (n->type) {
    case N_FUNCDECL: /* (only met inside a block: the top ones are declared as functions) */
        if (info->body && n->a && n->a->str && !(n->a->flags & (F_ASYNC | F_GENERATOR)) && !declares_lexically(info->body->list, n->a->str)) {
            n->flags |= F_LEXICAL; /* (exec gives the variable its value) */
            add_var_name(info, n->a->str);
        }
        return;
    case N_VAR:
        if (n->op == 'v') {
            for (Ast *d = n->list; d; d = d->next) collect_pattern_names(d->a, info);
        }
        return;
    case N_BLOCK:
        for (Ast *s = n->list; s; s = s->next)
            if (s->type != N_FUNCDECL || n != info->body) collect_vars(s, info);
        return;
    case N_IF: collect_vars(n->b, info); collect_vars(n->c, info); return;
    case N_FOR: collect_vars(n->a, info); collect_vars(n->d, info); return;
    case N_FORIN: collect_vars(n->a, info); collect_vars(n->d, info); return;
    case N_WHILE: collect_vars(n->b, info); return;
    case N_DOWHILE: collect_vars(n->a, info); return;
    case N_TRY: collect_vars(n->a, info); collect_vars(n->c, info); collect_vars(n->d, info); return;
    case N_LABEL: collect_vars(n->a, info); return;
    case N_SWITCH:
        for (Ast *c = n->list; c; c = c->next) {
            for (Ast *s = c->list; s; s = s->next) collect_vars(s, info);
        }
        return;
    }
}

static FnInfo *function_info(Ast *fn) {
    if (fn->cache) return fn->cache;
    FnInfo *info = arena_alloc(sizeof(FnInfo));
    if (!(fn->flags & F_EXPR_BODY)) {
        info->body = fn->a;
        collect_vars(fn->a, info);
        for (Ast *s = fn->a ? fn->a->list : NULL; s && !info->hoists; s = s->next) info->hoists = s->type == N_FUNCDECL;
    }
    info->room = info->nvars + 1;
    for (Ast *p = fn->list; p; p = p->next) info->room++;
    if (info->room > 64) info->room = 64;
    if (!(fn->flags & F_EXPR_BODY) && fn->a && fn->a->list && fn->a->list->type == N_EXPR && fn->a->list->a->type == N_STR &&
        fn->a->list->a->str->len == 10 && !memcmp(fn->a->list->a->str->s, "use strict", 10))
        info->strict = 1;
    if (!(fn->flags & F_ARROW)) {
        scan_uses_arguments(fn->a, info);
        for (Ast *p = fn->list; p; p = p->next) scan_uses_arguments(p, info);
    }
    fn->cache = info;
    return info;
}

static unsigned closures_made; /* (a loop's variables need a fresh scope each turn only if something may have kept the last) */

static JsObj *make_closure(Ast *fn, Frame *f) {
    closures_made++;
    JsObj *o = obj_new_raw(CL_FUNCTION, !(fn->flags & (F_GENERATOR | F_ASYNC)) ? FunctionProto
                                        : !(fn->flags & F_GENERATOR)           ? AsyncFunctionProto
                                        : fn->flags & F_ASYNC                  ? AsyncGeneratorFunctionProto : GeneratorFunctionProto);
    o->fn = fn;
    o->scope = f->env;
    o->fn_kind = (fn->flags & F_ARROW) ? FN_ARROW : (fn->flags & F_METHOD) ? FN_METHOD : FN_NORMAL;
    int lazy = fn->a && fn->a->type == N_LAZY; /* (not parsed yet: its strictness was noted when skimmed) */
    o->strict = (unsigned char)(f->strict || (lazy ? (fn->flags & F_LAZY_STRICT) != 0 : function_info(fn)->strict));
    if (fn->flags & F_ARROW) {
        if (f->derived) o->strict |= 2;
        else o->this_val = f->this_v;
        o->home = f->home;
        o->target = f->new_target;
    }
    return o;
}

static int eval(Ast *n, Frame *f, Value *out);
static int exec(Ast *n, Frame *f, Value *out);
static int exec_list(Ast *first, Frame *f, Value *out);
static int exec_statements(Ast *first, Frame *f, Value *out);
static void hoist_functions(Ast *first, Frame *f);
static int construct(JsObj *fo, Value *args, int argc, JsObj *new_target, Value *out);

/* What custom elements have to be told about changes a built-in made to
   the page: done as it returns (js_elements.c). */
static int reactions_n, reactions_base;
static void run_reactions(void);

/* The text around a call (which script it was in is not known: those are
   shown that have a "(" there). */
static void trace_around(int at) {
    int shown = 0;
    for (KeptSource *k = kept_sources; k && at > 0 && shown < 3; k = k->next) {
        const char *s = k->text;
        int len = (int)strlen(s);
        if (at >= len || (s[at] != '(' && s[at] != '`')) continue;
        printf("[around] ");
        for (int i = at > 300 ? at - 300 : 0; i < len && i < at + 200; i++) printf("%c", s[i] < 32 ? ' ' : s[i]);
        printf("\n");
        shown++;
    }
}

static void trace_stack(void) { /* the functions running, innermost first */
    printf("[stack] functions running (where each starts):");
    int top = js_frame_depth < JS_FRAMES ? js_frame_depth : JS_FRAMES;
    for (int i = top - 1; i >= 0 && i >= top - 12; i--) {
        Ast *fn = js_frames[i];
        printf(" %d", fn && fn->cache_len > 0 ? fn->cache_len - 1 : -1);
    }
    printf("\n");
}

static void trace_throw(const char *msg) {
    static char last[200];
    static int again;
    if (!strncmp(msg, last, sizeof(last) - 1)) {
        if (++again > 3) return;
    } else {
        if (again > 3) printf("[throw] (the same %d times)\n", again);
        again = 0;
        strncpy(last, msg, sizeof(last) - 1);
    }
    printf("[throw] %s (last call at character %d)\n", msg, js_call_pos);
    trace_stack();
    trace_around(js_call_pos);
}

/* (once in 1024 steps, or when something is wrong) */
static int page_left(void); /* (browser.c) */
__attribute__((noinline)) static int check_limits_now(void) {
    if (js_abort) return C_THROW;
    if (js_oom) {
        js_abort = 1;
        js_exception = v_str(str_c("the script ran out of memory"));
        return C_THROW;
    }
    if (js_steps > js_step_limit || (js_deadline && uptime_ms() > js_deadline)) {
        js_abort = 1;
        char text[140] = "the script ran too long and was stopped (at line ";
        char t[16];
        number_to_text(js_exec_line, t);
        strncat_safe(text, t, 12);
        strncat_safe(text, ", last call at character ", 26);
        number_to_text(js_call_pos, t);
        strncat_safe(text, t, 12);
        strncat_safe(text, ")", 2);
        if (getenv("BROWSER_TRACE")) trace_stack();
        js_exception = v_str(str_c(text));
        return C_THROW;
    }
    page_breathe();
    if (page_left()) { /* the user went elsewhere and has waited long enough */
        js_abort = 1;
        js_exception = v_str(str_c("the page was left while the script ran"));
        return C_THROW;
    }
    return C_NORMAL;
}

static inline int check_limits(void) {
    return (((++js_steps & 1023) != 0) & !js_abort & !js_oom) ? C_NORMAL : check_limits_now();
}

static int bind_pattern(Ast *t, Value v, Frame *f, int mode);

/* Run a JavaScript function's body. */
static int run_function_body(JsObj *fo, Value this_v, Value *args, int argc, JsObj *new_target, Value *ret);

static int run_function(JsObj *fo, Value this_v, Value *args, int argc, JsObj *new_target, Value *ret) {
    if (js_frame_depth < JS_FRAMES) js_frames[js_frame_depth] = fo->fn;
    js_frame_depth++;
    int r;
    if (!new_target && fo->fn && (fo->fn->flags & F_GENERATOR)) r = coro_make_generator(fo, this_v, args, argc, ret);
    else if (!new_target && fo->fn && (fo->fn->flags & F_ASYNC)) r = coro_run_async(fo, this_v, args, argc, ret);
    else r = run_function_body(fo, this_v, args, argc, new_target, ret);
    js_frame_depth--;
    return r;
}

static int run_function_body(JsObj *fo, Value this_v, Value *args, int argc, JsObj *new_target, Value *ret) {
    char here;
    if (js_stack_base - &here > js_stack_room) return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    TRY(check_limits());
    Ast *fn = fo->fn;
    if (fn->a && fn->a->type == N_LAZY && parse_lazy_body(fn) != 0) { /* first call: parse the body now */
        return throw_error(SyntaxErrorProto, parse_error);
    }
    FnInfo *info = function_info(fn);
    Env *env = env_new_for(fo->scope, info->room);
    Frame fr;
    fr.env = env;
    fr.var_env = env;
    fr.derived = 0;
    fr.func = fo;
    fr.args = args;
    fr.argc = argc;
    if (fo->fn_kind == FN_ARROW) {
        fr.this_v = fo->this_val;
        fr.home = fo->home;
        fr.new_target = fo->target;
        fr.derived = fo->strict >> 1;
    } else {
        fr.this_v = this_v;
        fr.home = fo->home;
        fr.new_target = new_target;
        /* sloppy mode: a missing this is the global object */
        if (!fo->strict && this_v.t != V_OBJ && global_obj) fr.this_v = is_nullish(this_v) ? v_obj(global_obj) : v_obj(to_object_or_null(this_v));
        if (fo->fn_kind == FN_DERIVED && new_target) { /* super() makes `this` */
            fr.derived = 1;
            env_define(env, S_this, v_hole(), 0);
            env_define(env, S_super, v_obj(fo), 1);
        }
    }
    fr.strict = fo->strict & 1;
    if (info->uses_arguments) {
        JsObj *a = obj_new_raw(CL_ARGUMENTS, ObjectProto);
        arr_reserve(a, argc);
        for (int i = 0; i < argc; i++) arr_push(a, args[i]);
        Prop *values = own_prop(ArrayProto, S_iterator); /* (arguments is iterable, like an array) */
        if (values) prop_set_raw(a, S_iterator, values->v, P_HIDDEN);
        if (!fo->strict) prop_set_raw(a, S_callee, v_obj(fo), P_HIDDEN);
        env_define(env, S_arguments, v_obj(a), 0);
    }
    if (env->n) {
        for (int i = 0; i < info->nvars; i++) env_define(env, info->vars[i], v_undef(), 0);
    } else {
        for (int i = 0; i < info->nvars; i++) env_add(env, info->vars[i], v_undef(), 0); /* (each is in the list once) */
    }
    int i = 0;
    for (Ast *p = fn->list; p; p = p->next, i++) {
        if (p->type == N_SPREAD) {
            JsObj *rest = new_array(argc > i ? argc - i : 0);
            for (int k = i; k < argc; k++) arr_push(rest, args[k]);
            TRY(bind_pattern(p->a, v_obj(rest), &fr, 'l'));
            break;
        }
        if (p->type == N_IDENT) env_define(env, p->str, i < argc ? args[i] : v_undef(), 0);
        else TRY(bind_pattern(p, i < argc ? args[i] : v_undef(), &fr, 'l'));
    }
    if (fn->flags & F_EXPR_BODY) return eval(fn->a, &fr, ret);
    Value v = v_undef();
    Ast *body = fn->a ? fn->a->list : NULL;
    if (info->hoists) hoist_functions(body, &fr);
    int r = exec_statements(body, &fr, &v);
    if (env->n > info->room && info->room < 64) info->room = env->n < 64 ? env->n : 64;
    if (r == C_THROW) return r;
    *ret = r == C_RETURN ? v : v_undef();
    if (fr.derived && new_target && ret->t != V_OBJ) { /* what is made is `this`, which super() must have made */
        if (ret->t != V_UNDEF) return throw_type("Derived constructors may only return object or undefined", NULL, NULL);
        Value *made = env_slot(env, S_this);
        if (is_hole(*made)) return throw_error(ReferenceErrorProto, "Must call super constructor in derived class before accessing 'this' or returning from derived constructor");
        *ret = *made;
    }
    return C_NORMAL;
}

static int is_constructor(Value v) {
    if (v.t != V_OBJ || v.u.o->cls != CL_FUNCTION) return 0;
    JsObj *f = v.u.o;
    if (f->proxy) return f->extra_len; /* (as its target was when it was made) */
    if (f->target && !f->fn && !f->native) return is_constructor(v_obj(f->target));
    if (f->fn && (f->fn->flags & (F_GENERATOR | F_ASYNC))) return 0;
    return f->fn_kind == FN_NORMAL || f->fn_kind >= FN_CLASS;
}

/* Too deep in the C stack to call anything more? (built-in functions can
   call each other in a cycle without passing through run_function) */
static int stack_exhausted(void) {
    char here;
    return js_stack_base && js_stack_base - &here > js_stack_room + 100000;
}

static int call_function(JsObj *fo, Value this_v, Value *args, int argc, Value *ret) {
    if (!fo || fo->cls != CL_FUNCTION) return throw_type("not a function", NULL, NULL);
    if (stack_exhausted()) {
        if (js_trace_throws) {
            Prop *p = own_prop(fo, S_name);
            printf("[deep] calling %s %s\n", fo->native ? "built-in" : "function",
                   p && p->v.t == V_STR ? p->v.u.s->s : fo->fn && fo->fn->str ? fo->fn->str->s : "(anonymous)");
        }
        return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    }
    if (fo->proxy) return proxy_call(fo, this_v, args, argc, ret);
    if (fo->native) {
        JsObj *saved = native_new_target;
        native_new_target = NULL;
        TRY(check_limits());
        int r = fo->native(fo, this_v, args, argc, ret);
        native_new_target = saved;
        if (reactions_n > reactions_base) run_reactions();
        return r;
    }
    if (fo->target && !fo->fn) { /* a bound function */
        int total = fo->nbound + argc;
        Value small[16], *all = total <= 16 ? small : malloc(sizeof(Value) * (size_t)total);
        if (!all) return throw_error(RangeErrorProto, "out of memory");
        for (int i = 0; i < fo->nbound; i++) all[i] = fo->bound[i];
        for (int i = 0; i < argc; i++) all[fo->nbound + i] = args[i];
        if (all != small) gc_extra_add(all, sizeof(Value) * (size_t)total);
        int r = call_function(fo->target, fo->this_val, all, total, ret);
        free_args(all, small);
        return r;
    }
    if (fo->fn_kind == FN_CLASS || fo->fn_kind == FN_DERIVED) return throw_type("Class constructor cannot be invoked without 'new'", NULL, NULL);
    return run_function(fo, this_v, args, argc, NULL, ret);
}

/* ---------------------------------------------------------------- variables */

/* hint: where this bit of the program found the name the last time. (It is
   only believed if the name is there; and a scope's filter tells at once,
   nearly always, that a nearer one does not have it.) */
static inline Value *lookup_at(Env *e, JsStr *name, Env **where, int *hint) {
    unsigned long long bit = name_bit(name);
    for (; e; e = e->parent) {
        if (e->object) {
            Prop *p = own_prop_at(e->object, name, hint);
            if (p) {
                *where = e;
                return &p->v;
            }
        } else if (e->filter & bit) {
            unsigned h = (unsigned)*hint;
            Value *slot;
            if (h < (unsigned)e->n && e->names[h] == name) slot = &e->vals[h];
            else if ((slot = env_search(e, name)) != NULL) *hint = (int)(slot - e->vals);
            if (slot) {
                *where = e;
                return slot;
            }
        }
    }
    return NULL;
}

static Value *lookup(Env *e, JsStr *name, Env **where) {
    Env *found;
    int hint = 0;
    return lookup_at(e, name, where ? where : &found, &hint);
}

static int not_defined(JsStr *name) {
    Buf m = {0};
    buf_add(&m, name->s, name->len);
    buf_c(&m, " is not defined");
    int r = throw_error(ReferenceErrorProto, m.p);
    free(m.p);
    return r;
}

static int read_variable(JsStr *name, Frame *f, Value *out, int *hint) {
    Env *where;
    Value *slot = lookup_at(f->env, name, &where, hint);
    if (!slot) {
        if (name == S_undefined) {
            *out = v_undef();
            return C_NORMAL;
        }
        int has;
        if (global_obj->proto) { /* (the global object may have inherited it) */
            TRY(has_prop(global_obj, name, &has));
            if (has) return get_from(global_obj, name, v_obj(global_obj), out);
        }
        if (named_element(name, out)) return C_NORMAL;
        return not_defined(name);
    }
    if (where->object) {
        /* the global object: its properties may be accessors */
        Prop *p = (Prop *)((char *)slot - __builtin_offsetof(Prop, v));
        if (p->flags & P_ACCESSOR) return get_from(where->object, name, v_obj(where->object), out);
    }
    str_shared(*slot);
    *out = *slot;
    return C_NORMAL;
}

static int write_variable(JsStr *name, Value v, Frame *f, int *hint) {
    Env *where;
    Value *slot = lookup_at(f->env, name, &where, hint);
    if (!slot) {
        int has = 0;
        if (f->strict) TRY(has_prop(global_obj, name, &has));
        if (f->strict && !has) return not_defined(name);
        return set_prop(v_obj(global_obj), name, v, f->strict); /* an undeclared variable becomes global */
    }
    if (where->object) return set_prop(v_obj(where->object), name, v, f->strict);
    int index = (int)(slot - where->vals);
    if (where->consts[index] == 2 && !f->strict) return C_NORMAL; /* (a function expression's own name) */
    if (where->consts[index]) return throw_type("Assignment to constant variable.", NULL, NULL);
    *slot = v;
    return C_NORMAL;
}

/* Evaluate what is being stored under a name: an anonymous function or
   class takes it. (The name of a function is left on its tree node, as
   most are never asked for theirs.) */
static int eval_class(Ast *c, Frame *f, JsStr *name, Value *out);
static int eval_named(Ast *n, Frame *f, JsStr *name, Value *out) {
    if (n->type == N_CLASS && !n->str) return eval_class(n, f, name, out);
    if (n->type == N_FUNC && !n->str && !is_symbol_key(name)) {
        if (!n->d) n->d = (Ast *)name;
        if (n->d == (Ast *)name) {
            *out = v_obj(make_closure(n, f));
            return C_NORMAL;
        }
    }
    TRY(eval(n, f, out));
    if (n->type == N_FUNC && !n->str) set_name(out->u.o, name, NULL);
    return C_NORMAL;
}

/* `this`, where it is in the scope (a derived class's constructor, and arrow functions in one) */
static int read_this(Frame *f, Value *out) {
    *out = f->this_v;
    if (!f->derived) return C_NORMAL;
    Value *slot = lookup(f->env, S_this, NULL);
    if (!slot || is_hole(*slot)) return throw_error(ReferenceErrorProto, "Must call super constructor in derived class before accessing 'this' or returning from derived constructor");
    *out = *slot;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- private names (#x) */

static int private_key(JsStr *name, Frame *f, JsStr **key) {
    Value *slot = lookup(f->env, name, NULL);
    if (!slot || slot->t != V_SYM) return throw_error(SyntaxErrorProto, "a private name is used that no class around it declares");
    *key = slot->u.s;
    return C_NORMAL;
}

/* (the methods are kept on the prototype, the fields on the object itself) */
static Prop *private_prop(Value obj, JsStr *key) {
    if (obj.t != V_OBJ) return NULL;
    for (JsObj *p = obj.u.o; p; p = p->proxy ? NULL : p->proto) {
        Prop *pr = own_prop(p, key);
        if (pr) return pr;
    }
    return NULL;
}

static int private_get(Value obj, JsStr *name, Frame *f, Value *out) {
    JsStr *key;
    TRY(private_key(name, f, &key));
    Prop *p = private_prop(obj, key);
    if (!p) return throw_type("Cannot read private member ", name->s, " from an object whose class did not declare it");
    if (p->flags & P_ACCESSOR) {
        if (!p->get) return throw_type("'", name->s, "' was defined without a getter");
        return call_function(p->get, obj, NULL, 0, out);
    }
    *out = p->v;
    return C_NORMAL;
}

static int private_put(Value obj, JsStr *name, Value v, Frame *f) {
    JsStr *key;
    TRY(private_key(name, f, &key));
    Prop *p = private_prop(obj, key);
    if (!p) return throw_type("Cannot write private member ", name->s, " to an object whose class did not declare it");
    if (p->flags & P_ACCESSOR) {
        Value ignored;
        if (!p->set) return throw_type("'", name->s, "' was defined without a setter");
        return call_function(p->set, obj, &v, 1, &ignored);
    }
    if (p->flags & P_READONLY) return throw_type("Private method '", name->s, "' is not writable");
    p->v = v;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- references */

/* Something that can be assigned to, its parts evaluated. */
typedef struct {
    Ast *t;
    Value base, key;
    JsObj *super; /* super.x: where the looking starts (base is `this`) */
} Ref;

static int super_base(Frame *f, JsObj **base) {
    if (!f->home) return throw_error(SyntaxErrorProto, "'super' keyword unexpected here");
    return get_proto(f->home, base);
}

static int ref_make(Ast *t, Frame *f, Ref *r) {
    r->t = t;
    r->base = r->key = v_undef();
    r->super = NULL;
    if (t->type != N_MEMBER && t->type != N_INDEX) return C_NORMAL;
    if (t->a->type == N_SUPER) {
        TRY(read_this(f, &r->base));
        if (t->type == N_INDEX) TRY(eval(t->b, f, &r->key));
        TRY(super_base(f, &r->super));
        if (!r->super) return throw_type("Cannot read properties of null", NULL, NULL);
        return C_NORMAL;
    }
    TRY(eval(t->a, f, &r->base));
    if (t->type == N_INDEX) TRY(eval(t->b, f, &r->key));
    return C_NORMAL;
}

static int ref_get(Ref *r, Frame *f, Value *out) {
    Ast *t = r->t;
    if (t->type == N_IDENT) return read_variable(t->str, f, out, &t->cache_len);
    if (t->type != N_MEMBER && t->type != N_INDEX) return throw_error(ReferenceErrorProto, "Invalid left-hand side in assignment");
    if (t->flags & F_PRIVATE) return private_get(r->base, t->str, f, out);
    if (!r->super) {
        if (t->type == N_MEMBER) return get_value_at(r->base, t->str, out, &t->cache_len);
        if (r->key.t == V_OBJ && !is_nullish(r->base)) { /* (the key is converted once, for reading and writing) */
            JsStr *k;
            TRY(to_key(r->key, &k));
            r->key = key_value(k);
        }
        return get_index(r->base, r->key, out);
    }
    JsStr *k = t->str;
    if (t->type == N_INDEX) TRY(to_key(r->key, &k));
    return get_from(r->super, k, r->base, out);
}

static int ref_put(Ref *r, Value v, Frame *f) {
    Ast *t = r->t;
    if (t->type == N_IDENT) return write_variable(t->str, v, f, &t->cache_len);
    if (t->type != N_MEMBER && t->type != N_INDEX) return throw_error(ReferenceErrorProto, "Invalid left-hand side in assignment");
    if (t->flags & F_PRIVATE) return private_put(r->base, t->str, v, f);
    if (t->type == N_MEMBER && !r->super && r->base.t == V_OBJ && r->base.u.o->cls == CL_OBJECT && !r->base.u.o->proxy) {
        Prop *p = own_prop_at(r->base.u.o, t->str, &t->cache_len);
        if (p && !(p->flags & (P_ACCESSOR | P_READONLY))) {
            p->v = v;
            return C_NORMAL;
        }
    }
    if (!r->super) return t->type == N_MEMBER ? set_prop(r->base, t->str, v, f->strict) : set_index(r->base, r->key, v, f->strict);
    JsStr *k = t->str;
    int ok;
    if (t->type == N_INDEX) TRY(to_key(r->key, &k));
    TRY(set_on(r->super, k, v, r->base, &ok));
    return ok || !f->strict ? C_NORMAL : cannot_set(r->base, k);
}

/* ---------------------------------------------------------------- patterns */

static int bind_pattern(Ast *t, Value v, Frame *f, int mode);

/* An element of a pattern: where it goes is worked out before its value is
   asked for. */
static int element_ref(Ast *e, Frame *f, int mode, Ref *r) {
    Ast *t = e->type == N_ASSIGN || e->type == N_SPREAD ? e->a : e;
    r->t = NULL;
    return mode || (t->type != N_MEMBER && t->type != N_INDEX) ? C_NORMAL : ref_make(t, f, r);
}

static int element_bind(Ast *e, Ref *r, Value v, Frame *f, int mode) {
    if (!r->t) return bind_pattern(e, v, f, mode);
    if (e->type == N_ASSIGN && v.t == V_UNDEF) TRY(eval(e->b, f, &v));
    return ref_put(r, v, f);
}

/* Bind or assign a target: mode 0 assigns, 'v' / 'l' / 'c' declares. */
static int bind_pattern(Ast *t, Value v, Frame *f, int mode) {
    switch (t->type) {
    case N_IDENT:
        if (mode == 'l' || mode == 'c') {
            env_define(f->env, t->str, v, mode == 'c');
            return C_NORMAL;
        }
        if (mode == 'v') {
            Value *slot = lookup(f->var_env, t->str, NULL);
            if (slot && f->var_env->object == NULL) {
                *slot = v;
                return C_NORMAL;
            }
        }
        return write_variable(t->str, v, f, &t->cache_len);
    case N_MEMBER: case N_INDEX: {
        Ref r;
        TRY(ref_make(t, f, &r));
        return ref_put(&r, v, f);
    }
    case N_ASSIGN: /* a default value */
        if (v.t == V_UNDEF) TRY(t->a->type == N_IDENT ? eval_named(t->b, f, t->a->str, &v) : eval(t->b, f, &v));
        return bind_pattern(t->a, v, f, mode);
    case N_ARRAY: {
        Iter it;
        TRY(iter_open(v, &it));
        for (Ast *e = t->list; e; e = e->next) {
            Value item = v_undef();
            Ref ref;
            int done, r;
            if (e->type == N_HOLE) {
                TRY(iter_next(&it, &item, &done));
                continue;
            }
            r = element_ref(e, f, mode, &ref);
            if (r != C_NORMAL) return iter_close(&it, r);
            if (e->type == N_SPREAD) {
                JsObj *rest = new_array(0);
                for (;;) {
                    TRY(iter_next(&it, &item, &done));
                    if (done) break;
                    arr_push(rest, item);
                    if (js_oom) return check_limits();
                }
                return ref.t ? ref_put(&ref, v_obj(rest), f) : bind_pattern(e->a, v_obj(rest), f, mode);
            }
            TRY(iter_next(&it, &item, &done));
            r = element_bind(e, &ref, item, f, mode);
            if (r != C_NORMAL) return iter_close(&it, r);
        }
        return iter_close(&it, C_NORMAL);
    }
    case N_OBJECT: {
        if (is_nullish(v)) return throw_type("Cannot destructure '", v.t == V_NULL ? "null" : "undefined", "' as it is null or undefined");
        JsStr *used[64];
        int nused = 0;
        for (Ast *p = t->list; p; p = p->next) {
            Ref ref;
            if (p->flags & F_SPREAD) {
                JsObj *rest = new_object();
                TRY(element_ref(p->b, f, mode, &ref));
                TRY(copy_properties(rest, v, used, nused, 0));
                TRY(element_bind(p->b, &ref, v_obj(rest), f, mode));
                continue;
            }
            JsStr *key = p->str;
            if (p->flags & F_COMPUTED) {
                Value k;
                TRY(eval(p->a, f, &k));
                TRY(to_key(k, &key));
            }
            if (nused < 64) used[nused++] = key;
            Value item;
            TRY(element_ref(p->b, f, mode, &ref));
            TRY(get_value(v, key, &item));
            TRY(element_bind(p->b, &ref, item, f, mode));
        }
        return C_NORMAL;
    }
    }
    return throw_error(SyntaxErrorProto, "Invalid destructuring target");
}

/* ---------------------------------------------------------------- classes */

/* One field of a class, on the object it is for. */
static int define_field(JsObj *o, JsStr *key, Value v) {
    if (is_private_key(key)) {
        if (own_prop(o, key)) return throw_type("Cannot initialize a private field twice on the same object", NULL, NULL);
        prop_add(o, key)->v = v;
        return C_NORMAL;
    }
    if (o->cls == CL_OBJECT && !o->proxy && !o->frozen) {
        prop_set_raw(o, key, v, 0);
        return C_NORMAL;
    }
    return create_data_strict(o, key, v);
}

/* The instance fields of a class (cls->bound: their computed names). */
static int init_fields(JsObj *cls, Value this_v) {
    Ast *c = cls->extra;
    if (!c || !cls->acap || this_v.t != V_OBJ) return C_NORMAL; /* (acap: how many it has) */
    Frame fr;
    memset(&fr, 0, sizeof(fr));
    fr.env = cls->scope;
    fr.var_env = cls->scope;
    fr.this_v = this_v;
    fr.home = cls->home;
    fr.func = cls;
    fr.strict = 1;
    int computed = 0;
    for (Ast *m = c->list; m; m = m->next) {
        if (!(m->flags & F_FIELD) || (m->flags & F_STATIC)) continue;
        JsStr *key = m->str;
        if (m->flags & F_PRIVATE) TRY(private_key(m->str, &fr, &key));
        if (m->flags & F_COMPUTED) key = cls->bound[computed++].u.s;
        Value v = v_undef();
        if (m->b) TRY(eval_named(m->b, &fr, key, &v));
        TRY(define_field(this_v.u.o, key, v));
    }
    return C_NORMAL;
}

static int private_count;

static int eval_class(Ast *c, Frame *f, JsStr *name, Value *out) {
    closures_made++;
    Env *scope = env_new(f->env);
    Frame cf = *f;
    cf.env = scope;
    cf.strict = 1;
    Ast *ctor_ast = NULL;
    int nfields = 0, ncomputed = 0;
    for (Ast *m = c->list; m; m = m->next) {
        if (m->flags & F_CTOR) ctor_ast = m->b;
        if ((m->flags & F_PRIVATE) && !env_slot(scope, m->str)) { /* a new private name each time the class is made */
            char t[16];
            Buf b = {0};
            number_to_text(++private_count, t);
            buf_c(&b, "@@#");
            buf_c(&b, t);
            buf_add(&b, m->str->s, m->str->len);
            env_define(scope, m->str, v_sym(interned(buf_done(&b))), 1);
        }
        if ((m->flags & F_FIELD) && !(m->flags & F_STATIC)) {
            nfields++;
            ncomputed += (m->flags & F_COMPUTED) != 0;
        }
    }
    Value parent = v_undef();
    JsObj *proto_parent = ObjectProto, *ctor_parent = FunctionProto;
    if (c->a) {
        TRY(eval(c->a, &cf, &parent));
        if (parent.t == V_NULL) proto_parent = NULL;
        else {
            if (!is_constructor(parent)) return throw_type("Class extends value is not a constructor or null", NULL, NULL);
            Value pp;
            TRY(get_value(parent, S_prototype, &pp));
            if (pp.t != V_OBJ && pp.t != V_NULL) return throw_type("Class extends value does not have valid prototype property", NULL, NULL);
            proto_parent = pp.t == V_OBJ ? pp.u.o : NULL;
            ctor_parent = parent.u.o;
        }
    }
    if (!ctor_ast) { /* a default constructor (op 'D'; construct() knows what a derived class's does) */
        if (!c->b) {
            c->b = arena_alloc(sizeof(Ast));
            c->b->type = N_FUNC;
            c->b->op = 'D';
            c->b->flags = F_METHOD;
            c->b->a = arena_alloc(sizeof(Ast));
            c->b->a->type = N_BLOCK;
        }
        ctor_ast = c->b;
    }
    JsObj *cls = obj_new_raw(CL_FUNCTION, ctor_parent);
    cls->strict = 1;
    cls->fn = ctor_ast;
    cls->scope = scope;
    cls->fn_kind = c->a ? FN_DERIVED : FN_CLASS;
    cls->extra = c;
    JsObj *proto = obj_new_raw(CL_OBJECT, proto_parent);
    cls->home = proto;
    Value length;
    TRY(get_value(v_obj(cls), S_length, &length));
    prop_set_raw(cls, S_length, length, P_HIDDEN | P_READONLY);
    set_name(cls, c->str ? c->str : name ? name : S_empty, NULL);
    prop_set_raw(cls, S_prototype, v_obj(proto), P_HIDDEN | P_READONLY | P_LOCKED);
    cls->frozen |= OF_NAMED;
    prop_set_raw(proto, S_constructor, v_obj(cls), P_HIDDEN);
    JsObj *static_keys = NULL;
    if (ncomputed) {
        cls->bound = malloc(sizeof(Value) * (size_t)ncomputed);
        if (!cls->bound) return throw_error(RangeErrorProto, "out of memory");
    }
    for (Ast *m = c->list; m; m = m->next) { /* methods and computed names, in order */
        if (m->flags & F_CTOR) continue;
        JsObj *target = (m->flags & F_STATIC) ? cls : proto;
        JsStr *key = m->str;
        if (m->flags & F_PRIVATE) TRY(private_key(m->str, &cf, &key));
        if ((m->flags & F_COMPUTED) && m->a) {
            Value k;
            TRY(eval(m->a, &cf, &k));
            TRY(to_key(k, &key));
            if (m->flags & F_FIELD) {
                if (m->flags & F_STATIC) {
                    if (!static_keys) static_keys = new_array(0);
                    arr_push(static_keys, v_sym(key));
                } else cls->bound[cls->nbound++] = v_sym(key);
            }
        }
        if (m->flags & F_FIELD) continue;
        JsObj *method = make_closure(m->b, &cf);
        method->home = target;
        method->fn_kind = FN_METHOD;
        int accessor = m->flags & (F_GETTER | F_SETTER);
        if (accessor || (m->flags & (F_COMPUTED | F_PRIVATE))) set_name(method, key, !accessor ? NULL : m->flags & F_GETTER ? "get " : "set ");
        if (m->flags & F_PRIVATE) {
            Prop *p = prop_add(target, key);
            p->flags = P_HIDDEN | (accessor ? P_ACCESSOR : P_READONLY);
            if (m->flags & F_GETTER) p->get = method;
            else if (m->flags & F_SETTER) p->set = method;
            else p->v = v_obj(method);
            continue;
        }
        Desc d = {accessor ? D_ENUMERABLE | D_CONFIGURABLE | (m->flags & F_GETTER ? D_GET : D_SET) : D_ALL_DATA, P_HIDDEN, v_obj(method), method, method};
        int ok;
        TRY(define_own(target, key, &d, &ok));
        if (!ok) return throw_type("Cannot redefine property: ", key_name(key), NULL);
    }
    cls->acap = nfields;
    if (c->str) env_define(scope, c->str, v_obj(cls), 1);
    /* static fields and blocks, with this = the class */
    Frame sf = cf;
    sf.this_v = v_obj(cls);
    sf.home = cls;
    sf.func = cls;
    sf.new_target = NULL;
    sf.derived = 0;
    int computed = 0;
    for (Ast *m = c->list; m; m = m->next) {
        if (!(m->flags & F_FIELD) || !(m->flags & F_STATIC)) continue;
        JsStr *key = m->str;
        if (m->flags & F_PRIVATE) TRY(private_key(m->str, &sf, &key));
        if ((m->flags & F_COMPUTED) && m->a) key = static_keys->arr[computed++].u.s;
        Value v = v_undef();
        if (m->b && m->b->type == N_CALL && (m->b->flags & F_STATIC)) { /* static { ... } */
            JsObj *block = make_closure(m->b->a, &sf);
            block->home = cls;
            TRY(call_function(block, v_obj(cls), NULL, 0, &v));
            continue;
        }
        if (m->b) TRY(key ? eval_named(m->b, &sf, key, &v) : eval(m->b, &sf, &v));
        if (key) TRY(define_field(cls, key, v)); /* (none: a static block) */
    }
    *out = v_obj(cls);
    return C_NORMAL;
}

/* new F(args) */
static int construct(JsObj *fo, Value *args, int argc, JsObj *new_target, Value *out) {
    if (!is_constructor(v_obj(fo))) return throw_type("not a constructor", NULL, NULL);
    if (stack_exhausted()) return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    if (fo->proxy) return proxy_construct(fo, args, argc, new_target, out);
    if (fo->target && !fo->fn && !fo->native) { /* a bound function: what it is bound to, with its arguments first */
        int total = fo->nbound + argc;
        Value small[16], *all = total <= 16 ? small : malloc(sizeof(Value) * (size_t)total);
        if (!all) return throw_error(RangeErrorProto, "out of memory");
        for (int i = 0; i < fo->nbound; i++) all[i] = fo->bound[i];
        for (int i = 0; i < argc; i++) all[fo->nbound + i] = args[i];
        if (all != small) gc_extra_add(all, sizeof(Value) * (size_t)total);
        int code = construct(fo->target, all, total, new_target == fo ? fo->target : new_target, out);
        free_args(all, small);
        return code;
    }
    if (fo->fn_kind == FN_DERIVED && !fo->native) {
        if (fo->fn->op != 'D') return run_function(fo, v_undef(), args, argc, new_target, out);
        JsObj *parent; /* constructor(...args) { super(...args); } */
        TRY(get_proto(fo, &parent));
        if (!parent || !is_constructor(v_obj(parent))) return throw_type("Super constructor is not a constructor", NULL, NULL);
        TRY(construct(parent, args, argc, new_target, out));
        return init_fields(fo, *out);
    }
    Value proto_v;
    TRY(get_value(v_obj(new_target), S_prototype, &proto_v));
    JsObj *proto = proto_v.t == V_OBJ ? proto_v.u.o : ObjectProto;
    if (fo->native) {
        JsObj *obj = obj_new_raw(CL_OBJECT, proto);
        JsObj *saved = native_new_target;
        native_new_target = new_target;
        Value r;
        r = v_undef();
        int code = fo->native(fo, v_obj(obj), args, argc, &r);
        native_new_target = saved;
        if (reactions_n > reactions_base) {
            Value hold = r;
            run_reactions();
            r = hold;
        }
        if (code != C_NORMAL) return code;
        if (r.t == V_OBJ) {
            /* a built-in made its own object (Array, Date, Map...): give it the subclass's prototype */
            if (new_target != fo && proto_v.t == V_OBJ && !r.u.o->proxy) r.u.o->proto = proto;
            *out = r;
        } else {
            *out = v_obj(obj);
        }
        return C_NORMAL;
    }
    Value this_v = v_obj(obj_new_raw(CL_OBJECT, proto));
    if (fo->fn_kind == FN_CLASS) TRY(init_fields(fo, this_v));
    Value r;
    TRY(run_function(fo, this_v, args, argc, new_target, &r));
    *out = r.t == V_OBJ ? r : this_v;
    return C_NORMAL;
}

/* super(...) inside a derived class's constructor (or an arrow function there). */
static int call_super(Frame *f, Value *args, int argc) {
    Value *cv = f->derived ? lookup(f->env, S_super, NULL) : NULL, made;
    if (!cv || cv->t != V_OBJ) return throw_error(SyntaxErrorProto, "'super' keyword unexpected here");
    JsObj *cls = cv->u.o, *parent;
    TRY(get_proto(cls, &parent));
    if (!parent || !is_constructor(v_obj(parent))) return throw_type("Super constructor is not a constructor", NULL, NULL);
    TRY(construct(parent, args, argc, f->new_target ? f->new_target : cls, &made));
    Value *slot = lookup(f->env, S_this, NULL);
    if (!is_hole(*slot)) return throw_error(ReferenceErrorProto, "Super constructor may only be called once");
    *slot = made;
    return init_fields(cls, made);
}

/* ---------------------------------------------------------------- expressions */

static int eval_args(Ast *list, Frame *f, Value **out, int *count, Value *small, int small_n) {
    int n = 0, cap = small_n;
    Value *args = small;
    for (Ast *a = list; a; a = a->next) {
        if (a->type == N_SPREAD) {
            Value v;
            JsObj *items;
            int r = eval(a->a, f, &v);
            if (r == C_NORMAL) r = iterate_to_array(v, &items);
            if (r != C_NORMAL) {
                free_args(args, small);
                return r;
            }
            for (int i = 0; i < items->alen; i++) {
                if (n == cap) {
                    cap *= 2;
                    Value *bigger = malloc(sizeof(Value) * (size_t)cap);
                    if (!bigger) {
                        free_args(args, small);
                        return throw_error(RangeErrorProto, "out of memory");
                    }
                    memset(bigger, 0, sizeof(Value) * (size_t)cap);
                    memcpy(bigger, args, sizeof(Value) * (size_t)n);
                    free_args(args, small);
                    gc_extra_add(bigger, sizeof(Value) * (size_t)cap);
                    args = bigger;
                }
                args[n++] = items->arr[i];
            }
            continue;
        }
        if (n == cap) {
            cap *= 2;
            Value *bigger = malloc(sizeof(Value) * (size_t)cap);
            if (!bigger) {
                free_args(args, small);
                return throw_error(RangeErrorProto, "out of memory");
            }
            memset(bigger, 0, sizeof(Value) * (size_t)cap);
            memcpy(bigger, args, sizeof(Value) * (size_t)n);
            free_args(args, small);
            gc_extra_add(bigger, sizeof(Value) * (size_t)cap);
            args = bigger;
        }
        int r = eval(a, f, &args[n]);
        if (r != C_NORMAL) {
            free_args(args, small);
            return r;
        }
        n++;
    }
    *out = args;
    *count = n;
    return C_NORMAL;
}

/* ", line 12" for an error message */
static void add_line(Buf *b, int line) {
    if (line <= 0) return;
    char t[16];
    number_to_text(line, t);
    buf_c(b, ", line ");
    buf_c(b, t);
}

/* Source-like text for the thing being called, for error messages:
   "a.b.c", "x[...]", "(0, r.default)" -> "r.default", "f(...)". */
static void describe_callee(Ast *n, Buf *b, int depth) {
    if (!n || depth > 6 || b->len > 80) {
        buf_c(b, "...");
        return;
    }
    switch (n->type) {
    case N_IDENT: buf_add(b, n->str->s, n->str->len); return;
    case N_THIS: buf_c(b, "this"); return;
    case N_MEMBER:
        describe_callee(n->a, b, depth + 1);
        buf_ch(b, '.');
        buf_add(b, n->str->s, n->str->len);
        return;
    case N_INDEX:
        describe_callee(n->a, b, depth + 1);
        if (n->b && n->b->type == N_STR) {
            buf_c(b, "[\"");
            buf_add(b, n->b->str->s, n->b->str->len < 40 ? n->b->str->len : 40);
            buf_c(b, "\"]");
        } else {
            buf_c(b, "[...]");
        }
        return;
    case N_SEQ: describe_callee(n->b, b, depth + 1); return;
    case N_CALL:
        describe_callee(n->a, b, depth + 1);
        buf_c(b, "(...)");
        return;
    case N_FUNC: buf_c(b, "a function expression"); return;
    default: buf_c(b, "expression"); return;
    }
}

/* BigInt op BigInt */
static int big_binary(int op, Value a, Value b, Value *out) {
    if (a.t != V_BIG || b.t != V_BIG) return throw_type("Cannot mix BigInt and other types, use explicit conversions", NULL, NULL);
    if (op == P3('>', '>', '>')) return throw_type("BigInts have no unsigned right shift, use >> instead", NULL, NULL);
    const char *error = NULL;
    JsStr *r = big_arith(op, a.u.s, b.u.s, &error);
    if (!r) return throw_error(RangeErrorProto, error ? error : "BigInt operation failed");
    *out = v_big(r);
    return C_NORMAL;
}

static int arith(int op, Value a, Value b, Value *out) {
    if (a.t == V_NUM && b.t == V_NUM) { /* (the common case, quickly) */
        double x = a.u.n, y = b.u.n;
        switch (op) {
        case '+': *out = v_num(x + y); return C_NORMAL;
        case '-': *out = v_num(x - y); return C_NORMAL;
        case '*': *out = v_num(x * y); return C_NORMAL;
        case '/': *out = v_num(x / y); return C_NORMAL;
        case '&': *out = v_num(to_int32(x) & to_int32(y)); return C_NORMAL;
        case '|': *out = v_num(to_int32(x) | to_int32(y)); return C_NORMAL;
        }
    }
    if (op == '+') {
        Value pa, pb;
        TRY(to_primitive(a, 'd', &pa));
        TRY(to_primitive(b, 'd', &pb));
        if (pa.t == V_STR || pb.t == V_STR) {
            JsStr *sa, *sb;
            TRY(to_string(pa, &sa));
            TRY(to_string(pb, &sb));
            *out = v_str(str_concat(sa, sb));
            return C_NORMAL;
        }
        if (pa.t == V_BIG || pb.t == V_BIG) return big_binary(op, pa, pb, out);
        double x, y;
        TRY(to_number(pa, &x));
        TRY(to_number(pb, &y));
        *out = v_num(x + y);
        return C_NORMAL;
    }
    if (a.t == V_OBJ) TRY(to_primitive(a, 'n', &a));
    if (b.t == V_OBJ) TRY(to_primitive(b, 'n', &b));
    if (a.t == V_BIG || b.t == V_BIG) return big_binary(op, a, b, out);
    double x, y;
    TRY(to_number(a, &x));
    TRY(to_number(b, &y));
    switch (op) {
    case '-': *out = v_num(x - y); break;
    case '*': *out = v_num(x * y); break;
    case '/': *out = v_num(x / y); break;
    case '%': *out = v_num(js_fmod(x, y)); break;
    case P2('*', '*'): *out = v_num(js_pow(x, y)); break;
    case '&': *out = v_num(to_int32(x) & to_int32(y)); break;
    case '|': *out = v_num(to_int32(x) | to_int32(y)); break;
    case '^': *out = v_num(to_int32(x) ^ to_int32(y)); break;
    case P2('<', '<'): *out = v_num((int)((unsigned)to_int32(x) << (to_uint32(y) & 31))); break;
    case P2('>', '>'): *out = v_num(to_int32(x) >> (to_uint32(y) & 31)); break;
    case P3('>', '>', '>'): *out = v_num(to_uint32(x) >> (to_uint32(y) & 31)); break;
    default: *out = v_undef();
    }
    return C_NORMAL;
}

/* a < b: 1, 0, or -1 for undefined (NaN involved) */
static int less_than(Value a, Value b, int *result) {
    Value pa, pb;
    TRY(to_primitive(a, 'n', &pa));
    TRY(to_primitive(b, 'n', &pb));
    if (pa.t == V_STR && pb.t == V_STR) {
        *result = str_cmp(pa.u.s, pb.u.s) < 0;
        return C_NORMAL;
    }
    if (pa.t == V_BIG || pb.t == V_BIG) {
        for (int i = 0; i < 2; i++) { /* a string side is read as a BigInt */
            Value *p = i ? &pb : &pa;
            if (p->t == V_STR) {
                Big t = {0};
                if (!big_from_text(&t, p->u.s->s, p->u.s->len, 0)) {
                    big_free(&t);
                    *result = -1;
                    return C_NORMAL;
                }
                *p = v_big(big_store(&t));
            }
        }
        if (pa.t == V_BIG && pb.t == V_BIG) {
            *result = big_compare(pa.u.s, pb.u.s) < 0;
            return C_NORMAL;
        }
        double d;
        if (pa.t == V_BIG) {
            TRY(to_number(pb, &d));
            int c = big_compare_number(pa.u.s, d);
            *result = c == 2 ? -1 : c < 0;
        } else {
            TRY(to_number(pa, &d));
            int c = big_compare_number(pb.u.s, d);
            *result = c == 2 ? -1 : c > 0;
        }
        return C_NORMAL;
    }
    double x, y;
    TRY(to_number(pa, &x));
    TRY(to_number(pb, &y));
    *result = is_nan(x) || is_nan(y) ? -1 : x < y;
    return C_NORMAL;
}

static int function_has_instance(JsObj *self, Value this_v, Value *args, int argc, Value *ret);

static int ordinary_instance(Value v, Value ctor, int *result) {
    *result = 0;
    if (!is_callable(ctor)) return C_NORMAL;
    JsObj *c = ctor.u.o;
    while (c->target && !c->fn && !c->native && !c->proxy) c = c->target; /* bound */
    if (v.t != V_OBJ) return C_NORMAL;
    Value proto;
    TRY(get_value(v_obj(c), S_prototype, &proto));
    if (proto.t != V_OBJ) return throw_type("Function has non-object prototype in instanceof check", NULL, NULL);
    JsObj *p = v.u.o;
    for (;;) {
        TRY(get_proto(p, &p));
        if (!p) return C_NORMAL;
        if (p == proto.u.o) {
            *result = 1;
            return C_NORMAL;
        }
    }
}

static int instance_of(Value v, Value ctor, int *result) {
    if (ctor.t != V_OBJ) return throw_type("Right-hand side of 'instanceof' is not an object", NULL, NULL);
    static JsStr *key;
    if (!key) key = intern_c("@@hasInstance");
    Value own; /* (a class may say itself what is an instance of it) */
    TRY(get_value(ctor, key, &own));
    if (!is_nullish(own) && !(own.t == V_OBJ && own.u.o->native == function_has_instance)) {
        if (!is_callable(own)) return throw_type("Symbol.hasInstance is not a function", NULL, NULL);
        Value yes;
        TRY(call_function(own.u.o, ctor, &v, 1, &yes));
        *result = to_boolean(yes);
        return C_NORMAL;
    }
    if (!is_callable(ctor)) return throw_type("Right-hand side of 'instanceof' is not callable", NULL, NULL);
    return ordinary_instance(v, ctor, result);
}

static int binary(int op, Value a, Value b, Value *out) {
    int r;
    switch (op) {
    case P3('=', '=', '='): *out = v_bool(strict_equals(a, b)); return C_NORMAL;
    case P3('!', '=', '='): *out = v_bool(!strict_equals(a, b)); return C_NORMAL;
    case P2('=', '='): TRY(loose_equals(a, b, &r)); *out = v_bool(r); return C_NORMAL;
    case P2('!', '='): TRY(loose_equals(a, b, &r)); *out = v_bool(!r); return C_NORMAL;
    case '<': TRY(less_than(a, b, &r)); *out = v_bool(r == 1); return C_NORMAL;
    case '>': TRY(less_than(b, a, &r)); *out = v_bool(r == 1); return C_NORMAL;
    case P2('<', '='): TRY(less_than(b, a, &r)); *out = v_bool(r == 0); return C_NORMAL;
    case P2('>', '='): TRY(less_than(a, b, &r)); *out = v_bool(r == 0); return C_NORMAL;
    case P2('i', 'o'): TRY(instance_of(a, b, &r)); *out = v_bool(r); return C_NORMAL;
    case P2('i', 'n'): {
        if (b.t != V_OBJ) return throw_type("Cannot use 'in' operator to search for a key in a primitive", NULL, NULL);
        JsStr *k;
        TRY(to_key(a, &k));
        TRY(has_prop(b.u.o, k, &r));
        *out = v_bool(r);
        return C_NORMAL;
    }
    }
    return arith(op, a, b, out);
}

static int eval_object(Ast *n, Frame *f, Value *out) {
    JsObj *o = new_object();
    for (Ast *p = n->list; p; p = p->next) {
        Value v;
        if (p->flags & F_SPREAD) {
            TRY(eval(p->b, f, &v));
            TRY(copy_properties(o, v, NULL, 0, 0));
            continue;
        }
        JsStr *key = p->str;
        if (p->flags & F_COMPUTED) {
            Value k;
            TRY(eval(p->a, f, &k));
            TRY(to_key(k, &key));
        }
        if (p->flags & F_METHOD) {
            JsObj *m = make_closure(p->b, f);
            m->home = o;
            m->fn_kind = FN_METHOD;
            int accessor = p->flags & (F_GETTER | F_SETTER);
            if (accessor || (p->flags & F_COMPUTED)) set_name(m, key, !accessor ? NULL : p->flags & F_GETTER ? "get " : "set ");
            if (accessor) {
                Prop *pr = prop_add(o, key);
                if (!(pr->flags & P_ACCESSOR)) pr->get = pr->set = NULL;
                pr->flags = P_ACCESSOR;
                pr->v = v_undef();
                if (p->flags & F_GETTER) pr->get = m;
                else pr->set = m;
            } else {
                prop_set_raw(o, key, v_obj(m), 0);
            }
            continue;
        }
        if (key == S_proto && !(p->flags & (F_COMPUTED | F_SHORTHAND))) {
            TRY(eval(p->b, f, &v));
            if (v.t == V_OBJ) o->proto = v.u.o;
            else if (v.t == V_NULL) o->proto = NULL;
            continue;
        }
        TRY(eval_named(p->b, f, key, &v));
        prop_set_raw(o, key, v, 0);
    }
    *out = v_obj(o);
    return C_NORMAL;
}

static int global_eval(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int direct_eval(Value code, Frame *f, Value *out); /* (js_lib.c) */

static int eval_call(Ast *n, Frame *f, Value *out) {
    Ast *callee = n->a;
    Value fn, this_v = v_undef(), called_key = v_undef();
    if (callee->type == N_SUPER) {
        Value small[8], *args;
        int argc;
        TRY(eval_args(n->list, f, &args, &argc, small, 8));
        int r = call_super(f, args, argc);
        free_args(args, small);
        *out = v_undef();
        return r;
    }
    if (callee->type == N_MEMBER || callee->type == N_INDEX) {
        if (callee->a->type == N_SUPER) {
            Ref r;
            TRY(ref_make(callee, f, &r));
            this_v = r.base;
            TRY(ref_get(&r, f, &fn));
        } else {
            TRY(eval(callee->a, f, &this_v));
            if (optional_short) {
                if (callee->flags & F_CHAIN) {
                    *out = v_undef();
                    return C_NORMAL;
                }
                optional_short = 0;
            }
            if ((callee->flags & F_OPTIONAL) && is_nullish(this_v)) {
                optional_short = 1;
                *out = v_undef();
                return C_NORMAL;
            }
            if (is_nullish(this_v)) { /* a.b.c() with a.b undefined: say which */
                Buf m = {0};
                buf_c(&m, this_v.t == V_NULL ? "null (calling '" : "undefined (calling '");
                if (callee->type == N_MEMBER) buf_add(&m, callee->str->s, callee->str->len < 60 ? callee->str->len : 60);
                else buf_c(&m, "[...]");
                buf_c(&m, "' of ");
                describe_callee(callee->a, &m, 0);
                buf_ch(&m, ')');
                add_line(&m, n->line);
                int r = throw_type("Cannot read properties of ", m.p, NULL);
                free(m.p);
                return r;
            }
            if (callee->type == N_MEMBER) {
                if (callee->flags & F_PRIVATE) TRY(private_get(this_v, callee->str, f, &fn));
                else TRY(get_value_at(this_v, callee->str, &fn, &callee->cache_len));
            } else {
                Value k;
                TRY(eval(callee->b, f, &k));
                called_key = k;
                TRY(get_index(this_v, k, &fn));
            }
        }
    } else {
        TRY(eval(callee, f, &fn));
        if (optional_short) {
            if (n->flags & F_CHAIN) {
                *out = v_undef();
                return C_NORMAL;
            }
            optional_short = 0;
        }
    }
    if ((n->flags & F_OPTIONAL) && is_nullish(fn)) {
        optional_short = 1;
        *out = v_undef();
        return C_NORMAL;
    }
    if (!is_callable(fn)) {
        Buf what = {0};
        describe_callee(callee, &what, 0);
        buf_c(&what, " is not a function");
        if (fn.t == V_UNDEF || fn.t == V_NULL) buf_c(&what, fn.t == V_UNDEF ? " (it is undefined)" : " (it is null)");
        if (called_key.t == V_STR && called_key.u.s->len < 60) { /* x[k](): which k */
            buf_c(&what, " (calling '");
            buf_add(&what, called_key.u.s->s, called_key.u.s->len);
            buf_c(&what, "'");
            if (js_trace_throws && this_v.t == V_OBJ) {
                Prop *cp = NULL;
                for (JsObj *p = this_v.u.o; p && !cp; p = p->proto) cp = own_prop(p, S_constructor);
                Prop *np = cp && cp->v.t == V_OBJ ? own_prop(cp->v.u.o, S_name) : NULL;
                if (np && np->v.t == V_STR) {
                    buf_c(&what, " on a ");
                    buf_add(&what, np->v.u.s->s, np->v.u.s->len);
                }
            }
            buf_ch(&what, ')');
        }
        add_line(&what, n->line);
        if (n->cache_len > 0) {
            char t[16];
            number_to_text(n->cache_len - 1, t);
            buf_c(&what, ", character ");
            buf_c(&what, t);
        }
        int r = throw_type(what.p, NULL, NULL);
        free(what.p);
        return r;
    }
    Value small[8], *args;
    int argc;
    TRY(eval_args(n->list, f, &args, &argc, small, 8));
    js_call_pos = n->cache_len - 1;
    if (fn.u.o->native == global_eval && callee->type == N_IDENT && !strcmp(callee->str->s, "eval") && !(n->flags & F_OPTIONAL)) {
        int r = argc ? direct_eval(args[0], f, out) : C_NORMAL;
        if (!argc) *out = v_undef();
        free_args(args, small);
        return r;
    }
    if (fn.u.o->native) { /* (for built-ins' error messages: where they were called from) */
        native_call_line = n->line;
        native_call_pos = n->cache_len - 1;
    }
    int r = call_function(fn.u.o, this_v, args, argc, out);
    free_args(args, small);
    return r;
}

/* (Cases of eval with big locals live in functions of their own: eval's
   own stack frame is paid for at every level of every expression.) */

static int eval_unused(Ast *n, Frame *f, Value *out);

/* a, b, c, ...: a left-leaning chain, walked without recursion */
__attribute__((noinline)) static int eval_seq(Ast *n, Frame *f, Value *out, int unused) {
    Ast *chain[256];
    int k = 0;
    Ast *x = n;
    while (x->type == N_SEQ && k < 256) {
        chain[k++] = x;
        x = x->a;
    }
    Value ignored;
    TRY(eval_unused(x, f, &ignored));
    for (int i = k - 1; i > 0; i--) TRY(eval_unused(chain[i]->b, f, &ignored));
    return unused ? eval_unused(chain[0]->b, f, out) : eval(chain[0]->b, f, out);
}

/* variable += b, its value not used: a long text grows in its place (see
   str_grow). Returns -1, with nothing done, if this is not such a case. */
__attribute__((noinline)) static int append_to_variable(Ast *n, Frame *f, Value *out) {
    Env *where;
    JsStr *name = n->a->str, *piece;
    Value *slot = lookup_at(f->env, name, &where, &n->a->cache_len);
    if (!slot || where->object || slot->t != V_STR || slot->u.s->len < 128 || where->consts[slot - where->vals]) return -1;
    JsStr *old = slot->u.s;
    int len = old->len;
    Value b;
    TRY(eval(n->b, f, &b));
    TRY(to_primitive(b, 'd', &b));
    TRY(to_string(b, &piece));
    slot = env_slot(where, name); /* (the scope may have moved) */
    if (!slot) return write_variable(name, v_str(str_concat(old, piece)), f, &n->a->cache_len);
    *slot = *out = v_str(str_grow(old, len, piece));
    return C_NORMAL;
}

/* An expression whose value nothing looks at (but, for the last statement
   of a script or eval, what ran it: that calls str_shared). */
static int eval_unused(Ast *n, Frame *f, Value *out) {
    if (n->type == N_ASSIGN && n->a->type == N_IDENT && n->op == ('+' | '=' << 8)) {
        int r = append_to_variable(n, f, out);
        if (r != -1) return r;
    } else if (n->type == N_SEQ) {
        return eval_seq(n, f, out, 1);
    }
    return eval(n, f, out);
}

/* tag`a ${b} c`: the tag is called with the pieces (the same array each time
   this bit of the program runs: libraries remember things by it). */
static JsObj *template_objects; /* (those arrays, kept alive) */

__attribute__((noinline)) static int eval_tagged(Ast *n, Frame *f, Value *out) {
    Value tag, this_v = v_undef();
    if (n->a->type == N_MEMBER || n->a->type == N_INDEX) {
        Ref r;
        TRY(ref_make(n->a, f, &r));
        TRY(ref_get(&r, f, &tag));
        this_v = r.base;
    } else TRY(eval(n->a, f, &tag));
    JsObj *strings = n->cache;
    if (!strings) {
        JsObj *raw = new_array(0);
        strings = new_array(0);
        int i = 0;
        for (Ast *p = n->b->list; p; p = p->next, i++) {
            if (i % 2) continue;
            arr_push(strings, p->str ? v_str(p->str) : v_undef());
            arr_push(raw, v_str(p->a ? p->a->str : p->str));
        }
        prop_set_raw(strings, intern_c("raw"), v_obj(raw), P_HIDDEN | P_READONLY | P_LOCKED);
        strings->frozen = raw->frozen = OF_FIXED | OF_SEALED | OF_FROZEN | OF_LENGTH;
        if (!template_objects) template_objects = new_array(0);
        arr_push(template_objects, v_obj(strings));
        n->cache = strings;
    }
    JsObj *args = new_array(0);
    arr_push(args, v_obj(strings));
    int i = 0;
    for (Ast *p = n->b->list; p; p = p->next, i++) {
        Value v;
        if (i % 2 == 0) continue;
        TRY(eval(p, f, &v));
        arr_push(args, v);
    }
    if (!is_callable(tag)) return throw_type("the tag of a template is not a function", NULL, NULL);
    return call_function(tag.u.o, this_v, args->arr, args->alen, out);
}

__attribute__((noinline)) static int eval_regex(Ast *n, Value *out) {
    char error[120];
    JsObj *re = regexp_new(n->str, n->a->str, error);
    if (!re) return throw_error(SyntaxErrorProto, error);
    *out = v_obj(re);
    return C_NORMAL;
}

static int eval_delete(Ast *t, Frame *f, Value *out) {
    int ok = 1;
    *out = v_bool(1);
    if (t->type == N_IDENT && t->op != 'k') { /* a variable: only properties of the global object go */
        Env *where;
        if (!lookup(f->env, t->str, &where)) return C_NORMAL;
        ok = 0;
        if (where->object) TRY(delete_own(where->object, t->str, &ok));
        *out = v_bool(ok);
        return C_NORMAL;
    }
    if (t->type != N_MEMBER && t->type != N_INDEX) {
        TRY(eval(t, f, out));
        *out = v_bool(1);
        return C_NORMAL;
    }
    if (t->a->type == N_SUPER) {
        Value ignored;
        TRY(read_this(f, &ignored));
        return throw_error(ReferenceErrorProto, "Unsupported reference to 'super'");
    }
    Value obj, k;
    TRY(eval(t->a, f, &obj));
    if (optional_short) { /* delete a?.b.c with nothing there */
        optional_short = 0;
        if (t->flags & F_CHAIN) return C_NORMAL;
    }
    if ((t->flags & F_OPTIONAL) && is_nullish(obj)) return C_NORMAL;
    JsStr *key = t->str;
    if (t->type == N_INDEX) TRY(eval(t->b, f, &k));
    if (is_nullish(obj)) return throw_type("Cannot convert undefined or null to object", NULL, NULL);
    if (t->type == N_INDEX) TRY(to_key(k, &key));
    if (obj.t != V_OBJ) obj = v_obj(to_object_or_null(obj));
    TRY(delete_own(obj.u.o, key, &ok));
    *out = v_bool(ok);
    if (!ok && f->strict) return throw_type("Cannot delete property '", key_name(key), "' of object");
    return C_NORMAL;
}

/* a.b and a[b], a being worked out */
__attribute__((noinline)) static int eval_member(Ast *n, Frame *f, Value obj, Value *out) {
    if (optional_short) {
        if (n->flags & F_CHAIN) {
            *out = v_undef();
            return C_NORMAL;
        }
        optional_short = 0;
    }
    if ((n->flags & F_OPTIONAL) && is_nullish(obj)) {
        optional_short = 1;
        *out = v_undef();
        return C_NORMAL;
    }
    if (n->type == N_MEMBER) {
        if (is_nullish(obj)) { /* "Cannot read properties of undefined (reading 'x' of a.b)" */
            Buf m = {0};
            buf_c(&m, obj.t == V_NULL ? "null (reading '" : "undefined (reading '");
            buf_add(&m, n->str->s, n->str->len < 60 ? n->str->len : 60);
            buf_c(&m, "' of ");
            describe_callee(n->a, &m, 0);
            buf_ch(&m, ')');
            add_line(&m, n->line);
            int r = throw_type("Cannot read properties of ", m.p, NULL);
            free(m.p);
            return r;
        }
        if (n->flags & F_PRIVATE) return private_get(obj, n->str, f, out);
        return get_value_at(obj, n->str, out, &n->cache_len);
    }
    Value key;
    TRY(eval(n->b, f, &key));
    if (is_nullish(obj)) { /* "Cannot read properties of undefined (reading 'x' of a.b)" */
        JsStr *k;
        if (key.t == V_SYM) k = key.u.s;
        else if (to_string(key, &k) != C_NORMAL) k = S_empty;
        Buf m = {0};
        buf_c(&m, obj.t == V_NULL ? "null (reading '" : "undefined (reading '");
        buf_add(&m, k->s, k->len < 60 ? k->len : 60);
        buf_c(&m, "' of ");
        describe_callee(n->a, &m, 0);
        buf_ch(&m, ')');
        add_line(&m, n->line);
        int r = throw_type("Cannot read properties of ", m.p, NULL);
        free(m.p);
        return r;
    }
    return get_index(obj, key, out);
}

__attribute__((noinline)) static int eval_any(Ast *n, Frame *f, Value *out) {
    char here;
    if (js_stack_base - &here > js_stack_room + 300000) return throw_error(RangeErrorProto, "Maximum call stack size exceeded (expression too deeply nested)");
    switch (n->type) {
    case N_NUM: *out = n->op == 'n' ? v_big(n->str) : v_num(n->num); return C_NORMAL;
    case N_STR: *out = v_str(n->str); return C_NORMAL;
    case N_IDENT:
        if (n->op == 'k') {
            *out = n->str == S_null ? v_null() : v_bool(n->str == S_true);
            return C_NORMAL;
        }
        return read_variable(n->str, f, out, &n->cache_len);
    case N_THIS: return read_this(f, out);
    case N_NEWTARGET: *out = f->new_target ? v_obj(f->new_target) : v_undef(); return C_NORMAL;
    case N_YIELD: return coro_yield(n, f, out);
    case N_TEMPLATE: {
        Buf b = {0};
        int i = 0;
        for (Ast *p = n->list; p; p = p->next, i++) {
            Value v;
            if (i % 2 == 0) {
                buf_add(&b, p->str->s, p->str->len);
                continue;
            }
            int r = eval(p, f, &v);
            JsStr *s;
            if (r == C_NORMAL) r = to_string(v, &s);
            if (r != C_NORMAL) {
                free(b.p);
                return r;
            }
            buf_add(&b, s->s, s->len);
        }
        *out = v_str(buf_done(&b));
        return C_NORMAL;
    }
    case N_TAGGED: return eval_tagged(n, f, out);
    case N_REGEX: return eval_regex(n, out);
    case N_ARRAY: {
        JsObj *a = new_array(0);
        for (Ast *e = n->list; e; e = e->next) {
            Value v;
            if (e->type == N_HOLE) {
                arr_push_slot(a, v_hole());
            } else if (e->type == N_SPREAD) {
                TRY(eval(e->a, f, &v));
                JsObj *items;
                TRY(iterate_to_array(v, &items));
                for (int i = 0; i < items->alen; i++) arr_push(a, items->arr[i]);
            } else {
                TRY(eval(e, f, &v));
                arr_push(a, v);
            }
        }
        *out = v_obj(a);
        return C_NORMAL;
    }
    case N_OBJECT: return eval_object(n, f, out);
    case N_FUNC: {
        if (n->str && !(n->flags & (F_ARROW | F_METHOD))) {
            /* function name() {...} as an expression: inside, `name` is the
               function itself, in a scope of its own (it shadows any outer
               `name`, and is not visible outside) */
            Env *named = env_new(f->env);
            Frame inner = *f;
            inner.env = named;
            JsObj *fn = make_closure(n, &inner);
            env_define(named, n->str, v_obj(fn), 2);
            *out = v_obj(fn);
            return C_NORMAL;
        }
        JsObj *fn = make_closure(n, f);
        *out = v_obj(fn);
        return C_NORMAL;
    }
    case N_CLASS: return eval_class(n, f, NULL, out);
    case N_MEMBER:
    case N_INDEX: {
        Value obj;
        if (n->a->type == N_SUPER) {
            Ref r;
            TRY(ref_make(n, f, &r));
            return ref_get(&r, f, out);
        }
        TRY(eval(n->a, f, &obj));
        return eval_member(n, f, obj, out);
    }
    case N_CALL: return eval_call(n, f, out);
    case N_NEW: {
        Value fn;
        TRY(eval(n->a, f, &fn));
        Value small[8], *args;
        int argc;
        TRY(eval_args(n->list, f, &args, &argc, small, 8));
        if (!is_constructor(fn)) {
            const char *what = n->a->type == N_IDENT || n->a->type == N_MEMBER ? n->a->str->s : "expression";
            free_args(args, small);
            return throw_type(what, " is not a constructor", NULL);
        }
        int r = construct(fn.u.o, args, argc, fn.u.o, out);
        free_args(args, small);
        return r;
    }
    case N_UNARY: {
        Value named;
        if (n->op == 't' && n->a->type == N_IDENT && n->a->op != 'k' && !lookup(f->env, n->a->str, NULL) && !has_property(global_obj, n->a->str) &&
            !named_element(n->a->str, &named)) {
            if (missing_on) note_missing(global_obj, n->a->str, "typeof");
            *out = v_str(S_undefined); /* typeof an undeclared name */
            return C_NORMAL;
        }
        if (n->op == 'd') return eval_delete(n->a, f, out);
        Value v;
        TRY(eval(n->a, f, &v));
        double d;
        switch (n->op) {
        case '!': *out = v_bool(!to_boolean(v)); return C_NORMAL;
        case '-':
            if (v.t == V_OBJ) TRY(to_primitive(v, 'n', &v));
            if (v.t == V_BIG) {
                *out = v_big(big_negate(v.u.s));
                return C_NORMAL;
            }
            TRY(to_number(v, &d));
            *out = v_num(-d);
            return C_NORMAL;
        case '+': TRY(to_number(v, &d)); *out = v_num(d); return C_NORMAL;
        case '~':
            if (v.t == V_OBJ) TRY(to_primitive(v, 'n', &v));
            if (v.t == V_BIG) {
                *out = v_big(big_not(v.u.s));
                return C_NORMAL;
            }
            TRY(to_number(v, &d));
            *out = v_num(~to_int32(d));
            return C_NORMAL;
        case 't': *out = v_str(type_of(v)); return C_NORMAL;
        case 'v': *out = v_undef(); return C_NORMAL;
        case 'a': /* await: in an async function, waits for the promise to settle */
            return coro_await(v, out);
        }
        *out = v_undef();
        return C_NORMAL;
    }
    case N_UPDATE: {
        Value old;
        Ref ref;
        if (n->a->type == N_IDENT) { /* i++: a number, in its place */
            Env *where;
            Value *slot = lookup_at(f->env, n->a->str, &where, &n->a->cache_len);
            if (slot && slot->t == V_NUM && !where->object && !where->consts[slot - where->vals]) {
                double was = slot->u.n, now = n->op == P2('+', '+') ? was + 1 : was - 1;
                slot->u.n = now;
                *out = v_num((n->flags & F_PREFIX) ? now : was);
                return C_NORMAL;
            }
        }
        TRY(ref_make(n->a, f, &ref));
        TRY(ref_get(&ref, f, &old));
        if (old.t == V_OBJ) TRY(to_primitive(old, 'n', &old));
        if (old.t == V_BIG) {
            const char *error = NULL;
            Value nv = v_big(big_arith(n->op == P2('+', '+') ? '+' : '-', old.u.s, big_small(1), &error));
            TRY(ref_put(&ref, nv, f));
            *out = (n->flags & F_PREFIX) ? nv : old;
            return C_NORMAL;
        }
        double d;
        TRY(to_number(old, &d));
        double nd = n->op == P2('+', '+') ? d + 1 : d - 1;
        TRY(ref_put(&ref, v_num(nd), f));
        *out = v_num((n->flags & F_PREFIX) ? nd : d);
        return C_NORMAL;
    }
    case N_BINARY: {
        Value a, b;
        if ((n->a->flags & F_PRIVATE) && n->a->type == N_STR) { /* #x in obj */
            JsStr *key;
            TRY(eval(n->b, f, &b));
            if (b.t != V_OBJ) return throw_type("Cannot use 'in' operator to search for a private name in a primitive", NULL, NULL);
            TRY(private_key(n->a->str, f, &key));
            *out = v_bool(private_prop(b, key) != NULL);
            return C_NORMAL;
        }
        TRY(eval(n->a, f, &a));
        TRY(eval(n->b, f, &b));
        return binary(n->op, a, b, out);
    }
    case N_LOGICAL: {
        Value a;
        TRY(eval(n->a, f, &a));
        if (n->op == P2('&', '&') ? !to_boolean(a) : n->op == P2('|', '|') ? to_boolean(a) : !is_nullish(a)) {
            *out = a;
            return C_NORMAL;
        }
        return eval(n->b, f, out);
    }
    case N_COND: {
        Value t;
        TRY(eval(n->a, f, &t));
        return eval(to_boolean(t) ? n->b : n->c, f, out);
    }
    case N_SEQ: return eval_seq(n, f, out, 0);
    case N_ASSIGN: {
        Ast *t = n->a;
        if (n->op == '=') {
            Value v;
            if (t->type == N_OBJECT || t->type == N_ARRAY) {
                TRY(eval(n->b, f, &v));
                TRY(bind_pattern(t, v, f, 0));
                *out = v;
                return C_NORMAL;
            }
            Ref ref;
            TRY(ref_make(t, f, &ref));
            TRY(t->type == N_IDENT ? eval_named(n->b, f, t->str, &v) : eval(n->b, f, &v));
            TRY(ref_put(&ref, v, f));
            *out = v;
            return C_NORMAL;
        }
        Value old, v;
        Ref ref;
        TRY(ref_make(t, f, &ref));
        TRY(ref_get(&ref, f, &old));
        if (n->op == P3('&', '&', '=') || n->op == P3('|', '|', '=') || n->op == P3('?', '?', '=')) {
            int keep = n->op == P3('&', '&', '=') ? !to_boolean(old) : n->op == P3('|', '|', '=') ? to_boolean(old) : !is_nullish(old);
            if (keep) {
                *out = old;
                return C_NORMAL;
            }
            TRY(t->type == N_IDENT ? eval_named(n->b, f, t->str, &v) : eval(n->b, f, &v));
        } else {
            Value rhs;
            TRY(eval(n->b, f, &rhs));
            int op = n->op & 0xFFFFFF;
            /* "+=" -> '+', "**=" -> "**", ">>>=" -> ">>>" */
            if ((op & 0xFF00) == ('=' << 8)) op &= 0xFF;
            else if ((op & 0xFF0000) == ('=' << 16)) op &= 0xFFFF;
            else op = n->op & 0xFFFFFF;
            TRY(arith(op, old, rhs, &v));
        }
        TRY(ref_put(&ref, v, f));
        *out = v;
        return C_NORMAL;
    }
    case N_SPREAD: return throw_error(SyntaxErrorProto, "unexpected ...");
    case N_SUPER: return throw_error(SyntaxErrorProto, "'super' keyword unexpected here");
    case N_EMPTY: *out = v_undef(); return C_NORMAL;
    }
    return throw_error(SyntaxErrorProto, "this kind of expression is not supported");
}

/* name = b, name += b (and the other operators of one character) */
__attribute__((noinline)) static int assign_variable(Ast *n, Frame *f, Value *out) {
    Ast *t = n->a;
    Value old, v;
    if (n->op == '=') {
        TRY(eval_named(n->b, f, t->str, &v));
    } else {
        int op = n->op & 0xFF; /* "+=" -> '+' */
        TRY(read_variable(t->str, f, &old, &t->cache_len));
        TRY(eval(n->b, f, &v));
        TRY(arith(op, old, v, &v));
    }
    TRY(write_variable(t->str, v, f, &t->cache_len));
    *out = v;
    return C_NORMAL;
}

/* The kinds of expressions that programs are mostly made of, here for their
   usual cases only: eval_any's stack frame is big, and this one runs at
   every level. */
static int eval(Ast *n, Frame *f, Value *out) {
    switch (n->type) {
    case N_NUM:
        if (n->op == 'n') break;
        *out = v_num(n->num);
        return C_NORMAL;
    case N_STR: *out = v_str(n->str); return C_NORMAL;
    case N_IDENT:
        if (n->op == 'k') break;
        return read_variable(n->str, f, out, &n->cache_len);
    case N_THIS:
        if (f->derived) break;
        *out = f->this_v;
        return C_NORMAL;
    case N_CALL: return eval_call(n, f, out);
    case N_MEMBER: case N_INDEX: {
        char here;
        Value obj, key;
        if (n->a->type == N_SUPER || js_stack_base - &here > js_stack_room + 300000) break;
        TRY(eval(n->a, f, &obj));
        if (optional_short || is_nullish(obj) || (n->flags & F_PRIVATE)) return eval_member(n, f, obj, out);
        if (n->type == N_MEMBER) return get_value_at(obj, n->str, out, &n->cache_len);
        TRY(eval(n->b, f, &key));
        return get_index(obj, key, out);
    }
    case N_BINARY: {
        char here;
        Value a, b;
        if (n->a->type == N_STR || js_stack_base - &here > js_stack_room + 300000) break; /* (perhaps #x in obj) */
        TRY(eval(n->a, f, &a));
        TRY(eval(n->b, f, &b));
        if (a.t == V_NUM && b.t == V_NUM) {
            double x = a.u.n, y = b.u.n;
            switch (n->op) {
            case '+': *out = v_num(x + y); return C_NORMAL;
            case '-': *out = v_num(x - y); return C_NORMAL;
            case '*': *out = v_num(x * y); return C_NORMAL;
            case '<': *out = v_bool(x < y); return C_NORMAL;
            case '>': *out = v_bool(x > y); return C_NORMAL;
            case P2('<', '='): *out = v_bool(x <= y); return C_NORMAL;
            case P2('>', '='): *out = v_bool(x >= y); return C_NORMAL;
            case P3('=', '=', '='): case P2('=', '='): *out = v_bool(x == y); return C_NORMAL;
            case P3('!', '=', '='): case P2('!', '='): *out = v_bool(x != y); return C_NORMAL;
            }
        }
        return binary(n->op, a, b, out);
    }
    case N_LOGICAL: case N_COND: {
        char here;
        Value a;
        if (js_stack_base - &here > js_stack_room + 300000) break;
        TRY(eval(n->a, f, &a));
        if (n->type == N_COND) return eval(to_boolean(a) ? n->b : n->c, f, out);
        if (n->op == P2('&', '&') ? !to_boolean(a) : n->op == P2('|', '|') ? to_boolean(a) : !is_nullish(a)) {
            *out = a;
            return C_NORMAL;
        }
        return eval(n->b, f, out);
    }
    case N_UNARY: {
        char here;
        Value a;
        if (n->op != '!' || js_stack_base - &here > js_stack_room + 300000) break;
        TRY(eval(n->a, f, &a));
        *out = v_bool(!to_boolean(a));
        return C_NORMAL;
    }
    case N_ASSIGN: {
        char here;
        if (n->a->type != N_IDENT || js_stack_base - &here > js_stack_room + 300000) break;
        if (n->op == '=' || (n->op >> 8) == '=') return assign_variable(n, f, out);
        break;
    }
    }
    return eval_any(n, f, out);
}

/* ---------------------------------------------------------------- statements */

static int block_is_lexical(Ast *b) {
    if (!b->cache_len) {
        b->cache_len = 1;
        for (Ast *s = b->list; s; s = s->next) {
            if ((s->type == N_VAR && s->op != 'v') || s->type == N_CLASSDECL || s->type == N_FUNCDECL) b->flags |= F_LEXICAL;
        }
    }
    return (b->flags & F_LEXICAL) != 0;
}

static int switch_is_lexical(Ast *w) {
    if (!w->cache_len) {
        w->cache_len = 1;
        for (Ast *c = w->list; c; c = c->next)
            for (Ast *s = c->list; s; s = s->next)
                if ((s->type == N_VAR && s->op != 'v') || s->type == N_CLASSDECL || s->type == N_FUNCDECL) w->cache_len = 2;
    }
    return w->cache_len == 2;
}

/* Declare the function declarations of a statement list (hoisting). */
static void hoist_functions(Ast *first, Frame *f) {
    for (Ast *s = first; s; s = s->next) {
        if (s->type == N_FUNCDECL && s->a && s->a->str) {
            JsObj *fn = make_closure(s->a, f);
            env_define(f->env == global_lex ? global_env : f->env, s->a->str, v_obj(fn), 0);
        }
    }
}

static int exec_list(Ast *first, Frame *f, Value *out) {
    hoist_functions(first, f);
    return exec_statements(first, f, out);
}

static int exec_statements(Ast *first, Frame *f, Value *out) {
    for (Ast *s = first; s; s = s->next) {
        int r = exec(s, f, out);
        if (r != C_NORMAL) return r;
    }
    return C_NORMAL;
}

static int loop_continues(int r, JsStr *label, int *stop) {
    /* returns the completion to pass on; *stop: leave the loop */
    *stop = 0;
    if (r == C_BREAK) {
        *stop = 1;
        if (!jump_label || jump_label == label) {
            jump_label = NULL;
            return C_NORMAL;
        }
        return C_BREAK;
    }
    if (r == C_CONTINUE) {
        if (!jump_label || jump_label == label) {
            jump_label = NULL;
            return C_NORMAL;
        }
        *stop = 1;
        return C_CONTINUE;
    }
    if (r != C_NORMAL) *stop = 1;
    return r;
}

static int exec_labeled(Ast *n, Frame *f, Value *out, JsStr *label);
static int exec_for_in(Ast *n, Frame *f, Value *out, JsStr *label);

static int exec(Ast *n, Frame *f, Value *out) {
    if (!n) return C_NORMAL;
    switch (n->type) { /* (the most common kinds: exec_labeled has a big stack frame) */
    case N_EXPR:
        js_exec_line = n->line;
        TRY(check_limits());
        return eval_unused(n->a, f, out);
    case N_RETURN:
        js_exec_line = n->line;
        TRY(check_limits());
        if (n->a) TRY(eval(n->a, f, out));
        else *out = v_undef();
        return C_RETURN;
    case N_IF: {
        Value t;
        js_exec_line = n->line;
        TRY(check_limits());
        TRY(eval(n->a, f, &t));
        return exec(to_boolean(t) ? n->b : n->c, f, out);
    }
    case N_BLOCK:
        if (block_is_lexical(n)) break;
        js_exec_line = n->line;
        TRY(check_limits());
        return exec_statements(n->list, f, out);
    }
    return exec_labeled(n, f, out, NULL);
}

/* Give the loop's variable (or target) its value for a turn. */
static int loop_bind(Ast *n, Frame *f, Frame *turn, Value v) {
    *turn = *f;
    if (n->a->type != N_VAR) return bind_pattern(n->a, v, turn, 0);
    if (n->a->op != 'v') turn->env = env_new(f->env);
    return bind_pattern(n->a->list->a, v, turn, n->a->op);
}

/* for await (x of y) */
static int exec_for_await(Ast *n, Frame *f, Value *out, JsStr *label) {
    Value subject, method, it, next;
    TRY(eval(n->b, f, &subject));
    if (is_nullish(subject)) return not_iterable(subject);
    TRY(get_value(subject, intern_c("@@asyncIterator"), &method));
    int sync = is_nullish(method); /* (a plain iterable: what it gives is waited for) */
    if (sync) TRY(get_value(subject, S_iterator, &method));
    if (!is_callable(method)) return not_iterable(subject);
    TRY(call_function(method.u.o, subject, NULL, 0, &it));
    if (it.t != V_OBJ) return throw_type("Result of the Symbol.asyncIterator method is not an object", NULL, NULL);
    TRY(get_value(it, S_next, &next));
    for (;;) {
        Value step, done, v;
        Frame turn;
        if (!is_callable(next)) return throw_type("iterator.next is not a function", NULL, NULL);
        TRY(call_function(next.u.o, it, NULL, 0, &step));
        if (!sync) TRY(coro_await(step, &step));
        if (step.t != V_OBJ) return throw_type("Iterator result is not an object", NULL, NULL);
        TRY(get_value(step, S_done, &done));
        if (to_boolean(done)) return C_NORMAL;
        TRY(get_value(step, S_value, &v));
        if (sync) TRY(coro_await(v, &v));
        int r = loop_bind(n, f, &turn, v), stop = r != C_NORMAL;
        if (!stop) r = loop_continues(exec(n->d, &turn, out), label, &stop);
        if (!stop) {
            TRY(check_limits());
            continue;
        }
        Value saved = js_exception, fn, res = v_undef();
        JsStr *saved_label = jump_label;
        if (js_abort) return r;
        int c = get_value(it, S_return, &fn), called = 0;
        if (c == C_NORMAL && !is_nullish(fn)) {
            called = 1;
            c = is_callable(fn) ? call_function(fn.u.o, it, NULL, 0, &res) : throw_type("iterator.return is not a function", NULL, NULL);
            if (c == C_NORMAL) c = coro_await(res, &res);
        }
        jump_label = saved_label;
        if (r == C_THROW || js_abort) {
            js_exception = saved;
            return r;
        }
        if (c == C_THROW) return c;
        if (called && res.t != V_OBJ) return throw_type("iterator.return() did not give an object", NULL, NULL);
        js_exception = saved;
        return r;
    }
}

/* for (x of y), for (x in y) */
static int exec_for_in(Ast *n, Frame *f, Value *out, JsStr *label) {
    Value subject, v;
    Frame turn;
    int stop, r;
    if (n->flags & F_ASYNC) return exec_for_await(n, f, out, label);
    if (n->a->type == N_VAR && n->a->list->b) TRY(exec(n->a, f, out)); /* (for (var i = 0 in x): old, sloppy code) */
    TRY(eval(n->b, f, &subject));
    if (n->flags & F_FOR_OF) {
        Iter it;
        TRY(iter_open(subject, &it));
        for (;;) {
            int done;
            TRY(iter_next(&it, &v, &done));
            if (done) return C_NORMAL;
            r = loop_bind(n, f, &turn, v);
            if (r != C_NORMAL) return iter_close(&it, r);
            r = loop_continues(exec(n->d, &turn, out), label, &stop);
            if (stop) return iter_close(&it, r);
            TRY(check_limits());
        }
    }
    JsObj *o = to_object_or_null(subject), *keys = new_array(0);
    if (!o) return C_NORMAL;
    TRY(enumerable_names(o, keys, 0));
    for (int i = 0; i < keys->alen; i++) {
        if (i && !o->proxy) { /* (one removed since the loop began is left out) */
            int there;
            TRY(has_prop(o, interned(keys->arr[i].u.s), &there));
            if (!there) continue;
        }
        TRY(loop_bind(n, f, &turn, keys->arr[i]));
        r = loop_continues(exec(n->d, &turn, out), label, &stop);
        if (stop) return r;
        TRY(check_limits());
    }
    return C_NORMAL;
}

static int exec_labeled(Ast *n, Frame *f, Value *out, JsStr *label) {
    if (!n) return C_NORMAL;
    js_exec_line = n->line;
    TRY(check_limits());
    switch (n->type) {
    case N_EXPR: return eval_unused(n->a, f, out);
    case N_VAR: {
        for (Ast *d = n->list; d; d = d->next) {
            if (!d->b) {
                if (n->op != 'v' && d->a->type == N_IDENT) env_define(f->env, d->a->str, v_undef(), 0);
                continue;
            }
            Value v;
            TRY(d->a->type == N_IDENT ? eval_named(d->b, f, d->a->str, &v) : eval(d->b, f, &v));
            TRY(bind_pattern(d->a, v, f, n->op));
        }
        return C_NORMAL;
    }
    case N_FUNCDECL: /* hoisted; one in a block is also a variable of the function around it */
        if ((n->flags & F_LEXICAL) && !f->strict && f->env != f->var_env && !f->env->object) {
            Value *fn = env_slot(f->env, n->a->str), *var = lookup(f->var_env, n->a->str, NULL);
            if (fn) str_shared(*fn);
            if (fn && var) *var = *fn;
        }
        return C_NORMAL;
    case N_CLASSDECL: {
        Value cls;
        TRY(eval_class(n->a, f, NULL, &cls));
        env_define(f->env == global_lex ? global_lex : f->env, n->a->str, cls, 0);
        return C_NORMAL;
    }
    case N_EMPTY: return C_NORMAL;
    case N_BLOCK: {
        if (!block_is_lexical(n)) return exec_statements(n->list, f, out); /* (no functions to declare) */
        Frame inner = *f;
        inner.env = env_new(f->env);
        return exec_list(n->list, &inner, out);
    }
    case N_IF: {
        Value t;
        TRY(eval(n->a, f, &t));
        if (to_boolean(t)) return exec(n->b, f, out);
        return n->c ? exec(n->c, f, out) : C_NORMAL;
    }
    case N_WHILE:
        for (;;) {
            Value t;
            TRY(eval(n->a, f, &t));
            if (!to_boolean(t)) return C_NORMAL;
            int stop, r = loop_continues(exec(n->b, f, out), label, &stop);
            if (stop) return r;
            TRY(check_limits());
        }
    case N_DOWHILE:
        for (;;) {
            int stop, r = loop_continues(exec(n->a, f, out), label, &stop);
            if (stop) return r;
            Value t;
            TRY(eval(n->b, f, &t));
            if (!to_boolean(t)) return C_NORMAL;
            TRY(check_limits());
        }
    case N_FOR: {
        Frame lf = *f;
        unsigned kept = closures_made;
        int per_iteration = n->a && n->a->type == N_VAR && n->a->op != 'v';
        if (per_iteration) lf.env = env_new(f->env);
        if (n->a) {
            if (n->a->type == N_VAR) TRY(exec(n->a, &lf, out));
            else {
                Value ignored;
                TRY(eval(n->a, &lf, &ignored));
            }
        }
        for (;;) {
            if (n->b) {
                Value t;
                TRY(eval(n->b, &lf, &t));
                if (!to_boolean(t)) return C_NORMAL;
            }
            int stop, r = loop_continues(exec(n->d, &lf, out), label, &stop);
            if (stop) return r;
            if (per_iteration && kept != closures_made) { /* a fresh copy of the loop variables, for closures made in the body */
                Env *next = env_new_for(f->env, lf.env->n);
                kept = closures_made;
                for (int i = 0; i < lf.env->n; i++) str_shared(lf.env->vals[i]), env_define(next, lf.env->names[i], lf.env->vals[i], lf.env->consts[i]);
                lf.env = next;
            }
            if (n->c) {
                Value ignored;
                TRY(eval_unused(n->c, &lf, &ignored));
            }
            TRY(check_limits());
        }
    }
    case N_FORIN: return exec_for_in(n, f, out, label);
    case N_RETURN:
        if (n->a) TRY(eval(n->a, f, out));
        else *out = v_undef();
        return C_RETURN;
    case N_BREAK:
        jump_label = n->str;
        return C_BREAK;
    case N_CONTINUE:
        jump_label = n->str;
        return C_CONTINUE;
    case N_THROW: {
        Value v;
        TRY(eval(n->a, f, &v));
        if (js_trace_throws) {
            char text[200];
            Value saved = js_exception;
            js_exception = v;
            describe_exception(text, sizeof(text));
            js_exception = saved;
            printf("[throw] (by the script, line %d, last call at character %d) %s\n", n->line, js_call_pos, text);
            if (v.t == V_OBJ) { /* what it is, when it says little */
                Value stack;
                if (get_value(v, intern_c("stack"), &stack) == C_NORMAL && stack.t == V_STR && stack.u.s->len < 400)
                    printf("[throw]   stack: %s\n", stack.u.s->s);
                Prop *cp = NULL;
                for (JsObj *p = v.u.o; p && !cp; p = p->proto) cp = own_prop(p, S_constructor);
                Prop *np = cp && cp->v.t == V_OBJ ? own_prop(cp->v.u.o, S_name) : NULL;
                if (np && np->v.t == V_STR) printf("[throw]   made by %s\n", np->v.u.s->s);
            }
        }
        js_exception = v;
        return C_THROW;
    }
    case N_TRY: {
        int r = exec(n->a, f, out);
        if (r == C_THROW && n->c && !js_abort) {
            Frame cf = *f;
            cf.env = env_new(f->env);
            Value caught = js_exception;
            js_exception = v_undef();
            r = C_NORMAL;
            if (n->b) r = bind_pattern(n->b, caught, &cf, 'l');
            if (r == C_NORMAL) r = exec(n->c, &cf, out);
        }
        if (n->d && !js_abort) {
            Value saved_out = *out, saved_exc = js_exception;
            JsStr *saved_label = jump_label;
            int fr = exec(n->d, f, out);
            if (fr != C_NORMAL) return fr; /* finally's own jump wins */
            *out = saved_out;
            js_exception = saved_exc;
            jump_label = saved_label;
        }
        return r;
    }
    case N_SWITCH: {
        Value d;
        TRY(eval(n->a, f, &d));
        Frame sf = *f;
        if (switch_is_lexical(n)) sf.env = env_new(f->env);
        Ast *start = NULL, *def = NULL;
        for (Ast *c = n->list; c && !start; c = c->next) {
            if (!c->a) {
                def = c;
                continue;
            }
            Value v;
            TRY(eval(c->a, &sf, &v));
            if (strict_equals(d, v)) start = c;
        }
        if (!start) start = def;
        for (Ast *c = start; c; c = c->next) {
            int r = exec_list(c->list, &sf, out);
            if (r == C_BREAK && (!jump_label || jump_label == label)) {
                jump_label = NULL;
                return C_NORMAL;
            }
            if (r != C_NORMAL) return r;
        }
        return C_NORMAL;
    }
    case N_LABEL: {
        int r = exec_labeled(n->a, f, out, n->str);
        if ((r == C_BREAK) && jump_label == n->str) {
            jump_label = NULL;
            return C_NORMAL;
        }
        return r;
    }
    }
    return eval(n, f, out); /* an expression in statement position */
}

/* ---------------------------------------------------------------- running scripts */

static char js_last_error[300];

static void describe_exception(char *out, int max) {
    Value e = js_exception;
    Buf b = {0};
    if (e.t == V_OBJ && e.u.o->cls == CL_ERROR) {
        Value name, msg;
        if (get_value(e, S_name, &name) != C_NORMAL) name = v_str(intern_c("Error"));
        if (get_value(e, S_message, &msg) != C_NORMAL) msg = v_str(S_empty);
        JsStr *ns = name.t == V_STR ? name.u.s : intern_c("Error"), *ms = msg.t == V_STR ? msg.u.s : S_empty;
        buf_add(&b, ns->s, ns->len);
        if (ms->len) {
            buf_c(&b, ": ");
            buf_add(&b, ms->s, ms->len);
        }
    } else {
        JsStr *s;
        int saved_abort = js_abort;
        js_abort = 0;
        if (to_string(e, &s) == C_NORMAL) buf_add(&b, s->s, s->len);
        js_abort = saved_abort;
        if (!b.len) buf_c(&b, js_oom ? "not enough memory: the script was stopped" : "(an exception)");
    }
    int n = b.len < max - 1 ? b.len : max - 1;
    if (b.p) memcpy(out, b.p, (size_t)n);
    out[n] = 0;
    free(b.p);
}

/* Run a function from outside (an event, a timer). Errors are reported,
   not passed on. Returns 0, or -1 if it threw. */
static size_t page_script_bytes;
/* What runs longer without a pause is stopped (pages made of megabytes of script may start slowly). */
#define SCRIPT_MS (page_script_bytes > 2000000 ? 30000 : 8000)

static void js_report(const char *what);
static void window_error(Value e, JsObj *promise); /* (js_dom.c) */

static int js_call_toplevel(Value fn, Value this_v, Value *args, int argc, Value *ret) {
    if (!is_callable(fn)) return -1;
    char here;
    js_set_stack_base(&here);
    JsRun run;
    js_run_begin(&run, SCRIPT_MS); /* an event handler or timer */
    optional_short = 0;
    Value r;
    int code = call_function(fn.u.o, this_v, args, argc, &r);
    if (ret) *ret = code == C_NORMAL ? r : v_undef();
    if (code == C_THROW) {
        window_error(js_exception, NULL);
        js_abort = 0;
    }
    js_run_end(&run);
    return code == C_THROW ? -1 : 0;
}

/* Run a script's text in the global scope. */
static int js_run_script(const char *src, int len, const char *where) {
    if (js_oom) return -1; /* out of memory: no more scripts on this page */
    int chunks_before = arena_chunks;
    u64 parse_t0 = uptime_ms();
    Ast *program = parse_script(src, len);
    u64 parse_ms = uptime_ms() - parse_t0;
    if (js_trace_throws) printf("[parse] %d bytes of script -> %d KiB of tree (js heap +%d KiB since collection, whole heap %d KiB; lazy %d made %d small %d parsed)\n", len, (arena_chunks - chunks_before) * 64, (int)(heap_since_gc / 1024), (int)(((char *)sbrk(0) - (char *)0x10040000000ull) / 1024), stat_lazy_made, stat_lazy_small, stat_lazy_parsed);
    if (js_oom) {
        strcpy(js_last_error, "the page's scripts used all the memory RDX allows; they were stopped");
        js_report(js_last_error);
        return -1;
    }
    if (!program) {
        strcpy(js_last_error, parse_error);
        js_report(js_last_error);
        return -1;
    }
    (void)where;
    Frame f;
    memset(&f, 0, sizeof(f));
    f.env = global_lex;
    f.var_env = global_env;
    f.this_v = v_obj(global_obj);
    f.strict = program->list && program->list->type == N_EXPR && program->list->a->type == N_STR && program->list->a->str->len == 10 &&
               !memcmp(program->list->a->str->s, "use strict", 10);
    FnInfo info;
    memset(&info, 0, sizeof(info));
    collect_vars(program, &info);
    for (int i = 0; i < info.nvars; i++) {
        if (!own_prop(global_obj, info.vars[i])) env_define(global_env, info.vars[i], v_undef(), 0);
    }
    free(info.vars);
    char here;
    js_set_stack_base(&here);
    JsRun run;
    js_run_begin(&run, SCRIPT_MS); /* a whole script */
    js_frame_depth = 0;
    optional_short = 0;
    Value out = v_undef();
    hoist_functions(program->list, &f);
    int code = C_NORMAL;
    for (Ast *s = program->list; s && code == C_NORMAL; s = s->next) code = exec(s, &f, &out);
    if (getenv("BROWSER_TIMING") && (len > 20000 || uptime_ms() - parse_t0 > 100))
        printf("[script] %d KiB: parse %d ms, run %d ms, %d steps: %s\n", len / 1024, (int)parse_ms, (int)(uptime_ms() - parse_t0 - parse_ms), (int)js_steps, where);
    if (code == C_THROW) {
        if (js_trace_throws) printf("[script] the error below is from %s (stopped at line %d, last call at character %d)\n", where, js_exec_line, js_call_pos);
        window_error(js_exception, NULL);
        js_abort = 0;
        js_run_end(&run);
        return -1;
    }
    js_run_end(&run);
    return 0;
}
