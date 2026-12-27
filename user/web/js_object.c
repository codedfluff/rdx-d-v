/* web/js_object.c - JavaScript's objects: looking properties up, setting,
   defining and deleting them, listing them, and Proxy, which can stand in
   the way of any of that. Part of the browser (included by js_eval.c).

   Most properties are in o->props. Kept elsewhere: the elements of arrays
   and `arguments` (o->arr; one with attributes of its own is moved to
   props, leaving a hole), the length of those, the characters of String
   objects, and what the page's own objects answer (dom_get, dom_set). */

/* A property's description; `has` says which parts of it are given. */
enum { D_VALUE = 1, D_WRITABLE = 2, D_GET = 4, D_SET = 8, D_ENUMERABLE = 16, D_CONFIGURABLE = 32, D_ALL_DATA = 1 | 2 | 16 | 32 };
typedef struct {
    int has, flags; /* P_* */
    Value v;
    JsObj *get, *set;
} Desc;

static int proxy_get_own(JsObj *p, JsStr *key, Desc *d, int *found);
static int proxy_define(JsObj *p, JsStr *key, Desc *d, int *ok);
static int proxy_has(JsObj *p, JsStr *key, int *has);
static int proxy_get(JsObj *p, JsStr *key, Value receiver, Value *out);
static int proxy_set(JsObj *p, JsStr *key, Value v, Value receiver, int *ok);
static int proxy_delete(JsObj *p, JsStr *key, int *ok);
static int proxy_keys(JsObj *p, JsObj *out);
static int proxy_proto(JsObj *p, JsObj **out);
static int proxy_set_proto(JsObj *p, JsObj *proto, int *ok);
static int proxy_extensible(JsObj *p, int *yes);
static int proxy_fix(JsObj *p, int *ok);
static void function_own_props(JsObj *f);

static Value key_value(JsStr *key) { return is_symbol_key(key) ? v_sym(key) : v_str(key); }
static JsStr *symbol_description(JsStr *key, int *has);

/* A class's #name (those are kept under keys like "@@#12#name"). */
static int is_private_key(const JsStr *key) { return key->len > 2 && key->s[0] == '@' && key->s[1] == '@' && key->s[2] == '#'; }

/* A key as it is called in messages. */
static const char *key_name(JsStr *key) {
    static char text[80];
    if (!is_symbol_key(key)) return key->s;
    int has;
    strcpy(text, "Symbol(");
    strncat_safe(text, symbol_description(key, &has)->s, 60);
    strncat_safe(text, ")", 2);
    return text;
}

static int keeps_elements(const JsObj *o) { return o->cls == CL_ARRAY || o->cls == CL_ARGUMENTS; }
static int is_typed(const JsObj *o) { return o->cls == CL_TYPED; }

/* ---------------------------------------------------------------- one property of an object's own */

static int get_own(JsObj *o, JsStr *key, Desc *d, int *found) {
    *found = 1;
    d->has = D_ALL_DATA;
    d->get = d->set = NULL;
    if (o->proxy) return proxy_get_own(o, key, d, found);
    if (keeps_elements(o)) {
        if (key->index >= 0 && key->index < o->alen && !is_hole(o->arr[key->index])) {
            d->v = o->arr[key->index];
            d->flags = (o->frozen & OF_FROZEN ? P_READONLY : 0) | (o->frozen & (OF_FROZEN | OF_SEALED) ? P_LOCKED : 0);
            return C_NORMAL;
        }
        if (key == S_length && !(o->cls == CL_ARGUMENTS && (o->frozen & OF_LENGTH))) {
            d->v = v_num(o->alen);
            d->flags = o->cls == CL_ARGUMENTS ? P_HIDDEN : P_HIDDEN | P_LOCKED | (o->frozen & OF_LENGTH ? P_READONLY : 0);
            return C_NORMAL;
        }
    } else if (is_typed(o) && key->index >= 0) {
        if ((*found = key->index < typed_len(o))) {
            d->v = typed_at(o, key->index);
            d->flags = 0;
        }
        return C_NORMAL;
    } else if (o->cls == CL_STRING && o->this_val.t == V_STR) {
        if (key == S_length) {
            d->v = v_num(str_units(o->this_val.u.s));
            d->flags = P_HIDDEN | P_READONLY | P_LOCKED;
            return C_NORMAL;
        }
        if (key->index >= 0 && key->index < str_units(o->this_val.u.s)) {
            d->v = v_str(str_sub(o->this_val.u.s, key->index, key->index + 1));
            d->flags = P_READONLY | P_LOCKED;
            return C_NORMAL;
        }
    } else if (o->cls == CL_FUNCTION) {
        if (!(o->frozen & OF_NAMED) && (key == S_prototype || key == S_name || key == S_length)) function_own_props(o);
    } else if (o->cls == CL_DATASET || o->cls == CL_STORAGE) {
        int handled = 0;
        Value v = v_undef();
        TRY(dom_get(o, key, &v, &handled));
        if (handled && v.t != V_UNDEF && v.t != V_OBJ) {
            d->v = v;
            d->flags = 0;
            return C_NORMAL;
        }
    }
    Prop *p = own_prop(o, key);
    if (!p) {
        *found = 0;
        return C_NORMAL;
    }
    d->v = p->v;
    d->flags = p->flags;
    if (p->flags & P_ACCESSOR) {
        d->has = D_GET | D_SET | D_ENUMERABLE | D_CONFIGURABLE;
        d->get = p->get;
        d->set = p->set;
        d->v = v_undef();
    }
    return C_NORMAL;
}

static int get_proto(JsObj *o, JsObj **out) {
    if (o->proxy) return proxy_proto(o, out);
    *out = o->proto;
    return C_NORMAL;
}

static int is_extensible(JsObj *o, int *yes) {
    if (o->proxy) return proxy_extensible(o, yes);
    *yes = !(o->frozen & OF_FIXED);
    return C_NORMAL;
}

static int prevent_extensions(JsObj *o, int *ok) {
    if (o->proxy) return proxy_fix(o, ok);
    if (o->cls == CL_FUNCTION) function_own_props(o);
    o->frozen |= OF_FIXED;
    *ok = 1;
    return C_NORMAL;
}

static int set_proto(JsObj *o, JsObj *proto, int *ok) {
    if (o->proxy) return proxy_set_proto(o, proto, ok);
    *ok = 1;
    if (o->proto == proto) return C_NORMAL;
    *ok = 0;
    if ((o->frozen & OF_FIXED) || o == ObjectProto) return C_NORMAL;
    for (JsObj *p = proto; p; p = p->proto) {
        if (p == o) return C_NORMAL;
        if (p->proxy) break;
    }
    o->proto = proto;
    *ok = 1;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- reading */

/* An element by its id, as a property of the window (js_dom.c). */
static int named_element(JsStr *key, Value *out);
static int attribute_on(JsObj *o, JsStr *key, Value *out);

/* (hint: see own_prop_at) */
static int get_from_at(JsObj *o, JsStr *key, Value receiver, Value *out, int *hint) {
    /* the names some objects have without there being a property */
    int special = key->index >= 0 || key == S_length || key == S_name || key == S_prototype;
    if (o->cls == CL_NODE && key->len > 2 && key->s[0] == 'o' && key->s[1] == 'n' && attribute_on(o, key, out)) return C_NORMAL;
    for (JsObj *p = o; p; p = p->proto) {
        if (p->proxy) return proxy_get(p, key, receiver, out);
        if (p->cls > CL_NODE) {
            int handled = 0;
            int r = dom_get(p, key, out, &handled);
            if (handled || r != C_NORMAL) return r;
        }
        if (!special) {
        } else if (p->cls == CL_ARRAY || p->cls == CL_ARGUMENTS) {
            if (key == S_length && !(p->cls == CL_ARGUMENTS && (p->frozen & OF_LENGTH))) {
                *out = v_num(p->alen);
                return C_NORMAL;
            }
            if (key->index >= 0) {
                if (key->index < p->alen && !is_hole(p->arr[key->index])) {
                    *out = p->arr[key->index];
                    return C_NORMAL;
                }
            }
        } else if (is_typed(p)) {
            if (key->index >= 0) { /* (past its end is nothing at all) */
                *out = key->index < typed_len(p) ? typed_at(p, key->index) : v_undef();
                return C_NORMAL;
            }
        } else if (p->cls == CL_STRING && p->this_val.t == V_STR) {
            if (key == S_length) {
                *out = v_num(str_units(p->this_val.u.s));
                return C_NORMAL;
            }
            if (key->index >= 0 && key->index < str_units(p->this_val.u.s)) {
                *out = v_str(str_sub(p->this_val.u.s, key->index, key->index + 1));
                return C_NORMAL;
            }
        } else if (p->cls == CL_FUNCTION && !(p->frozen & OF_NAMED)) {
            if (key == S_prototype && p->fn && (p->fn_kind == FN_NORMAL || p->fn_kind >= FN_CLASS || (p->fn->flags & F_GENERATOR)) && !own_prop(p, key)) {
                *out = v_obj(make_function_proto(p));
                return C_NORMAL;
            }
            if (key == S_name && !own_prop(p, key)) {
                *out = v_str(p->fn && p->fn->str ? p->fn->str : S_empty);
                return C_NORMAL;
            }
            if (key == S_length && !own_prop(p, key)) {
                int n = 0;
                if (p->fn) {
                    for (Ast *a = p->fn->list; a && a->type != N_SPREAD && a->type != N_ASSIGN; a = a->next) n++;
                } else {
                    n = p->magic >> 16;
                }
                *out = v_num(n);
                return C_NORMAL;
            }
        }
        Prop *pr = own_prop_at(p, key, hint);
        if (pr) {
            if (pr->flags & P_ACCESSOR) {
                if (!pr->get) {
                    *out = v_undef();
                    return C_NORMAL;
                }
                return call_function(pr->get, receiver, NULL, 0, out);
            }
            *out = pr->v;
            return C_NORMAL;
        }
    }
    if (o == global_obj && named_element(key, out)) return C_NORMAL;
    if (missing_on) note_missing(o, key, "read");
    *out = v_undef();
    return C_NORMAL;
}

static int get_from(JsObj *o, JsStr *key, Value receiver, Value *out) {
    int hint = 0;
    return get_from_at(o, key, receiver, out, &hint);
}

static int get_value_at(Value obj, JsStr *key, Value *out, int *hint) {
    if (obj.t == V_OBJ) return get_from_at(obj.u.o, key, obj, out, hint);
    if (is_nullish(obj)) return throw_type("Cannot read properties of ", obj.t == V_NULL ? "null" : "undefined", NULL);
    if (obj.t == V_STR) {
        if (key == S_length) {
            *out = v_num(str_units(obj.u.s));
            return C_NORMAL;
        }
        if (key->index >= 0 && key->index < str_units(obj.u.s)) {
            *out = v_str(str_sub(obj.u.s, key->index, key->index + 1));
            return C_NORMAL;
        }
    }
    return get_from_at(proto_of_primitive(obj), key, obj, out, hint);
}

static int get_value(Value obj, JsStr *key, Value *out) {
    int hint = 0;
    return get_value_at(obj, key, out, &hint);
}

static int get_index(Value obj, Value key, Value *out) {
    if (obj.t == V_OBJ && key.t == V_NUM && is_typed(obj.u.o)) {
        double d = key.u.n;
        *out = d >= 0 && d < typed_len(obj.u.o) && d == (int)d ? typed_at(obj.u.o, (int)d) : v_undef();
        return C_NORMAL;
    }
    if (obj.t == V_OBJ && key.t == V_NUM && keeps_elements(obj.u.o)) {
        double d = key.u.n;
        if (d >= 0 && d < obj.u.o->alen && d == js_trunc(d) && !is_hole(obj.u.o->arr[(int)d])) {
            *out = obj.u.o->arr[(int)d];
            return C_NORMAL;
        }
    }
    if (obj.t == V_STR && key.t == V_NUM) {
        double d = key.u.n;
        if (d >= 0 && d < str_units(obj.u.s) && d == js_trunc(d)) {
            *out = v_str(str_sub(obj.u.s, (int)d, (int)d + 1));
            return C_NORMAL;
        }
    }
    if (is_nullish(obj)) {
        JsStr *k;
        if (key.t == V_SYM) k = key.u.s;
        else if (to_string(key, &k) != C_NORMAL) k = S_empty;
        Buf m = {0};
        buf_c(&m, obj.t == V_NULL ? "null (reading '" : "undefined (reading '");
        buf_add(&m, k->s, k->len < 60 ? k->len : 60);
        buf_c(&m, "')");
        int r = throw_type("Cannot read properties of ", m.p, NULL);
        free(m.p);
        return r;
    }
    JsStr *k;
    TRY(to_key(key, &k));
    return get_value(obj, k, out);
}

static int has_prop(JsObj *o, JsStr *key, int *has) {
    *has = 1;
    for (JsObj *p = o; p; p = p->proto) {
        if (p->proxy) return proxy_has(p, key, has);
        if (keeps_elements(p) && (key == S_length || (key->index >= 0 && key->index < p->alen && !is_hole(p->arr[key->index])))) return C_NORMAL;
        if (is_typed(p) && key->index >= 0) {
            *has = key->index < typed_len(p);
            return C_NORMAL;
        }
        if (p->cls == CL_FUNCTION && !(p->frozen & OF_NAMED) && (key == S_prototype || key == S_name || key == S_length)) function_own_props(p);
        if (p->cls == CL_STRING && p->this_val.t == V_STR && (key == S_length || (key->index >= 0 && key->index < str_units(p->this_val.u.s)))) return C_NORMAL;
        if (own_prop(p, key)) return C_NORMAL;
        if (p->cls > CL_NODE) {
            Value v;
            int handled = 0;
            dom_get(p, key, &v, &handled);
            if (handled && v.t != V_UNDEF) return C_NORMAL;
        }
    }
    if (missing_on) note_missing(o, key, "tested with in");
    *has = 0;
    return C_NORMAL;
}

/* (for the browser's own code, where nothing can throw) */
static int has_property(JsObj *o, JsStr *key) {
    int has;
    return has_prop(o, key, &has) == C_NORMAL && has;
}

/* ---------------------------------------------------------------- defining */

static int set_length(JsObj *o, double n, int *ok) { /* an array's */
    *ok = 1;
    if (n == o->alen) return C_NORMAL;
    if (o->frozen & OF_LENGTH) {
        *ok = 0;
        return C_NORMAL;
    }
    if (n > 2147483647.0) return C_NORMAL; /* (not representable here) */
    int want = (int)n;
    if (want < o->alen) {
        if (o->frozen & (OF_SEALED | OF_FROZEN)) {
            int last = o->alen;
            while (last > want && is_hole(o->arr[last - 1])) last--;
            *ok = last == want;
            o->alen = last;
            return C_NORMAL;
        }
        if (o->nprops) { /* elements kept as properties go too, down to one that cannot */
            for (int i = o->alen - 1; i >= want; i--) {
                if (!is_hole(o->arr[i])) continue;
                JsStr *k = interned(number_str(i));
                Prop *p = own_prop(o, k);
                if (p && (p->flags & P_LOCKED)) {
                    o->alen = i + 1;
                    *ok = 0;
                    return C_NORMAL;
                }
                if (p) prop_delete(o, k);
            }
        }
        o->alen = want;
        return C_NORMAL;
    }
    arr_set_len(o, want);
    return C_NORMAL;
}

static int to_array_length(Value v, double *out) {
    double d, n;
    TRY(to_number(v, &d));
    n = to_uint32(d);
    TRY(to_number(v, &d));
    if (d != n) return throw_error(RangeErrorProto, "Invalid array length");
    *out = n;
    return C_NORMAL;
}

/* Put an element where it can have attributes of its own: among the properties. */
static void move_element(JsObj *o, JsStr *key) {
    Value v = o->arr[key->index];
    int flags = (o->frozen & OF_FROZEN ? P_READONLY : 0) | (o->frozen & (OF_FROZEN | OF_SEALED) ? P_LOCKED : 0);
    o->arr[key->index] = v_hole();
    prop_set_raw(o, key, v, flags);
}

/* Define (or change) one of an object's own properties, as the rules
   allow: *ok is 0 if they do not. */
static int define_own(JsObj *o, JsStr *key, Desc *d, int *ok) {
    if (o->proxy) return proxy_define(o, key, d, ok);
    *ok = 1;
    if (o->cls == CL_ARRAY && key == S_length) {
        double n = o->alen;
        if (d->has & D_VALUE) TRY(to_array_length(d->v, &n));
        if (((d->has & D_CONFIGURABLE) && !(d->flags & P_LOCKED)) || ((d->has & D_ENUMERABLE) && !(d->flags & P_HIDDEN)) || (d->has & (D_GET | D_SET)) ||
            ((o->frozen & OF_LENGTH) && (d->has & D_WRITABLE) && !(d->flags & P_READONLY))) {
            *ok = 0;
            return C_NORMAL;
        }
        TRY(set_length(o, n, ok));
        if ((d->has & D_WRITABLE) && (d->flags & P_READONLY)) o->frozen |= OF_LENGTH;
        return C_NORMAL;
    }
    if (is_typed(o) && key->index >= 0) {
        *ok = key->index < typed_len(o) && !((d->has & D_CONFIGURABLE) && (d->flags & P_LOCKED)) && !((d->has & D_ENUMERABLE) && (d->flags & P_HIDDEN)) &&
              !(d->has & (D_GET | D_SET)) && !((d->has & D_WRITABLE) && (d->flags & P_READONLY));
        if (*ok && (d->has & D_VALUE)) return typed_put(o, key->index, d->v);
        return C_NORMAL;
    }
    if (o->cls == CL_ARGUMENTS && key == S_length && !(o->frozen & OF_LENGTH)) { /* it becomes a property like any other */
        prop_set_raw(o, S_length, v_num(o->alen), P_HIDDEN);
        o->frozen |= OF_LENGTH;
    }
    Desc old;
    int found;
    TRY(get_own(o, key, &old, &found));
    if (!found) {
        if (o->frozen & OF_FIXED) {
            *ok = 0;
            return C_NORMAL;
        }
        int flags = (d->has & D_ENUMERABLE ? d->flags & P_HIDDEN : P_HIDDEN) | (d->has & D_CONFIGURABLE ? d->flags & P_LOCKED : P_LOCKED);
        if (d->has & (D_GET | D_SET)) flags |= P_ACCESSOR;
        else flags |= d->has & D_WRITABLE ? d->flags & P_READONLY : P_READONLY;
        if (keeps_elements(o) && key->index >= 0 && key->index < o->alen + SPARSE_GAP) {
            if (key->index >= o->alen) {
                if (o->cls == CL_ARRAY && (o->frozen & OF_LENGTH)) {
                    *ok = 0;
                    return C_NORMAL;
                }
                if (o->cls == CL_ARRAY) arr_set_len(o, key->index + 1);
                if (js_oom) return C_NORMAL;
            }
            if (!flags && key->index < o->alen) {
                o->arr[key->index] = d->has & D_VALUE ? real(d->v) : v_undef();
                return C_NORMAL;
            }
        }
        Prop *p = prop_add(o, key);
        p->flags = (unsigned char)flags;
        p->v = d->has & D_VALUE ? d->v : v_undef();
        p->get = d->has & D_GET ? d->get : NULL;
        p->set = d->has & D_SET ? d->set : NULL;
        return C_NORMAL;
    }
    int accessor = (d->has & (D_GET | D_SET)) != 0, data = (d->has & (D_VALUE | D_WRITABLE)) != 0, was_accessor = (old.flags & P_ACCESSOR) != 0;
    if (old.flags & P_LOCKED) {
        if (((d->has & D_CONFIGURABLE) && !(d->flags & P_LOCKED)) || ((d->has & D_ENUMERABLE) && ((d->flags ^ old.flags) & P_HIDDEN)) ||
            (accessor && !was_accessor) || (data && was_accessor) ||
            (was_accessor && (((d->has & D_GET) && d->get != old.get) || ((d->has & D_SET) && d->set != old.set))) ||
            (!was_accessor && (old.flags & P_READONLY) &&
             (((d->has & D_WRITABLE) && !(d->flags & P_READONLY)) || ((d->has & D_VALUE) && !same_value(d->v, old.v))))) {
            *ok = 0;
            return C_NORMAL;
        }
    }
    int flags = old.flags;
    if (d->has & D_ENUMERABLE) flags = (flags & ~P_HIDDEN) | (d->flags & P_HIDDEN);
    if (d->has & D_CONFIGURABLE) flags = (flags & ~P_LOCKED) | (d->flags & P_LOCKED);
    if (accessor && !was_accessor) flags = (flags & ~P_READONLY) | P_ACCESSOR;
    if (data && was_accessor) flags = (flags & ~P_ACCESSOR) | P_READONLY;
    if (d->has & D_WRITABLE) flags = (flags & ~P_READONLY) | (d->flags & P_READONLY);
    if (keeps_elements(o) && key->index >= 0 && key->index < o->alen && !is_hole(o->arr[key->index])) {
        if (flags == old.flags) {
            if (d->has & D_VALUE) o->arr[key->index] = real(d->v);
            return C_NORMAL;
        }
        move_element(o, key);
    }
    Prop *p = own_prop(o, key);
    if (!p) return C_NORMAL; /* (a String object's characters and length: the same again) */
    p->flags = (unsigned char)flags;
    if (accessor) {
        if (!was_accessor) p->get = p->set = NULL;
        p->v = v_undef();
        if (d->has & D_GET) p->get = d->get;
        if (d->has & D_SET) p->set = d->set;
    } else if (data) {
        if (was_accessor) {
            p->get = p->set = NULL;
            p->v = v_undef();
        }
        if (d->has & D_VALUE) p->v = d->v;
    }
    return C_NORMAL;
}

/* An ordinary property: writable, enumerable, configurable. */
static int create_data(JsObj *o, JsStr *key, Value v, int *ok) {
    Desc d = {D_ALL_DATA, 0, v, NULL, NULL};
    return define_own(o, key, &d, ok);
}

static int create_data_strict(JsObj *o, JsStr *key, Value v) {
    int ok;
    TRY(create_data(o, key, v, &ok));
    return ok ? C_NORMAL : throw_type("Cannot define property ", key_name(key), ", object is not extensible");
}

/* ---------------------------------------------------------------- writing */

/* o[key] = v, where `receiver` is what it was said of. *ok: 0 if it may not be. */
static int set_on(JsObj *o, JsStr *key, Value v, Value receiver, int *ok) {
    int own = receiver.t == V_OBJ && receiver.u.o == o; /* (the usual case) */
    *ok = 1;
    for (JsObj *p = o; p; p = p->proto) {
        if (p->proxy) return proxy_set(p, key, v, receiver, ok);
        if (p->cls > CL_NODE) {
            int handled = 0;
            int r = dom_set(p, key, v, &handled);
            if (handled || r != C_NORMAL) return r;
        }
        Desc d;
        if (is_typed(p) && key->index >= 0) {
            if (p == o && own) return typed_put(p, key->index, v);
            if (key->index >= typed_len(p)) return C_NORMAL;
            break;
        }
        if (keeps_elements(p)) {
            if (key->index >= 0 && key->index < p->alen && !is_hole(p->arr[key->index])) {
                if (p->frozen & OF_FROZEN) {
                    *ok = 0;
                    return C_NORMAL;
                }
                if (p == o && own) {
                    p->arr[key->index] = real(v);
                    return C_NORMAL;
                }
                break;
            }
            if (key == S_length && p->cls == CL_ARRAY) {
                if (p != o || !own) break;
                if (p->frozen & OF_LENGTH) {
                    *ok = 0;
                    return C_NORMAL;
                }
                double n;
                TRY(to_array_length(v, &n));
                return set_length(p, n, ok);
            }
            if (key == S_length && p->cls == CL_ARGUMENTS && !(p->frozen & OF_LENGTH)) {
                if (p != o || !own) break;
                prop_set_raw(p, S_length, v, P_HIDDEN);
                p->frozen |= OF_LENGTH;
                return C_NORMAL;
            }
        } else if (p->cls == CL_STRING || (p->cls == CL_FUNCTION && !(p->frozen & OF_NAMED))) {
            int found;
            TRY(get_own(p, key, &d, &found));
            if (found && p->cls == CL_STRING && (d.flags & P_READONLY)) {
                *ok = 0;
                return C_NORMAL;
            }
        }
        Prop *pr = own_prop(p, key);
        if (!pr) continue;
        if (pr->flags & P_ACCESSOR) {
            if (!pr->set) {
                *ok = 0;
                if (p->gc.builtin && pr->get && pr->get->gc.builtin) { /* (be kind where the browser may lack a setter) */
                    if (js_trace_throws) printf("[readonly] %s set\n", key->s);
                    *ok = 1;
                }
                return C_NORMAL;
            }
            Value ignored;
            return call_function(pr->set, receiver, &v, 1, &ignored);
        }
        if (pr->flags & P_READONLY) {
            *ok = 0;
            return C_NORMAL;
        }
        if (p == o && own) {
            pr->v = v;
            return C_NORMAL;
        }
        break;
    }
    if (receiver.t != V_OBJ) {
        *ok = 0;
        return C_NORMAL;
    }
    JsObj *r = receiver.u.o;
    if (own && !keeps_elements(r)) { /* (it has no such property) */
        if (r->frozen & OF_FIXED) {
            *ok = 0;
            return C_NORMAL;
        }
        prop_add(r, key)->v = v;
        return C_NORMAL;
    }
    Desc d;
    int found;
    TRY(get_own(r, key, &d, &found));
    if (found) {
        if (d.flags & (P_ACCESSOR | P_READONLY)) {
            *ok = 0;
            return C_NORMAL;
        }
        Desc change = {D_VALUE, 0, v, NULL, NULL};
        return define_own(r, key, &change, ok);
    }
    return create_data(r, key, v, ok);
}

static int cannot_set(Value obj, JsStr *key) {
    if (obj.t == V_OBJ && !obj.u.o->proxy) {
        Desc d;
        int found = 0;
        JsObj *p = obj.u.o;
        while (p && !p->proxy && !found) {
            TRY(get_own(p, key, &d, &found));
            p = p->proto;
        }
        if (found && (d.flags & P_ACCESSOR)) return throw_type("Cannot set property ", key_name(key), " of an object which has only a getter");
        if (!found) return throw_type("Cannot add property ", key_name(key), ", object is not extensible");
    }
    return throw_type("Cannot assign to read only property '", key_name(key), "' of object");
}

/* obj[key] = v in a script: strict code throws where others carry on. */
static int set_prop(Value obj, JsStr *key, Value v, int strict) {
    int ok;
    if (obj.t == V_OBJ) {
        JsObj *o = obj.u.o;
        if (o->cls == CL_OBJECT && !o->proxy) { /* (the usual case) */
            Prop *p = own_prop(o, key);
            if (p && !(p->flags & (P_ACCESSOR | P_READONLY))) {
                p->v = v;
                return C_NORMAL;
            }
        }
        TRY(set_on(o, key, v, obj, &ok));
    } else {
        if (is_nullish(obj)) {
            Buf m = {0};
            buf_c(&m, obj.t == V_NULL ? "null (setting '" : "undefined (setting '");
            buf_c(&m, key_name(key));
            buf_c(&m, "')");
            int r = throw_type("Cannot set properties of ", m.p, NULL);
            free(m.p);
            return r;
        }
        if (obj.t == V_STR && (key == S_length || (key->index >= 0 && key->index < str_units(obj.u.s)))) ok = 0;
        else TRY(set_on(proto_of_primitive(obj), key, v, obj, &ok));
    }
    return ok || !strict ? C_NORMAL : cannot_set(obj, key);
}

static int put_value(Value obj, JsStr *key, Value v) { return set_prop(obj, key, v, 0); }
static int put_strict(Value obj, JsStr *key, Value v) { return set_prop(obj, key, v, 1); }

static int set_index(Value obj, Value key, Value v, int strict) {
    if (obj.t == V_OBJ && key.t == V_NUM && is_typed(obj.u.o)) {
        double d = key.u.n;
        return typed_put(obj.u.o, d >= 0 && d < 2147483648.0 && d == (int)d ? (int)d : -1, v);
    }
    if (obj.t == V_OBJ && key.t == V_NUM && obj.u.o->cls == CL_ARRAY) {
        double d = key.u.n;
        JsObj *a = obj.u.o;
        if (d >= 0 && d < a->alen && d == js_trunc(d) && !is_hole(a->arr[(int)d]) && !(a->frozen & OF_FROZEN)) {
            a->arr[(int)d] = real(v);
            return C_NORMAL;
        }
        if (d == a->alen && !a->frozen && !a->nprops && a->proto == ArrayProto) { /* one more at the end */
            arr_push(a, v);
            return C_NORMAL;
        }
    }
    if (is_nullish(obj) && key.t == V_OBJ) return throw_type("Cannot set properties of ", obj.t == V_NULL ? "null" : "undefined", NULL);
    JsStr *k;
    TRY(to_key(key, &k));
    return set_prop(obj, k, v, strict);
}

/* ---------------------------------------------------------------- deleting */

static int delete_own(JsObj *o, JsStr *key, int *ok) {
    if (o->proxy) return proxy_delete(o, key, ok);
    Desc d;
    int found;
    *ok = 1;
    TRY(get_own(o, key, &d, &found));
    if (!found) return C_NORMAL;
    if (d.flags & P_LOCKED) {
        *ok = 0;
        return C_NORMAL;
    }
    if (is_typed(o) && key->index >= 0) {
        *ok = 0;
        return C_NORMAL;
    }
    if (keeps_elements(o)) {
        if (key->index >= 0 && key->index < o->alen && !is_hole(o->arr[key->index])) {
            o->arr[key->index] = v_hole();
            return C_NORMAL;
        }
        if (key == S_length && o->cls == CL_ARGUMENTS) o->frozen |= OF_LENGTH;
    }
    if (o->cls > CL_NODE) { /* (data-... attributes, stored items) */
        int handled = 0;
        TRY(dom_delete(o, key, &handled));
        if (handled) return C_NORMAL;
    }
    prop_delete(o, key);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- listing */

/* All the keys of an object's own properties: numbers in order, then names
   in the order they were made, then symbols. */
static int own_keys(JsObj *o, JsObj *out) {
    if (o->proxy) return proxy_keys(o, out);
    if (o->cls == CL_FUNCTION) function_own_props(o);
    if (keeps_elements(o)) {
        for (int i = 0; i < o->alen; i++)
            if (!is_hole(o->arr[i])) arr_push(out, v_str(number_str(i)));
    } else if (is_typed(o)) {
        for (int i = 0, n = typed_len(o); i < n; i++) arr_push(out, v_str(number_str(i)));
    } else if (o->cls == CL_STRING && o->this_val.t == V_STR) {
        for (int i = 0; i < str_units(o->this_val.u.s); i++) arr_push(out, v_str(number_str(i)));
    } else if (o->cls == CL_DATASET || o->cls == CL_STORAGE) {
        TRY(dom_keys(o, out));
    }
    int from = 0, numbers = 0, symbols = 0;
    for (int i = 0; i < o->nprops; i++) {
        numbers += o->props[i].key->index >= 0;
        symbols += is_symbol_key(o->props[i].key) && !is_private_key(o->props[i].key);
    }
    if (numbers) {
        for (int i = 0; i < o->nprops; i++)
            if (o->props[i].key->index >= 0) arr_push(out, v_str(o->props[i].key));
        for (int gap = out->alen / 2; gap > 0; gap /= 2) {
            for (int i = from + gap; i < out->alen; i++) {
                Value x = out->arr[i];
                int n = canonical_index(x.u.s->s, x.u.s->len), k = i;
                for (; k >= gap && canonical_index(out->arr[k - gap].u.s->s, out->arr[k - gap].u.s->len) > n; k -= gap) out->arr[k] = out->arr[k - gap];
                out->arr[k] = x;
            }
        }
    }
    if ((keeps_elements(o) && !(o->cls == CL_ARGUMENTS && (o->frozen & OF_LENGTH))) || (o->cls == CL_STRING && o->this_val.t == V_STR)) arr_push(out, v_str(S_length));
    for (int i = 0; i < o->nprops; i++)
        if (o->props[i].key->index < 0 && !is_symbol_key(o->props[i].key)) arr_push(out, v_str(o->props[i].key));
    if (symbols)
        for (int i = 0; i < o->nprops; i++)
            if (is_symbol_key(o->props[i].key) && !is_private_key(o->props[i].key)) arr_push(out, v_sym(o->props[i].key));
    return C_NORMAL;
}

/* The names of enumerable properties, own only or inherited too (for...in). */
static int enumerable_names(JsObj *o, JsObj *out, int own_only) {
    JsObj *seen = NULL;
    for (JsObj *p = o; p;) {
        JsObj *keys = new_array(0), *next = NULL;
        if (!own_only) TRY(get_proto(p, &next));
        if (!next && p != o && !p->proxy && !keeps_elements(p) && p->cls < CL_NODE) { /* (the last prototype: is anything there enumerable at all?) */
            int any = 0;
            for (int i = 0; i < p->nprops && !any; i++) any = !(p->props[i].flags & P_HIDDEN) && !is_symbol_key(p->props[i].key);
            if (!any) break;
        }
        TRY(own_keys(p, keys));
        if (p == o && next) seen = obj_new_raw(CL_OBJECT, NULL);
        for (int i = 0; i < keys->alen; i++) {
            if (keys->arr[i].t != V_STR) continue;
            JsStr *key = interned(keys->arr[i].u.s);
            if (p != o && own_prop(seen, key)) continue;
            Desc d;
            int found;
            TRY(get_own(p, key, &d, &found));
            if (!found) continue;
            if (seen) prop_add(seen, key);
            if (!(d.flags & P_HIDDEN)) arr_push(out, v_str(key));
        }
        p = next;
    }
    return C_NORMAL;
}

static void enumerable_keys(JsObj *o, JsObj *out, int own_only) { (void)(enumerable_names(o, out, own_only) == C_NORMAL); }

/* Copy an object's enumerable own properties (symbols too), as {...v} and
   Object.assign do: leaving out the `skip` ones. */
static int copy_properties(JsObj *to, Value v, JsStr **skip, int nskip, int assign) {
    if (is_nullish(v)) return C_NORMAL;
    if (v.t == V_STR) {
        for (int i = 0; i < str_units(v.u.s); i++) {
            JsStr *key = interned(number_str(i));
            Value one = v_str(str_sub(v.u.s, i, i + 1));
            if (assign) TRY(put_strict(v_obj(to), key, one));
            else TRY(create_data_strict(to, key, one));
        }
        return C_NORMAL;
    }
    if (v.t != V_OBJ) return C_NORMAL;
    JsObj *keys = new_array(0);
    TRY(own_keys(v.u.o, keys));
    for (int i = 0; i < keys->alen; i++) {
        JsStr *key = keys->arr[i].t == V_SYM ? keys->arr[i].u.s : interned(keys->arr[i].u.s);
        int skipped = 0;
        for (int k = 0; k < nskip && !skipped; k++) skipped = skip[k] == key;
        if (skipped) continue;
        Desc d;
        int found;
        Value item;
        TRY(get_own(v.u.o, key, &d, &found));
        if (!found || (d.flags & P_HIDDEN)) continue;
        TRY(get_value(v, key, &item));
        if (assign) TRY(put_strict(v_obj(to), key, item));
        else TRY(create_data_strict(to, key, item));
    }
    return C_NORMAL;
}

/* ================================================================ Proxy */

/* A proxy's target is o->target, its handler o->home (both gone: revoked).
   Calls on a proxy for a function go through proxy_call. */

static int proxy_trap(JsObj *p, const char *name, Value *trap) {
    if (stack_exhausted()) return throw_error(RangeErrorProto, "Maximum call stack size exceeded");
    if (!p->home) return throw_type("Cannot perform '", name, "' on a proxy that has been revoked");
    TRY(get_value(v_obj(p->home), intern_c(name), trap));
    if (is_nullish(*trap)) *trap = v_undef();
    else if (!is_callable(*trap)) return throw_type("proxy trap '", name, "' is not a function");
    return C_NORMAL;
}

static int proxy_wrong(const char *trap, JsStr *key) {
    char text[160] = "'";
    strncat_safe(text, trap, 30);
    strncat_safe(text, "' on proxy: trap result does not agree with the target", 60);
    if (key) {
        strncat_safe(text, " for property '", 20);
        strncat_safe(text, key_name(key), 40);
        strncat_safe(text, "'", 2);
    }
    return throw_type(text, NULL, NULL);
}

static Value desc_to_object(const Desc *d) {
    JsObj *o = new_object();
    if (d->has & D_VALUE) prop_set_raw(o, S_value, d->v, 0);
    if (d->has & D_WRITABLE) prop_set_raw(o, S_writable, v_bool(!(d->flags & P_READONLY)), 0);
    if (d->has & D_GET) prop_set_raw(o, S_get, d->get ? v_obj(d->get) : v_undef(), 0);
    if (d->has & D_SET) prop_set_raw(o, S_set, d->set ? v_obj(d->set) : v_undef(), 0);
    if (d->has & D_ENUMERABLE) prop_set_raw(o, S_enumerable, v_bool(!(d->flags & P_HIDDEN)), 0);
    if (d->has & D_CONFIGURABLE) prop_set_raw(o, S_configurable, v_bool(!(d->flags & P_LOCKED)), 0);
    return v_obj(o);
}

static int desc_from_object(Value v, Desc *d) {
    memset(d, 0, sizeof(*d));
    d->v = v_undef();
    if (v.t != V_OBJ) {
        JsStr *s = S_empty;
        if (v.t != V_SYM) TRY(to_string(v, &s));
        char text[60] = "";
        strncat_safe(text, s->s, 50);
        return throw_type("Property description must be an object: ", text, NULL);
    }
    struct { JsStr *key; int has, flag; } bools[] = {{S_enumerable, D_ENUMERABLE, P_HIDDEN}, {S_configurable, D_CONFIGURABLE, P_LOCKED}, {S_writable, D_WRITABLE, P_READONLY}};
    Value x;
    int has;
    for (int i = 0; i < 4; i++) { /* (in the order the standard asks for them) */
        if (i == 2) {
            TRY(has_prop(v.u.o, S_value, &has));
            if (has) {
                TRY(get_value(v, S_value, &d->v));
                d->has |= D_VALUE;
            }
        }
        if (i == 3) break;
        TRY(has_prop(v.u.o, bools[i].key, &has));
        if (!has) continue;
        TRY(get_value(v, bools[i].key, &x));
        d->has |= bools[i].has;
        if (!to_boolean(x)) d->flags |= bools[i].flag;
    }
    TRY(has_prop(v.u.o, S_get, &has));
    if (has) {
        TRY(get_value(v, S_get, &x));
        if (x.t != V_UNDEF && !is_callable(x)) return throw_type("Getter must be a function", NULL, NULL);
        d->has |= D_GET;
        d->get = x.t == V_OBJ ? x.u.o : NULL;
    }
    TRY(has_prop(v.u.o, S_set, &has));
    if (has) {
        TRY(get_value(v, S_set, &x));
        if (x.t != V_UNDEF && !is_callable(x)) return throw_type("Setter must be a function", NULL, NULL);
        d->has |= D_SET;
        d->set = x.t == V_OBJ ? x.u.o : NULL;
    }
    if ((d->has & (D_GET | D_SET)) && (d->has & (D_VALUE | D_WRITABLE)))
        return throw_type("Invalid property descriptor. Cannot both specify accessors and a value or writable attribute", NULL, NULL);
    return C_NORMAL;
}

/* Could a property like `old` (found) be made like d? (changes nothing) */
static int desc_compatible(int extensible, const Desc *d, int found, const Desc *old) {
    if (!found) return extensible;
    if (!(old->flags & P_LOCKED)) return 1;
    int accessor = (d->has & (D_GET | D_SET)) != 0, data = (d->has & (D_VALUE | D_WRITABLE)) != 0, was = (old->flags & P_ACCESSOR) != 0;
    if ((d->has & D_CONFIGURABLE) && !(d->flags & P_LOCKED)) return 0;
    if ((d->has & D_ENUMERABLE) && ((d->flags ^ old->flags) & P_HIDDEN)) return 0;
    if ((accessor && !was) || (data && was)) return 0;
    if (was) return !((d->has & D_GET) && d->get != old->get) && !((d->has & D_SET) && d->set != old->set);
    if (!(old->flags & P_READONLY)) return 1;
    return !((d->has & D_WRITABLE) && !(d->flags & P_READONLY)) && !((d->has & D_VALUE) && !same_value(d->v, old->v));
}

static int proxy_get_own(JsObj *p, JsStr *key, Desc *d, int *found) {
    Value trap, r;
    TRY(proxy_trap(p, "getOwnPropertyDescriptor", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return get_own(target, key, d, found);
    Value a[2] = {v_obj(target), key_value(key)};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 2, &r));
    if (r.t != V_OBJ && r.t != V_UNDEF) return proxy_wrong("getOwnPropertyDescriptor", key);
    Desc old;
    int had, extensible;
    TRY(get_own(target, key, &old, &had));
    *found = r.t == V_OBJ;
    if (!*found) {
        if (!had) return C_NORMAL;
        if (old.flags & P_LOCKED) return proxy_wrong("getOwnPropertyDescriptor", key);
        TRY(is_extensible(target, &extensible));
        return extensible ? C_NORMAL : proxy_wrong("getOwnPropertyDescriptor", key);
    }
    TRY(is_extensible(target, &extensible));
    TRY(desc_from_object(r, d));
    if (!(d->has & (D_GET | D_SET))) { /* (what was left out takes its default) */
        if (!(d->has & D_WRITABLE)) d->flags |= P_READONLY;
        d->has |= D_VALUE | D_WRITABLE;
    } else {
        d->has |= D_GET | D_SET;
        d->flags |= P_ACCESSOR;
    }
    if (!(d->has & D_ENUMERABLE)) d->flags |= P_HIDDEN;
    if (!(d->has & D_CONFIGURABLE)) d->flags |= P_LOCKED;
    d->has |= D_ENUMERABLE | D_CONFIGURABLE;
    if (!desc_compatible(extensible, d, had, &old)) return proxy_wrong("getOwnPropertyDescriptor", key);
    if ((d->flags & P_LOCKED) && (!had || !(old.flags & P_LOCKED) || (!(d->flags & P_ACCESSOR) && (d->flags & P_READONLY) && !(old.flags & P_READONLY))))
        return proxy_wrong("getOwnPropertyDescriptor", key);
    return C_NORMAL;
}

static int proxy_define(JsObj *p, JsStr *key, Desc *d, int *ok) {
    Value trap, r;
    TRY(proxy_trap(p, "defineProperty", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return define_own(target, key, d, ok);
    Value a[3] = {v_obj(target), key_value(key), desc_to_object(d)};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 3, &r));
    *ok = to_boolean(r);
    if (!*ok) return C_NORMAL;
    Desc old;
    int had, extensible, locking = (d->has & D_CONFIGURABLE) && (d->flags & P_LOCKED);
    TRY(get_own(target, key, &old, &had));
    TRY(is_extensible(target, &extensible));
    if (!had) return !extensible || locking ? proxy_wrong("defineProperty", key) : C_NORMAL;
    if (!desc_compatible(extensible, d, had, &old) || (locking && !(old.flags & P_LOCKED)) ||
        (!(old.flags & P_ACCESSOR) && (old.flags & P_LOCKED) && !(old.flags & P_READONLY) && (d->has & D_WRITABLE) && (d->flags & P_READONLY)))
        return proxy_wrong("defineProperty", key);
    return C_NORMAL;
}

static int proxy_has(JsObj *p, JsStr *key, int *has) {
    Value trap, r;
    TRY(proxy_trap(p, "has", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return has_prop(target, key, has);
    Value a[2] = {v_obj(target), key_value(key)};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 2, &r));
    *has = to_boolean(r);
    if (*has) return C_NORMAL;
    Desc old;
    int had, extensible;
    TRY(get_own(target, key, &old, &had));
    if (!had) return C_NORMAL;
    TRY(is_extensible(target, &extensible));
    return (old.flags & P_LOCKED) || !extensible ? proxy_wrong("has", key) : C_NORMAL;
}

static int proxy_get(JsObj *p, JsStr *key, Value receiver, Value *out) {
    Value trap;
    TRY(proxy_trap(p, "get", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return get_from(target, key, receiver, out);
    Value a[3] = {v_obj(target), key_value(key), receiver};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 3, out));
    if (!target->proxy && target->cls == CL_OBJECT && !own_prop(target, key)) return C_NORMAL;
    Desc old;
    int had;
    TRY(get_own(target, key, &old, &had));
    if (!had || !(old.flags & P_LOCKED)) return C_NORMAL;
    if (old.flags & P_ACCESSOR ? !old.get && out->t != V_UNDEF : (old.flags & P_READONLY) && !same_value(*out, old.v)) return proxy_wrong("get", key);
    return C_NORMAL;
}

static int proxy_set(JsObj *p, JsStr *key, Value v, Value receiver, int *ok) {
    Value trap, r;
    TRY(proxy_trap(p, "set", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return set_on(target, key, v, receiver, ok);
    Value a[4] = {v_obj(target), key_value(key), v, receiver};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 4, &r));
    *ok = to_boolean(r);
    if (!*ok) return C_NORMAL;
    Desc old;
    int had;
    TRY(get_own(target, key, &old, &had));
    if (!had || !(old.flags & P_LOCKED)) return C_NORMAL;
    if (old.flags & P_ACCESSOR ? !old.set : (old.flags & P_READONLY) && !same_value(v, old.v)) return proxy_wrong("set", key);
    return C_NORMAL;
}

static int proxy_delete(JsObj *p, JsStr *key, int *ok) {
    Value trap, r;
    TRY(proxy_trap(p, "deleteProperty", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return delete_own(target, key, ok);
    Value a[2] = {v_obj(target), key_value(key)};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 2, &r));
    *ok = to_boolean(r);
    if (!*ok) return C_NORMAL;
    Desc old;
    int had, extensible;
    TRY(get_own(target, key, &old, &had));
    if (!had) return C_NORMAL;
    if (old.flags & P_LOCKED) return proxy_wrong("deleteProperty", key);
    TRY(is_extensible(target, &extensible));
    return extensible ? C_NORMAL : proxy_wrong("deleteProperty", key);
}

static int proxy_keys(JsObj *p, JsObj *out) {
    Value trap, r;
    TRY(proxy_trap(p, "ownKeys", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return own_keys(target, out);
    Value a = v_obj(target), v;
    TRY(call_function(trap.u.o, v_obj(p->home), &a, 1, &r));
    if (r.t != V_OBJ) return throw_type("CreateListFromArrayLike called on non-object", NULL, NULL);
    double n;
    TRY(get_value(r, S_length, &v));
    TRY(to_number(v, &n));
    JsObj *given = obj_new_raw(CL_OBJECT, NULL);
    for (int i = 0; i < n; i++) {
        TRY(get_index(r, v_num(i), &v));
        if (v.t != V_STR && v.t != V_SYM) return throw_type("proxy ownKeys: a key is not a string or symbol", NULL, NULL);
        JsStr *key = v.t == V_SYM ? v.u.s : interned(v.u.s);
        if (own_prop(given, key)) return throw_type("'ownKeys' on proxy: trap returned duplicate entries", NULL, NULL);
        prop_add(given, key);
        arr_push(out, v);
    }
    int extensible, kept = 0;
    TRY(is_extensible(target, &extensible));
    JsObj *keys = new_array(0);
    TRY(own_keys(target, keys));
    for (int i = 0; i < keys->alen; i++) {
        JsStr *key = keys->arr[i].t == V_SYM ? keys->arr[i].u.s : interned(keys->arr[i].u.s);
        Desc d;
        int found;
        TRY(get_own(target, key, &d, &found));
        int there = own_prop(given, key) != NULL;
        if (!there && ((found && (d.flags & P_LOCKED)) || !extensible)) return proxy_wrong("ownKeys", key);
        kept += there;
    }
    return extensible || kept == given->nprops ? C_NORMAL : proxy_wrong("ownKeys", NULL);
}

static int proxy_proto(JsObj *p, JsObj **out) {
    Value trap, r;
    TRY(proxy_trap(p, "getPrototypeOf", &trap));
    JsObj *target = p->target, *real_proto;
    if (trap.t == V_UNDEF) return get_proto(target, out);
    Value a = v_obj(target);
    TRY(call_function(trap.u.o, v_obj(p->home), &a, 1, &r));
    if (r.t != V_OBJ && r.t != V_NULL) return proxy_wrong("getPrototypeOf", NULL);
    *out = r.t == V_OBJ ? r.u.o : NULL;
    int extensible;
    TRY(is_extensible(target, &extensible));
    if (extensible) return C_NORMAL;
    TRY(get_proto(target, &real_proto));
    return real_proto == *out ? C_NORMAL : proxy_wrong("getPrototypeOf", NULL);
}

static int proxy_set_proto(JsObj *p, JsObj *proto, int *ok) {
    Value trap, r;
    TRY(proxy_trap(p, "setPrototypeOf", &trap));
    JsObj *target = p->target, *real_proto;
    if (trap.t == V_UNDEF) return set_proto(target, proto, ok);
    Value a[2] = {v_obj(target), proto ? v_obj(proto) : v_null()};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 2, &r));
    *ok = to_boolean(r);
    if (!*ok) return C_NORMAL;
    int extensible;
    TRY(is_extensible(target, &extensible));
    if (extensible) return C_NORMAL;
    TRY(get_proto(target, &real_proto));
    return real_proto == proto ? C_NORMAL : proxy_wrong("setPrototypeOf", NULL);
}

static int proxy_extensible(JsObj *p, int *yes) {
    Value trap, r;
    TRY(proxy_trap(p, "isExtensible", &trap));
    JsObj *target = p->target;
    TRY(is_extensible(target, yes));
    if (trap.t == V_UNDEF) return C_NORMAL;
    Value a = v_obj(target);
    TRY(call_function(trap.u.o, v_obj(p->home), &a, 1, &r));
    TRY(is_extensible(target, yes));
    return to_boolean(r) == *yes ? C_NORMAL : proxy_wrong("isExtensible", NULL);
}

static int proxy_fix(JsObj *p, int *ok) {
    Value trap, r;
    TRY(proxy_trap(p, "preventExtensions", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return prevent_extensions(target, ok);
    Value a = v_obj(target);
    TRY(call_function(trap.u.o, v_obj(p->home), &a, 1, &r));
    *ok = to_boolean(r);
    if (!*ok) return C_NORMAL;
    int extensible;
    TRY(is_extensible(target, &extensible));
    return extensible ? proxy_wrong("preventExtensions", NULL) : C_NORMAL;
}

static int proxy_call(JsObj *p, Value this_v, Value *args, int argc, Value *ret) {
    Value trap;
    TRY(proxy_trap(p, "apply", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return call_function(target, this_v, args, argc, ret);
    JsObj *list = new_array(argc);
    for (int i = 0; i < argc; i++) arr_push(list, args[i]);
    Value a[3] = {v_obj(target), this_v, v_obj(list)};
    return call_function(trap.u.o, v_obj(p->home), a, 3, ret);
}

static int proxy_construct(JsObj *p, Value *args, int argc, JsObj *new_target, Value *ret) {
    Value trap;
    TRY(proxy_trap(p, "construct", &trap));
    JsObj *target = p->target;
    if (trap.t == V_UNDEF) return construct(target, args, argc, new_target, ret);
    JsObj *list = new_array(argc);
    for (int i = 0; i < argc; i++) arr_push(list, args[i]);
    Value a[3] = {v_obj(target), v_obj(list), v_obj(new_target)};
    TRY(call_function(trap.u.o, v_obj(p->home), a, 3, ret));
    return ret->t == V_OBJ ? C_NORMAL : throw_type("proxy [[Construct]] must return an object", NULL, NULL);
}
