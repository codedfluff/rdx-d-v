/* web/js_iterate.c - the tables behind Map and Set, and going through what
   can be gone through (for...of, [...x], destructuring). Part of the
   browser (included by js_eval.c). */

/* ---------------------------------------------------------------- tables */

/* A Map's or Set's entries: pairs of Values in extra (extra_len of them,
   room for extra_cap), in the order they were put in; a removed one is
   (undefined, null) until the table is next packed. bound: where each key
   is (ints: entry + 1, open addressing, twice extra_cap slots); acap: how
   many entries are left; magic: how often it has been packed, and arr:
   where the entries went that last time, for iterators under way. */

static int map_gone(const JsObj *m, int i) {
    const Value *e = m->extra;
    return e[2 * i].t == V_UNDEF && e[2 * i + 1].t == V_NULL;
}

static unsigned key_hash(Value k) {
    unsigned long long x = 0;
    switch (k.t) {
    case V_NUM:
        if (k.u.n == 0 || is_nan(k.u.n)) return k.u.n == 0 ? 7 : 11; /* (0 and -0 are one key) */
        memcpy(&x, &k.u.n, 8);
        break;
    case V_STR: case V_BIG: case V_SYM:
        if (!k.u.s->hash) k.u.s->hash = str_hash(k.u.s->s, k.u.s->len);
        return k.u.s->hash;
    case V_OBJ: x = (unsigned long long)(size_t)k.u.o; break;
    case V_BOOL: return 3 + (unsigned)k.u.b;
    default: return (unsigned)k.t + 20;
    }
    x *= 0x9E3779B97F4A7C15ull;
    return (unsigned)(x >> 32);
}

static int map_find(JsObj *m, Value key) {
    const int *at = (const int *)m->bound;
    const Value *e = m->extra;
    if (!at || !m->extra_len) return -1;
    unsigned mask = (unsigned)m->extra_cap * 2 - 1, h = key_hash(key) & mask;
    for (; at[h]; h = (h + 1) & mask) {
        int i = at[h] - 1;
        if (i < m->extra_len && !map_gone(m, i) && same_value_zero(e[2 * i], key)) return i;
    }
    return -1;
}

static void map_index(JsObj *m, int i) {
    int *at = (int *)m->bound;
    unsigned mask = (unsigned)m->extra_cap * 2 - 1, h = key_hash(((Value *)m->extra)[2 * i]) & mask;
    while (at[h]) h = (h + 1) & mask;
    at[h] = i + 1;
}

/* Make room: drop removed entries if they are many, or grow. */
static int map_room(JsObj *m) {
    int cap = m->extra_cap ? m->extra_cap : 8;
    if (m->acap * 2 > m->extra_len || !m->extra_cap) cap = m->extra_cap ? cap * 2 : cap;
    Value *e = malloc(sizeof(Value) * 2 * (size_t)cap), *old = m->extra;
    int *at = malloc(sizeof(int) * 2 * (size_t)cap);
    int *moved = m->extra_len ? malloc(sizeof(int) * (size_t)(m->extra_len + 1)) : NULL;
    if (!e || !at || (m->extra_len && !moved)) {
        free(e);
        free(at);
        free(moved);
        js_oom_where(__LINE__);
        return 0;
    }
    int n = 0;
    for (int i = 0; i < m->extra_len; i++) {
        moved[i] = n;
        if (map_gone(m, i)) continue;
        e[2 * n] = old[2 * i];
        e[2 * n + 1] = old[2 * i + 1];
        n++;
    }
    if (moved) {
        moved[m->extra_len] = n;
        free(m->arr);
        m->arr = (Value *)moved;
    }
    heap_since_gc += sizeof(Value) * (size_t)cap;
    free(old);
    free(m->bound);
    memset(at, 0, sizeof(int) * 2 * (size_t)cap);
    m->extra = e;
    m->bound = (Value *)at;
    m->extra_cap = cap;
    m->extra_len = n;
    m->magic++;
    for (int i = 0; i < n; i++) map_index(m, i);
    return 1;
}

static void map_put(JsObj *m, Value key, Value v) {
    int i = map_find(m, key);
    if (i >= 0) {
        ((Value *)m->extra)[2 * i + 1] = v;
        return;
    }
    if (m->extra_len == m->extra_cap && !map_room(m)) return;
    if (key.t == V_NUM && key.u.n == 0) key.u.n = 0; /* (not -0) */
    Value *e = m->extra;
    e[2 * m->extra_len] = key;
    e[2 * m->extra_len + 1] = v;
    map_index(m, m->extra_len++);
    m->acap++;
}

static void map_remove(JsObj *m, int i) {
    ((Value *)m->extra)[2 * i] = v_undef();
    ((Value *)m->extra)[2 * i + 1] = v_null();
    m->acap--;
}

static void map_clear(JsObj *m) {
    for (int i = 0; i < m->extra_len; i++)
        if (!map_gone(m, i)) map_remove(m, i);
}

static int map_size(JsObj *m) { return m->acap; }

/* The next entry from *at on, which moves past it; -1: no more. */
static int map_step(JsObj *m, int *at, int *generation) {
    if (*generation != m->magic) { /* (packed since) */
        if (*generation == m->magic - 1 && m->arr) *at = ((int *)m->arr)[*at];
        else if (*at > m->extra_len) *at = m->extra_len;
        *generation = m->magic;
    }
    while (*at < m->extra_len && map_gone(m, *at)) ++*at;
    return *at < m->extra_len ? (*at)++ : -1;
}

static JsObj *new_array(int n);
/* kind: 0 its key, 1 its value, 2 both */
static Value map_item(JsObj *m, int i, int kind) {
    Value *e = m->extra, k = e[2 * i], v = m->cls == CL_SET ? k : e[2 * i + 1];
    if (kind < 2) return kind ? v : k;
    JsObj *p = new_array(2);
    arr_push(p, k);
    arr_push(p, v);
    return v_obj(p);
}

/* ---------------------------------------------------------------- iterating */

static JsObj *IteratorProto, *ArrayIteratorProto, *StringIteratorProto, *MapIteratorProto, *SetIteratorProto;

/* The built-ins' own iterators (js_array.c), known so that going through
   a plain array, string, Map or Set need not really make and ask one. */
static int array_keys(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int array_iterator_next(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int string_iterator(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int string_iterator_next(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int map_method(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int map_iterator_next(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static JsStr *S_next, *S_return;

enum { IT_SCRIPT, IT_ARRAY, IT_STRING, IT_TABLE };
typedef struct {
    int kind, done;
    int at, generation, what; /* (IT_TABLE: what = keys, values or both) */
    JsObj *o;
    JsStr *s;
    Value it, next;
} Iter;

static int still_native(JsObj *proto, JsStr *key, Native fn) {
    Prop *p = proto ? own_prop(proto, key) : NULL;
    return p && p->v.t == V_OBJ && p->v.u.o->native == fn;
}

/* Can v[Symbol.iterator] = method be gone through directly? */
static int iter_direct(Value v, Value method, Iter *x) {
    if (method.t != V_OBJ || !method.u.o->native) return 0;
    JsObj *f = method.u.o;
    if (v.t == V_OBJ && keeps_elements(v.u.o) && !v.u.o->proxy && f->native == array_keys && (f->magic & 0xFF) == 1 &&
        still_native(ArrayIteratorProto, S_next, array_iterator_next)) {
        x->kind = IT_ARRAY;
        x->o = v.u.o;
        return 1;
    }
    if (v.t == V_STR && f->native == string_iterator && still_native(StringIteratorProto, S_next, string_iterator_next)) {
        x->kind = IT_STRING;
        x->s = v.u.s;
        return 1;
    }
    if (v.t == V_OBJ && (v.u.o->cls == CL_MAP || v.u.o->cls == CL_SET) && f->native == map_method && (f->magic & 0xF) >= 8 &&
        ((f->magic & 0x10) != 0) == (v.u.o->cls == CL_SET) && !v.u.o->fn_kind &&
        still_native(v.u.o->cls == CL_SET ? SetIteratorProto : MapIteratorProto, S_next, map_iterator_next)) {
        x->kind = IT_TABLE;
        x->o = v.u.o;
        x->what = (f->magic & 0xF) - 8;
        x->generation = v.u.o->magic;
        return 1;
    }
    return 0;
}

/* Go on with an iterator that is already made. */
static int iter_of(Value it, Iter *x) {
    memset(x, 0, sizeof(*x));
    if (it.t != V_OBJ) return throw_type("the iterator is not an object", NULL, NULL);
    x->it = it;
    return get_value(it, S_next, &x->next);
}

static int iter_open_with(Value v, Value method, Iter *x) {
    memset(x, 0, sizeof(*x));
    if (iter_direct(v, method, x)) return C_NORMAL;
    Value it;
    TRY(call_function(method.u.o, v, NULL, 0, &it));
    if (it.t != V_OBJ) return throw_type("Result of the Symbol.iterator method is not an object", NULL, NULL);
    return iter_of(it, x);
}

static int not_iterable(Value v) {
    char what[80] = "";
    if (v.t == V_OBJ) strcpy(what, v.u.o->cls == CL_FUNCTION ? "a function" : "the object");
    else if (v.t == V_STR) strcpy(what, "the string");
    else {
        JsStr *s;
        if (v.t != V_SYM && to_string(v, &s) == C_NORMAL) strncat_safe(what, s->s, 60);
    }
    return throw_type(what, " is not iterable", NULL);
}

static int iter_open(Value v, Iter *x) {
    Value method;
    if (is_nullish(v)) return not_iterable(v);
    TRY(get_value(v, S_iterator, &method));
    if (!is_callable(method)) return not_iterable(v);
    return iter_open_with(v, method, x);
}

static int iter_next(Iter *x, Value *out, int *done) {
    *done = x->done;
    if (x->done) return C_NORMAL;
    switch (x->kind) {
    case IT_ARRAY: {
        JsObj *o = x->o;
        int len = o->alen;
        if (o->cls == CL_ARGUMENTS && (o->frozen & OF_LENGTH)) { /* (its length was changed) */
            Value lv;
            double d;
            TRY(get_value(v_obj(o), S_length, &lv));
            TRY(to_number(lv, &d));
            len = d > 0 && d < 2147483647.0 ? (int)d : 0;
        }
        if (x->at >= len) break;
        int i = x->at++;
        if (i < o->alen && !is_hole(o->arr[i])) {
            *out = o->arr[i];
            return C_NORMAL;
        }
        return get_index(v_obj(o), v_num(i), out);
    }
    case IT_STRING:
        if (x->at >= str_units(x->s)) break;
        else {
            int n = str_pair_at(x->s, x->at);
            *out = v_str(str_sub(x->s, x->at, x->at + n));
            x->at += n;
            return C_NORMAL;
        }
    case IT_TABLE: {
        int i = map_step(x->o, &x->at, &x->generation);
        if (i < 0) break;
        *out = map_item(x->o, i, x->what);
        return C_NORMAL;
    }
    default: {
        Value r, d;
        x->done = 1; /* (if anything below throws, it is not to be asked to finish) */
        if (!is_callable(x->next)) return throw_type("iterator.next is not a function", NULL, NULL);
        TRY(call_function(x->next.u.o, x->it, NULL, 0, &r));
        if (r.t != V_OBJ) return throw_type("Iterator result is not an object", NULL, NULL);
        TRY(get_value(r, S_done, &d));
        if (to_boolean(d)) break;
        TRY(get_value(r, S_value, out));
        x->done = 0;
        return C_NORMAL;
    }
    }
    x->done = *done = 1;
    *out = v_undef();
    return C_NORMAL;
}

/* Left before its end, with completion r (C_THROW: js_exception): tell the
   iterator. Gives the completion to go on with. */
static int iter_close(Iter *x, int r) {
    if (x->kind != IT_SCRIPT || x->done || js_abort) return r;
    x->done = 1;
    Value saved = js_exception, f, v = v_undef();
    JsStr *label = jump_label;
    int c = get_value(x->it, S_return, &f), called = 0;
    if (c == C_NORMAL && !is_nullish(f)) {
        if (!is_callable(f)) c = throw_type("iterator.return is not a function", NULL, NULL);
        else {
            c = call_function(f.u.o, x->it, NULL, 0, &v);
            called = 1;
        }
    }
    jump_label = label;
    if (js_abort) return C_THROW;
    if (r == C_THROW) {
        js_exception = saved;
        return r;
    }
    if (c == C_THROW) return c;
    js_exception = saved;
    if (called && v.t != V_OBJ) return throw_type("iterator.return() did not give an object", NULL, NULL);
    return r;
}

/* Everything an iterable yields. */
static int iterate_to_array(Value v, JsObj **out) {
    JsObj *a = new_array(0);
    Iter it;
    *out = a;
    if (stack_exhausted()) return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    TRY(iter_open(v, &it));
    if (it.kind == IT_ARRAY) arr_reserve(a, it.o->alen);
    for (;;) {
        Value item;
        int done;
        TRY(iter_next(&it, &item, &done));
        if (done) return C_NORMAL;
        arr_push(a, item);
        if (js_oom || (a->alen & 4095) == 0) TRY(check_limits());
    }
}

/* Everything in something with a length (Function.prototype.apply). */
static int list_from(Value v, JsObj **out) {
    JsObj *a = new_array(0);
    *out = a;
    if (v.t != V_OBJ) return throw_type("CreateListFromArrayLike called on non-object", NULL, NULL);
    Value lv;
    double len;
    TRY(get_value(v, S_length, &lv));
    TRY(to_number(lv, &len));
    if (is_nan(len) || len <= 0) return C_NORMAL;
    if (len > 10000000) return throw_error(RangeErrorProto, "Invalid array length");
    arr_reserve(a, (int)len);
    for (int i = 0; i < (int)len; i++) {
        Value item;
        TRY(get_index(v, v_num(i), &item));
        arr_push(a, item);
    }
    return C_NORMAL;
}
