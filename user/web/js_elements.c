/* web/js_elements.c - custom elements (customElements.define, the
   HTMLElement constructor, connected / disconnected / attributeChanged
   callbacks) and MutationObserver. Part of the browser.

   Changes to the page are noticed where js_dom.c makes them; what scripts
   have to be told is put in a list and done as the built-in function that
   made the change returns (js_eval.c: call_function), as the standard's
   "reactions" are. */

enum { CE_NONE, CE_FAILED, CE_CUSTOM, CE_WAITING /* its upgrade is in the list */ };

typedef struct {
    char name[TAG_MAX];
    JsObj *ctor, *proto;
    Value connected, disconnected, attribute, adopted;
    JsStr **observed;
    int observed_n;
    Node **stack;      /* elements being upgraded: the constructor takes the last */
    int stack_n, stack_cap;
    int next;          /* in its hash bucket (-1: last) */
} CeDef;

static CeDef **ce_defs;
static int ce_count, ce_cap;
static int ce_bucket[256];

static CeDef *ce_find(const char *name) {
    if (!ce_count) return NULL;
    for (int i = ce_bucket[fingerprint('t', name) & 255]; i >= 0; i = ce_defs[i]->next)
        if (!strcmp(ce_defs[i]->name, name)) return ce_defs[i];
    return NULL;
}

static CeDef *ce_by_ctor(JsObj *ctor) {
    if (ctor->fn) return ctor->magic > 0 && ctor->magic <= ce_count && ce_defs[ctor->magic - 1]->ctor == ctor ? ce_defs[ctor->magic - 1] : NULL;
    for (int i = 0; i < ce_count; i++)
        if (ce_defs[i]->ctor == ctor) return ce_defs[i];
    return NULL;
}

/* ---------------------------------------------------------------- the list of reactions */

enum { RE_UPGRADE, RE_CONNECTED, RE_DISCONNECTED, RE_ATTRIBUTE };
typedef struct {
    int kind;
    Node *node;
    JsStr *name;
    Value old, now;
} Reaction;
static Reaction *reactions;
static int reactions_cap;

static void reaction_add(int kind, Node *n, JsStr *name, Value old, Value now) {
    if (!grow((void **)&reactions, &reactions_cap, reactions_n + 1, sizeof(Reaction))) return;
    wrap(n); /* (so it is kept) */
    reactions[reactions_n++] = (Reaction){kind, n, name, old, now};
}

static void report_thrown(void) {
    describe_exception(js_last_error, sizeof(js_last_error));
    js_report(js_last_error);
    js_errors++;
    js_exception = v_undef();
}

static void call_callback(Value fn, Node *n, Value *args, int argc) {
    Value r;
    if (!is_callable(fn)) return;
    if (call_function(fn.u.o, v_obj(wrap(n)), args, argc, &r) == C_THROW && !js_abort) report_thrown();
}

static int ce_observes(const CeDef *d, const JsStr *name) {
    for (int i = 0; i < d->observed_n; i++)
        if (d->observed[i] == name) return 1;
    return 0;
}

static int ce_names(Node *n, JsStr **names, int max);

/* Make an element what its definition says: run the constructor on it. */
static void ce_upgrade(Node *n) {
    CeDef *d = ce_find(n->tag);
    if (!d || n->ce_state == CE_CUSTOM || n->ce_state == CE_FAILED) return;
    n->ce_state = CE_FAILED; /* (until it has worked) */
    if (!grow((void **)&d->stack, &d->stack_cap, d->stack_n + 1, sizeof(Node *))) return;
    int at = d->stack_n;
    d->stack[d->stack_n++] = n;
    Value made;
    int r = construct(d->ctor, NULL, 0, d->ctor, &made);
    d->stack_n = at;
    if (r != C_NORMAL) {
        if (!js_abort) report_thrown();
        return;
    }
    n->ce_state = CE_CUSTOM;
    if (is_callable(d->attribute) && d->observed_n) {
        JsStr *names[64];
        int count = ce_names(n, names, 64);
        for (int i = 0; i < count; i++) {
            if (!ce_observes(d, names[i])) continue;
            Value args[4] = {v_str(names[i]), v_null(), attr_value(n, names[i]->s), v_null()};
            call_callback(d->attribute, n, args, 4);
        }
    }
    if (contains_node(document, n)) call_callback(d->connected, n, NULL, 0);
}

static void run_reactions(void) {
    int from = reactions_base, to = reactions_n;
    Value kept = js_exception; /* (the built-in may have thrown) */
    js_exception = v_undef();
    reactions_base = to;
    for (int i = from; i < to && !js_abort; i++) {
        Reaction re = reactions[i];
        Node *n = re.node;
        if (re.kind == RE_UPGRADE) {
            if (n->ce_state == CE_WAITING) ce_upgrade(n);
            continue;
        }
        CeDef *d = n->ce_state == CE_CUSTOM ? ce_find(n->tag) : NULL;
        if (!d) continue;
        if (re.kind == RE_CONNECTED) call_callback(d->connected, n, NULL, 0);
        else if (re.kind == RE_DISCONNECTED) call_callback(d->disconnected, n, NULL, 0);
        else {
            Value args[4] = {v_str(re.name), re.old, re.now, v_null()};
            call_callback(d->attribute, n, args, 4);
        }
    }
    reactions_n = from;
    reactions_base = from;
    if (!js_abort) js_exception = kept;
}

/* Elements of a tree that a script made in one go (a copy): they become
   what they are defined as. */
static void ce_upgrade_tree(Node *root) {
    if (!ce_count) return;
    for (Node *d = root; d; d = next_in_tree(d, root)) {
        if (d->dashed && d->ce_state == CE_NONE && ce_find(d->tag)) {
            d->ce_state = CE_WAITING;
            reaction_add(RE_UPGRADE, d, NULL, v_undef(), v_undef());
        }
    }
}

/* A tree was put in the page, or is about to be taken out of it. */
static void ce_connected(Node *root) {
    if (!ce_count || !contains_node(document, root)) return;
    for (Node *d = root; d; d = next_in_tree(d, root)) {
        if (!d->dashed) continue;
        if (d->ce_state == CE_CUSTOM) {
            CeDef *def = ce_find(d->tag);
            if (def && def->connected.t == V_OBJ) reaction_add(RE_CONNECTED, d, NULL, v_undef(), v_undef());
        } else if (d->ce_state == CE_NONE && ce_find(d->tag)) {
            d->ce_state = CE_WAITING;
            reaction_add(RE_UPGRADE, d, NULL, v_undef(), v_undef());
        }
    }
}

static void ce_disconnected(Node *root) {
    if (!ce_count || !contains_node(document, root)) return;
    for (Node *d = root; d; d = next_in_tree(d, root)) {
        if (!d->dashed || d->ce_state != CE_CUSTOM) continue;
        CeDef *def = ce_find(d->tag);
        if (def && def->disconnected.t == V_OBJ) reaction_add(RE_DISCONNECTED, d, NULL, v_undef(), v_undef());
    }
}

/* document.createElement of a defined name: runs its constructor. 0: it is
   not defined (or failed): a plain element. -1: the script must stop. */
static int ce_create(const char *name, Value *out) {
    CeDef *d = strchr(name, '-') ? ce_find(name) : NULL;
    if (!d) return 0;
    int r = construct(d->ctor, NULL, 0, d->ctor, out);
    if (r != C_NORMAL) {
        if (js_abort) return -1;
        report_thrown();
        return 0;
    }
    return node_of(*out) != NULL;
}

/* new HTMLElement() and those under it: only as the base of a defined class. */
NATIVE(html_element_ctor) {
    UNUSED;
    CeDef *d = native_new_target ? ce_by_ctor(native_new_target) : NULL;
    if (!d) return throw_type("Illegal constructor", NULL, NULL);
    Node *n;
    if (d->stack_n) {
        n = d->stack[d->stack_n - 1];
        if (!n) return throw_type("This instance is already constructed", NULL, NULL);
        d->stack[d->stack_n - 1] = NULL;
        Value proto;
        TRY(get_value(v_obj(native_new_target), S_prototype, &proto));
        if (proto.t == V_OBJ) wrap(n)->proto = proto.u.o;
    } else {
        n = new_node(NODE_ELEMENT, d->name);
        if (!n) return throw_error(RangeErrorProto, "out of memory");
        n->ce_state = CE_CUSTOM;
        orphan_add(n);
    }
    *ret = v_obj(wrap(n));
    return C_NORMAL;
}

/* ---------------------------------------------------------------- customElements */

/* define(name, constructor) */
NATIVE(ce_define) {
    UNUSED;
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    Value c = ARG(1);
    if (!is_callable(c)) return throw_type("Failed to execute 'define' on 'CustomElementRegistry': parameter 2 is not of type 'Function'", NULL, NULL);
    int ok = name->len < TAG_MAX && strchr(name->s, '-') != NULL && name->s[0] >= 'a' && name->s[0] <= 'z';
    for (int i = 0; i < name->len && ok; i++) ok = !(name->s[i] >= 'A' && name->s[i] <= 'Z') && !is_space(name->s[i]);
    if (!ok) {
        Buf m = {0};
        buf_c(&m, "SyntaxError: Failed to execute 'define' on 'CustomElementRegistry': \"");
        buf_c(&m, name->s);
        buf_c(&m, "\" is not a valid custom element name");
        int r = throw_error(SyntaxErrorProto, m.p);
        free(m.p);
        return r;
    }
    if (ce_find(name->s) || ce_by_ctor(c.u.o)) {
        Buf m = {0};
        buf_c(&m, "NotSupportedError: Failed to execute 'define' on 'CustomElementRegistry': the name \"");
        buf_c(&m, name->s);
        buf_c(&m, "\" (or this constructor) has already been used with this registry");
        int r = throw_error(ErrorProto, m.p);
        free(m.p);
        return r;
    }
    CeDef d;
    memset(&d, 0, sizeof(d));
    strcpy(d.name, name->s);
    d.ctor = c.u.o;
    Value proto, observed = v_undef();
    TRY(get_value(c, S_prototype, &proto));
    if (proto.t != V_OBJ) return throw_type("The custom element constructor's prototype is not an object", NULL, NULL);
    d.proto = proto.u.o;
    d.connected = d.disconnected = d.attribute = d.adopted = v_undef();
    TRY(get_value(proto, intern_c("connectedCallback"), &d.connected));
    TRY(get_value(proto, intern_c("disconnectedCallback"), &d.disconnected));
    TRY(get_value(proto, intern_c("adoptedCallback"), &d.adopted));
    TRY(get_value(proto, intern_c("attributeChangedCallback"), &d.attribute));
    if (d.attribute.t != V_UNDEF) {
        TRY(get_value(c, intern_c("observedAttributes"), &observed));
        if (observed.t == V_OBJ) {
            JsObj *list;
            TRY(iterate_to_array(observed, &list));
            d.observed = malloc(sizeof(JsStr *) * (size_t)(list->alen + 1));
            for (int i = 0; d.observed && i < list->alen; i++) {
                JsStr *s;
                TRY(to_string(list->arr[i], &s));
                d.observed[d.observed_n++] = interned(s);
            }
        }
    }
    CeDef *kept = malloc(sizeof(CeDef));
    if (!kept || !grow((void **)&ce_defs, &ce_cap, ce_count + 1, sizeof(CeDef *))) return throw_error(RangeErrorProto, "out of memory");
    if (!ce_count) memset(ce_bucket, 255, sizeof(ce_bucket));
    *kept = d;
    int *bucket = &ce_bucket[fingerprint('t', d.name) & 255];
    kept->next = *bucket;
    *bucket = ce_count;
    ce_defs[ce_count++] = kept;
    if (d.ctor->fn) d.ctor->magic = ce_count;
    /* what is in the page already */
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->dashed && n->ce_state == CE_NONE && !strcmp(n->tag, d.name)) {
            n->ce_state = CE_WAITING;
            reaction_add(RE_UPGRADE, n, NULL, v_undef(), v_undef());
        }
    }
    *ret = v_undef();
    return C_NORMAL;
}

/* customElements.get(name) (magic 0), getName(constructor) (1), upgrade(node) (2) */
NATIVE(ce_lookup) {
    UNUSED;
    int mode = self->magic & 0xFFFF;
    *ret = v_undef();
    if (mode == 1) {
        CeDef *d = ARG(0).t == V_OBJ ? ce_by_ctor(ARG(0).u.o) : NULL;
        *ret = d ? v_str(str_c(d->name)) : v_null();
        return C_NORMAL;
    }
    if (mode == 2) {
        if (node_of(ARG(0))) ce_upgrade_tree(node_of(ARG(0)));
        return C_NORMAL;
    }
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    CeDef *d = ce_find(name->s);
    if (d) *ret = v_obj(d->ctor);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- MutationObserver */

enum { MO_CHILDREN = 1, MO_ATTRIBUTES = 2, MO_TEXT = 4, MO_SUBTREE = 8, MO_OLD_ATTRIBUTE = 16, MO_OLD_TEXT = 32 };
typedef struct {
    JsObj *observer; /* arr: its records; target: the callback; magic: 1 if waiting to be told */
    Node *node;
    int flags;
    JsObj *filter;   /* attribute names, or NULL: all */
} Watch;
static Watch *watches;
static int watch_n, watch_cap;
static int watch_flags; /* what any of them asks for */
static JsObj *observers_waiting;
static JsObj *MutationObserverProto, *MutationRecordProto;

static void watch_flags_update(void) {
    watch_flags = 0;
    for (int i = 0; i < watch_n; i++) watch_flags |= watches[i].flags;
}

NATIVE(mutation_observer_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Failed to construct 'MutationObserver': Please use the 'new' operator", NULL, NULL);
    if (!is_callable(ARG(0))) return throw_type("Failed to construct 'MutationObserver': parameter 1 is not of type 'Function'", NULL, NULL);
    JsObj *o = this_v.u.o;
    o->target = ARG(0).u.o;
    JsObj *records = new_array(0);
    prop_set_raw(o, intern_c("__records"), v_obj(records), P_HIDDEN);
    *ret = this_v;
    return C_NORMAL;
}

static JsObj *observer_records(JsObj *o) {
    Prop *p = own_prop(o, intern_c("__records"));
    return p && p->v.t == V_OBJ ? p->v.u.o : NULL;
}

static int truthy_option(Value opts, const char *name, int *present, int *out) {
    Value v;
    TRY(get_value(opts, intern_c(name), &v));
    *present = v.t != V_UNDEF;
    *out = to_boolean(v);
    return C_NORMAL;
}

/* magic: 0 observe, 1 disconnect, 2 takeRecords */
NATIVE(mutation_observer_method) {
    UNUSED;
    JsObj *records = this_v.t == V_OBJ ? observer_records(this_v.u.o) : NULL;
    if (!records) return throw_type("Illegal invocation", NULL, NULL);
    JsObj *o = this_v.u.o;
    int mode = self->magic & 0xFFFF;
    *ret = v_undef();
    if (mode == 0) {
        Node *n = node_of(ARG(0));
        Value opts = ARG(1);
        if (!n) return throw_type("Failed to execute 'observe' on 'MutationObserver': parameter 1 is not of type 'Node'", NULL, NULL);
        if (opts.t != V_OBJ) return throw_type("Failed to execute 'observe' on 'MutationObserver': The options object must set at least one of 'attributes', 'characterData', or 'childList' to true", NULL, NULL);
        static const struct { const char *name; int flag; } names[] = {
            {"childList", MO_CHILDREN}, {"attributes", MO_ATTRIBUTES}, {"characterData", MO_TEXT}, {"subtree", MO_SUBTREE},
            {"attributeOldValue", MO_OLD_ATTRIBUTE}, {"characterDataOldValue", MO_OLD_TEXT}};
        int flags = 0, attributes_given = 0, text_given = 0;
        for (int i = 0; i < 6; i++) {
            int present, on;
            TRY(truthy_option(opts, names[i].name, &present, &on));
            if (on) flags |= names[i].flag;
            if (i == 1) attributes_given = present;
            if (i == 2) text_given = present;
        }
        Value filter;
        TRY(get_value(opts, intern_c("attributeFilter"), &filter));
        JsObj *list = NULL;
        if (filter.t == V_OBJ) {
            TRY(iterate_to_array(filter, &list));
            for (int i = 0; i < list->alen; i++) {
                JsStr *s;
                TRY(to_string(list->arr[i], &s));
                list->arr[i] = v_str(interned(s));
            }
        }
        if (!attributes_given && (list || (flags & MO_OLD_ATTRIBUTE))) flags |= MO_ATTRIBUTES;
        if (!text_given && (flags & MO_OLD_TEXT)) flags |= MO_TEXT;
        if (!(flags & (MO_CHILDREN | MO_ATTRIBUTES | MO_TEXT))) return throw_type("Failed to execute 'observe' on 'MutationObserver': The options object must set at least one of 'attributes', 'characterData', or 'childList' to true", NULL, NULL);
        int at = 0;
        while (at < watch_n && !(watches[at].observer == o && watches[at].node == n)) at++;
        if (at == watch_n) {
            if (!grow((void **)&watches, &watch_cap, watch_n + 1, sizeof(Watch))) return throw_error(RangeErrorProto, "out of memory");
            watch_n++;
        }
        wrap(n);
        watches[at] = (Watch){o, n, flags, list};
        watch_flags_update();
    } else {
        if (mode == 1) {
            int k = 0;
            for (int i = 0; i < watch_n; i++)
                if (watches[i].observer != o) watches[k++] = watches[i];
            watch_n = k;
            watch_flags_update();
        } else {
            JsObj *out = new_array(records->alen);
            for (int i = 0; i < records->alen; i++) arr_push(out, records->arr[i]);
            *ret = v_obj(out);
        }
        records->alen = 0;
    }
    return C_NORMAL;
}

/* A change of `kind` at n: a record for each observer that asked. */
static void mutation(Node *n, int kind, Node *added, Node *removed, Node *prev, Node *next, JsStr *name, Value old) {
    JsObj *record[2] = {NULL, NULL}; /* without and with the old value */
    for (int i = 0; i < watch_n; i++) {
        Watch *w = &watches[i];
        if (!(w->flags & kind) || !(w->node == n || ((w->flags & MO_SUBTREE) && contains_node(w->node, n)))) continue;
        if (kind == MO_ATTRIBUTES && w->filter) {
            int in = 0;
            for (int k = 0; k < w->filter->alen && !in; k++) in = w->filter->arr[k].u.s == name;
            if (!in) continue;
        }
        JsObj *records = observer_records(w->observer);
        if (!records) continue;
        int twice = 0; /* (an observer watching both a node and one above it gets one record) */
        for (int k = 0; k < 2 && records->alen && !twice; k++) twice = record[k] && records->arr[records->alen - 1].u.o == record[k];
        if (twice) continue;
        int with_old = kind == MO_ATTRIBUTES ? (w->flags & MO_OLD_ATTRIBUTE) != 0 : kind == MO_TEXT ? (w->flags & MO_OLD_TEXT) != 0 : 0;
        JsObj *r = record[with_old];
        if (!r) {
            r = record[with_old] = obj_new_raw(CL_OBJECT, MutationRecordProto);
            prop_set_raw(r, intern_c("type"), v_str(intern_c(kind == MO_CHILDREN ? "childList" : kind == MO_ATTRIBUTES ? "attributes" : "characterData")), 0);
            prop_set_raw(r, intern_c("target"), v_obj(wrap(n)), 0);
            JsObj *a = new_array(1), *d = new_array(1);
            if (added) arr_push(a, v_obj(wrap(added)));
            if (removed) arr_push(d, v_obj(wrap(removed)));
            prop_set_raw(r, intern_c("addedNodes"), v_obj(a), 0);
            prop_set_raw(r, intern_c("removedNodes"), v_obj(d), 0);
            prop_set_raw(r, intern_c("previousSibling"), wrap_v(prev), 0);
            prop_set_raw(r, intern_c("nextSibling"), wrap_v(next), 0);
            prop_set_raw(r, intern_c("attributeName"), name ? v_str(name) : v_null(), 0);
            prop_set_raw(r, intern_c("attributeNamespace"), v_null(), 0);
            prop_set_raw(r, intern_c("oldValue"), with_old ? old : v_null(), 0);
        }
        arr_push(records, v_obj(r));
        if (!w->observer->magic) {
            w->observer->magic = 1;
            if (!observers_waiting) observers_waiting = new_array(0);
            if (!observers_waiting->alen) queue_job(5, v_undef(), v_undef(), v_undef());
            arr_push(observers_waiting, v_obj(w->observer));
        }
    }
}

/* (a microtask) Give the observers their records. */
static void mutation_deliver(void) {
    JsObj *list = observers_waiting;
    observers_waiting = NULL;
    for (int i = 0; list && i < list->alen; i++) {
        JsObj *o = list->arr[i].u.o;
        o->magic = 0;
        JsObj *records = observer_records(o);
        if (!records || !records->alen || !o->target) continue;
        JsObj *out = new_array(records->alen);
        for (int k = 0; k < records->alen; k++) arr_push(out, records->arr[k]);
        records->alen = 0;
        Value args[2] = {v_obj(out), v_obj(o)};
        js_call_toplevel(v_obj(o->target), v_obj(o), args, 2, NULL);
    }
}

/* ---------------------------------------------------------------- changes, as js_dom.c makes them */

/* Put c under parent before `before`. */
static void attach_node(Node *parent, Node *c, Node *before) {
    insert_before(parent, c, before);
    dom_dirty = 1;
    if (watch_flags & MO_CHILDREN) mutation(parent, MO_CHILDREN, c, NULL, c->prev, c->next, NULL, v_undef());
    ce_connected(c);
}

/* Take c out of where it is. */
static void detach_node(Node *c) {
    Node *parent = c->parent;
    if (!parent) return;
    ce_disconnected(c);
    if (watch_flags & MO_CHILDREN) mutation(parent, MO_CHILDREN, NULL, c, c->prev, c->next, NULL, v_undef());
    remove_child(c);
    dom_dirty = 1;
}

static int attribute_watched(Node *n) { return (watch_flags & MO_ATTRIBUTES) || (n->ce_state == CE_CUSTOM && n->dashed); }

static void attribute_changed(Node *n, const char *name, Value old) {
    JsStr *key = intern_c(name);
    if (watch_flags & MO_ATTRIBUTES) mutation(n, MO_ATTRIBUTES, NULL, NULL, NULL, NULL, key, old);
    if (n->ce_state == CE_CUSTOM && n->dashed) {
        CeDef *d = ce_find(n->tag);
        if (d && d->attribute.t == V_OBJ && ce_observes(d, key)) reaction_add(RE_ATTRIBUTE, n, key, old, attr_value(n, name));
    }
}

static void text_changed(Node *n, Value old) {
    if (watch_flags & MO_TEXT) mutation(n, MO_TEXT, NULL, NULL, NULL, NULL, NULL, old);
}

/* ---------------------------------------------------------------- the page's life */

static void elements_mark(void) {
    for (int i = 0; i < ce_count; i++) {
        CeDef *d = ce_defs[i];
        gc_push(&d->ctor->gc);
        gc_push(&d->proto->gc);
        gc_value(d->connected);
        gc_value(d->disconnected);
        gc_value(d->attribute);
        gc_value(d->adopted);
    }
    for (int i = 0; i < reactions_n; i++) {
        if (reactions[i].node->js) gc_push(&((JsObj *)reactions[i].node->js)->gc);
        gc_value(reactions[i].old);
        gc_value(reactions[i].now);
    }
    if (observers_waiting) gc_push(&observers_waiting->gc);
    if (MutationObserverProto) gc_push(&MutationObserverProto->gc);
    if (MutationRecordProto) gc_push(&MutationRecordProto->gc);
    gc_value(ctor_this);
}

/* Observers live as long as a node they watch: called with everything else
   marked; returns 1 if it marked more. */
static int watches_mark(void) {
    int more = 0;
    for (int i = 0; i < watch_n; i++) {
        Watch *w = &watches[i];
        JsObj *js = w->node->js;
        if (!js || !(js->gc.mark || js->gc.perm)) continue;
        if (!w->observer->gc.mark) {
            gc_push(&w->observer->gc);
            more = 1;
        }
        if (w->filter && !w->filter->gc.mark) {
            gc_push(&w->filter->gc);
            more = 1;
        }
    }
    return more;
}

static void watches_sweep(void) {
    int k = 0;
    for (int i = 0; i < watch_n; i++) {
        JsObj *js = watches[i].node->js;
        if (js && (js->gc.mark || js->gc.perm)) watches[k++] = watches[i];
    }
    if (k != watch_n) {
        watch_n = k;
        watch_flags_update();
    }
}

static void elements_end(void) {
    for (int i = 0; i < ce_count; i++) {
        free(ce_defs[i]->observed);
        free(ce_defs[i]->stack);
        free(ce_defs[i]);
    }
    ce_count = 0;
    reactions_n = reactions_base = 0;
    watch_n = watch_flags = 0;
    observers_waiting = NULL;
    MutationObserverProto = MutationRecordProto = NULL;
    ctor_this = v_undef();
}

static void elements_start(JsObj *w) {
    JsObj *RegistryProto = new_object();
    dom_interface("CustomElementRegistry", RegistryProto);
    JsObj *ce = obj_new_raw(CL_OBJECT, RegistryProto);
    define_hidden(w, "customElements", v_obj(ce));
    define_method(RegistryProto, "define", ce_define, 2, 0);
    define_method(RegistryProto, "get", ce_lookup, 1, 0);
    define_method(RegistryProto, "getName", ce_lookup, 1, 1);
    define_method(RegistryProto, "upgrade", ce_lookup, 1, 2);
    MutationObserverProto = new_object();
    MutationRecordProto = new_object();
    make_ctor("MutationObserver", mutation_observer_ctor, 1, 0, MutationObserverProto);
    define_hidden(w, "WebKitMutationObserver", own_prop(w, intern_c("MutationObserver"))->v);
    dom_interface("MutationRecord", MutationRecordProto);
    define_method(MutationObserverProto, "observe", mutation_observer_method, 1, 0);
    define_method(MutationObserverProto, "disconnect", mutation_observer_method, 0, 1);
    define_method(MutationObserverProto, "takeRecords", mutation_observer_method, 0, 2);
}
