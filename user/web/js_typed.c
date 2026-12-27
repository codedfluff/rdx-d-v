/* web/js_typed.c - typed arrays, ArrayBuffer and DataView. Part of the
   browser (included by js_lib.c).

   (See typed_len and the others in js_eval.c for what they are made of.) */

/* TypedArrayProto is %TypedArray%.prototype (the shared methods and the
   buffer getters); each kind has its own prototype under it. */
static JsObj *TypedArrayProto, *ArrayBufferProto, *DataViewProto, *TypedProtos[12], *TypedCtors[12];
static const char *TYPED_NAMES[12] = {NULL, "Int8Array", "Uint8Array", "Uint8ClampedArray", "Int16Array", "Uint16Array",
                                      "Int32Array", "Uint32Array", "Float32Array", "Float64Array", "BigInt64Array", "BigUint64Array"};
#define MAX_TYPED 50000000

static JsObj *typed_new(int kind, int length) {
    JsObj *a = obj_new_raw(CL_TYPED, TypedProtos[kind] ? TypedProtos[kind] : TypedArrayProto);
    a->fn_kind = (unsigned char)kind;
    size_t size = (size_t)(length > 0 ? length : 1) * (size_t)TYPED_BYTES[kind];
    if (!(a->extra = calloc(1, size))) {
        js_oom_where(__LINE__);
        return a;
    }
    a->extra_len = length > 0 ? length : 0;
    heap_since_gc += size;
    return a;
}

static JsObj *buffer_new(int bytes) {
    JsObj *b = obj_new_raw(CL_BUFFER, ArrayBufferProto);
    size_t size = (size_t)(bytes > 0 ? bytes : 1);
    if (!(b->extra = calloc(1, size))) {
        js_oom_where(__LINE__);
        return b;
    }
    b->extra_len = bytes > 0 ? bytes : 0;
    heap_since_gc += size;
    return b;
}

/* a typed array over bytes [offset, offset + length * size) of buf */
static JsObj *view_new(int kind, JsObj *buf, int offset, int length) {
    JsObj *a = obj_new_raw(CL_TYPED, TypedProtos[kind]);
    a->fn_kind = (unsigned char)kind;
    a->target = buf;
    a->magic = offset;
    a->extra_len = length;
    return a;
}

/* the buffer under a typed array (made now, if it had none: it takes the bytes over) */
static JsObj *typed_buffer_of(JsObj *a) {
    if (a->target) return a->target;
    JsObj *buf = obj_new_raw(CL_BUFFER, ArrayBufferProto);
    buf->extra = a->extra;
    buf->extra_len = a->extra_len * TYPED_BYTES[a->fn_kind];
    a->extra = NULL;
    a->magic = 0;
    a->target = buf;
    return buf;
}

static int to_index(Value v, const char *what, double *out) {
    TRY(to_integer(v, out));
    if (*out < 0 || *out > 2147483647.0) return throw_error(RangeErrorProto, what);
    return C_NORMAL;
}

static int typed_is(Value v) { return v.t == V_OBJ && is_typed(v.u.o) ? C_NORMAL : throw_type("this is not a typed array.", NULL, NULL); }
static int typed_this(Value v) { /* (one that can still be used) */
    TRY(typed_is(v));
    return buffer_gone(v.u.o->target) ? gone_error() : C_NORMAL;
}

/* The bytes go to a new buffer (of `bytes` bytes; -1: as many as there are). */
static int buffer_hand_on(JsObj *b, int bytes, Value *ret) {
    if (buffer_gone(b)) return gone_error();
    if (b->magic) return throw_type("a WebAssembly memory's buffer cannot be handed on", NULL, NULL);
    JsObj *to = buffer_new(bytes < 0 || bytes == b->extra_len ? 0 : bytes);
    if (bytes < 0 || bytes == b->extra_len) {
        free(to->extra);
        to->extra = b->extra;
        to->extra_len = b->extra_len;
    } else {
        int n = bytes < b->extra_len ? bytes : b->extra_len;
        if (n && to->extra_len == bytes) memcpy(to->extra, b->extra, (size_t)n);
        free(b->extra);
    }
    b->extra = NULL;
    b->extra_len = 0;
    b->fn_kind = 1;
    *ret = v_obj(to);
    return C_NORMAL;
}

/* new ctor(...args), which must give a typed array of n elements or more */
static int typed_create(Value ctor, Value *args, int argc, double n, Value *out) {
    TRY(construct(ctor.u.o, args, argc, ctor.u.o, out));
    TRY(typed_this(*out));
    return typed_len(out->u.o) < n ? throw_type("the typed array made is too short", NULL, NULL) : C_NORMAL;
}

static int typed_species(JsObj *o, double n, Value *out) {
    Value ctor, size = v_num(n);
    TRY(species_of(v_obj(o), TypedCtors[o->fn_kind], &ctor));
    if (ctor.u.o == TypedCtors[o->fn_kind]) {
        *out = v_obj(typed_new(o->fn_kind, (int)n));
        return C_NORMAL;
    }
    TRY(typed_create(ctor, &size, 1, n, out));
    return big_kind(out->u.o->fn_kind) != big_kind(o->fn_kind) ? throw_type("Content type of source and derived typed arrays differ", NULL, NULL) : C_NORMAL;
}

/* A list of what a typed array is to be filled from. */
static int typed_source(Value src, JsObj **items) {
    Value make;
    if (src.t == V_OBJ && is_typed(src.u.o)) return list_from(src, items);
    TRY(get_method(src, S_iterator, &make));
    if (make.t != V_UNDEF) return iterate_to_array(src, items);
    TRY(to_object(src, &src));
    return list_from(src, items);
}

NATIVE(typed_ctor) {
    UNUSED;
    int kind = self->magic & 0xFF, size = TYPED_BYTES[kind];
    Value src = ARG(0);
    if (!native_new_target) return throw_type("Constructor ", TYPED_NAMES[kind], " requires 'new'");
    if (src.t != V_OBJ) {
        double n;
        TRY(to_index(src, "Invalid typed array length", &n));
        if (n > MAX_TYPED || n * size > 1073741824.0) return throw_error(RangeErrorProto, "Invalid typed array length");
        *ret = v_obj(typed_new(kind, (int)n));
        return C_NORMAL;
    }
    if (src.u.o->cls == CL_BUFFER) {
        JsObj *buf = src.u.o;
        double off, len;
        TRY(to_index(ARG(1), "Start offset is outside the bounds of the buffer", &off));
        if ((int)off % size) return throw_error(RangeErrorProto, "start offset should be a multiple of the element size");
        if (ARG(2).t != V_UNDEF) TRY(to_index(ARG(2), "Invalid typed array length", &len));
        if (buffer_gone(buf)) return gone_error();
        if (ARG(2).t == V_UNDEF) {
            if (buf->extra_len % size) return throw_error(RangeErrorProto, "byte length should be a multiple of the element size");
            if (off > buf->extra_len) return throw_error(RangeErrorProto, "Start offset is outside the bounds of the buffer");
            len = (buf->extra_len - off) / size;
        } else {
            if (off + len * size > buf->extra_len) return throw_error(RangeErrorProto, "Invalid typed array length");
        }
        *ret = v_obj(view_new(kind, buf, (int)off, (int)len));
        return C_NORMAL;
    }
    JsObj *items;
    if (is_typed(src.u.o) && big_kind(src.u.o->fn_kind) != big_kind(kind)) return throw_type("Cannot mix BigInt and other types", NULL, NULL);
    if (is_typed(src.u.o) && src.u.o->fn_kind == kind && !buffer_gone(src.u.o->target)) {
        int n = typed_len(src.u.o);
        JsObj *a = typed_new(kind, n);
        if (typed_len(a) == n && n) memcpy(typed_bytes(a), typed_bytes(src.u.o), (size_t)n * (size_t)size);
        *ret = v_obj(a);
        return C_NORMAL;
    }
    if (is_typed(src.u.o) && buffer_gone(src.u.o->target)) return gone_error();
    TRY(typed_source(src, &items));
    JsObj *a = typed_new(kind, items->alen);
    *ret = v_obj(a);
    for (int i = 0; i < items->alen; i++) TRY(typed_put(a, i, items->arr[i]));
    return C_NORMAL;
}

NATIVE(typed_base_ctor) {
    UNUSED, (void)ret;
    return throw_type("Abstract class TypedArray not directly constructable", NULL, NULL);
}

/* from (magic 0), of (1): `this` makes the result */
NATIVE(typed_from) {
    UNUSED;
    int of = self->magic & 1;
    Value fn = of ? v_undef() : ARG(1), out;
    JsObj *items;
    if (!is_constructor(this_v)) return throw_type("this is not a constructor", NULL, NULL);
    if (fn.t != V_UNDEF && !is_callable(fn)) return throw_type("TypedArray.from: the second argument is not a function", NULL, NULL);
    if (of) {
        items = new_array(argc);
        for (int i = 0; i < argc; i++) arr_push(items, args[i]);
    } else TRY(typed_source(ARG(0), &items));
    Value n = v_num(items->alen);
    TRY(typed_create(this_v, &n, 1, items->alen, &out));
    for (int i = 0; i < items->alen; i++) {
        Value v = items->arr[i];
        if (fn.t != V_UNDEF) {
            Value a[2] = {v, v_num(i)};
            TRY(call_function(fn.u.o, ARG(2), a, 2, &v));
        }
        TRY(set_index(out, v_num(i), v, 1));
    }
    *ret = out;
    return C_NORMAL;
}

/* set(array, offset) */
NATIVE(typed_set) {
    UNUSED;
    TRY(typed_is(this_v));
    JsObj *a = this_v.u.o, *items;
    double off;
    Value src;
    TRY(to_integer(ARG(1), &off));
    if (off < 0) return throw_error(RangeErrorProto, "offset is out of bounds");
    if (buffer_gone(a->target)) return gone_error();
    TRY(to_object(ARG(0), &src));
    if (is_typed(src.u.o) && buffer_gone(src.u.o->target)) return gone_error();
    if (is_typed(src.u.o) && big_kind(src.u.o->fn_kind) != big_kind(a->fn_kind)) return throw_type("Cannot mix BigInt and other types", NULL, NULL);
    if (is_typed(src.u.o) && (src.u.o->fn_kind == a->fn_kind || (src.u.o->fn_kind + a->fn_kind == 3))) { /* the bytes as they are */
        int n = typed_len(src.u.o), size = TYPED_BYTES[a->fn_kind];
        if (off + n > typed_len(a)) return throw_error(RangeErrorProto, "offset is out of bounds");
        if (n) memmove(typed_bytes(a) + (size_t)off * (size_t)size, typed_bytes(src.u.o), (size_t)n * (size_t)size);
        *ret = v_undef();
        return C_NORMAL;
    }
    TRY(list_from(src, &items));
    if (off + items->alen > typed_len(a)) return throw_error(RangeErrorProto, "offset is out of bounds");
    for (int i = 0; i < items->alen; i++) TRY(typed_put(a, (int)off + i, items->arr[i]));
    *ret = v_undef();
    return C_NORMAL;
}

/* subarray (magic 0: a view over the same bytes) / slice (1: a copy) */
NATIVE(typed_subarray) {
    UNUSED;
    TRY(self->magic & 1 ? typed_this(this_v) : typed_is(this_v));
    JsObj *a = this_v.u.o;
    double from, to;
    TRY(arg_relative(ARG(0), typed_len(a), 0, &from));
    TRY(arg_relative(ARG(1), typed_len(a), typed_len(a), &to));
    int n = to > from ? (int)(to - from) : 0;
    if (self->magic & 1) {
        TRY(typed_species(a, n, ret));
        if (n && buffer_gone(a->target)) return gone_error();
        JsObj *out = ret->u.o;
        int have = typed_len(a) - (int)from;
        if (n > have) n = have;
        if (n > 0 && out->fn_kind == a->fn_kind) {
            size_t size = (size_t)TYPED_BYTES[a->fn_kind];
            unsigned char *to = typed_bytes(out), *at = typed_bytes(a) + (size_t)from * size;
            if (out->target != a->target || !a->target) memcpy(to, at, (size_t)n * size);
            else for (size_t k = 0; k < (size_t)n * size; k++) to[k] = at[k]; /* (one after the other, says the standard) */
        } else
            for (int i = 0; i < n; i++) TRY(typed_put(out, i, typed_at(a, (int)from + i)));
        return C_NORMAL;
    }
    Value ctor;
    JsObj *buf = typed_buffer_of(a);
    int at = a->magic + (int)from * TYPED_BYTES[a->fn_kind];
    TRY(species_of(this_v, TypedCtors[a->fn_kind], &ctor));
    if (ctor.u.o == TypedCtors[a->fn_kind]) {
        *ret = v_obj(view_new(a->fn_kind, buf, at, n));
        return C_NORMAL;
    }
    Value given[3] = {v_obj(buf), v_num(at), v_num(n)};
    return typed_create(ctor, given, 3, 0, ret);
}

/* buffer (magic 0), byteOffset (1), byteLength (2), [Symbol.toStringTag] (3), length (4) */
NATIVE(typed_info) {
    UNUSED;
    int mode = self->magic & 0xFF;
    if (mode == 3) { /* (undefined for anything but a typed array) */
        *ret = this_v.t == V_OBJ && is_typed(this_v.u.o) ? v_str(intern_c(TYPED_NAMES[this_v.u.o->fn_kind])) : v_undef();
        return C_NORMAL;
    }
    TRY(typed_is(this_v));
    JsObj *a = this_v.u.o;
    *ret = mode == 0 ? v_obj(typed_buffer_of(a)) : v_num(mode == 1 ? (a->target && !buffer_gone(a->target) ? a->magic : 0) : mode == 2 ? typed_len(a) * TYPED_BYTES[a->fn_kind] : typed_len(a));
    return C_NORMAL;
}

/* ================================================================ ArrayBuffer */

NATIVE(array_buffer_ctor) {
    UNUSED;
    double n;
    if (!native_new_target) return throw_type("Constructor ArrayBuffer requires 'new'", NULL, NULL);
    TRY(to_index(ARG(0), "Array buffer allocation failed", &n));
    if (n > 256.0 * 1024 * 1024) return throw_error(RangeErrorProto, "Array buffer allocation failed");
    *ret = v_obj(buffer_new((int)n));
    return C_NORMAL;
}

/* byteLength (magic 0), slice (1), detached (2), transfer (3), resizable (4), maxByteLength (5) */
NATIVE(array_buffer_method) {
    UNUSED;
    if (this_v.t != V_OBJ || this_v.u.o->cls != CL_BUFFER) return throw_type("not an ArrayBuffer", NULL, NULL);
    JsObj *b = this_v.u.o;
    int mode = self->magic & 0xFF;
    if (mode == 3) {
        double n = -1;
        if (ARG(0).t != V_UNDEF) TRY(to_index(ARG(0), "Array buffer allocation failed", &n));
        if (n > 1073741824.0) return throw_error(RangeErrorProto, "Array buffer allocation failed");
        return buffer_hand_on(b, (int)n, ret);
    }
    if (mode != 1) {
        *ret = mode == 0 || mode == 5 ? v_num(b->extra_len) : v_bool(mode == 2 && buffer_gone(b));
        return C_NORMAL;
    }
    double from, to;
    if (buffer_gone(b)) return gone_error();
    TRY(arg_relative(ARG(0), b->extra_len, 0, &from));
    TRY(arg_relative(ARG(1), b->extra_len, b->extra_len, &to));
    int n = to > from ? (int)(to - from) : 0;
    Value ctor, size = v_num(n);
    TRY(species_of(this_v, self, &ctor));
    if (ctor.u.o == self) *ret = v_obj(buffer_new(n));
    else TRY(construct(ctor.u.o, &size, 1, ctor.u.o, ret));
    if (ret->t != V_OBJ || ret->u.o->cls != CL_BUFFER || ret->u.o == b || ret->u.o->extra_len < n) return throw_type("species gave no suitable ArrayBuffer", NULL, NULL);
    if (buffer_gone(ret->u.o) || buffer_gone(b)) return gone_error();
    if (n && from + n <= b->extra_len) memcpy(ret->u.o->extra, (char *)b->extra + (int)from, (size_t)n);
    return C_NORMAL;
}

/* ArrayBuffer.isView(x): is x a typed array or a DataView? */
NATIVE(array_buffer_is_view) {
    UNUSED;
    Value v = ARG(0);
    *ret = v_bool(v.t == V_OBJ && (is_typed(v.u.o) || v.u.o->cls == CL_DATAVIEW));
    return C_NORMAL;
}

/* ================================================================ DataView */

/* target = the buffer, magic = byte offset, extra_len = byte length */
NATIVE(data_view_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Constructor DataView requires 'new'", NULL, NULL);
    if (ARG(0).t != V_OBJ || ARG(0).u.o->cls != CL_BUFFER) return throw_type("First argument to DataView constructor must be an ArrayBuffer", NULL, NULL);
    JsObj *buf = ARG(0).u.o;
    double off, len;
    TRY(to_index(ARG(1), "Start offset is outside the bounds of the buffer", &off));
    if (buffer_gone(buf)) return gone_error();
    if (off > buf->extra_len) return throw_error(RangeErrorProto, "Start offset is outside the bounds of the buffer");
    if (ARG(2).t == V_UNDEF) len = buf->extra_len - off;
    else TRY(to_index(ARG(2), "Invalid DataView length", &len));
    if (off + len > buf->extra_len) return throw_error(RangeErrorProto, "Invalid DataView length");
    JsObj *v = obj_new_raw(CL_DATAVIEW, DataViewProto);
    v->target = buf;
    v->magic = (int)off;
    v->extra_len = (int)len;
    *ret = v_obj(v);
    return C_NORMAL;
}

static int data_view_this(Value v) { return v.t == V_OBJ && v.u.o->cls == CL_DATAVIEW ? C_NORMAL : throw_type("not a DataView", NULL, NULL); }

/* buffer (0), byteOffset (1), byteLength (2) */
NATIVE(data_view_info) {
    UNUSED;
    TRY(data_view_this(this_v));
    JsObj *v = this_v.u.o;
    int mode = self->magic & 0xFF;
    if (mode && buffer_gone(v->target)) return gone_error();
    *ret = mode == 0 ? v_obj(v->target) : v_num(mode == 1 ? v->magic : v->extra_len);
    return C_NORMAL;
}

/* get<Type>(offset, littleEndian) / set<Type>(offset, value, littleEndian):
   magic = element kind, | 0x100 for set */
NATIVE(data_view_access) {
    UNUSED;
    TRY(data_view_this(this_v));
    JsObj *v = this_v.u.o, *buf = v->target;
    int kind = self->magic & 0xFF, set = (self->magic & 0x100) != 0, size = TYPED_BYTES[kind];
    double off;
    Value x = v_undef();
    TRY(to_index(ARG(0), "Offset is outside the bounds of the DataView", &off));
    if (set) TRY(typed_value(kind, ARG(1), &x));
    int little = to_boolean(ARG(set ? 2 : 1));
    if (buffer_gone(buf)) return gone_error();
    if (off + size > v->extra_len || v->magic + off + size > buf->extra_len) return throw_error(RangeErrorProto, "Offset is outside the bounds of the DataView");
    unsigned char t[8], *at = (unsigned char *)buf->extra + v->magic + (int)off;
    if (!set) {
        for (int i = 0; i < size; i++) t[i] = at[little ? i : size - 1 - i];
        *ret = typed_read(kind, t);
        return C_NORMAL;
    }
    if (big_kind(kind)) {
        unsigned long long u = big_to_u64(x);
        memcpy(t, &u, 8);
    } else typed_encode(kind, x.u.n, t);
    for (int i = 0; i < size; i++) at[little ? i : size - 1 - i] = t[i];
    *ret = v_undef();
    return C_NORMAL;
}

/* ================================================================ setting it up */

static void init_typed_arrays(void) {
    TypedArrayProto = obj_new_raw(CL_OBJECT, ObjectProto);
    define_array_methods(TypedArrayProto, 0x100);
    prop_set_raw(TypedArrayProto, S_toString, own_prop(ArrayProto, S_toString)->v, P_HIDDEN); /* (the very same function) */
    define_method(TypedArrayProto, "set", typed_set, 1, 0);
    define_method(TypedArrayProto, "subarray", typed_subarray, 2, 0);
    define_method(TypedArrayProto, "slice", typed_subarray, 2, 1);
    static const char *info[] = {"buffer", "byteOffset", "byteLength", "@@toStringTag", "length"};
    for (int i = 0; i < 5; i++) define_getter(TypedArrayProto, info[i], typed_info, NULL, i);
    JsObj *base = make_native("TypedArray", typed_base_ctor, 0, 0); /* %TypedArray%: not a global */
    base->fn_kind = FN_NORMAL;
    prop_set_raw(base, S_prototype, v_obj(TypedArrayProto), P_HIDDEN | P_READONLY | P_LOCKED);
    define_hidden(TypedArrayProto, "constructor", v_obj(base));
    define_method(base, "from", typed_from, 1, 0);
    define_method(base, "of", typed_from, 0, 1);
    define_species(base);
    for (int k = 1; k < 12; k++) {
        TypedProtos[k] = obj_new_raw(CL_OBJECT, TypedArrayProto);
        JsObj *c = TypedCtors[k] = make_ctor(TYPED_NAMES[k], typed_ctor, 3, k, TypedProtos[k]);
        c->proto = base;
        prop_set_raw(c, intern_c("BYTES_PER_ELEMENT"), v_num(TYPED_BYTES[k]), P_HIDDEN | P_READONLY | P_LOCKED);
        prop_set_raw(TypedProtos[k], intern_c("BYTES_PER_ELEMENT"), v_num(TYPED_BYTES[k]), P_HIDDEN | P_READONLY | P_LOCKED);
    }
    ArrayBufferProto = obj_new_raw(CL_OBJECT, ObjectProto);
    JsObj *ab = make_ctor("ArrayBuffer", array_buffer_ctor, 1, 0, ArrayBufferProto);
    define_method(ab, "isView", array_buffer_is_view, 1, 0);
    define_species(ab);
    define_getter(ArrayBufferProto, "byteLength", array_buffer_method, NULL, 0);
    define_getter(ArrayBufferProto, "detached", array_buffer_method, NULL, 2);
    define_getter(ArrayBufferProto, "resizable", array_buffer_method, NULL, 4);
    define_getter(ArrayBufferProto, "maxByteLength", array_buffer_method, NULL, 5);
    define_method(ArrayBufferProto, "transfer", array_buffer_method, 0, 3);
    define_method(ArrayBufferProto, "transferToFixedLength", array_buffer_method, 0, 3);
    define_method(ArrayBufferProto, "slice", array_buffer_method, 2, 1);
    define_tag(ArrayBufferProto, "ArrayBuffer");
    DataViewProto = obj_new_raw(CL_OBJECT, ObjectProto);
    make_ctor("DataView", data_view_ctor, 1, 0, DataViewProto);
    for (int i = 0; i < 3; i++) define_getter(DataViewProto, info[i], data_view_info, NULL, i);
    define_tag(DataViewProto, "DataView");
    static const char *names[12] = {NULL, "Int8", "Uint8", NULL, "Int16", "Uint16", "Int32", "Uint32", "Float32", "Float64", "BigInt64", "BigUint64"};
    for (int k = 1; k < 12; k++) {
        if (!names[k]) continue;
        char name[24] = "get";
        strncat_safe(name, names[k], 16);
        define_method(DataViewProto, name, data_view_access, 1, k);
        name[0] = 's';
        define_method(DataViewProto, name, data_view_access, 2, k | 0x100);
    }
}
