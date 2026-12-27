/* web/js_builtin.c - Object, Function, Reflect, Proxy and eval, as scripts
   see them (what objects do is in js_object.c). Part of the browser
   (included by js_lib.c). */

/* ================================================================ Object */

static JsObj *to_object_or_null(Value v) {
    if (v.t == V_OBJ) return v.u.o;
    JsObj *proto = proto_of_primitive(v);
    if (!proto) return NULL;
    JsObj *o = obj_new_raw(v.t == V_STR ? CL_STRING : v.t == V_NUM ? CL_NUMBER : v.t == V_BOOL ? CL_BOOLEAN : CL_OBJECT, proto);
    o->this_val = v;
    return o;
}

static int to_object(Value v, Value *out) {
    JsObj *o = to_object_or_null(v);
    if (!o) return throw_type("Cannot convert undefined or null to object", NULL, NULL);
    *out = v_obj(o);
    return C_NORMAL;
}

static JsObj *define_symbol_method(JsObj *o, const char *symbol, Native fn, int nargs) {
    char name[40] = "[Symbol.", key[40] = "@@";
    strncat_safe(name, symbol, 24);
    strncat_safe(name, "]", 2);
    strncat_safe(key, symbol, 24);
    JsObj *f = make_native(name, fn, nargs, 0);
    prop_set_raw(o, intern_c(key), v_obj(f), P_HIDDEN);
    return f;
}

NATIVE(object_ctor) {
    UNUSED;
    if (native_new_target && native_new_target != self) { /* (super() in a class that extends Object) */
        *ret = this_v;
        return C_NORMAL;
    }
    JsObj *o = to_object_or_null(ARG(0));
    *ret = v_obj(o ? o : new_object());
    return C_NORMAL;
}

/* magic: 0 keys, 1 values, 2 entries, 3 getOwnPropertyNames, 4 getOwnPropertySymbols */
NATIVE(object_keys) {
    UNUSED;
    Value o;
    int mode = self->magic & 0xFF;
    TRY(to_object(ARG(0), &o));
    JsObj *out = new_array(0), *keys = new_array(0);
    *ret = v_obj(out);
    if (mode == 0) return enumerable_names(o.u.o, out, 1);
    TRY(own_keys(o.u.o, keys));
    for (int i = 0; i < keys->alen; i++) {
        Value k = keys->arr[i];
        if (mode >= 3) {
            if ((k.t == V_SYM) == (mode == 4)) arr_push(out, k);
            continue;
        }
        if (k.t != V_STR) continue;
        JsStr *key = interned(k.u.s);
        Desc d;
        int found;
        Value v;
        TRY(get_own(o.u.o, key, &d, &found));
        if (!found || (d.flags & P_HIDDEN)) continue;
        TRY(get_value(o, key, &v));
        if (mode == 2) {
            JsObj *pair = new_array(2);
            arr_push(pair, k);
            arr_push(pair, v);
            v = v_obj(pair);
        }
        arr_push(out, v);
    }
    return C_NORMAL;
}

NATIVE(object_assign) {
    UNUSED;
    Value to;
    TRY(to_object(ARG(0), &to));
    for (int i = 1; i < argc; i++) TRY(copy_properties(to.u.o, args[i], NULL, 0, 1));
    *ret = to;
    return C_NORMAL;
}

static int define_strict(JsObj *o, JsStr *key, Desc *d) {
    int ok;
    TRY(define_own(o, key, d, &ok));
    return ok ? C_NORMAL : throw_type("Cannot redefine property: ", key_name(key), NULL);
}

/* Define what the properties of `from` describe (all read before any is defined). */
static int define_all(JsObj *o, Value from) {
    JsObj *keys = new_array(0), *descs = new_array(0);
    Desc d;
    int found;
    TRY(to_object(from, &from));
    TRY(own_keys(from.u.o, keys));
    for (int i = 0; i < keys->alen; i++) {
        JsStr *key = keys->arr[i].t == V_SYM ? keys->arr[i].u.s : interned(keys->arr[i].u.s);
        Value v;
        TRY(get_own(from.u.o, key, &d, &found));
        if (!found || (d.flags & P_HIDDEN)) continue;
        TRY(get_value(from, key, &v));
        TRY(desc_from_object(v, &d));
        v = desc_to_object(&d);
        v.u.o->proto = NULL;
        arr_push(descs, key_value(key));
        arr_push(descs, v);
    }
    for (int i = 0; i + 1 < descs->alen; i += 2) {
        TRY(desc_from_object(descs->arr[i + 1], &d));
        TRY(define_strict(o, descs->arr[i].u.s, &d));
    }
    return C_NORMAL;
}

NATIVE(object_create) {
    UNUSED;
    Value p = ARG(0);
    if (p.t != V_OBJ && p.t != V_NULL) return throw_type("Object prototype may only be an Object or null", NULL, NULL);
    JsObj *o = obj_new_raw(CL_OBJECT, p.t == V_OBJ ? p.u.o : NULL);
    *ret = v_obj(o);
    return ARG(1).t == V_UNDEF ? C_NORMAL : define_all(o, ARG(1));
}

NATIVE(object_define_property) {
    UNUSED;
    Value o = ARG(0);
    if (o.t != V_OBJ) return throw_type_here("Object.defineProperty called on non-object", o.t == V_UNDEF ? " (undefined)" : NULL);
    JsStr *key;
    Desc d;
    TRY(to_key(ARG(1), &key));
    TRY(desc_from_object(ARG(2), &d));
    *ret = o;
    return define_strict(o.u.o, key, &d);
}

NATIVE(object_define_properties) {
    UNUSED;
    Value o = ARG(0);
    if (o.t != V_OBJ) return throw_type("Object.defineProperties called on non-object", NULL, NULL);
    *ret = o;
    return define_all(o.u.o, ARG(1));
}

/* getOwnPropertyDescriptor (magic 0), getOwnPropertyDescriptors (1) */
NATIVE(object_descriptor) {
    UNUSED;
    Value o;
    JsStr *key;
    Desc d;
    int found;
    TRY(to_object(ARG(0), &o));
    if (!(self->magic & 1)) {
        TRY(to_key(ARG(1), &key));
        TRY(get_own(o.u.o, key, &d, &found));
        *ret = found ? desc_to_object(&d) : v_undef();
        return C_NORMAL;
    }
    JsObj *keys = new_array(0), *out = new_object();
    *ret = v_obj(out);
    TRY(own_keys(o.u.o, keys));
    for (int i = 0; i < keys->alen; i++) {
        key = keys->arr[i].t == V_SYM ? keys->arr[i].u.s : interned(keys->arr[i].u.s);
        TRY(get_own(o.u.o, key, &d, &found));
        if (found) TRY(create_data_strict(out, key, desc_to_object(&d)));
    }
    return C_NORMAL;
}

NATIVE(object_get_prototype_of) {
    UNUSED;
    Value o;
    JsObj *p;
    TRY(to_object(ARG(0), &o));
    TRY(get_proto(o.u.o, &p));
    *ret = p ? v_obj(p) : v_null();
    return C_NORMAL;
}

static int set_proto_strict(Value o, Value p) {
    int ok;
    TRY(set_proto(o.u.o, p.t == V_OBJ ? p.u.o : NULL, &ok));
    return ok ? C_NORMAL : throw_type("Cannot set the prototype: the object is not extensible, or it would be its own prototype", NULL, NULL);
}

NATIVE(object_set_prototype_of) {
    UNUSED;
    Value o = ARG(0), p = ARG(1);
    if (is_nullish(o)) return throw_type("Object.setPrototypeOf called on null or undefined", NULL, NULL);
    if (p.t != V_OBJ && p.t != V_NULL) return throw_type("Object prototype may only be an Object or null", NULL, NULL);
    *ret = o;
    return o.t == V_OBJ ? set_proto_strict(o, p) : C_NORMAL;
}

/* o.__proto__: read (no argument) or set */
NATIVE(object_proto) {
    UNUSED;
    if (is_nullish(this_v)) return throw_type("Object.prototype.__proto__ called on null or undefined", NULL, NULL);
    *ret = v_undef();
    if (!(self->magic & 1)) return object_get_prototype_of(self, this_v, &this_v, 1, ret);
    Value p = ARG(0);
    if (this_v.t != V_OBJ || (p.t != V_OBJ && p.t != V_NULL)) return C_NORMAL;
    return set_proto_strict(this_v, p);
}

/* Object.freeze and Object.seal */
static int set_integrity(JsObj *o, int freeze) {
    int ok;
    if (is_typed(o) && typed_len(o)) return throw_type(freeze ? "Cannot freeze array buffer views with elements" : "Cannot seal array buffer views with elements", NULL, NULL);
    TRY(prevent_extensions(o, &ok));
    if (!ok) return throw_type("Cannot prevent extensions", NULL, NULL);
    if (o->proxy) {
        JsObj *keys = new_array(0);
        TRY(own_keys(o, keys));
        for (int i = 0; i < keys->alen; i++) {
            JsStr *key = keys->arr[i].t == V_SYM ? keys->arr[i].u.s : interned(keys->arr[i].u.s);
            Desc d = {D_CONFIGURABLE, P_LOCKED, v_undef(), NULL, NULL}, old;
            if (freeze) {
                int found;
                TRY(get_own(o, key, &old, &found));
                if (!found) continue;
                if (!(old.flags & P_ACCESSOR)) d.has |= D_WRITABLE, d.flags |= P_READONLY;
            }
            TRY(define_strict(o, key, &d));
        }
        return C_NORMAL;
    }
    if (o->cls == CL_ARGUMENTS && !(o->frozen & OF_LENGTH)) { /* (its length becomes a property like any other) */
        prop_set_raw(o, S_length, v_num(o->alen), P_HIDDEN);
        o->frozen |= OF_LENGTH;
    }
    for (int i = 0; i < o->nprops; i++) {
        Prop *p = &o->props[i];
        if (is_private_key(p->key)) continue;
        p->flags |= P_LOCKED;
        if (freeze && !(p->flags & P_ACCESSOR)) p->flags |= P_READONLY;
    }
    o->frozen |= freeze ? OF_SEALED | OF_FROZEN | OF_LENGTH : OF_SEALED;
    return C_NORMAL;
}

static int has_integrity(JsObj *o, int frozen, int *yes) {
    int extensible;
    TRY(is_extensible(o, &extensible));
    *yes = 0;
    if (extensible) return C_NORMAL;
    JsObj *keys = new_array(0);
    TRY(own_keys(o, keys));
    for (int i = 0; i < keys->alen; i++) {
        Desc d;
        int found;
        TRY(get_own(o, keys->arr[i].t == V_SYM ? keys->arr[i].u.s : interned(keys->arr[i].u.s), &d, &found));
        if (found && (!(d.flags & P_LOCKED) || (frozen && !(d.flags & (P_ACCESSOR | P_READONLY))))) return C_NORMAL;
    }
    *yes = 1;
    return C_NORMAL;
}

/* magic: 0 freeze, 1 isFrozen, 2 seal, 3 isSealed, 4 preventExtensions, 5 isExtensible */
NATIVE(object_integrity) {
    UNUSED;
    Value o = ARG(0);
    int mode = self->magic & 0xFF, yes = 0;
    *ret = mode & 1 ? v_bool(mode != 5) : o; /* (what anything but an object gives) */
    if (o.t != V_OBJ) return C_NORMAL;
    switch (mode) {
    case 0: case 2: return set_integrity(o.u.o, mode == 0);
    case 1: case 3: TRY(has_integrity(o.u.o, mode == 1, &yes)); break;
    case 4:
        TRY(prevent_extensions(o.u.o, &yes));
        return yes ? C_NORMAL : throw_type("Cannot prevent extensions", NULL, NULL);
    default: TRY(is_extensible(o.u.o, &yes));
    }
    *ret = v_bool(yes);
    return C_NORMAL;
}

NATIVE(object_from_entries) {
    UNUSED;
    Iter it;
    JsObj *o = new_object();
    *ret = v_obj(o);
    TRY(iter_open(ARG(0), &it));
    for (;;) {
        Value item, k, v;
        int done;
        JsStr *key;
        TRY(iter_next(&it, &item, &done));
        if (done) return C_NORMAL;
        int r = item.t == V_OBJ ? get_index(item, v_num(0), &k) : throw_type("Iterator value is not an entry object", NULL, NULL);
        if (r == C_NORMAL) r = get_index(item, v_num(1), &v);
        if (r == C_NORMAL) r = to_key(k, &key);
        if (r == C_NORMAL) r = create_data_strict(o, key, v);
        if (r != C_NORMAL) return iter_close(&it, r);
    }
}

NATIVE(object_is) {
    UNUSED;
    *ret = v_bool(same_value(ARG(0), ARG(1)));
    return C_NORMAL;
}

/* magic: 0 o.hasOwnProperty(k), 1 Object.hasOwn(o, k), 2 o.propertyIsEnumerable(k) */
NATIVE(object_has_own) {
    UNUSED;
    int mode = self->magic & 0xFF, found;
    Value o;
    JsStr *key;
    Desc d;
    if (mode == 1) TRY(to_object(ARG(0), &o));
    TRY(to_key(ARG(mode == 1), &key));
    if (mode != 1) TRY(to_object(this_v, &o));
    TRY(get_own(o.u.o, key, &d, &found));
    *ret = v_bool(found && !(mode == 2 && (d.flags & P_HIDDEN)));
    return C_NORMAL;
}

NATIVE(object_is_prototype_of) {
    UNUSED;
    Value o;
    *ret = v_bool(0);
    if (ARG(0).t != V_OBJ) return C_NORMAL;
    TRY(to_object(this_v, &o));
    for (JsObj *p = args[0].u.o;;) {
        TRY(get_proto(p, &p));
        if (!p) return C_NORMAL;
        if (p == o.u.o) break;
    }
    *ret = v_bool(1);
    return C_NORMAL;
}

static int is_array(Value v, int *yes); /* (js_array.c) */

NATIVE(object_to_string) {
    UNUSED;
    const char *tag = "Object";
    Buf b = {0};
    if (is_nullish(this_v)) {
        *ret = v_str(intern_c(this_v.t == V_UNDEF ? "[object Undefined]" : "[object Null]"));
        return C_NORMAL;
    }
    Value o, own;
    int array;
    TRY(to_object(this_v, &o));
    TRY(is_array(o, &array));
    if (array) tag = "Array";
    else if (!o.u.o->proxy || o.u.o->cls == CL_FUNCTION) {
        switch (o.u.o->cls) {
        case CL_FUNCTION: tag = "Function"; break;
        case CL_ERROR: tag = "Error"; break;
        case CL_BOOLEAN: tag = "Boolean"; break;
        case CL_NUMBER: tag = "Number"; break;
        case CL_STRING: tag = "String"; break;
        case CL_DATE: tag = "Date"; break;
        case CL_REGEXP: tag = "RegExp"; break;
        case CL_ARGUMENTS: tag = "Arguments"; break;
        }
    }
    TRY(get_value(o, intern_c("@@toStringTag"), &own)); /* (what it calls itself, if it does) */
    buf_c(&b, "[object ");
    if (own.t == V_STR) buf_add(&b, own.u.s->s, own.u.s->len);
    else buf_c(&b, tag);
    buf_ch(&b, ']');
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(object_to_locale_string) {
    UNUSED;
    Value f;
    TRY(get_value(this_v, S_toString, &f));
    if (!is_callable(f)) return throw_type("toString is not a function", NULL, NULL);
    return call_function(f.u.o, this_v, NULL, 0, ret);
}

NATIVE(object_value_of) {
    UNUSED;
    return to_object(this_v, ret);
}

/* ================================================================ Function */

static int need_function(Value v, const char *what) {
    if (is_callable(v)) return C_NORMAL;
    return throw_type_here(what, v.t == V_UNDEF ? " (undefined)" : NULL);
}

NATIVE(function_call) {
    UNUSED;
    TRY(need_function(this_v, "Function.prototype.call called on a non-function"));
    return call_function(this_v.u.o, ARG(0), argc > 1 ? args + 1 : NULL, argc > 1 ? argc - 1 : 0, ret);
}

NATIVE(function_apply) {
    UNUSED;
    TRY(need_function(this_v, "Function.prototype.apply called on a non-function"));
    if (is_nullish(ARG(1))) return call_function(this_v.u.o, ARG(0), NULL, 0, ret);
    JsObj *items;
    TRY(list_from(ARG(1), &items));
    return call_function(this_v.u.o, ARG(0), items->arr, items->alen, ret);
}

NATIVE(function_bind) {
    UNUSED;
    TRY(need_function(this_v, "Bind must be called on a function"));
    JsObj *f = this_v.u.o, *proto;
    TRY(get_proto(f, &proto));
    JsObj *b = obj_new_raw(CL_FUNCTION, proto);
    b->target = f;
    b->this_val = ARG(0);
    b->fn_kind = FN_NORMAL;
    if (argc > 1) {
        b->bound = malloc(sizeof(Value) * (size_t)(argc - 1));
        if (!b->bound) return throw_error(RangeErrorProto, "out of memory");
        memcpy(b->bound, args + 1, sizeof(Value) * (size_t)(argc - 1));
        b->nbound = argc - 1;
    }
    Desc d;
    int found;
    double n = 0;
    Value v;
    TRY(get_own(f, S_length, &d, &found));
    if (found) {
        TRY(get_value(this_v, S_length, &v));
        if (v.t == V_NUM && !is_nan(v.u.n)) n = js_trunc(v.u.n) - b->nbound;
    }
    prop_set_raw(b, S_length, v_num(n > 0 ? n : 0), P_HIDDEN | P_READONLY);
    TRY(get_value(this_v, S_name, &v));
    Buf name = {0};
    buf_c(&name, "bound ");
    if (v.t == V_STR) buf_add(&name, v.u.s->s, v.u.s->len);
    prop_set_raw(b, S_name, v_str(buf_done(&name)), P_HIDDEN | P_READONLY);
    b->frozen = OF_NAMED;
    *ret = v_obj(b);
    return C_NORMAL;
}

/* (Libraries look for "[native code]" to tell built-ins from replacements.) */
NATIVE(function_to_string) {
    UNUSED;
    TRY(need_function(this_v, "Function.prototype.toString requires that 'this' be a Function"));
    JsObj *f = this_v.u.o;
    if (f->fn) {
        *ret = v_str(intern_c(f->fn_kind >= FN_CLASS ? "class { [code] }" : "function () { [code] }"));
        return C_NORMAL;
    }
    Prop *p = f->proxy ? NULL : own_prop(f, S_name);
    Buf b = {0};
    buf_c(&b, "function ");
    if (p && p->v.t == V_STR && !f->target) buf_add(&b, p->v.u.s->s, p->v.u.s->len);
    buf_c(&b, "() { [native code] }");
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

static int function_has_instance(JsObj *self, Value this_v, Value *args, int argc, Value *ret) {
    UNUSED;
    int yes;
    TRY(ordinary_instance(ARG(0), this_v, &yes));
    *ret = v_bool(yes);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- eval */

/* Run a text as eval does: in frame g, whose var_env takes its variables. */
static int run_eval(Value code, Frame g, Value *out) {
    Ast *program = parse_script(code.u.s->s, code.u.s->len);
    if (!program) return throw_error(SyntaxErrorProto, parse_error);
    Ast *first = program->list;
    if (first && first->type == N_EXPR && first->a->type == N_STR && first->a->str->len == 10 && !memcmp(first->a->str->s, "use strict", 10)) g.strict = 1;
    g.env = env_new(g.env); /* (let, const and class stay inside) */
    if (g.strict) g.var_env = g.env;
    FnInfo info;
    memset(&info, 0, sizeof(info));
    info.body = g.strict ? NULL : program;
    collect_vars(program, &info);
    for (int i = 0; i < info.nvars; i++) {
        Env *e = g.var_env;
        if (e->object ? own_prop(e->object, info.vars[i]) != NULL : env_slot(e, info.vars[i]) != NULL) continue;
        env_define(e, info.vars[i], v_undef(), 0);
    }
    free(info.vars);
    for (Ast *s = first; s; s = s->next)
        if (s->type == N_FUNCDECL && s->a && s->a->str) env_define(g.var_env, s->a->str, v_obj(make_closure(s->a, &g)), 0);
    *out = v_undef();
    int r = C_NORMAL;
    for (Ast *s = first; s && r == C_NORMAL; s = s->next) r = exec(s, &g, out);
    str_shared(*out);
    return r == C_THROW ? r : C_NORMAL;
}

/* eval(text) written as such: it sees the variables around it. */
static int direct_eval(Value code, Frame *f, Value *out) {
    *out = code;
    return code.t == V_STR ? run_eval(code, *f, out) : C_NORMAL;
}

/* eval called any other way: in the global scope. */
NATIVE(global_eval) {
    UNUSED;
    Value code = ARG(0);
    *ret = code;
    if (code.t != V_STR) return C_NORMAL;
    Frame f;
    memset(&f, 0, sizeof(f));
    f.env = global_lex;
    f.var_env = global_env;
    f.this_v = v_obj(global_obj);
    return run_eval(code, f, ret);
}

/* new Function("a", "b", "return a + b"): the text made into a function
   expression and evaluated at the top level, as the standard says.
   magic: 0 Function, 1 GeneratorFunction, 2 AsyncFunction, 3 AsyncGeneratorFunction */
NATIVE(function_ctor) {
    UNUSED;
    static const char *start[] = {"(function anonymous(", "(function* anonymous(", "(async function anonymous(", "(async function* anonymous("};
    Buf b = {0};
    buf_c(&b, start[self->magic & 3]);
    for (int i = 0; i < argc; i++) {
        JsStr *p;
        int r = to_string(args[i], &p);
        if (r != C_NORMAL) {
            free(b.p);
            return r;
        }
        if (i && i + 1 < argc) buf_ch(&b, ',');
        if (i + 1 == argc) buf_c(&b, "\n) {\n");
        buf_add(&b, p->s, p->len);
    }
    if (!argc) buf_c(&b, "\n) {\n");
    buf_c(&b, "\n})");
    Value src = v_str(buf_done(&b));
    TRY(global_eval(self, this_v, &src, 1, ret));
    if (!is_callable(*ret)) return throw_error(SyntaxErrorProto, "Function(): the text is not a function body");
    return C_NORMAL;
}

/* ================================================================ Reflect */

/* magic: 0 construct, 1 apply, 2 ownKeys, 3 has, 4 get, 5 set, 6 getPrototypeOf, 7 setPrototypeOf,
   8 defineProperty, 9 deleteProperty, 10 getOwnPropertyDescriptor, 11 isExtensible, 12 preventExtensions */
NATIVE(reflect_method) {
    UNUSED;
    Value t = ARG(0);
    int mode = self->magic & 0xFF, ok = 0;
    JsStr *key = NULL;
    JsObj *list;
    Desc d;
    if (mode == 0) {
        Value nt = argc > 2 ? args[2] : t;
        if (!is_constructor(t) || !is_constructor(nt)) return throw_type("Reflect.construct: not a constructor", NULL, NULL);
        TRY(list_from(ARG(1), &list));
        return construct(t.u.o, list->arr, list->alen, nt.u.o, ret);
    }
    if (mode == 1) {
        if (!is_callable(t)) return throw_type("Reflect.apply: not a function", NULL, NULL);
        TRY(list_from(ARG(2), &list));
        return call_function(t.u.o, ARG(1), list->arr, list->alen, ret);
    }
    if (t.t != V_OBJ) return throw_type("Reflect method called on non-object", NULL, NULL);
    if (mode == 3 || mode == 4 || mode == 5 || (mode >= 8 && mode <= 10)) TRY(to_key(ARG(1), &key));
    switch (mode) {
    case 2:
        list = new_array(0);
        *ret = v_obj(list);
        return own_keys(t.u.o, list);
    case 3: TRY(has_prop(t.u.o, key, &ok)); break;
    case 4: return get_from(t.u.o, key, argc > 2 ? args[2] : t, ret);
    case 5: TRY(set_on(t.u.o, key, ARG(2), argc > 3 ? args[3] : t, &ok)); break;
    case 6: return object_get_prototype_of(self, this_v, args, 1, ret);
    case 7:
        if (ARG(1).t != V_OBJ && ARG(1).t != V_NULL) return throw_type("Object prototype may only be an Object or null", NULL, NULL);
        TRY(set_proto(t.u.o, args[1].t == V_OBJ ? args[1].u.o : NULL, &ok));
        break;
    case 8:
        TRY(desc_from_object(ARG(2), &d));
        TRY(define_own(t.u.o, key, &d, &ok));
        break;
    case 9: TRY(delete_own(t.u.o, key, &ok)); break;
    case 10:
        TRY(get_own(t.u.o, key, &d, &ok));
        *ret = ok ? desc_to_object(&d) : v_undef();
        return C_NORMAL;
    case 11: TRY(is_extensible(t.u.o, &ok)); break;
    default: TRY(prevent_extensions(t.u.o, &ok));
    }
    *ret = v_bool(ok);
    return C_NORMAL;
}

/* ================================================================ Proxy */

static int proxy_make(Value target, Value handler, Value *out) {
    if (target.t != V_OBJ || handler.t != V_OBJ) return throw_type("Cannot create proxy with a non-object as target or handler", NULL, NULL);
    JsObj *p = obj_new_raw(target.u.o->cls == CL_FUNCTION ? CL_FUNCTION : CL_OBJECT, NULL);
    p->proxy = 1;
    p->target = target.u.o;
    p->home = handler.u.o;
    p->extra_len = is_constructor(target);
    *out = v_obj(p);
    return C_NORMAL;
}

NATIVE(proxy_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Constructor Proxy requires 'new'", NULL, NULL);
    return proxy_make(ARG(0), ARG(1), ret);
}

NATIVE(proxy_revoke) {
    UNUSED;
    JsObj *p = self->target;
    self->target = NULL;
    if (p) p->target = p->home = NULL;
    *ret = v_undef();
    return C_NORMAL;
}

NATIVE(proxy_revocable) {
    UNUSED;
    Value p;
    TRY(proxy_make(ARG(0), ARG(1), &p));
    JsObj *o = new_object(), *f = make_native("", proxy_revoke, 0, 0);
    f->target = p.u.o;
    prop_set_raw(o, intern_c("proxy"), p, 0);
    prop_set_raw(o, intern_c("revoke"), v_obj(f), 0);
    *ret = v_obj(o);
    return C_NORMAL;
}

/* ================================================================ setting it up */

static void define_tag(JsObj *o, const char *tag) { prop_set_raw(o, intern_c("@@toStringTag"), v_str(intern_c(tag)), P_HIDDEN | P_READONLY); }

static void init_objects(void) {
    JsObj *O = make_ctor("Object", object_ctor, 1, 0, ObjectProto);
    static const struct { const char *name; Native fn; signed char args, magic; } statics[] = {
        {"keys", object_keys, 1, 0}, {"values", object_keys, 1, 1}, {"entries", object_keys, 1, 2},
        {"getOwnPropertyNames", object_keys, 1, 3}, {"getOwnPropertySymbols", object_keys, 1, 4},
        {"assign", object_assign, 2, 0}, {"create", object_create, 2, 0},
        {"defineProperty", object_define_property, 3, 0}, {"defineProperties", object_define_properties, 2, 0},
        {"getOwnPropertyDescriptor", object_descriptor, 2, 0}, {"getOwnPropertyDescriptors", object_descriptor, 1, 1},
        {"getPrototypeOf", object_get_prototype_of, 1, 0}, {"setPrototypeOf", object_set_prototype_of, 2, 0},
        {"freeze", object_integrity, 1, 0}, {"isFrozen", object_integrity, 1, 1}, {"seal", object_integrity, 1, 2}, {"isSealed", object_integrity, 1, 3},
        {"preventExtensions", object_integrity, 1, 4}, {"isExtensible", object_integrity, 1, 5},
        {"fromEntries", object_from_entries, 1, 0}, {"is", object_is, 2, 0}, {"hasOwn", object_has_own, 2, 1}, {"groupBy", group_by, 2, 0},
    };
    for (int i = 0; i < COUNT_OF(statics); i++) define_method(O, statics[i].name, statics[i].fn, statics[i].args, statics[i].magic);
    define_method(ObjectProto, "hasOwnProperty", object_has_own, 1, 0);
    define_method(ObjectProto, "isPrototypeOf", object_is_prototype_of, 1, 0);
    define_method(ObjectProto, "propertyIsEnumerable", object_has_own, 1, 2);
    define_method(ObjectProto, "toString", object_to_string, 0, 0);
    define_method(ObjectProto, "toLocaleString", object_to_locale_string, 0, 0);
    define_method(ObjectProto, "valueOf", object_value_of, 0, 0);
    define_getter(ObjectProto, "__proto__", object_proto, object_proto, 0);
    own_prop(ObjectProto, S_proto)->set->magic |= 1;

    make_ctor("Function", function_ctor, 1, 0, FunctionProto);
    define_method(FunctionProto, "call", function_call, 1, 0);
    define_method(FunctionProto, "apply", function_apply, 2, 0);
    define_method(FunctionProto, "bind", function_bind, 1, 0);
    define_method(FunctionProto, "toString", function_to_string, 0, 0);
    define_symbol_method(FunctionProto, "hasInstance", function_has_instance, 1);
    own_prop(FunctionProto, intern_c("@@hasInstance"))->flags = P_HIDDEN | P_READONLY | P_LOCKED;

    /* the prototypes of generator and async functions, and their constructors (not globals) */
    JsObj **protos[] = {NULL, &GeneratorFunctionProto, &AsyncFunctionProto, &AsyncGeneratorFunctionProto};
    static const char *names[] = {NULL, "GeneratorFunction", "AsyncFunction", "AsyncGeneratorFunction"};
    for (int i = 1; i < 4; i++) {
        JsObj *p = *protos[i] = obj_new_raw(CL_OBJECT, FunctionProto), *c = make_native(names[i], function_ctor, 1, i);
        c->fn_kind = FN_NORMAL;
        prop_set_raw(c, S_prototype, v_obj(p), P_HIDDEN | P_READONLY | P_LOCKED);
        prop_set_raw(p, S_constructor, v_obj(c), P_HIDDEN | P_READONLY);
        define_tag(p, names[i]);
    }

    JsObj *r = new_object();
    define_hidden(global_obj, "Reflect", v_obj(r));
    define_tag(r, "Reflect");
    static const char *reflect[] = {"construct", "apply", "ownKeys", "has", "get", "set", "getPrototypeOf", "setPrototypeOf", "defineProperty",
                                    "deleteProperty", "getOwnPropertyDescriptor", "isExtensible", "preventExtensions"};
    static const signed char counts[] = {2, 3, 1, 2, 2, 3, 1, 2, 3, 2, 2, 1, 1};
    for (int i = 0; i < COUNT_OF(reflect); i++) define_method(r, reflect[i], reflect_method, counts[i], i);

    JsObj *P = make_native("Proxy", proxy_ctor, 2, 0);
    P->fn_kind = FN_NORMAL;
    define_hidden(global_obj, "Proxy", v_obj(P));
    define_method(P, "revocable", proxy_revocable, 2, 0);
}
