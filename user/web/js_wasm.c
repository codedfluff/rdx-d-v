/* web/js_wasm.c - WebAssembly for scripts: modules, instances, memories,
   tables, globals. Part of the browser (included after js_canvas.c). What
   runs them is in webasm.c; compile() and the other promises are in
   prelude.js.

   Who keeps whom: each instance has an object that holds on to its module's
   object, to those of its memory, tables and globals, to the functions it
   imports and to those it has given out. A function has its instance's
   object (or, one of a script, an object of its own) in `data`. */

enum { WK_MODULE = 1, WK_INSTANCE, WK_MEMORY, WK_TABLE, WK_GLOBAL, WK_HOST /* a script's function */ }; /* fn_kind of CL_WASM objects */
static JsObj *WasmProtos[6], *WasmSpace;

static void *wasm_of(Value v, int kind) { return v.t == V_OBJ && v.u.o->cls == CL_WASM && v.u.o->fn_kind == kind ? v.u.o->extra : NULL; }
static JsObj *wasm_obj(int kind, void *extra) {
    JsObj *o = obj_new_raw(CL_WASM, kind < WK_HOST ? WasmProtos[kind] : ObjectProto);
    o->fn_kind = (unsigned char)kind;
    o->extra = extra;
    return o;
}

static void wasm_keep(JsObj *who, JsObj *what) { /* (`bound` is looked through by the collector) */
    if (who->nbound == who->extra_cap) {
        int room = who->extra_cap ? who->extra_cap * 2 : 16;
        Value *b = realloc(who->bound, sizeof(Value) * (size_t)room);
        if (!b) return;
        who->bound = b;
        who->extra_cap = room;
    }
    who->bound[who->nbound++] = v_obj(what);
}

/* CompileError, LinkError, RuntimeError: classes of the prelude. */
static int throw_wasm(const char *kind, const char *where, const char *msg) {
    char text[260];
    snprintf(text, sizeof(text), "%s%s%s", where, where[0] ? ": " : "", msg);
    Prop *p = WasmSpace ? own_prop(WasmSpace, intern_c(kind)) : NULL;
    Value arg = v_str(str_new(text, (int)strlen(text))), e;
    if (!p || p->v.t != V_OBJ) return throw_error(ErrorProto, text);
    TRY(construct(p->v.u.o, &arg, 1, p->v.u.o, &e));
    js_exception = e;
    return C_THROW;
}

/* ---------------------------------------------------------------- collected */

static void wasm_mark_ref(u64 cell, int type) {
    if (!cell) return;
    if (type == WASM_EXTERNREF) gc_push(&((JsObj *)cell)->gc);
    else if (type == WASM_FUNCREF) {
        WasmFunc *f = (WasmFunc *)cell;
        JsObj *o = f->in ? f->in->data : f->data;
        if (o) gc_push(&o->gc);
    }
}
static void wasm_children(JsObj *o) {
    if (!o->extra) return;
    if (o->fn_kind == WK_TABLE) {
        WasmTable *t = o->extra;
        for (unsigned i = 0; i < t->len; i++) wasm_mark_ref(t->cells[i], t->type);
    } else if (o->fn_kind == WK_GLOBAL) {
        WasmGlobal *g = o->extra;
        wasm_mark_ref(g->v, g->type);
    }
}
static void wasm_free(JsObj *o) {
    if (!o->extra) return;
    if (o->fn_kind == WK_MODULE) wasm_module_free(o->extra);
    else if (o->fn_kind == WK_INSTANCE) wasm_instance_free(o->extra);
    else if (o->fn_kind == WK_MEMORY) wasm_memory_free(o->extra);
    else if (o->fn_kind == WK_TABLE) wasm_table_free(o->extra);
    else free(o->extra);
}
static void wasm_mark(void) {
    for (int i = 0; i < 6; i++) if (WasmProtos[i]) gc_push(&WasmProtos[i]->gc);
    if (WasmSpace) gc_push(&WasmSpace->gc);
}
static void wasm_mark_running(void) { /* values in functions that run now */
    u64 *from, *to;
    wasm_stack(&from, &to);
    if (from) gc_scan_range((const char *)from, (const char *)to);
}

/* ---------------------------------------------------------------- values */

static int wasm_host(WasmFunc *f, u64 *cells);
static int wasm_export_call(JsObj *self, Value this_v, Value *args, int argc, Value *ret);

static WasmFunc *func_of(Value v) { return v.t == V_OBJ && v.u.o->native == wasm_export_call ? v.u.o->extra : NULL; }

static int to_cell(Value v, int type, u64 *out) {
    double d;
    switch (type) {
    case WASM_I32: TRY(to_number(v, &d)); *out = to_uint32(d); return C_NORMAL;
    case WASM_F32: {
        TRY(to_number(v, &d));
        float f = (float)d;
        unsigned u;
        __builtin_memcpy(&u, &f, 4);
        *out = u;
        return C_NORMAL;
    }
    case WASM_F64: TRY(to_number(v, &d)); __builtin_memcpy(out, &d, 8); return C_NORMAL;
    case WASM_I64: {
        Value b;
        Big big;
        TRY(to_bigint(v, 0, &b));
        big_load(b.u.s, &big);
        u64 x = (big.n > 0 ? big.d[0] : 0) | (big.n > 1 ? (u64)big.d[1] << 32 : 0);
        *out = big.neg ? 0 - x : x;
        big_free(&big);
        return C_NORMAL;
    }
    case WASM_FUNCREF:
        *out = 0;
        if (v.t == V_NULL) return C_NORMAL;
        if (!(*out = (u64)func_of(v))) return throw_type("function-typed object expected", NULL, NULL);
        return C_NORMAL;
    }
    *out = 0; /* externref: null is null, all else in a box */
    if (v.t == V_NULL) return C_NORMAL;
    JsObj *box = obj_new_raw(CL_OBJECT, ObjectProto);
    box->this_val = v;
    *out = (u64)box;
    return C_NORMAL;
}

/* The function object of a function: always the same one. */
static Value func_value(WasmFunc *f) {
    JsObj *owner = f->in ? f->in->data : f->data;
    if (!owner) return v_null();
    for (int i = 0; i < owner->nbound; i++) if (owner->bound[i].u.o->native == wasm_export_call && owner->bound[i].u.o->extra == f) return owner->bound[i];
    char name[16];
    snprintf(name, sizeof(name), "%d", f->in ? f->index + (f->in->funcs_n - (int)f->in->own_n) : 0);
    JsObj *o = make_native(name, wasm_export_call, f->type->params, 0);
    o->extra = f;
    o->target = owner;
    wasm_keep(owner, o);
    return v_obj(o);
}

static Value from_cell(u64 c, int type) {
    float f;
    double d;
    unsigned u = (unsigned)c;
    switch (type) {
    case WASM_I32: return v_num((int)c);
    case WASM_I64: return v_big(big_small((i64)c));
    case WASM_F32: __builtin_memcpy(&f, &u, 4); return v_num(f);
    case WASM_F64: __builtin_memcpy(&d, &c, 8); return v_num(d);
    case WASM_FUNCREF: return c ? func_value((WasmFunc *)c) : v_null();
    }
    return c ? ((JsObj *)c)->this_val : v_null();
}

/* ---------------------------------------------------------------- calls */

static int wasm_must_stop(void) {
    js_steps += 7500; /* (for 50000 jumps back: about as long as a script may run) */
    return check_limits_now() != C_NORMAL;
}

static int wasm_status(int status, const char *error) {
    if (status == WASM_THROWN || status == WASM_STOPPED) return C_THROW;
    if (status == WASM_STACK) return throw_error(RangeErrorProto, error);
    return throw_wasm("RuntimeError", "", error);
}

static int wasm_export_call(JsObj *self, Value this_v, Value *args, int argc, Value *ret) {
    (void)this_v;
    WasmFunc *f = self->extra;
    const WasmType *t = f->type;
    u64 few[24], *cells = few;
    int n = t->params > t->results ? t->params : t->results, r = C_NORMAL;
    char error[160] = "";
    if (n > 24 && !(cells = malloc(sizeof(u64) * (size_t)n))) return throw_error(RangeErrorProto, "out of memory");
    for (int i = 0; i < t->params && r == C_NORMAL; i++) r = to_cell(ARG(i), t->types[i], &cells[i]);
    if (r == C_NORMAL) {
        int status = wasm_call(f, cells, error);
        if (status) r = wasm_status(status, error);
    }
    *ret = v_undef();
    if (r == C_NORMAL && t->results == 1) *ret = from_cell(cells[0], t->types[t->params]);
    else if (r == C_NORMAL && t->results) {
        JsObj *a = new_array(0);
        for (int i = 0; i < t->results; i++) arr_push(a, from_cell(cells[i], t->types[t->params + i]));
        *ret = v_obj(a);
    }
    if (cells != few) free(cells);
    return r;
}

/* A script's function is called from WebAssembly. */
static int wasm_host(WasmFunc *f, u64 *cells) {
    const WasmType *t = f->type;
    JsObj *holder = f->data;
    Value few[12], *args = few, ret;
    if (t->params > 12 && !(args = malloc(sizeof(Value) * (size_t)t->params))) return throw_error(RangeErrorProto, "out of memory"), WASM_THROWN;
    for (int i = 0; i < t->params; i++) args[i] = from_cell(cells[i], t->types[i]);
    int r = check_limits();
    if (r == C_NORMAL) r = call_function(holder->target, v_undef(), args, t->params, &ret);
    if (args != few) free(args);
    if (r == C_NORMAL && t->results == 1) r = to_cell(ret, t->types[t->params], &cells[0]);
    else if (r == C_NORMAL && t->results) {
        JsObj *a = NULL;
        r = iterate_to_array(ret, &a);
        if (r == C_NORMAL && a->alen != t->results) r = throw_type("multi-return length mismatch", NULL, NULL);
        for (int i = 0; i < t->results && r == C_NORMAL; i++) r = to_cell(a->arr[i], t->types[t->params + i], &cells[i]);
    }
    return r == C_NORMAL ? 0 : WASM_THROWN;
}

/* ---------------------------------------------------------------- memories */

/* The memory grew: the buffer scripts had is no more. */
static void wasm_moved(WasmMemory *m) {
    JsObj *o = m->data;
    if (!o || !o->target) return;
    o->target->fn_kind = 1;
    o->target->extra = NULL;
    o->target->extra_len = 0;
    o->target = NULL;
}

static JsObj *memory_object(WasmMemory *m) {
    if (!m->data) m->data = wasm_obj(WK_MEMORY, m), heap_since_gc += m->len;
    return m->data;
}

NATIVE(memory_buffer) {
    UNUSED;
    WasmMemory *m = wasm_of(this_v, WK_MEMORY);
    if (!m) return throw_type("WebAssembly.Memory.buffer: Receiver is not a WebAssembly.Memory", NULL, NULL);
    JsObj *o = this_v.u.o;
    if (!o->target) {
        JsObj *b = obj_new_raw(CL_BUFFER, ArrayBufferProto);
        b->magic = 1; /* (not the buffer's to free) */
        b->extra = m->base;
        b->extra_len = (int)m->len;
        b->home = o;
        o->target = b;
    }
    *ret = v_obj(o->target);
    return C_NORMAL;
}

/* A size: a whole number from 0 on. */
static int wasm_size(Value v, const char *what, double most, unsigned *out) {
    double d;
    char msg[120];
    TRY(to_number(v, &d));
    d = d < 0 ? ceil(d) : floor(d);
    if (!(d >= 0 && d <= most)) {
        snprintf(msg, sizeof(msg), "%s must be a whole number from 0 to %.0f", what, most);
        return throw_error(TypeErrorProto, msg);
    }
    *out = (unsigned)d;
    return C_NORMAL;
}
static int limits_of(Value v, double most, WasmLimits *l) {
    Value x;
    memset(l, 0, sizeof(*l));
    if (v.t != V_OBJ) return throw_type("Argument 0 must be a descriptor", NULL, NULL);
    TRY(get_value(v, intern_c("initial"), &x));
    if (x.t == V_UNDEF) TRY(get_value(v, intern_c("minimum"), &x));
    if (x.t == V_UNDEF) return throw_type("Property 'initial' is required", NULL, NULL);
    TRY(wasm_size(x, "Property 'initial'", most, &l->min));
    TRY(get_value(v, intern_c("maximum"), &x));
    if (x.t == V_UNDEF) return C_NORMAL;
    TRY(wasm_size(x, "Property 'maximum'", most, &l->max));
    l->has_max = 1;
    if (l->max < l->min) return throw_error(RangeErrorProto, "Property 'maximum' is lower than the lower bound");
    return C_NORMAL;
}

NATIVE(memory_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("WebAssembly.Memory must be invoked with 'new'", NULL, NULL);
    WasmLimits l;
    TRY(limits_of(ARG(0), 65536, &l));
    WasmMemory *m = wasm_memory_new(l);
    if (!m) return throw_error(RangeErrorProto, "WebAssembly.Memory(): could not allocate memory");
    *ret = v_obj(memory_object(m));
    return C_NORMAL;
}
NATIVE(memory_grow) {
    UNUSED;
    WasmMemory *m = wasm_of(this_v, WK_MEMORY);
    unsigned n;
    if (!m) return throw_type("Receiver is not a WebAssembly.Memory", NULL, NULL);
    TRY(wasm_size(ARG(0), "Argument 0", 4294967295.0, &n));
    long long was = wasm_memory_grow(m, n);
    if (was < 0) return throw_error(RangeErrorProto, "WebAssembly.Memory.grow(): Maximum memory size exceeded");
    if (!n) wasm_moved(m);
    heap_since_gc += (size_t)n * WASM_PAGE;
    *ret = v_num((double)was);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- tables and globals */

static JsObj *table_object(WasmTable *t) {
    if (!t->data) t->data = wasm_obj(WK_TABLE, t);
    return t->data;
}
static JsObj *global_object(WasmGlobal *g) {
    if (!g->data) g->data = wasm_obj(WK_GLOBAL, g);
    return g->data;
}
static int type_named(Value v, int refs, int *type) {
    static const struct { const char *name; int type; } TYPES[] = {{"i32", WASM_I32}, {"i64", WASM_I64}, {"f32", WASM_F32}, {"f64", WASM_F64}, {"externref", WASM_EXTERNREF}, {"anyfunc", WASM_FUNCREF}, {"funcref", WASM_FUNCREF}};
    JsStr *s;
    TRY(to_string(v, &s));
    for (int i = refs ? 4 : 0; i < 7; i++) if (!strcmp(TYPES[i].name, s->s)) return *type = TYPES[i].type, C_NORMAL;
    return throw_type(refs ? "Descriptor property 'element' must be a WebAssembly reference type" : "Descriptor property 'value' must be a WebAssembly type", NULL, NULL);
}
/* (an externref not given is undefined, a function null) */
static int given_cell(Value v, int there, int type, u64 *out) {
    if (!there && type == WASM_FUNCREF) return *out = 0, C_NORMAL;
    return to_cell(v, type, out);
}

NATIVE(table_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("WebAssembly.Table must be invoked with 'new'", NULL, NULL);
    WasmLimits l;
    Value e;
    int type;
    u64 fill;
    if (ARG(0).t != V_OBJ) return throw_type("Argument 0 must be a table descriptor", NULL, NULL);
    TRY(get_value(ARG(0), intern_c("element"), &e));
    TRY(type_named(e, 1, &type));
    TRY(limits_of(ARG(0), 4294967295.0, &l));
    TRY(given_cell(ARG(1), argc > 1 && ARG(1).t != V_UNDEF, type, &fill));
    WasmTable *t = wasm_table_new(type, l, fill);
    if (!t) return throw_error(RangeErrorProto, "WebAssembly.Table(): could not allocate the table");
    *ret = v_obj(table_object(t));
    return C_NORMAL;
}
/* length (0), get (1), set (2), grow (3) */
NATIVE(table_method) {
    UNUSED;
    WasmTable *t = wasm_of(this_v, WK_TABLE);
    int what = self->magic & 0xFFFF;
    unsigned i;
    u64 v;
    *ret = v_undef();
    if (!t) return throw_type("Receiver is not a WebAssembly.Table", NULL, NULL);
    if (!what) return *ret = v_num(t->len), C_NORMAL;
    TRY(wasm_size(ARG(0), "Argument 0", 4294967295.0, &i));
    if (what < 3 && i >= t->len) return throw_error(RangeErrorProto, "invalid address in the table");
    if (what == 1) return *ret = from_cell(t->cells[i], t->type), C_NORMAL;
    TRY(given_cell(ARG(1), argc > 1, t->type, &v));
    if (what == 2) return t->cells[i] = v, C_NORMAL;
    long long was = wasm_table_grow(t, i, v);
    if (was < 0) return throw_error(RangeErrorProto, "WebAssembly.Table.grow(): failed to grow table");
    *ret = v_num((double)was);
    return C_NORMAL;
}

NATIVE(global_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("WebAssembly.Global must be invoked with 'new'", NULL, NULL);
    Value x;
    int type, mutable;
    if (ARG(0).t != V_OBJ) return throw_type("Argument 0 must be a global descriptor", NULL, NULL);
    TRY(get_value(ARG(0), intern_c("mutable"), &x));
    mutable = to_boolean(x);
    TRY(get_value(ARG(0), S_value, &x));
    TRY(type_named(x, 0, &type));
    u64 v = 0;
    if (ARG(1).t != V_UNDEF || type == WASM_EXTERNREF) TRY(to_cell(ARG(1), type, &v));
    WasmGlobal *g = calloc(1, sizeof(WasmGlobal));
    if (!g) return throw_error(RangeErrorProto, "out of memory");
    *g = (WasmGlobal){v, type, mutable, NULL};
    *ret = v_obj(global_object(g));
    return C_NORMAL;
}
NATIVE(global_get) {
    UNUSED;
    WasmGlobal *g = wasm_of(this_v, WK_GLOBAL);
    if (!g) return throw_type("Receiver is not a WebAssembly.Global", NULL, NULL);
    *ret = from_cell(g->v, g->type);
    return C_NORMAL;
}
NATIVE(global_set) {
    UNUSED;
    WasmGlobal *g = wasm_of(this_v, WK_GLOBAL);
    *ret = v_undef();
    if (!g) return throw_type("Receiver is not a WebAssembly.Global", NULL, NULL);
    if (!g->mutable) return throw_type("set WebAssembly.Global.value: Can't set the value of an immutable global.", NULL, NULL);
    return to_cell(ARG(0), g->type, &g->v);
}

/* ---------------------------------------------------------------- modules and instances */

static int bytes_given(Value v) { return v.t == V_OBJ && (v.u.o->cls == CL_BUFFER || v.u.o->cls == CL_DATAVIEW || is_typed(v.u.o)); }

/* validate(bytes) (magic 1): only whether it is one */
NATIVE(wasm_module_ctor) {
    UNUSED;
    int ask = self->magic & 0xFFFF;
    JsStr *b;
    char error[160];
    if (!ask && !native_new_target) return throw_type("WebAssembly.Module must be invoked with 'new'", NULL, NULL);
    if (!bytes_given(ARG(0))) return throw_type(ask ? "WebAssembly.validate(): Argument 0 must be a buffer source" : "WebAssembly.Module(): Argument 0 must be a buffer source", NULL, NULL);
    TRY(bytes_of(ARG(0), &b));
    WasmModule *m = wasm_module((const unsigned char *)b->s, (size_t)b->len, error);
    if (ask) {
        wasm_module_free(m);
        *ret = v_bool(m != NULL);
        return C_NORMAL;
    }
    if (!m) return throw_wasm("CompileError", "WebAssembly.Module()", error);
    *ret = v_obj(wasm_obj(WK_MODULE, m));
    return C_NORMAL;
}

static const char *const WASM_KINDS[] = {"function", "table", "memory", "global"};

/* Module.exports (0), .imports (1), .customSections (2) */
NATIVE(module_about) {
    UNUSED;
    WasmModule *m = wasm_of(ARG(0), WK_MODULE);
    int what = self->magic & 0xFFFF;
    if (!m) return throw_type("Argument 0 must be a WebAssembly.Module", NULL, NULL);
    JsObj *list = new_array(0);
    *ret = v_obj(list);
    if (what == 2) {
        JsStr *name;
        const unsigned char *data;
        size_t len;
        if (ARG(1).t == V_UNDEF) return throw_type("Argument 1 is required", NULL, NULL);
        TRY(to_string(ARG(1), &name));
        for (int i = 0; wasm_custom(m, name->s, i, &data, &len); i++) {
            JsObj *b = buffer_new((int)len);
            if (b->extra_len == (int)len && len) memcpy(b->extra, data, len);
            arr_push(list, v_obj(b));
        }
        return C_NORMAL;
    }
    const WasmExport *e = NULL;
    const WasmImport *im = NULL;
    int n = what ? wasm_imports(m, &im) : wasm_exports(m, &e);
    for (int i = 0; i < n; i++) {
        JsObj *o = new_object();
        const char *name = what ? im[i].name : e[i].name;
        if (what) prop_set_raw(o, intern_c("module"), v_str(str_new(im[i].module, (int)strlen(im[i].module))), 0);
        prop_set_raw(o, S_name, v_str(str_new(name, (int)strlen(name))), 0);
        prop_set_raw(o, intern_c("kind"), v_str(intern_c(WASM_KINDS[what ? im[i].kind : e[i].kind])), 0);
        arr_push(list, v_obj(o));
    }
    return C_NORMAL;
}

static WasmFunc *host_func(const WasmType *t, JsObj *callable) {
    WasmFunc *f = calloc(1, sizeof(WasmFunc));
    if (!f) return NULL;
    JsObj *holder = wasm_obj(WK_HOST, f);
    holder->target = callable;
    f->type = t, f->host = wasm_host, f->data = holder;
    return f;
}

/* Finds what import p is given; `keep` holds on to it. */
static int import_of(const WasmImport *p, int number, Value given, JsObj *keep, void **out) {
    Value space, v;
    char where[200];
    snprintf(where, sizeof(where), "WebAssembly.Instance(): Import #%d \"%.60s\"", number, p->module);
    TRY(get_value(given, intern_c(p->module), &space));
    if (space.t != V_OBJ) {
        char msg[260];
        snprintf(msg, sizeof(msg), "%s: module is not an object or function", where);
        return throw_error(TypeErrorProto, msg);
    }
    TRY(get_value(space, intern_c(p->name), &v));
    snprintf(where, sizeof(where), "WebAssembly.Instance(): Import #%d \"%.60s\" \"%.60s\"", number, p->module, p->name);
    if (p->kind == WASM_FUNC) {
        if (!is_callable(v)) return throw_wasm("LinkError", where, "function import requires a callable");
        WasmFunc *f = func_of(v);
        if (!f && !(f = host_func(p->func, v.u.o))) return throw_error(RangeErrorProto, "out of memory");
        wasm_keep(keep, f->in ? f->in->data : f->data);
        *out = f;
    } else if (p->kind == WASM_MEMORY) {
        if (!(*out = wasm_of(v, WK_MEMORY))) return throw_wasm("LinkError", where, "memory import must be a WebAssembly.Memory object");
        wasm_keep(keep, v.u.o);
    } else if (p->kind == WASM_TABLE) {
        if (!(*out = wasm_of(v, WK_TABLE))) return throw_wasm("LinkError", where, "table import requires a WebAssembly.Table");
        wasm_keep(keep, v.u.o);
    } else if (wasm_of(v, WK_GLOBAL)) {
        *out = v.u.o->extra;
        wasm_keep(keep, v.u.o);
    } else { /* a number stands for an immutable global */
        if (p->mutable) return throw_wasm("LinkError", where, "imported mutable global must be a WebAssembly.Global object");
        if (p->type == WASM_I64 ? v.t != V_BIG : p->type >= WASM_F64 && v.t != V_NUM) return throw_wasm("LinkError", where, p->type == WASM_I64 ? "global import must be a BigInt" : "global import must be a number, valid Wasm reference, or WebAssembly.Global object");
        if (p->type == WASM_FUNCREF && v.t != V_NULL && !func_of(v)) return throw_wasm("LinkError", where, "imported funcref global must be null or WebAssembly function object");
        u64 cell;
        TRY(to_cell(v, p->type, &cell));
        WasmGlobal *g = calloc(1, sizeof(WasmGlobal));
        if (!g) return throw_error(RangeErrorProto, "out of memory");
        *g = (WasmGlobal){cell, p->type, 0, NULL};
        wasm_keep(keep, global_object(g));
        *out = g;
    }
    return C_NORMAL;
}

NATIVE(wasm_instance_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("WebAssembly.Instance must be invoked with 'new'", NULL, NULL);
    WasmModule *m = wasm_of(ARG(0), WK_MODULE);
    if (!m) return throw_type("WebAssembly.Instance(): Argument 0 must be a WebAssembly.Module", NULL, NULL);
    if (ARG(1).t != V_UNDEF && ARG(1).t != V_OBJ) return throw_type("WebAssembly.Instance(): Argument 1 must be an object", NULL, NULL);
    const WasmImport *im;
    const WasmExport *e;
    int n = wasm_imports(m, &im);
    if (n && ARG(1).t != V_OBJ) return throw_type("WebAssembly.Instance(): Imports argument must be present and must be an object", NULL, NULL);
    JsObj *o = wasm_obj(WK_INSTANCE, NULL);
    *ret = v_obj(o);
    o->target = ARG(0).u.o;
    void **given = calloc((size_t)n + 1, sizeof(void *));
    if (!given) return throw_error(RangeErrorProto, "out of memory");
    for (int i = 0; i < n; i++) {
        int r = import_of(&im[i], i, ARG(1), o, &given[i]);
        if (r != C_NORMAL) return free(given), r;
    }
    WasmInstance *in;
    char error[160];
    int status = wasm_instance(m, given, &in, error);
    free(given);
    if (status) return status == WASM_LINK ? throw_wasm("LinkError", "WebAssembly.Instance()", error) : throw_error(RangeErrorProto, error);
    in->data = o;
    in->hosted = 1; /* (its memory, tables and globals belong to their own objects) */
    o->extra = in;
    if (in->memory) wasm_keep(o, memory_object(in->memory));
    for (int i = 0; i < in->tables_n; i++) wasm_keep(o, table_object(in->tables[i]));
    for (int i = 0; i < in->globals_n; i++) wasm_keep(o, global_object(in->globals[i]));
    JsObj *exports = obj_new_raw(CL_OBJECT, NULL);
    prop_set_raw(o, intern_c("exports"), v_obj(exports), P_READONLY);
    n = wasm_exports(m, &e);
    for (int i = 0; i < n; i++) {
        int x = e[i].index;
        Value v = e[i].kind == WASM_FUNC ? func_value(in->funcs[x]) : v_obj(e[i].kind == WASM_MEMORY ? in->memory->data : e[i].kind == WASM_TABLE ? in->tables[x]->data : in->globals[x]->data);
        prop_set_raw(exports, intern_c(e[i].name), v, P_READONLY | P_LOCKED);
    }
    exports->frozen |= OF_FIXED | OF_SEALED | OF_FROZEN;
    status = wasm_start(in, error);
    return status ? wasm_status(status, error) : C_NORMAL;
}

static void wasm_page_start(void) {
    static const struct { const char *name; Native make; } CLASSES[] = {{NULL, NULL}, {"Module", wasm_module_ctor}, {"Instance", wasm_instance_ctor}, {"Memory", memory_ctor}, {"Table", table_ctor}, {"Global", global_ctor}};
    wasm_stop = wasm_must_stop;
    wasm_memory_moved = wasm_moved;
    WasmSpace = new_object();
    define_tag(WasmSpace, "WebAssembly");
    define_hidden(global_obj, "WebAssembly", v_obj(WasmSpace));
    for (int i = 1; i < 6; i++) {
        JsObj *p = WasmProtos[i] = obj_new_raw(CL_OBJECT, ObjectProto), *c = make_native(CLASSES[i].name, CLASSES[i].make, 1, 0);
        char tag[40];
        snprintf(tag, sizeof(tag), "WebAssembly.%s", CLASSES[i].name);
        define_tag(p, tag);
        c->fn_kind = FN_NORMAL;
        prop_set_raw(c, S_prototype, v_obj(p), P_HIDDEN | P_READONLY | P_LOCKED);
        prop_set_raw(p, S_constructor, v_obj(c), P_HIDDEN);
        define_hidden(WasmSpace, CLASSES[i].name, v_obj(c));
        if (i == 1) define_method(c, "exports", module_about, 1, 0), define_method(c, "imports", module_about, 1, 1), define_method(c, "customSections", module_about, 2, 2);
    }
    define_method(WasmSpace, "validate", wasm_module_ctor, 1, 1);
    define_getter(WasmProtos[WK_MEMORY], "buffer", memory_buffer, NULL, 0);
    define_method(WasmProtos[WK_MEMORY], "grow", memory_grow, 1, 0);
    define_getter(WasmProtos[WK_TABLE], "length", table_method, NULL, 0);
    define_method(WasmProtos[WK_TABLE], "get", table_method, 1, 1);
    define_method(WasmProtos[WK_TABLE], "set", table_method, 1, 2);
    define_method(WasmProtos[WK_TABLE], "grow", table_method, 1, 3);
    define_getter(WasmProtos[WK_GLOBAL], "value", global_get, global_set, 0);
    define_method(WasmProtos[WK_GLOBAL], "valueOf", global_get, 0, 0);
}
