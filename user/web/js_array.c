/* web/js_array.c - arrays, iterators, Map and Set. Part of the browser
   (included by js_lib.c).

   The methods of arrays work on anything with a length, as the standard
   has it; plain arrays (nearly all of them) take short cuts. */

/* An ordinary array with all its elements in arr (see OF_SPARSE). */
static JsObj *dense(Value v) {
    return v.t == V_OBJ && v.u.o->cls == CL_ARRAY && !v.u.o->frozen && !v.u.o->proxy ? v.u.o : NULL;
}

#define MAX_LENGTH 9007199254740991.0

static int length_of(Value o, double *out) {
    if (o.t == V_OBJ && o.u.o->cls == CL_ARRAY && !o.u.o->proxy) {
        *out = o.u.o->alen;
        return C_NORMAL;
    }
    if (o.t == V_OBJ && is_typed(o.u.o)) {
        *out = typed_len(o.u.o);
        return C_NORMAL;
    }
    Value v;
    TRY(get_value(o, S_length, &v));
    return to_length(v, out);
}

/* `this` as an object, and how long it is */
static int array_this(Value this_v, Value *o, double *len) {
    if (is_nullish(this_v)) return throw_type("Array.prototype method called on null or undefined", NULL, NULL);
    TRY(to_object(this_v, o));
    return length_of(*o, len);
}

/* A relative index argument (negative: from the end) within [0, len]. */
static int arg_relative(Value v, double len, double fallback, double *out) {
    *out = fallback;
    if (v.t == V_UNDEF) return C_NORMAL;
    double d;
    TRY(to_integer(v, &d));
    *out = d < 0 ? (d + len > 0 ? d + len : 0) : d < len ? d : len;
    return C_NORMAL;
}

/* An element, if there is one there. */
static int element_at(Value o, double i, Value *out, int *there) {
    JsObj *a = o.u.o;
    *there = 1;
    if (a->cls == CL_ARRAY && i < a->alen && !is_hole(a->arr[(int)i])) {
        *out = a->arr[(int)i];
        return C_NORMAL;
    }
    if (is_typed(a)) {
        if ((*there = i < typed_len(a))) *out = typed_at(a, (int)i);
        return C_NORMAL;
    }
    JsStr *k;
    TRY(to_key(v_num(i), &k));
    TRY(has_prop(a, k, there));
    return *there ? get_value(o, k, out) : C_NORMAL;
}

static int put_element(Value o, double i, Value v) { return set_index(o, v_num(i), v, 1); }

static int remove_element(Value o, double i) {
    JsStr *k;
    int ok;
    TRY(to_key(v_num(i), &k));
    TRY(delete_own(o.u.o, k, &ok));
    return ok ? C_NORMAL : throw_type("Cannot delete property '", k->s, "' of object");
}

static int put_length(Value o, double n) { return put_strict(o, S_length, v_num(n)); }

/* Make element i of a result. */
static int create_element(Value o, double i, Value v) {
    JsObj *a = dense(o);
    if (a && i == a->alen) {
        arr_push(a, v);
        return C_NORMAL;
    }
    JsStr *k;
    TRY(to_key(v_num(i), &k));
    return create_data_strict(o.u.o, k, v);
}

static int is_array(Value v, int *yes) {
    *yes = 0;
    if (v.t != V_OBJ) return C_NORMAL;
    JsObj *o = v.u.o;
    while (o->proxy) {
        if (!o->home) return throw_type("Cannot perform 'IsArray' on a proxy that has been revoked", NULL, NULL);
        o = o->target;
    }
    *yes = o->cls == CL_ARRAY;
    return C_NORMAL;
}

/* The object a method puts its result in: an array, or what a subclass says. */
static JsObj *ArrayCtor;
static int species_array(Value o, double n, Value *out) {
    int yes;
    if (dense(o) && o.u.o->proto == ArrayProto && !own_prop(o.u.o, S_constructor)) {
        Prop *c = own_prop(ArrayProto, S_constructor);
        if (c && c->v.t == V_OBJ && c->v.u.o == ArrayCtor) {
            if (n > 4294967295.0) return throw_error(RangeErrorProto, "Invalid array length");
            *out = v_obj(new_array(0));
            return C_NORMAL;
        }
    }
    TRY(is_array(o, &yes));
    Value c = v_undef();
    if (yes) {
        TRY(get_value(o, S_constructor, &c));
        if (c.t == V_OBJ) {
            TRY(get_value(c, intern_c("@@species"), &c));
            if (c.t == V_NULL) c = v_undef();
        }
    }
    if (c.t == V_UNDEF || (c.t == V_OBJ && c.u.o == ArrayCtor)) {
        if (n > 4294967295.0) return throw_error(RangeErrorProto, "Invalid array length");
        JsObj *a = new_array(0);
        if (n && n <= MAX_ELEMENTS && c.t == V_OBJ) arr_set_len(a, 0);
        *out = v_obj(a);
        return C_NORMAL;
    }
    if (!is_constructor(c)) return throw_type("object.constructor[Symbol.species] is not a constructor", NULL, NULL);
    Value size = v_num(n);
    return construct(c.u.o, &size, 1, c.u.o, out);
}

/* ================================================================ the Array constructor */

NATIVE(array_ctor) {
    UNUSED;
    JsObj *a = new_array(0);
    if (argc == 1 && args[0].t == V_NUM) {
        double n = args[0].u.n;
        if (n < 0 || n != js_trunc(n) || n > 4294967295.0) return throw_error(RangeErrorProto, "Invalid array length");
        if (n <= MAX_ELEMENTS) arr_set_len(a, (int)n);
    } else {
        for (int i = 0; i < argc; i++) arr_push(a, args[i]);
    }
    *ret = v_obj(a);
    return C_NORMAL;
}

NATIVE(array_is_array) {
    UNUSED;
    int yes;
    TRY(is_array(ARG(0), &yes));
    *ret = v_bool(yes);
    return C_NORMAL;
}

/* What `this` makes when it is a constructor (Array.of on a subclass), else an array. */
static int make_with(Value ctor, int with_size, double n, Value *out) {
    if (is_constructor(ctor) && !(ctor.t == V_OBJ && ctor.u.o == ArrayCtor)) {
        Value size = v_num(n);
        return construct(ctor.u.o, &size, with_size, ctor.u.o, out);
    }
    if (with_size && n > 4294967295.0) return throw_error(RangeErrorProto, "Invalid array length");
    *out = v_obj(new_array(0));
    return C_NORMAL;
}

NATIVE(array_from) {
    UNUSED;
    Value src = ARG(0), fn = ARG(1), make, out;
    if (fn.t != V_UNDEF && !is_callable(fn)) return throw_type("Array.from: the second argument is not a function", NULL, NULL);
    TRY(get_method(src, S_iterator, &make));
    if (make.t != V_UNDEF) {
        Iter it;
        TRY(make_with(this_v, 0, 0, &out));
        TRY(iter_open_with(src, make, &it));
        for (double i = 0;; i++) {
            Value v;
            int done;
            TRY(iter_next(&it, &v, &done));
            if (done) {
                *ret = out;
                return put_length(out, i);
            }
            int r = C_NORMAL;
            if (fn.t != V_UNDEF) {
                Value a[2] = {v, v_num(i)};
                r = call_function(fn.u.o, ARG(2), a, 2, &v);
            }
            if (r == C_NORMAL) r = create_element(out, i, v);
            if (r != C_NORMAL) return iter_close(&it, r);
        }
    }
    Value o;
    double len;
    TRY(array_this(src, &o, &len));
    TRY(make_with(this_v, 1, len, &out));
    for (double i = 0; i < len; i++) {
        Value v;
        TRY(get_index(o, v_num(i), &v));
        if (fn.t != V_UNDEF) {
            Value a[2] = {v, v_num(i)};
            TRY(call_function(fn.u.o, ARG(2), a, 2, &v));
        }
        TRY(create_element(out, i, v));
    }
    *ret = out;
    return put_length(out, len);
}

NATIVE(array_of) {
    UNUSED;
    TRY(make_with(this_v, 1, argc, ret));
    Value out = *ret;
    for (int i = 0; i < argc; i++) TRY(create_element(out, i, args[i]));
    return put_length(out, argc);
}

/* (Array[Symbol.species], and others': the constructor itself) */
NATIVE(species_getter) {
    UNUSED;
    *ret = this_v;
    return C_NORMAL;
}

/* ================================================================ changing an array */

NATIVE(array_push) {
    UNUSED;
    JsObj *a = dense(this_v);
    if (a) {
        for (int i = 0; i < argc; i++) arr_push(a, args[i]);
        *ret = v_num(a->alen);
        return C_NORMAL;
    }
    Value o;
    double len;
    TRY(array_this(this_v, &o, &len));
    if (len + argc > MAX_LENGTH) return throw_type("Pushing past the greatest array length", NULL, NULL);
    for (int i = 0; i < argc; i++) TRY(put_element(o, len + i, args[i]));
    *ret = v_num(len + argc);
    return put_length(o, len + argc);
}

NATIVE(array_pop) {
    UNUSED;
    JsObj *a = dense(this_v);
    if (a && (!a->alen || !is_hole(a->arr[a->alen - 1]))) {
        *ret = a->alen ? a->arr[--a->alen] : v_undef();
        return C_NORMAL;
    }
    Value o;
    double len;
    TRY(array_this(this_v, &o, &len));
    *ret = v_undef();
    if (len == 0) return put_length(o, 0);
    TRY(get_index(o, v_num(len - 1), ret));
    TRY(remove_element(o, len - 1));
    return put_length(o, len - 1);
}

/* Move elements [from, from + n) to start at `to`, holes and all. */
static int move_elements(Value o, double from, double to, double n) {
    int up = to > from;
    for (double k = 0; k < n; k++) {
        double i = up ? n - 1 - k : k;
        Value v;
        int there;
        TRY(element_at(o, from + i, &v, &there));
        if (there) TRY(put_element(o, to + i, v));
        else TRY(remove_element(o, to + i));
        if (js_abort || js_oom) return check_limits();
        if (!((int)k & 1023)) TRY(check_limits());
    }
    return C_NORMAL;
}

NATIVE(array_shift) {
    UNUSED;
    JsObj *a = dense(this_v);
    if (a) {
        *ret = a->alen ? real(a->arr[0]) : v_undef();
        if (!a->alen) return C_NORMAL;
        memmove(a->arr, a->arr + 1, sizeof(Value) * (size_t)(a->alen - 1));
        a->alen--;
        return C_NORMAL;
    }
    Value o;
    double len;
    TRY(array_this(this_v, &o, &len));
    *ret = v_undef();
    if (len == 0) return put_length(o, 0);
    Value first;
    TRY(get_index(o, v_num(0), &first));
    TRY(move_elements(o, 1, 0, len - 1));
    TRY(remove_element(o, len - 1));
    *ret = first;
    return put_length(o, len - 1);
}

NATIVE(array_unshift) {
    UNUSED;
    JsObj *a = dense(this_v);
    if (a) {
        arr_reserve(a, a->alen + argc);
        if (js_oom) return C_NORMAL;
        memmove(a->arr + argc, a->arr, sizeof(Value) * (size_t)a->alen);
        for (int i = 0; i < argc; i++) a->arr[i] = args[i];
        a->alen += argc;
        *ret = v_num(a->alen);
        return C_NORMAL;
    }
    Value o;
    double len;
    TRY(array_this(this_v, &o, &len));
    if (argc) {
        if (len + argc > MAX_LENGTH) return throw_type("Pushing past the greatest array length", NULL, NULL);
        TRY(move_elements(o, 0, argc, len));
        for (int i = 0; i < argc; i++) TRY(put_element(o, i, args[i]));
    }
    *ret = v_num(len + argc);
    return put_length(o, len + argc);
}

NATIVE(array_slice) {
    UNUSED;
    Value o, out;
    double len, from, to;
    TRY(array_this(this_v, &o, &len));
    TRY(arg_relative(ARG(0), len, 0, &from));
    TRY(arg_relative(ARG(1), len, len, &to));
    TRY(species_array(o, to > from ? to - from : 0, &out));
    JsObj *a = dense(o), *b = dense(out);
    if (a && b && !b->alen && to <= a->alen) {
        if (to > from) arr_reserve(b, (int)(to - from));
        for (int i = (int)from; i < (int)to; i++) arr_push_slot(b, a->arr[i]);
        *ret = out;
        return C_NORMAL;
    }
    double n = 0;
    for (double i = from; i < to; i++, n++) {
        Value v;
        int there;
        TRY(element_at(o, i, &v, &there));
        if (there) TRY(create_element(out, n, v));
    }
    *ret = out;
    return put_length(out, n);
}

NATIVE(array_splice) {
    UNUSED;
    Value o, out;
    double len, start, count = 0;
    TRY(array_this(this_v, &o, &len));
    TRY(arg_relative(ARG(0), len, 0, &start));
    if (argc == 1) count = len - start;
    else if (argc > 1) {
        TRY(to_integer(args[1], &count));
        count = clamp(count, 0, len - start);
    }
    int add = argc > 2 ? argc - 2 : 0;
    if (len + add - count > MAX_LENGTH) return throw_type("Splicing past the greatest array length", NULL, NULL);
    TRY(species_array(o, count, &out));
    JsObj *a = dense(o), *b = dense(out);
    if (a && b && !b->alen && a->alen == len) {
        int at = (int)start, n = (int)count;
        arr_reserve(b, n);
        for (int i = 0; i < n; i++) arr_push_slot(b, a->arr[at + i]);
        arr_reserve(a, a->alen - n + add);
        if (js_oom) return C_NORMAL;
        memmove(a->arr + at + add, a->arr + at + n, sizeof(Value) * (size_t)(a->alen - at - n));
        for (int i = 0; i < add; i++) a->arr[at + i] = args[2 + i];
        a->alen += add - n;
        *ret = out;
        return C_NORMAL;
    }
    for (double i = 0; i < count; i++) {
        Value v;
        int there;
        TRY(element_at(o, start + i, &v, &there));
        if (there) TRY(create_element(out, i, v));
    }
    TRY(put_length(out, count));
    if (add != count) TRY(move_elements(o, start + count, start + add, len - start - count));
    for (double i = len; i > len - count + add; i--) TRY(remove_element(o, i - 1));
    for (int i = 0; i < add; i++) TRY(put_element(o, start + i, args[2 + i]));
    *ret = out;
    return put_length(o, len - count + add);
}

NATIVE(array_concat) {
    UNUSED;
    Value o, out;
    if (is_nullish(this_v)) return throw_type("Array.prototype.concat called on null or undefined", NULL, NULL);
    TRY(to_object(this_v, &o));
    TRY(species_array(o, 0, &out));
    JsObj *b = dense(out);
    static JsStr *spreadable;
    if (!spreadable) spreadable = intern_c("@@isConcatSpreadable");
    double n = 0;
    for (int k = -1; k < argc; k++) {
        Value e = k < 0 ? o : args[k];
        int spread = 0;
        if (e.t == V_OBJ) {
            Value s;
            TRY(get_value(e, spreadable, &s));
            if (s.t != V_UNDEF) spread = to_boolean(s);
            else TRY(is_array(e, &spread));
        }
        if (!spread) {
            if (n >= MAX_LENGTH) return throw_type("Too long an array", NULL, NULL);
            TRY(create_element(out, n++, e));
            continue;
        }
        double len;
        TRY(length_of(e, &len));
        if (n + len > MAX_LENGTH) return throw_type("Too long an array", NULL, NULL);
        JsObj *a = dense(e);
        if (a && b && b->alen == n) {
            arr_reserve(b, b->alen + a->alen);
            for (int i = 0; i < a->alen; i++) arr_push_slot(b, a->arr[i]);
            n += a->alen;
            continue;
        }
        for (double i = 0; i < len; i++, n++) {
            Value v;
            int there;
            TRY(element_at(e, i, &v, &there));
            if (there) TRY(create_element(out, n, v));
        }
    }
    *ret = out;
    if (b && b->alen == n) return C_NORMAL;
    return put_length(out, n);
}

/* ---------------------------------------------------------------- join, toString, toLocaleString */

static JsObj *joining[64]; /* arrays being joined (one inside itself gives "") */
static int joining_n;

static int join_elements(Value o, double len, JsStr *sep, int locale, JsStr **out) {
    *out = S_empty;
    for (int i = 0; i < joining_n; i++)
        if (joining[i] == o.u.o) return C_NORMAL;
    if (joining_n == 64 || stack_exhausted()) return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    joining[joining_n++] = o.u.o;
    Buf b = {0};
    int r = C_NORMAL;
    for (double i = 0; i < len && r == C_NORMAL; i++) {
        if (i) buf_add(&b, sep->s, sep->len);
        Value v;
        r = get_index(o, v_num(i), &v);
        if (r != C_NORMAL || is_nullish(v)) continue;
        if (locale) {
            Value f;
            r = get_value(v, intern_c("toLocaleString"), &f);
            if (r == C_NORMAL && !is_callable(f)) r = throw_type("toLocaleString is not a function", NULL, NULL);
            if (r == C_NORMAL) r = call_function(f.u.o, v, NULL, 0, &v);
        }
        JsStr *s;
        if (r == C_NORMAL) r = to_string(v, &s);
        if (r == C_NORMAL) buf_add(&b, s->s, s->len);
        if (js_oom) r = check_limits();
    }
    joining_n--;
    if (r == C_NORMAL) *out = buf_done(&b);
    else free(b.p);
    return r;
}

/* magic: 0 join, 1 toLocaleString; | 0x100 the typed arrays' */
NATIVE(array_join) {
    UNUSED;
    Value o;
    double len;
    JsStr *sep = intern_c(","), *s;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    if (!(self->magic & 1) && ARG(0).t != V_UNDEF) TRY(to_string(ARG(0), &sep));
    TRY(join_elements(o, len, sep, self->magic & 1, &s));
    *ret = v_str(s);
    return C_NORMAL;
}

static int object_to_string(JsObj *self, Value this_v, Value *args, int argc, Value *ret);

NATIVE(array_to_string) {
    UNUSED;
    Value o, join;
    TRY(to_object(this_v, &o));
    TRY(get_value(o, intern_c("join"), &join));
    if (is_callable(join)) return call_function(join.u.o, o, NULL, 0, ret);
    return object_to_string(self, o, NULL, 0, ret);
}

/* ---------------------------------------------------------------- reverse, fill, copyWithin */

NATIVE(array_reverse) {
    UNUSED;
    Value o;
    double len;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    *ret = o;
    if (is_typed(o.u.o)) {
        int size = TYPED_BYTES[o.u.o->fn_kind];
        unsigned char *p = typed_bytes(o.u.o), *q = p + ((size_t)len - 1) * (size_t)size, t[8];
        for (; len > 1 && p < q; p += size, q -= size) memcpy(t, p, (size_t)size), memcpy(p, q, (size_t)size), memcpy(q, t, (size_t)size);
        return C_NORMAL;
    }
    if (dense(o)) {
        JsObj *a = o.u.o;
        for (int i = 0, j = a->alen - 1; i < j; i++, j--) {
            Value t = a->arr[i];
            a->arr[i] = a->arr[j];
            a->arr[j] = t;
        }
        return C_NORMAL;
    }
    for (double i = 0; i < js_floor(len / 2); i++) {
        double j = len - 1 - i;
        Value a, b;
        int has_a, has_b;
        TRY(element_at(o, i, &a, &has_a));
        TRY(element_at(o, j, &b, &has_b));
        if (has_b) TRY(put_element(o, i, b));
        else if (has_a) TRY(remove_element(o, i));
        if (has_a) TRY(put_element(o, j, a));
        else if (has_b) TRY(remove_element(o, j));
        TRY(check_limits());
    }
    return C_NORMAL;
}

NATIVE(array_fill) {
    UNUSED;
    Value o, v = ARG(0);
    double len, from, to;
    int typed = self->magic & 0x100;
    if (typed) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    if (typed) TRY(typed_value(o.u.o->fn_kind, v, &v));
    TRY(arg_relative(ARG(1), len, 0, &from));
    TRY(arg_relative(ARG(2), len, len, &to));
    *ret = o;
    if (typed) { /* the first one, then doubled */
        if (buffer_gone(o.u.o->target)) return gone_error();
        int n = to < typed_len(o.u.o) ? (int)to : typed_len(o.u.o), size = TYPED_BYTES[o.u.o->fn_kind];
        if (from >= n) return C_NORMAL;
        typed_store(o.u.o, (int)from, v);
        unsigned char *p = typed_bytes(o.u.o) + (size_t)from * (size_t)size;
        size_t all = (size_t)(n - (int)from) * (size_t)size;
        for (size_t k = (size_t)size; k < all; k *= 2) memcpy(p + k, p, k < all - k ? k : all - k);
        return C_NORMAL;
    }
    if (dense(o) && to <= o.u.o->alen) {
        for (int i = (int)from; i < (int)to; i++) o.u.o->arr[i] = v;
        return C_NORMAL;
    }
    for (double i = from; i < to; i++) {
        TRY(put_element(o, i, v));
        TRY(check_limits());
    }
    return C_NORMAL;
}

NATIVE(array_copy_within) {
    UNUSED;
    Value o;
    double len, to, from, last;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    TRY(arg_relative(ARG(0), len, 0, &to));
    TRY(arg_relative(ARG(1), len, 0, &from));
    TRY(arg_relative(ARG(2), len, len, &last));
    double n = last - from < len - to ? last - from : len - to;
    *ret = o;
    if (n <= 0) return C_NORMAL;
    if (is_typed(o.u.o)) {
        size_t size = (size_t)TYPED_BYTES[o.u.o->fn_kind];
        unsigned char *p = typed_bytes(o.u.o);
        if (buffer_gone(o.u.o->target)) return gone_error();
        int now = typed_len(o.u.o); /* (asking for the numbers may have changed it) */
        if (from + n <= now && to + n <= now) memmove(p + (size_t)to * size, p + (size_t)from * size, (size_t)n * size);
        return C_NORMAL;
    }
    if (dense(o)) {
        JsObj *a = o.u.o;
        if (from + n > a->alen || to + n > a->alen) return C_NORMAL;
        memmove(a->arr + (int)to, a->arr + (int)from, sizeof(Value) * (size_t)n);
        return C_NORMAL;
    }
    return move_elements(o, from, to, n);
}

/* ================================================================ looking through an array */

/* magic: 0 indexOf, 1 lastIndexOf, 2 includes */
NATIVE(array_index_of) {
    UNUSED;
    Value o, want = ARG(0);
    double len, from;
    int mode = self->magic & 0xFF;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    *ret = mode == 2 ? v_bool(0) : v_num(-1);
    if (len == 0) return C_NORMAL;
    JsObj *a = dense(o);
    if (mode == 1) {
        from = len - 1;
        if (argc > 1) {
            double d;
            TRY(to_integer(args[1], &d));
            from = d < 0 ? len + d : d < len - 1 ? d : len - 1;
        }
        for (double i = from; i >= 0; i--) {
            Value v;
            int there = 1;
            if (a && i < a->alen && !is_hole(a->arr[(int)i])) v = a->arr[(int)i];
            else TRY(element_at(o, i, &v, &there));
            if (there && strict_equals(v, want)) {
                *ret = v_num(i);
                return C_NORMAL;
            }
        }
        return C_NORMAL;
    }
    TRY(arg_relative(ARG(1), len, 0, &from));
    for (double i = from; i < len; i++) {
        Value v = v_undef();
        int there = 1;
        if (a && i < a->alen && !is_hole(a->arr[(int)i])) v = a->arr[(int)i];
        else if (mode == 2) TRY(get_index(o, v_num(i), &v));
        else TRY(element_at(o, i, &v, &there));
        if (mode == 2 ? same_value_zero(v, want) : there && strict_equals(v, want)) {
            *ret = mode == 2 ? v_bool(1) : v_num(i);
            return C_NORMAL;
        }
    }
    return C_NORMAL;
}

/* The callback methods. magic: 0 forEach, 1 map, 2 filter, 3 find,
   4 findIndex, 5 some, 6 every, 7 findLast, 8 findLastIndex, 9 flatMap;
   | 0x100 the typed arrays' */
static int flatten_into(Value out, double *n, Value v, double depth);

NATIVE(array_iterate) {
    UNUSED;
    Value o, fn = ARG(0), this_arg = ARG(1), out = v_undef();
    double len, n = 0;
    int mode = self->magic & 0xFF, typed = self->magic & 0x100, find = mode == 3 || mode == 4 || mode == 7 || mode == 8;
    if (typed) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    if (!is_callable(fn)) {
        char what[80] = "";
        JsStr *s;
        if (fn.t != V_OBJ && fn.t != V_SYM && to_string(fn, &s) == C_NORMAL) strncat_safe(what, s->s, 60);
        return throw_type(what[0] ? what : "the callback", " is not a function", NULL);
    }
    if (typed && mode == 2) out = v_obj(new_array(0)); /* (then copied to an array of the right kind) */
    else if (typed && mode == 1) TRY(typed_species(o.u.o, len, &out));
    else if (mode == 1 || mode == 2 || mode == 9) TRY(species_array(o, mode == 1 ? len : 0, &out));
    int backwards = mode == 7 || mode == 8;
    for (double k = 0; k < len; k++) {
        double i = backwards ? len - 1 - k : k;
        Value item = v_undef(), r;
        int there = 1;
        if (find || typed) TRY(get_index(o, v_num(i), &item));
        else TRY(element_at(o, i, &item, &there));
        if (!there) {
            if (mode == 1 && dense(out) && out.u.o->alen == i) arr_push_slot(out.u.o, v_hole());
            else if (!((int)k & 1023)) TRY(check_limits());
            continue;
        }
        Value a[3] = {item, v_num(i), o};
        TRY(call_function(fn.u.o, this_arg, a, 3, &r));
        switch (mode) {
        case 1: TRY(typed ? put_element(out, i, r) : create_element(out, i, r)); break;
        case 2: if (to_boolean(r)) TRY(create_element(out, n++, item)); break;
        case 3: case 7: if (to_boolean(r)) { *ret = item; return C_NORMAL; } break;
        case 4: case 8: if (to_boolean(r)) { *ret = v_num(i); return C_NORMAL; } break;
        case 5: if (to_boolean(r)) { *ret = v_bool(1); return C_NORMAL; } break;
        case 6: if (!to_boolean(r)) { *ret = v_bool(0); return C_NORMAL; } break;
        case 9: TRY(flatten_into(out, &n, r, 1)); break;
        }
    }
    switch (mode) {
    case 0: case 3: case 7: *ret = v_undef(); break;
    case 4: case 8: *ret = v_num(-1); break;
    case 5: *ret = v_bool(0); break;
    case 6: *ret = v_bool(1); break;
    default: *ret = out;
    }
    if (typed && mode == 2) {
        TRY(typed_species(o.u.o, n, ret));
        for (int i = 0; i < out.u.o->alen; i++) TRY(put_element(*ret, i, out.u.o->arr[i]));
    }
    return C_NORMAL;
}

/* magic 0 reduce, 1 reduceRight */
NATIVE(array_reduce) {
    UNUSED;
    Value o, fn = ARG(0), acc = ARG(1);
    double len, k = 0;
    int right = self->magic & 1, have = argc >= 2;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    if (!is_callable(fn)) return throw_type("the reduce callback is not a function", NULL, NULL);
    for (; k < len; k++) {
        double i = right ? len - 1 - k : k;
        Value v;
        int there;
        TRY(element_at(o, i, &v, &there));
        if (!there) continue;
        if (!have) {
            acc = v;
            have = 1;
            continue;
        }
        Value a[4] = {acc, v, v_num(i), o};
        TRY(call_function(fn.u.o, v_undef(), a, 4, &acc));
    }
    if (!have) return throw_type("Reduce of empty array with no initial value", NULL, NULL);
    *ret = acc;
    return C_NORMAL;
}

NATIVE(array_at) {
    UNUSED;
    Value o;
    double len, i;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    TRY(to_integer(ARG(0), &i));
    if (i < 0) i += len;
    *ret = v_undef();
    return i >= 0 && i < len ? get_index(o, v_num(i), ret) : C_NORMAL;
}

static int flatten_into(Value out, double *n, Value v, double depth) {
    int yes = 0;
    if (depth > 0) TRY(is_array(v, &yes));
    if (!yes) return create_element(out, (*n)++, v);
    if (stack_exhausted()) return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    double len;
    TRY(length_of(v, &len));
    for (double i = 0; i < len; i++) {
        Value e;
        int there;
        TRY(element_at(v, i, &e, &there));
        if (there) TRY(flatten_into(out, n, e, depth - 1));
    }
    return C_NORMAL;
}

NATIVE(array_flat) {
    UNUSED;
    Value o, out;
    double len, depth = 1, n = 0;
    TRY(array_this(this_v, &o, &len));
    if (ARG(0).t != V_UNDEF) TRY(to_integer(ARG(0), &depth));
    TRY(species_array(o, 0, &out));
    for (double i = 0; i < len; i++) {
        Value v;
        int there;
        TRY(element_at(o, i, &v, &there));
        if (there) TRY(flatten_into(out, &n, v, depth));
    }
    *ret = out;
    return C_NORMAL;
}

/* ================================================================ sorting */

/* A merge sort (stable, as the language requires). */
static int sort_compare(Value cmp, Value a, Value b, int *result) {
    if (a.t == V_UNDEF || b.t == V_UNDEF) {
        *result = a.t == V_UNDEF ? (b.t == V_UNDEF ? 0 : 1) : -1;
        return C_NORMAL;
    }
    if (cmp.t == V_OBJ) {
        Value pair[2] = {a, b}, r;
        double d;
        TRY(call_function(cmp.u.o, v_undef(), pair, 2, &r));
        TRY(to_number(r, &d));
        *result = d < 0 ? -1 : d > 0 ? 1 : 0;
        return C_NORMAL;
    }
    if (cmp.t == V_NULL) { /* (typed arrays: as numbers, -0 before 0 and NaN last) */
        if (a.t == V_BIG) {
            *result = big_compare(a.u.s, b.u.s);
            return C_NORMAL;
        }
        double x = a.u.n, y = b.u.n;
        *result = is_nan(x) || is_nan(y) ? is_nan(x) - is_nan(y) : x < y ? -1 : x > y ? 1 : x != 0 ? 0 : (1 / y < 0) - (1 / x < 0);
        return C_NORMAL;
    }
    JsStr *sa, *sb;
    TRY(to_string(a, &sa));
    TRY(to_string(b, &sb));
    *result = str_cmp(sa, sb);
    return C_NORMAL;
}

static int merge_sort(Value *v, Value *tmp, int n, Value cmp) {
    if (n < 2) return C_NORMAL;
    int h = n / 2, c;
    TRY(merge_sort(v, tmp, h, cmp));
    TRY(merge_sort(v + h, tmp, n - h, cmp));
    TRY(sort_compare(cmp, v[h], v[h - 1], &c));
    if (c >= 0) return C_NORMAL; /* (already in order) */
    int i = 0, j = h, k = 0;
    while (i < h && j < n) {
        TRY(sort_compare(cmp, v[j], v[i], &c));
        tmp[k++] = c < 0 ? v[j++] : v[i++];
    }
    while (i < h) tmp[k++] = v[i++];
    while (j < n) tmp[k++] = v[j++];
    memcpy(v, tmp, sizeof(Value) * (size_t)n);
    return C_NORMAL;
}

static int sort_values(JsObj *list, Value cmp) {
    Value *tmp = malloc(sizeof(Value) * (size_t)(list->alen + 1));
    if (!tmp) return throw_error(RangeErrorProto, "out of memory");
    memset(tmp, 0, sizeof(Value) * (size_t)(list->alen + 1));
    gc_extra_add(tmp, sizeof(Value) * (size_t)(list->alen + 1));
    int r = merge_sort(list->arr, tmp, list->alen, cmp);
    gc_extra_remove(tmp);
    free(tmp);
    return r;
}

/* sort (magic 0) and toSorted (1); | 0x100 the typed arrays' */
NATIVE(array_sort) {
    UNUSED;
    Value o, cmp = ARG(0);
    double len;
    int typed = self->magic & 0x100, copy = self->magic & 1;
    if (cmp.t != V_UNDEF && !is_callable(cmp)) return throw_type("The comparison function must be either a function or undefined", NULL, NULL);
    if (typed) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    if (copy && len > 4294967295.0) return throw_error(RangeErrorProto, "Invalid array length");
    if (typed && cmp.t == V_UNDEF) cmp = v_null();
    JsObj *list = new_array(0);
    for (double i = 0; i < len; i++) {
        Value v;
        int there = 1;
        if (copy) TRY(get_index(o, v_num(i), &v));
        else TRY(element_at(o, i, &v, &there));
        if (there) arr_push(list, v);
    }
    TRY(sort_values(list, cmp));
    if (copy) {
        *ret = v_obj(list);
        if (typed) {
            JsObj *t = typed_new(o.u.o->fn_kind, list->alen);
            for (int i = 0; i < list->alen && i < typed_len(t); i++) typed_store(t, i, list->arr[i]);
            *ret = v_obj(t);
        }
        return C_NORMAL;
    }
    *ret = o;
    if (typed) {
        for (int i = 0, n = typed_len(o.u.o); i < list->alen && i < n; i++) typed_store(o.u.o, i, list->arr[i]);
        return C_NORMAL;
    }
    JsObj *a = dense(o);
    if (a && a->alen == len && list->alen == len) {
        memcpy(a->arr, list->arr, sizeof(Value) * (size_t)len);
        return C_NORMAL;
    }
    for (int i = 0; i < list->alen; i++) TRY(put_element(o, i, list->arr[i]));
    for (double i = list->alen; i < len; i++) {
        Value v;
        int there;
        TRY(element_at(o, i, &v, &there));
        if (there) TRY(remove_element(o, i));
    }
    return C_NORMAL;
}

/* The methods that leave the array alone and give a changed copy:
   magic 0 toReversed, 1 toSpliced, 2 with; | 0x100 the typed arrays' */
NATIVE(array_changed_copy) {
    UNUSED;
    Value o, v = ARG(1);
    double len, at = 0, skip = 0;
    int mode = self->magic & 0xFF, typed = self->magic & 0x100, add = 0;
    if (typed) TRY(typed_this(this_v));
    TRY(array_this(this_v, &o, &len));
    if (mode == 1) {
        TRY(arg_relative(ARG(0), len, 0, &at));
        if (argc == 1) skip = len - at;
        else if (argc > 1) {
            TRY(to_integer(args[1], &skip));
            skip = clamp(skip, 0, len - at);
        }
        add = argc > 2 ? argc - 2 : 0;
        if (len + add - skip > MAX_LENGTH) return throw_type("Too long an array", NULL, NULL);
    } else if (mode == 2) {
        TRY(to_integer(ARG(0), &at));
        if (at < 0) at += len;
        if (typed) TRY(typed_value(o.u.o->fn_kind, v, &v));
        if (at < 0 || at >= len) return throw_error(RangeErrorProto, "Invalid index : the array is not that long");
    }
    if (len + add - skip > 4294967295.0) return throw_error(RangeErrorProto, "Invalid array length");
    JsObj *out = new_array(0);
    for (double i = 0; i < len; i++) {
        Value e = v;
        if (mode == 1 && i == at)
            for (int k = 0; k < add; k++) arr_push(out, args[2 + k]);
        if (mode == 1 && i >= at && i < at + skip) continue;
        if (mode != 2 || i != at) TRY(get_index(o, v_num(mode == 0 ? len - 1 - i : i), &e));
        arr_push(out, e);
        if (js_oom) return check_limits();
    }
    if (mode == 1 && at == len)
        for (int k = 0; k < add; k++) arr_push(out, args[2 + k]);
    *ret = v_obj(out);
    if (typed) {
        JsObj *t = typed_new(o.u.o->fn_kind, out->alen);
        for (int i = 0; i < out->alen && i < typed_len(t); i++) {
            Value e;
            TRY(typed_value(t->fn_kind, out->arr[i], &e));
            typed_store(t, i, e);
        }
        *ret = v_obj(t);
    }
    return C_NORMAL;
}

/* ================================================================ iterators */

/* An iterator made here: CL_ITERATOR; target: what it goes through (NULL
   when done), magic: where it is, extra_len: 0 keys, 1 values, 2 entries,
   extra_cap: a table's generation when it was last there. */
static JsObj *iterator_new(JsObj *proto, JsObj *over, int kind) {
    JsObj *it = obj_new_raw(CL_ITERATOR, proto);
    it->target = over;
    it->extra_len = kind;
    if (over && (over->cls == CL_MAP || over->cls == CL_SET)) it->extra_cap = over->magic;
    return it;
}

/* keys (magic 0), values (1), entries (2) of an array; | 0x100 of a typed one */
NATIVE(array_keys) {
    UNUSED;
    Value o;
    if (self->magic & 0x100) TRY(typed_this(this_v));
    TRY(to_object(this_v, &o));
    *ret = v_obj(iterator_new(ArrayIteratorProto, o.u.o, self->magic & 0xFF));
    return C_NORMAL;
}

static Value pair_of(Value a, Value b) {
    JsObj *p = new_array(2);
    arr_push(p, a);
    arr_push(p, b);
    return v_obj(p);
}

NATIVE(array_iterator_next) {
    UNUSED;
    if (this_v.t != V_OBJ || this_v.u.o->cls != CL_ITERATOR || this_v.u.o->proto == NULL || this_v.u.o->fn_kind)
        return throw_type("next method called on incompatible receiver", NULL, NULL);
    JsObj *it = this_v.u.o;
    *ret = v_obj(iter_result(v_undef(), 1));
    if (!it->target) return C_NORMAL;
    double len;
    TRY(length_of(v_obj(it->target), &len));
    if (it->magic >= len) {
        it->target = NULL;
        return C_NORMAL;
    }
    int i = it->magic++;
    Value v = v_num(i);
    if (it->extra_len) TRY(get_index(v_obj(it->target), v, &v));
    if (it->extra_len == 2) v = pair_of(v_num(i), v);
    *ret = v_obj(iter_result(v, 0));
    return C_NORMAL;
}

/* str[Symbol.iterator](): characters, whole surrogate pairs at a time */
NATIVE(string_iterator) {
    UNUSED;
    JsStr *s;
    if (is_nullish(this_v)) return throw_type("String.prototype[Symbol.iterator] called on null or undefined", NULL, NULL);
    TRY(to_string(this_v, &s));
    JsObj *it = iterator_new(StringIteratorProto, NULL, 0);
    it->this_val = v_str(s);
    it->fn_kind = 1;
    *ret = v_obj(it);
    return C_NORMAL;
}

NATIVE(string_iterator_next) {
    UNUSED;
    JsObj *it = this_v.t == V_OBJ ? this_v.u.o : NULL;
    if (!it || it->cls != CL_ITERATOR || it->fn_kind != 1) return throw_type("next method called on incompatible receiver", NULL, NULL);
    JsStr *s = it->this_val.t == V_STR ? it->this_val.u.s : S_empty;
    if (it->magic >= str_units(s)) {
        it->this_val = v_undef();
        it->magic = 0;
        *ret = v_obj(iter_result(v_undef(), 1));
        return C_NORMAL;
    }
    int n = str_pair_at(s, it->magic);
    Value v = v_str(str_sub(s, it->magic, it->magic + n));
    it->magic += n;
    *ret = v_obj(iter_result(v, 0));
    return C_NORMAL;
}

NATIVE(iterator_self) {
    UNUSED;
    *ret = this_v;
    return C_NORMAL;
}

/* ================================================================ Map and Set */

NATIVE(map_ctor) {
    UNUSED;
    int is_set = self->magic & 1, weak = self->magic & 2;
    const char *name = weak ? (is_set ? "WeakSet" : "WeakMap") : is_set ? "Set" : "Map";
    if (!native_new_target) return throw_type("Constructor ", name, " requires 'new'");
    JsObj *m = obj_new_raw(is_set ? CL_SET : CL_MAP, this_v.u.o->proto);
    m->fn_kind = weak != 0;
    Value init = ARG(0), self_v = v_obj(m), adder;
    *ret = self_v;
    if (is_nullish(init)) return C_NORMAL;
    TRY(get_value(self_v, intern_c(is_set ? "add" : "set"), &adder));
    if (!is_callable(adder)) return throw_type(is_set ? "'add'" : "'set'", " returned for property of object is not a function", NULL);
    int plain = adder.u.o->native == map_method && !weak;
    Iter it;
    TRY(iter_open(init, &it));
    for (;;) {
        Value item, kv[2];
        int done;
        TRY(iter_next(&it, &item, &done));
        if (done) return C_NORMAL;
        int r = C_NORMAL;
        if (is_set) kv[0] = kv[1] = item;
        else if (item.t != V_OBJ) r = throw_type("Iterator value is not an entry object", NULL, NULL);
        else {
            r = get_index(item, v_num(0), &kv[0]);
            if (r == C_NORMAL) r = get_index(item, v_num(1), &kv[1]);
        }
        Value ignored;
        if (r == C_NORMAL && plain) map_put(m, kv[0], is_set ? v_undef() : kv[1]);
        else if (r == C_NORMAL) r = call_function(adder.u.o, self_v, kv, is_set ? 1 : 2, &ignored);
        if (r != C_NORMAL) return iter_close(&it, r);
    }
}

/* magic: 0 get, 1 set, 2 has, 3 delete, 4 clear, 5 add, 6 size, 7 forEach,
   8 keys, 9 values, 10 entries; | 0x10 of a Set, | 0x20 of a weak one */
NATIVE(map_method) {
    UNUSED;
    JsObj *m = this_v.t == V_OBJ ? this_v.u.o : NULL;
    int mode = self->magic & 0xF, set = (self->magic & 0x10) != 0, weak = (self->magic & 0x20) != 0, i;
    if (!m || m->cls != (set ? CL_SET : CL_MAP) || m->fn_kind != weak)
        return throw_type("Method ", weak ? (set ? "WeakSet.prototype" : "WeakMap.prototype") : set ? "Set.prototype" : "Map.prototype", " called on incompatible receiver");
    if (weak && (mode == 1 || mode == 5)) {
        Value k = ARG(0);
        if (k.t != V_OBJ && (k.t != V_SYM || !strncmp(k.u.s->s, "@@symbol.for:", 13)))
            return throw_type(set ? "Invalid value used in weak set" : "Invalid value used as weak map key", NULL, NULL);
    }
    Value *e = m->extra;
    switch (mode) {
    case 0:
        i = map_find(m, ARG(0));
        *ret = i >= 0 ? e[2 * i + 1] : v_undef();
        return C_NORMAL;
    case 1: map_put(m, ARG(0), ARG(1)); *ret = this_v; return C_NORMAL;
    case 5: map_put(m, ARG(0), v_undef()); *ret = this_v; return C_NORMAL;
    case 2: *ret = v_bool(map_find(m, ARG(0)) >= 0); return C_NORMAL;
    case 3:
        i = map_find(m, ARG(0));
        if (i >= 0) map_remove(m, i);
        *ret = v_bool(i >= 0);
        return C_NORMAL;
    case 4: map_clear(m); *ret = v_undef(); return C_NORMAL;
    case 6: *ret = v_num(map_size(m)); return C_NORMAL;
    case 7: {
        Value fn = ARG(0);
        if (!is_callable(fn)) return throw_type("forEach callback is not a function", NULL, NULL);
        int at = 0, generation = m->magic;
        while ((i = map_step(m, &at, &generation)) >= 0) {
            e = m->extra;
            Value a[3] = {set ? e[2 * i] : e[2 * i + 1], e[2 * i], this_v}, r;
            TRY(call_function(fn.u.o, ARG(1), a, 3, &r));
        }
        *ret = v_undef();
        return C_NORMAL;
    }
    }
    *ret = v_obj(iterator_new(set ? SetIteratorProto : MapIteratorProto, m, mode - 8));
    ret->u.o->fn_kind = set ? 3 : 2;
    return C_NORMAL;
}

/* magic: 2 a Map's, 3 a Set's */
NATIVE(map_iterator_next) {
    UNUSED;
    JsObj *it = this_v.t == V_OBJ ? this_v.u.o : NULL;
    if (!it || it->cls != CL_ITERATOR || it->fn_kind != (self->magic & 0xFF)) return throw_type("next method called on incompatible receiver", NULL, NULL);
    int i = it->target ? map_step(it->target, &it->magic, &it->extra_cap) : -1;
    if (i < 0) {
        it->target = NULL;
        *ret = v_obj(iter_result(v_undef(), 1));
        return C_NORMAL;
    }
    *ret = v_obj(iter_result(map_item(it->target, i, it->extra_len), 0));
    return C_NORMAL;
}

/* ---------------------------------------------------------------- union, intersection ... */

/* The other set of a set method: what has, keys and size it offers. */
typedef struct {
    Value o, has, keys;
    double size;
} SetLike;

static int set_like(Value v, SetLike *s) {
    Value n;
    if (v.t != V_OBJ) return throw_type("the argument of a Set method is not a set", NULL, NULL);
    s->o = v;
    TRY(get_value(v, intern_c("size"), &n));
    TRY(to_number(n, &s->size));
    if (is_nan(s->size)) return throw_type("The 'size' property of the other set is not a number", NULL, NULL);
    s->size = js_trunc(s->size);
    if (s->size < 0) return throw_error(RangeErrorProto, "The 'size' property of the other set is negative");
    TRY(get_value(v, intern_c("has"), &s->has));
    if (!is_callable(s->has)) return throw_type("The 'has' property of the other set is not a function", NULL, NULL);
    TRY(get_value(v, intern_c("keys"), &s->keys));
    if (!is_callable(s->keys)) return throw_type("The 'keys' property of the other set is not a function", NULL, NULL);
    return C_NORMAL;
}

static int set_like_has(SetLike *s, Value k, int *yes) {
    Value r;
    TRY(call_function(s->has.u.o, s->o, &k, 1, &r));
    *yes = to_boolean(r);
    return C_NORMAL;
}

static int set_like_open(SetLike *s, Iter *it) {
    Value keys;
    TRY(call_function(s->keys.u.o, s->o, NULL, 0, &keys));
    return iter_of(keys, it);
}

/* magic: 0 union, 1 intersection, 2 difference, 3 symmetricDifference,
   4 isSubsetOf, 5 isSupersetOf, 6 isDisjointFrom */
NATIVE(set_method) {
    UNUSED;
    JsObj *m = this_v.t == V_OBJ && this_v.u.o->cls == CL_SET && !this_v.u.o->fn_kind ? this_v.u.o : NULL;
    if (!m) return throw_type("Set method called on incompatible receiver", NULL, NULL);
    int mode = self->magic & 0xFF, done, yes, i;
    SetLike other;
    TRY(set_like(ARG(0), &other));
    JsObj *out = obj_new_raw(CL_SET, SetProto);
    *ret = mode < 4 ? v_obj(out) : v_bool(0);
    int mine = map_size(m), at = 0, generation = m->magic;
    if (mode == 0 || mode == 2 || mode == 3)
        for (i = 0; i < m->extra_len; i++)
            if (!map_gone(m, i)) map_put(out, ((Value *)m->extra)[2 * i], v_undef());
    if (mode == 4 && mine > other.size) return C_NORMAL;
    if (mode == 5 && mine < other.size) return C_NORMAL;
    if (mode == 4 || ((mode == 1 || mode == 2 || mode == 6) && mine <= other.size)) { /* go through mine */
        while ((i = map_step(m, &at, &generation)) >= 0) {
            Value k = ((Value *)m->extra)[2 * i];
            TRY(set_like_has(&other, k, &yes));
            if (mode == 1 && yes) map_put(out, k, v_undef());
            if (mode == 2 && yes && (i = map_find(out, k)) >= 0) map_remove(out, i);
            if ((mode == 4 && !yes) || (mode == 6 && yes)) return C_NORMAL;
        }
        if (mode >= 4) *ret = v_bool(1);
        return C_NORMAL;
    }
    Iter it;
    TRY(set_like_open(&other, &it));
    for (;;) { /* go through the other's */
        Value k;
        TRY(iter_next(&it, &k, &done));
        if (done) break;
        yes = map_find(m, k) >= 0;
        i = map_find(out, k);
        if (mode == 0 || (mode == 1 && yes)) map_put(out, k, v_undef());
        else if (mode == 2 && i >= 0) map_remove(out, i);
        else if (mode == 3) {
            if (yes) {
                if (i >= 0) map_remove(out, i);
            } else map_put(out, k, v_undef());
        } else if ((mode == 5 && !yes) || (mode == 6 && yes)) {
            return iter_close(&it, C_NORMAL);
        }
    }
    if (mode >= 4) *ret = v_bool(1);
    return C_NORMAL;
}

/* Object.groupBy (magic 0), Map.groupBy (1) */
NATIVE(group_by) {
    UNUSED;
    Value fn = ARG(1);
    int as_map = self->magic & 1;
    if (is_nullish(ARG(0))) return throw_type("groupBy: nothing to group", NULL, NULL);
    if (!is_callable(fn)) return throw_type("groupBy: the callback is not a function", NULL, NULL);
    JsObj *groups = obj_new_raw(CL_MAP, MapProto);
    Iter it;
    TRY(iter_open(ARG(0), &it));
    for (double n = 0;; n++) {
        Value v, k;
        int done;
        TRY(iter_next(&it, &v, &done));
        if (done) break;
        Value a[2] = {v, v_num(n)};
        int r = call_function(fn.u.o, v_undef(), a, 2, &k);
        if (r == C_NORMAL && !as_map) {
            JsStr *key;
            r = to_key(k, &key);
            if (r == C_NORMAL) k = key_value(key);
        }
        if (r != C_NORMAL) return iter_close(&it, r);
        int i = map_find(groups, k);
        if (i < 0) {
            map_put(groups, k, v_obj(new_array(0)));
            i = map_find(groups, k);
        }
        if (js_oom || i < 0) return check_limits();
        arr_push(((Value *)groups->extra)[2 * i + 1].u.o, v);
    }
    *ret = v_obj(groups);
    if (as_map) return C_NORMAL;
    JsObj *o = obj_new_raw(CL_OBJECT, NULL);
    for (int i = 0; i < groups->extra_len; i++) {
        Value *e = groups->extra;
        prop_set_raw(o, e[2 * i].u.s, e[2 * i + 1], 0);
    }
    *ret = v_obj(o);
    return C_NORMAL;
}

/* ================================================================ setting it up */

/* The methods arrays and typed arrays have in common (typed: 0x100). */
static void define_array_methods(JsObj *p, int t) {
    define_method(p, "join", array_join, 1, t);
    define_method(p, "toLocaleString", array_join, 0, t | 1);
    define_method(p, "reverse", array_reverse, 0, t);
    define_method(p, "fill", array_fill, 1, t);
    define_method(p, "copyWithin", array_copy_within, 2, t);
    define_method(p, "indexOf", array_index_of, 1, t);
    define_method(p, "lastIndexOf", array_index_of, 1, t | 1);
    define_method(p, "includes", array_index_of, 1, t | 2);
    static const char *names[] = {"forEach", "map", "filter", "find", "findIndex", "some", "every", "findLast", "findLastIndex"};
    for (int i = 0; i < 9; i++) define_method(p, names[i], array_iterate, 1, t | i);
    define_method(p, "reduce", array_reduce, 1, t);
    define_method(p, "reduceRight", array_reduce, 1, t | 1);
    define_method(p, "at", array_at, 1, t);
    define_method(p, "sort", array_sort, 1, t);
    define_method(p, "toSorted", array_sort, 1, t | 1);
    define_method(p, "toReversed", array_changed_copy, 0, t);
    define_method(p, "with", array_changed_copy, 2, t | 2);
    define_method(p, "keys", array_keys, 0, t);
    JsObj *values = define_method(p, "values", array_keys, 0, t | 1);
    define_method(p, "entries", array_keys, 0, t | 2);
    prop_set_raw(p, S_iterator, v_obj(values), P_HIDDEN);
}

static void define_species(JsObj *ctor) {
    Prop *p = prop_add(ctor, intern_c("@@species"));
    p->flags = P_ACCESSOR | P_HIDDEN;
    p->get = make_native("get [Symbol.species]", species_getter, 0, 0);
}

static void init_arrays(void) {
    IteratorProto = obj_new_raw(CL_OBJECT, ObjectProto);
    define_symbol_method(IteratorProto, "iterator", iterator_self, 0);
    JsObj **protos[] = {&ArrayIteratorProto, &StringIteratorProto, &MapIteratorProto, &SetIteratorProto};
    static const char *tags[] = {"Array Iterator", "String Iterator", "Map Iterator", "Set Iterator"};
    static const Native nexts[] = {array_iterator_next, string_iterator_next, map_iterator_next, map_iterator_next};
    for (int i = 0; i < 4; i++) {
        *protos[i] = obj_new_raw(CL_OBJECT, IteratorProto);
        define_method(*protos[i], "next", nexts[i], 0, i);
        define_tag(*protos[i], tags[i]);
    }

    JsObj *A = make_ctor("Array", array_ctor, 1, 0, ArrayProto);
    ArrayCtor = A;
    define_species(A);
    define_method(A, "isArray", array_is_array, 1, 0);
    define_method(A, "from", array_from, 1, 0);
    define_method(A, "of", array_of, 0, 0);
    define_array_methods(ArrayProto, 0);
    define_method(ArrayProto, "push", array_push, 1, 0);
    define_method(ArrayProto, "pop", array_pop, 0, 0);
    define_method(ArrayProto, "shift", array_shift, 0, 0);
    define_method(ArrayProto, "unshift", array_unshift, 1, 0);
    define_method(ArrayProto, "slice", array_slice, 2, 0);
    define_method(ArrayProto, "splice", array_splice, 2, 0);
    define_method(ArrayProto, "toSpliced", array_changed_copy, 2, 1);
    define_method(ArrayProto, "concat", array_concat, 1, 0);
    define_method(ArrayProto, "toString", array_to_string, 0, 0);
    define_method(ArrayProto, "flat", array_flat, 0, 0);
    define_method(ArrayProto, "flatMap", array_iterate, 1, 9);
    static const char *hidden_from_with[] = {"at", "copyWithin", "entries", "fill", "find", "findIndex", "findLast", "findLastIndex", "flat", "flatMap",
                                             "includes", "keys", "toReversed", "toSorted", "toSpliced", "values"};
    JsObj *unscopables = obj_new_raw(CL_OBJECT, NULL);
    for (size_t i = 0; i < sizeof(hidden_from_with) / sizeof(hidden_from_with[0]); i++) prop_set_raw(unscopables, intern_c(hidden_from_with[i]), v_bool(1), 0);
    prop_set_raw(ArrayProto, intern_c("@@unscopables"), v_obj(unscopables), P_HIDDEN | P_READONLY);
    define_symbol_method(StringProto, "iterator", string_iterator, 0);
}

static void init_maps(void) {
    static const char *names[] = {"get", "set", "has", "delete", "clear", "add", NULL, "forEach", "keys", "values", "entries"};
    static const char *ctors[] = {"Map", "Set", "WeakMap", "WeakSet"};
    static const signed char counts[] = {1, 2, 1, 1, 0, 1, 0, 1, 0, 0, 0};
    JsObj *protos[4] = {MapProto, SetProto, obj_new_raw(CL_OBJECT, ObjectProto), obj_new_raw(CL_OBJECT, ObjectProto)};
    for (int k = 0; k < 4; k++) {
        JsObj *p = protos[k], *c = make_ctor(ctors[k], map_ctor, 0, k, p);
        int set = k & 1, flags = (set ? 0x10 : 0) | (k & 2 ? 0x20 : 0);
        for (int i = 0; i < 11; i++) {
            if (!names[i] || (set ? i == 0 || i == 1 || i == 8 : i == 5) || ((k & 2) && (i == 4 || i > 5))) continue;
            JsObj *f = define_method(p, names[i], map_method, counts[i], i | flags);
            if (k == 0 && i == 10) prop_set_raw(p, S_iterator, v_obj(f), P_HIDDEN);
            if (k == 1 && i == 9) {
                prop_set_raw(p, S_iterator, v_obj(f), P_HIDDEN);
                prop_set_raw(p, intern_c("keys"), v_obj(f), P_HIDDEN);
            }
        }
        if (!(k & 2)) {
            define_getter(p, "size", map_method, NULL, 6 | flags);
            define_species(c);
        }
        if (k == 0) define_method(c, "groupBy", group_by, 2, 1);
        define_tag(p, ctors[k]);
    }
    static const char *algebra[] = {"union", "intersection", "difference", "symmetricDifference", "isSubsetOf", "isSupersetOf", "isDisjointFrom"};
    for (int i = 0; i < 7; i++) define_method(SetProto, algebra[i], set_method, 1, i);
}
