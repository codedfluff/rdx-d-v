/* web/js_dom.c - the page as JavaScript sees it: window, document,
   elements, events, timers, fetch; and the garbage collector's roots.
   Part of the browser. */

static void relayout(void);
static int pictures_behind(void); /* (browser.c) */

#define PAGE_VIEW_W VIEW_W /* the page's part of the browser window (or a frame) */
#define PAGE_VIEW_H VIEW_H

static int dom_dirty;              /* scripts changed the page: lay it out again */
static char *js_navigate;          /* a script asked to go to this address */
static char js_alert[200];         /* a message from alert() for the status bar */
static int js_scroll_to = -1;      /* a script asked to scroll here */
static int page_scroll_y;          /* the browser's scroll position, for scripts */
static int script_laid_out; /* a script had the changed page laid out: it is not drawn yet */
static int page_scrolled, elements_scrolled; /* scroll events are due */
static void ensure_layout(void);
static void page_scroll_to(int y);
static int scroll_element(Node *n, int x, int y);
static int js_enabled = 1;
static int js_errors;              /* how many errors this page's scripts had */
static Node *current_script;       /* the <script> running (document.write, currentScript) */
static int page_loaded;            /* the load event has fired */
static int dom_interactive;        /* the page's own scripts have run (DOMContentLoaded) */

static JsObj *DocumentProto, *StyleProto, *ClassListProto, *DatasetProto, *StorageProto;
static JsObj *local_storage, *session_storage;
static JsObj *local_changed;      /* a map: the keys changed since it was written (storage.c) */
static int local_dirty, local_cleared;
static size_t storage_bytes[2];   /* in local, session storage */
#define STORAGE_MOST ((size_t)5 << 20)
static void storage_fill(void);
static int throw_dom(const char *name, const char *msg);
static void storage_save(int now);
static void storage_changed(JsObj *st, Value key);

/* Nodes taken out of the page (or made by scripts and not yet put in):
   kept until the page goes, since scripts may still hold them. */
static Node **orphans;
static int orphan_count, orphan_cap;

/* (js_elements.c: told about changes, for custom elements and MutationObserver) */
static void attach_node(Node *parent, Node *c, Node *before);
static void detach_node(Node *c);
static int attribute_watched(Node *n);
static void attribute_changed(Node *n, const char *name, Value old);
static void text_changed(Node *n, Value old);
static void ce_upgrade_tree(Node *root);
static void elements_mark(void);
static int watches_mark(void);
static void watches_sweep(void);
static void elements_start(JsObj *w);
static void elements_end(void);
static int ce_create(const char *name, Value *out);
static int contains_node(Node *outer, Node *inner);

static void orphan_add(Node *n) {
    if (n->orphan) return;
    n->orphan = 1;
    if (grow((void **)&orphans, &orphan_cap, orphan_count + 1, sizeof(Node *))) orphans[orphan_count++] = n;
}

/* Names of DOM properties, compared by pointer. */
#define DOM_NAMES(X)                                                                                                    \
    X(nodeType) X(nodeName) X(tagName) X(localName) X(id) X(className) X(classList) X(style) X(dataset) X(textContent) \
    X(innerText) X(innerHTML) X(outerHTML) X(value) X(checked) X(disabled) X(selectedIndex) X(options) X(type)         \
    X(href) X(src) X(title) X(hidden) X(parentNode) X(parentElement) X(childNodes) X(children) X(firstChild)          \
    X(lastChild) X(firstElementChild) X(lastElementChild) X(nextSibling) X(previousSibling) X(nextElementSibling)      \
    X(previousElementSibling) X(childElementCount) X(ownerDocument) X(isConnected) X(nodeValue) X(data)               \
    X(offsetWidth) X(offsetHeight) X(offsetTop) X(offsetLeft) X(offsetParent) X(clientWidth) X(clientHeight)          \
    X(scrollWidth) X(scrollHeight) X(scrollTop) X(scrollLeft) X(form) X(elements) X(body) X(head) X(documentElement)  \
    X(readyState) X(location) X(cookie) X(URL) X(documentURI) X(domain) X(referrer) X(forms) X(images) X(links)       \
    X(scripts) X(activeElement) X(defaultView) X(visibilityState) X(characterSet) X(currentScript) X(cssText)         \
    X(htmlFor) X(name) X(alt) X(placeholder) X(rel) X(target) X(action) X(method) X(lang) X(dir) X(role) X(tabIndex)   \
    X(width) X(height) X(content) X(selected) X(text) X(label) X(colSpan) X(rowSpan) X(naturalWidth)                  \
    X(naturalHeight) X(complete) X(defaultValue) X(defaultChecked) X(readOnly) X(required) X(multiple) X(maxLength)   \
    X(baseURI) X(namespaceURI) X(prefix) X(outerText) X(wholeText) X(clientTop) X(clientLeft) X(charset) X(inputEncoding) X(webkitHidden) X(webkitVisibilityState) X(htmlContent) X(compatMode) X(contentType) X(fullscreenElement) X(hasFocus) X(attributes) \
    X(protocol) X(host) X(hostname) X(port) X(pathname) X(search) X(hash) X(origin) X(contentWindow) X(contentDocument)

#define DECLARE_NAME(n) static JsStr *K_##n;
DOM_NAMES(DECLARE_NAME)
static JsStr *K_NodeList, *K_HTMLCollection;
static JsStr *K_listeners, *E_stop, *E_stop_now, *E_prevented, *E_target, *E_currentTarget, *E_bubbles, *E_path,
    *E_cancelable, *E_type, *E_phase, *E_time, *E_composed, *E_passive, *K_length, *K_error, *K_status, *K_responseText, *K_readyState, *K_onload, *K_onerror,
    *K_onreadystatechange, *K_response, *K_statusText, *K_responseURL;

static void init_dom_names(void) {
#define INIT_NAME(n) K_##n = intern_c(#n);
    DOM_NAMES(INIT_NAME)
    K_NodeList = intern_c("NodeList");
    K_HTMLCollection = intern_c("HTMLCollection");
    K_listeners = intern_c("__listeners");
    E_stop = intern_c("__stop");
    E_stop_now = intern_c("__stopNow");
    E_prevented = intern_c("__prevented");
    E_target = intern_c("__target");
    E_currentTarget = intern_c("__currentTarget");
    E_bubbles = intern_c("__bubbles");
    E_cancelable = intern_c("__cancelable");
    E_composed = intern_c("__composed");
    E_passive = intern_c("__passive");
    E_path = intern_c("__path");
    E_type = intern_c("__type");
    E_phase = intern_c("__phase");
    E_time = intern_c("__time");
    K_length = intern_c("length");
    K_status = intern_c("status");
    K_responseText = intern_c("responseText");
    K_readyState = intern_c("readyState");
    K_onload = intern_c("onload");
    K_error = intern_c("error");
    K_onerror = intern_c("onerror");
    K_onreadystatechange = intern_c("onreadystatechange");
    K_response = intern_c("response");
    K_statusText = intern_c("statusText");
    K_responseURL = intern_c("responseURL");
}

static int html_element_ctor(JsObj *self, Value this_v, Value *args, int argc, Value *ret);
static int ce_names(Node *n, JsStr **names, int max);

/* ---------------------------------------------------------------- wrappers */

/* The DOM's interfaces: each has its own prototype, under one another as
   in browsers (HTMLInputElement.prototype -> HTMLElement.prototype ->
   Element.prototype -> Node.prototype, where the methods all are), so
   instanceof tells them apart. */
static const char *const IFACE_TAGS[][2] = {
    {"div", "HTMLDivElement"}, {"span", "HTMLSpanElement"}, {"a", "HTMLAnchorElement"}, {"img", "HTMLImageElement"},
    {"input", "HTMLInputElement"}, {"button", "HTMLButtonElement"}, {"form", "HTMLFormElement"}, {"select", "HTMLSelectElement"},
    {"option", "HTMLOptionElement"}, {"textarea", "HTMLTextAreaElement"}, {"script", "HTMLScriptElement"},
    {"canvas", "HTMLCanvasElement"}, {"iframe", "HTMLIFrameElement"}, {"video", "HTMLVideoElement"}, {"audio", "HTMLAudioElement"},
    {"p", "HTMLParagraphElement"}, {"ul", "HTMLUListElement"}, {"ol", "HTMLOListElement"}, {"li", "HTMLLIElement"},
    {"body", "HTMLBodyElement"}, {"head", "HTMLHeadElement"}, {"html", "HTMLHtmlElement"}, {"link", "HTMLLinkElement"},
    {"style", "HTMLStyleElement"}, {"meta", "HTMLMetaElement"}, {"title", "HTMLTitleElement"}, {"label", "HTMLLabelElement"},
    {"table", "HTMLTableElement"}, {"tr", "HTMLTableRowElement"}, {"td", "HTMLTableCellElement"}, {"th", "HTMLTableCellElement"},
    {"br", "HTMLBRElement"}, {"hr", "HTMLHRElement"}, {"h1", "HTMLHeadingElement"}, {"h2", "HTMLHeadingElement"},
    {"h3", "HTMLHeadingElement"}, {"h4", "HTMLHeadingElement"}, {"h5", "HTMLHeadingElement"}, {"h6", "HTMLHeadingElement"},
    {"template", "HTMLTemplateElement"}, {"pre", "HTMLPreElement"}, {"source", "HTMLSourceElement"}, {"nav", "HTMLElement"},
    {"slot", "HTMLSlotElement"}, {"dialog", "HTMLDialogElement"}, {"progress", "HTMLProgressElement"}, {"object", "HTMLObjectElement"},
    {"embed", "HTMLEmbedElement"}, {"picture", "HTMLPictureElement"}, {"fieldset", "HTMLFieldSetElement"}, {"legend", "HTMLLegendElement"},
    {"area", "HTMLAreaElement"}, {"base", "HTMLBaseElement"}, {"optgroup", "HTMLOptGroupElement"}, {"meter", "HTMLMeterElement"},
    {"output", "HTMLOutputElement"}, {"track", "HTMLTrackElement"}, {"map", "HTMLMapElement"}, {"param", "HTMLParamElement"},
    {"data", "HTMLDataElement"}, {"time", "HTMLTimeElement"}, {"col", "HTMLTableColElement"}, {"colgroup", "HTMLTableColElement"},
    {"thead", "HTMLTableSectionElement"}, {"tbody", "HTMLTableSectionElement"}, {"tfoot", "HTMLTableSectionElement"},
    {"caption", "HTMLTableCaptionElement"}, {"details", "HTMLDetailsElement"}, {"menu", "HTMLMenuElement"}, {"dl", "HTMLDListElement"},
    {"ins", "HTMLModElement"}, {"del", "HTMLModElement"}, {"q", "HTMLQuoteElement"}, {"blockquote", "HTMLQuoteElement"},
    {"noscript", "HTMLElement"}};
#define IFACE_COUNT ((int)(sizeof(IFACE_TAGS) / sizeof(IFACE_TAGS[0])))
static JsObj *ElementProto, *HTMLElementProto, *SVGElementProto, *CharacterDataProto, *TextProto, *CommentProto, *FragmentProto,
    *ShadowRootProto, *EventTargetProto, *tag_protos[IFACE_COUNT];

/* A document made by a script (createHTMLDocument, DOMParser): a tree of
   its own that is never shown. */
static int other_document(const Node *n) { return n != document && n->type == NODE_ELEMENT && !strcmp(n->tag, "#document"); }

static JsObj *proto_for_node(Node *n) {
    if (n == document || other_document(n)) return DocumentProto;
    if (!ElementProto) return NodeProto;
    if (n->type == NODE_TEXT) return TextProto;
    if (n->type == NODE_COMMENT) return CommentProto;
    if (n->dashed) return HTMLElementProto;
    if (!strcmp(n->tag, "#shadow-root")) return ShadowRootProto;
    if (n->tag[0] == '#') return FragmentProto;
    for (Node *a = n; a; a = a->parent)
        if (a->type == NODE_ELEMENT && is(a->tag, "svg")) return SVGElementProto;
    for (int i = 0; i < IFACE_COUNT; i++)
        if (is(n->tag, IFACE_TAGS[i][0])) return tag_protos[i];
    return HTMLElementProto;
}

static JsObj *wrap(Node *n) {
    if (!n) return NULL;
    if (n->js) return n->js;
    JsObj *o = obj_new_raw(CL_NODE, proto_for_node(n));
    o->node = n;
    n->js = o;
    return o;
}

static Value wrap_v(Node *n) { return n ? v_obj(wrap(n)) : v_null(); }

static Node *node_of(Value v) { return v.t == V_OBJ && v.u.o->cls == CL_NODE ? v.u.o->node : NULL; }

/* Text from a script to text in the page: UTF-8 becomes what the font can show. */
static char *page_text(const char *s, int len, int *out_len) {
    char *out = malloc((size_t)len * 3 + 8); /* (a byte that is no character becomes three) */
    if (!out) {
        *out_len = 0;
        return NULL;
    }
    int k = 0;
    for (int i = 0; i < len;) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            out[k++] = (char)c;
            i++;
            continue;
        }
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        unsigned code = c & (0x3F >> n);
        int j = 1;
        for (; j <= n && i + j < len; j++) code = code << 6 | ((unsigned char)s[i + j] & 0x3F);
        i += j;
        char buf[8];
        int m = utf8_for(n ? code : 0xFFFD, buf); /* (kept as UTF-8) */
        for (int q = 0; q < m; q++) out[k++] = buf[q];
    }
    out[k] = 0;
    *out_len = k;
    return out;
}

static Node *text_node(const char *s, int len) {
    int n;
    char *t = page_text(s, len, &n);
    Node *node = new_node(NODE_TEXT, NULL);
    if (!node) {
        free(t);
        return NULL;
    }
    node->text = t ? t : copy_of("", 0);
    node->text_len = t ? n : 0;
    return node;
}

static int subtree_has_wrapper(Node *n) {
    for (Node *d = n; d; d = next_in_tree(d, n)) {
        if (d->js || d->orphan || (d->content && subtree_has_wrapper(d->content))) return 1;
    }
    return 0;
}

/* Something changed at n: the page is laid out again, if n is in it. */
static void page_touched(const Node *n) {
    while (n && n->parent) n = n->parent;
    if (n == document) dom_dirty = 1;
}

static unsigned dom_epoch; /* changes whenever nodes may have been freed */

/* What is taken out of the page while a script runs is freed when the page
   is laid out next: until then what is on the screen may still be drawn from
   it (see window_alive). */
static Node **buried;
static int buried_n, buried_cap;
static size_t buried_bytes; /* (their texts: a script may put a long one in its place again and again) */
#define BURIED_MOST ((size_t)4 << 20)
static int page_paintable; /* what was laid out last can still be drawn */

static void buried_free(void) {
    for (int i = 0; i < buried_n; i++) free_tree(buried[i]);
    buried_n = 0, buried_bytes = 0;
}

static void tree_bury(Node *n, int seen) {
    if (!seen) { free_tree(n); return; }
    for (Node *d = n; d; d = next_in_tree(d, n)) if (d->type == NODE_TEXT) buried_bytes += (size_t)d->text_len;
    if (js_run_depth > 0 && page_paintable && buried_n < 20000 && buried_bytes < BURIED_MOST && grow((void **)&buried, &buried_cap, buried_n + 1, sizeof(Node *))) {
        buried[buried_n++] = n;
        return;
    }
    if (js_run_depth > 0) page_paintable = 0, buried_free();
    free_tree(n);
}

/* Take a node out of the page for good. */
static void drop_node(Node *n) {
    int seen = !(n->type == NODE_TEXT && n->parent && (is(n->parent->tag, "style") || is(n->parent->tag, "script")));
    dom_epoch++;
    detach_node(n); /* (which marks the page changed) */
    for (Node *d = n; d; d = next_in_tree(d, n)) {
        if (d == focused_node) focused_node = NULL;
        if (d == current_script) current_script = NULL;
    }
    if (subtree_has_wrapper(n)) orphan_add(n);
    else tree_bury(n, seen);
}

static void remove_all_children(Node *n) {
    while (n->first) drop_node(n->first);
}

static void text_of(Node *n, Buf *b, int inner_text) {
    if (n->type == NODE_TEXT) {
        buf_add(b, n->text, n->text_len);
        return;
    }
    if (n->type != NODE_ELEMENT) return;
    if (inner_text && (is(n->tag, "script") || is(n->tag, "style") || is(n->tag, "noscript") || n->style.display == D_NONE)) return;
    if (inner_text && is(n->tag, "br")) buf_ch(b, '\n');
    for (Node *c = n->first; c; c = c->next) text_of(c, b, inner_text);
    if (inner_text && n->style.display != D_INLINE && n->style.display != D_NONE && b->len && b->p[b->len - 1] != '\n' && n->next)
        buf_ch(b, '\n');
}

static int is_void_tag(const char *t) {
    static const char *voids[] = {"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "source", "track", "wbr", NULL};
    return in_list(t, voids);
}

static void serialize(Node *n, Buf *b, int raw) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == NODE_TEXT) {
            if (raw) {
                buf_add(b, c->text, c->text_len);
                continue;
            }
            for (int i = 0; i < c->text_len; i++) {
                char ch = c->text[i];
                if (ch == '<') buf_c(b, "&lt;");
                else if (ch == '>') buf_c(b, "&gt;");
                else if (ch == '&') buf_c(b, "&amp;");
                else buf_ch(b, ch);
            }
            continue;
        }
        if (c->type == NODE_COMMENT) {
            buf_c(b, "<!--");
            buf_add(b, c->text, c->text_len);
            buf_c(b, "-->");
            continue;
        }
        buf_ch(b, '<');
        buf_c(b, c->tag);
        AttrSpan at;
        for (int i = 0, len = c->attrs ? (int)strlen(c->attrs) : 0; next_attribute(c->attrs, len, i, &at); i = at.end) {
            buf_ch(b, ' ');
            buf_add(b, c->attrs + at.name, at.name_len);
            buf_c(b, "=\"");
            for (int k = 0; k < at.value_len; k++) { /* (its &entities; are still as written) */
                if (c->attrs[at.value + k] == '"') buf_c(b, "&quot;");
                else buf_ch(b, c->attrs[at.value + k]);
            }
            buf_ch(b, '"');
        }
        buf_ch(b, '>');
        if (is_void_tag(c->tag)) continue;
        serialize(c->content ? c->content : c, b, is(c->tag, "script") || is(c->tag, "style"));
        buf_c(b, "</");
        buf_c(b, c->tag);
        buf_ch(b, '>');
    }
}

/* Parse an HTML fragment into the children of a new container node. */
static Node *parse_fragment(const char *html, int len) {
    Node *saved_doc = document, *saved_html = html_element, *saved_head = head_element, *saved_body = body_element;
    int plen;
    char *text = page_text(html, len, &plen);
    parsing_fragment = 1;
    parse_html(text ? text : "", text ? plen : 0);
    parsing_fragment = 0;
    free(text);
    Node *frag = new_node(NODE_ELEMENT, "#fragment");
    Node *temp_doc = document;
    for (Node *c = body_element->first; c;) {
        Node *next = c->next;
        remove_child(c);
        append_child(frag, c);
        c = next;
    }
    document = saved_doc;
    html_element = saved_html;
    head_element = saved_head;
    body_element = saved_body;
    free_tree(temp_doc);
    return frag;
}

static void run_inserted_scripts(Node *root);

/* Insert the children of a fragment before `before` (NULL: at the end). */
static void insert_fragment(Node *parent, Node *frag, Node *before) {
    while (frag->first) {
        Node *c = frag->first;
        remove_child(c);
        attach_node(parent, c, before);
    }
    free_tree(frag);
}

static void set_text_children(Node *n, const char *s, int len) {
    remove_all_children(n);
    if (len) {
        Node *t = text_node(s, len);
        if (t) attach_node(n, t, NULL);
    }
}

static Value attr_value(Node *n, const char *name);

static void remove_attribute(Node *n, const char *name) {
    if (!n->attrs || !has_attr(n, name)) return;
    int watched = attribute_watched(n);
    Value old = watched ? attr_value(n, name) : v_undef();
    style_attr_changed(n, name, NULL);
    cut_attribute(n->attrs, name, 0);
    n->keys_ok = 0;
    page_touched(n);
    if (watched) attribute_changed(n, name, old);
}

static void image_wanted(Node *n); /* (net.c) */
static void media_wanted(Node *n); /* (video.c) */
static int page_loaded;

/* Does it have this value already? (Pages set the same ones over and over.) */
static int same_attribute(const Node *n, const char *name, const char *value) {
    static char old[4096];
    if (!n->attrs || !attr(n, name, old, sizeof(old)) || strlen(old) >= sizeof(old) - 8) return 0;
    return !strcmp(old, value);
}

static void canvas_resized(Node *n);
static void set_attribute(Node *n, const char *name, const char *value) {
    int len;
    int watched = attribute_watched(n);
    Value old = watched ? attr_value(n, name) : v_undef();
    char *v = page_text(value, (int)strlen(value), &len);
    int same = same_attribute(n, name, v ? v : "");
    if (!same) set_attr(n, name, v ? v : "");
    free(v);
    if (is(name, "href") && !same && is(n->tag, "link")) n->img_state = 0; /* (its sheet: link_look) */
    if ((is(name, "src") || is(name, "srcset")) && is(n->tag, "img")) {
        if (n->img) {
            scaled_forget((image *)n->img);
            image_free((image *)n->img);
            free(n->img);
            n->img = NULL;
        }
        n->img_state = 0;
        n->img_event = 0;
        char lazy[8];
        int in_page = contains_node(document, n);
        /* (one in the page whose layout matters - srcset, loading=lazy - waits for load_images) */
        int waits = attr(n, "loading", lazy, sizeof(lazy)) && !strcasecmp_word(lazy, "lazy");
        if (!waits && (!in_page || ((page_loaded || pictures_behind()) && is(name, "src") && !has_attr(n, "srcset")))) image_wanted(n);
    }
    if (n->surface && (is(name, "width") || is(name, "height"))) canvas_resized(n);
    if (is(name, "src") && (is(n->tag, "video") || is(n->tag, "audio"))) media_wanted(n);
    if (!same || is(n->tag, "img")) page_touched(n);
    if (watched) attribute_changed(n, name, old);
}

static Value attr_value(Node *n, const char *name) {
    static char buf[65536];
    if (!attr(n, name, buf, sizeof(buf))) return v_null();
    if (strlen(buf) == sizeof(buf) - 1) { /* (a picture written into the page may be longer) */
        char *all = attr_long(n, name);
        Value v = v_str(str_c(all ? all : buf));
        free(all);
        return v;
    }
    return v_str(str_c(buf));
}

static Value attr_or_empty(Node *n, const char *name) {
    Value v = attr_value(n, name);
    return v.t == V_NULL ? v_str(S_empty) : v;
}

static JsObj *new_list(int collection);

/* ---------------------------------------------------------------- selectors */

static int bad_selector(JsStr *s) {
    Buf m = {0};
    buf_c(&m, "SyntaxError: '");
    buf_add(&m, s->s, s->len < 200 ? s->len : 200);
    buf_c(&m, "' is not a valid selector");
    int r = throw_error(SyntaxErrorProto, m.p);
    free(m.p);
    return r;
}

/* Match a selector list against elements under root (not root itself). */
static int select_nodes(Node *root, JsStr *selector, int all, JsObj *out, Node **first) {
    if (first) *first = NULL;
    const Query *q = query_for(selector->s, selector->len);
    if (!q || !q->valid) return bad_selector(selector);
    for (Node *d = root->first; d; d = next_in_tree(d, root)) {
        if (d->type != NODE_ELEMENT || !query_matches(q, d)) continue;
        if (!all) {
            if (first) *first = d;
            return C_NORMAL;
        }
        arr_push(out, wrap_v(d));
    }
    return C_NORMAL;
}

static int node_matches(Node *n, JsStr *selector, int *result) {
    const Query *q = query_for(selector->s, selector->len);
    if (!q || !q->valid) return bad_selector(selector);
    *result = query_matches(q, n);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- the DOM's methods */

static int this_node(Value v, Node **out) {
    Node *n = node_of(v);
    if (!n) return throw_type("Illegal invocation (not a node)", NULL, NULL);
    *out = n;
    return C_NORMAL;
}

static int arg_string(Value *args, int argc, int i, JsStr **out) { return to_string(arg(args, argc, i), out); }

static Node *find_by_id(Node *root, JsStr *id) {
    unsigned key = fingerprint('#', id->s);
    char buf[256];
    for (Node *d = root; d; d = next_in_tree(d, root)) {
        if (d->type != NODE_ELEMENT) continue;
        if (!d->keys_ok) node_keys(d);
        if (d->id_key == key && attr(d, "id", buf, sizeof(buf)) && !strncmp(buf, id->s, 255)) return d;
    }
    return NULL;
}

/* The same for the page, remembered until its elements change: scripts ask
   often, also (unknowingly) with every name that is not defined. */
static Node *element_by_id(Node *root, JsStr *id) {
    static struct {
        unsigned key, version;
        Node *root, *found;
        char id[56];
    } known[512];
    if (root != document || id->len >= 56) return find_by_id(root, id);
    unsigned key = fingerprint('#', id->s), k = (key ^ key >> 12) & 511;
    if (known[k].root == root && known[k].key == key && known[k].version == tree_version && !strcmp(known[k].id, id->s)) return known[k].found;
    Node *n = find_by_id(root, id);
    known[k].key = key;
    known[k].version = tree_version;
    known[k].root = root;
    known[k].found = n;
    strcpy(known[k].id, id->s);
    return n;
}

NATIVE(dom_get_element_by_id) {
    UNUSED;
    JsStr *id;
    TRY(arg_string(args, argc, 0, &id));
    Node *root = node_of(this_v);
    if (!root) root = document;
    *ret = v_null();
    if (!id->len) return C_NORMAL;
    Node *n = element_by_id(root, id);
    if (n) *ret = wrap_v(n);
    return C_NORMAL;
}

/* Scripts can use an element's id as if it were a variable (or a property
   of the window), unless something else has that name. */
static int named_element(JsStr *key, Value *out) {
    if (!document || !key->len || is_symbol_key(key)) return 0;
    Node *n = element_by_id(document, key);
    if (n) *out = wrap_v(n);
    return n != NULL;
}

/* magic: 0 querySelector, 1 querySelectorAll */
NATIVE(dom_query) {
    UNUSED;
    Node *root;
    TRY(this_node(this_v, &root));
    JsStr *sel;
    TRY(arg_string(args, argc, 0, &sel));
    if ((self->magic & 0xFFFF) == 1) {
        JsObj *out = new_list(0);
        TRY(select_nodes(root, sel, 1, out, NULL));
        *ret = v_obj(out);
    } else {
        Node *found;
        TRY(select_nodes(root, sel, 0, NULL, &found));
        *ret = wrap_v(found);
    }
    return C_NORMAL;
}

/* magic: 0 getElementsByTagName, 1 getElementsByClassName, 2 getElementsByName */
NATIVE(dom_get_elements) {
    UNUSED;
    Node *root;
    TRY(this_node(this_v, &root));
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    int mode = self->magic & 0xFFFF;
    JsObj *out = new_list(mode != 2);
    char want[64];
    int wl = name->len < 63 ? name->len : 63;
    for (int i = 0; i < wl; i++) want[i] = mode == 0 ? (char)tolower((unsigned char)name->s[i]) : name->s[i];
    want[wl] = 0;
    char buf[512];
    /* class names: all must be present */
    char classes[8][64];
    int nclasses = 0;
    if (mode == 1) {
        for (const char *p = want; *p && nclasses < 8;) {
            while (is_space(*p)) p++;
            int k = 0;
            while (*p && !is_space(*p) && k < 63) classes[nclasses][k++] = *p++;
            classes[nclasses][k] = 0;
            if (k) nclasses++;
        }
    }
    for (Node *d = root->first ? root->first : NULL; d; d = next_in_tree(d, root)) {
        if (d->type != NODE_ELEMENT) continue;
        int match = 0;
        if (mode == 0) match = (want[0] == '*' && !want[1]) || is(d->tag, want);
        else if (mode == 2) match = attr(d, "name", buf, sizeof(buf)) && !strcmp(buf, want);
        else if (attr(d, "class", buf, sizeof(buf))) {
            match = nclasses > 0;
            for (int c = 0; c < nclasses && match; c++) {
                int found = 0;
                for (const char *p = buf; *p && !found;) {
                    while (is_space(*p)) p++;
                    const char *st = p;
                    while (*p && !is_space(*p)) p++;
                    found = (size_t)(p - st) == strlen(classes[c]) && memcmp(st, classes[c], (size_t)(p - st)) == 0;
                }
                match = found;
            }
        }
        if (match) arr_push(out, wrap_v(d));
    }
    *ret = v_obj(out);
    return C_NORMAL;
}

static int strpbrk_space(const char *s) {
    for (; *s; s++)
        if (is_space(*s) || *s == '<' || *s == '>' || *s == '/' || *s == '"' || *s == '\'' || *s == '=') return 1;
    return 0;
}

/* The fragment a <template> keeps its children in. */
static Node *template_content(Node *n) {
    if (!n->content) {
        Node *f = new_node(NODE_ELEMENT, "#fragment");
        if (!f) return NULL;
        f->inert = 1;
        f->host = n;
        n->content = f;
    }
    return n->content;
}

NATIVE(dom_create_element) {
    UNUSED;
    JsStr *tag;
    TRY(arg_string(args, argc, 0, &tag));
    if ((self->magic & 0xFFFF) == 5) { /* (for the prelude) a document of its own, empty */
        Node *d = new_node(NODE_ELEMENT, "#document");
        if (!d) return throw_error(RangeErrorProto, "out of memory");
        d->inert = 1;
        orphan_add(d);
        *ret = wrap_v(d);
        return C_NORMAL;
    }
    int text = (self->magic & 0xFFFF) == 1, frag = (self->magic & 0xFFFF) == 2, comment = (self->magic & 0xFFFF) == 3;
    if ((self->magic & 0xFFFF) == 4) { /* createElementNS(namespace, "prefix:name") */
        TRY(arg_string(args, argc, 1, &tag));
        const char *colon = strchr(tag->s, ':');
        if (colon) tag = str_c(colon + 1);
    }
    Node *n;
    if (text || comment) {
        if (comment && argc == 0) tag = S_empty;
        n = text_node(tag->s, tag->len);
        if (n && comment) n->type = NODE_COMMENT;
    } else {
        char name[TAG_MAX];
        int k = 0;
        for (; k < tag->len && k < TAG_MAX - 1; k++) name[k] = (char)tolower((unsigned char)tag->s[k]);
        name[k] = 0;
        if (!frag) {
            if (!k || !(is_alpha(name[0]) || name[0] == '_' || (name[0] & 0x80)) || strpbrk_space(name))
                return throw_error(ErrorProto, "InvalidCharacterError: Failed to execute 'createElement' on 'Document': The tag name provided is not a valid name");
            int made = ce_create(name, ret);
            if (made < 0) return C_THROW;
            if (made) return C_NORMAL;
        }
        n = new_node(NODE_ELEMENT, frag ? "#fragment" : name);
        if (n && is(n->tag, "template") && !template_content(n)) return throw_error(RangeErrorProto, "out of memory");
    }
    if (!n) return throw_error(RangeErrorProto, "out of memory");
    orphan_add(n);
    *ret = wrap_v(n);
    return C_NORMAL;
}

static int contains_node(Node *outer, Node *inner) {
    for (Node *p = inner; p; p = p->parent) {
        if (p == outer) return 1;
    }
    return 0;
}

static int insert_node(Node *parent, Node *child, Node *before);

/* element.attachShadow({mode}): a shadow root, shown as the element's
   content (here: a box first inside it; its own children come after). */
NATIVE(dom_attach_shadow) {
    UNUSED;
    Node *host;
    TRY(this_node(this_v, &host));
    JsObj *h = wrap(host);
    if (own_prop(h, intern_c("__shadow"))) return throw_error(ErrorProto, "NotSupportedError: Failed to execute 'attachShadow' on 'Element': Shadow root cannot be created on a host which already hosts a shadow tree.");
    Value opts = ARG(0), mode = v_undef();
    if (opts.t == V_OBJ) TRY(get_value(opts, intern_c("mode"), &mode));
    Node *root = new_node(NODE_ELEMENT, "#shadow-root");
    if (!root) return throw_error(RangeErrorProto, "out of memory");
    set_attr(root, "style", "display:block");
    TRY(insert_node(host, root, host->first));
    JsObj *r = wrap(root);
    int open = mode.t == V_STR && !strcmp(mode.u.s->s, "open");
    prop_set_raw(r, intern_c("mode"), v_str(intern_c(open ? "open" : "closed")), P_HIDDEN);
    prop_set_raw(r, intern_c("host"), v_obj(h), P_HIDDEN);
    prop_set_raw(h, intern_c("__shadow"), v_obj(r), P_HIDDEN);
    prop_set_raw(h, intern_c("shadowRoot"), open ? v_obj(r) : v_null(), P_HIDDEN);
    dom_dirty = 1;
    *ret = v_obj(r);
    return C_NORMAL;
}

/* Insert `child` (a node or fragment) into parent before `before`. */
static int insert_node(Node *parent, Node *child, Node *before) {
    if (contains_node(child, parent)) return throw_error(ErrorProto, "HierarchyRequestError: the new child contains the parent");
    if (before && before->parent != parent) return throw_error(ErrorProto, "NotFoundError: the node before which to insert is not a child");
    if (child == before) return C_NORMAL;
    if (child->parent) detach_node(child);
    if (is(child->tag, "#fragment")) {
        while (child->first) {
            Node *c = child->first;
            remove_child(c);
            attach_node(parent, c, before);
            run_inserted_scripts(c);
            if (before && before->parent != parent) before = NULL; /* (a script moved it) */
        }
    } else {
        attach_node(parent, child, before);
        run_inserted_scripts(child);
    }
    return C_NORMAL;
}

/* magic: 0 appendChild, 1 insertBefore, 2 removeChild, 3 replaceChild */
NATIVE(dom_child_op) {
    UNUSED;
    Node *parent;
    TRY(this_node(this_v, &parent));
    Node *a = node_of(ARG(0)), *b = node_of(ARG(1));
    int mode = self->magic & 0xFFFF;
    if (!a) {
        if (getenv("BROWSER_TRACE") && ARG(0).t == V_OBJ) { /* what it was given instead */
            printf("[not a node] class %d, its properties:", ARG(0).u.o->cls);
            for (int i = 0; i < ARG(0).u.o->nprops && i < 12; i++) printf(" %s", ARG(0).u.o->props[i].key->s);
            printf("\n");
        }
        static const char *const what[] = {"appendChild", "insertBefore", "removeChild", "replaceChild"};
        char msg[120] = "Failed to execute '";
        strncat_safe(msg, what[mode], 20);
        strncat_safe(msg, "' on 'Node': parameter 1 is not of type 'Node'", 60);
        return throw_type(msg, NULL, NULL);
    }
    switch (mode) {
    case 0: TRY(insert_node(parent, a, NULL)); break;
    case 1: TRY(insert_node(parent, a, ARG(1).t == V_NULL || ARG(1).t == V_UNDEF ? NULL : b)); break;
    case 2:
        if (a->parent != parent) return throw_error(ErrorProto, "NotFoundError: the node to be removed is not a child of this node");
        detach_node(a);
        orphan_add(a);
        break;
    case 3:
        if (!b || b->parent != parent) return throw_error(ErrorProto, "NotFoundError: the node to be replaced is not a child");
        if (a == b) break;
        TRY(insert_node(parent, a, b));
        if (b->parent) detach_node(b);
        orphan_add(b);
        *ret = wrap_v(b);
        return C_NORMAL;
    }
    *ret = ARG(0);
    return C_NORMAL;
}

/* append / prepend / before / after / replaceWith (magic 0..4): nodes or strings */
NATIVE(dom_insert_many) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    int mode = self->magic & 0xFFFF;
    if (mode == 5) { /* replaceChildren */
        remove_all_children(n);
        mode = 0;
    }
    Node *parent = mode <= 1 ? n : n->parent;
    if (!parent) {
        *ret = v_undef();
        return C_NORMAL;
    }
    Node *before = mode == 0 ? NULL : mode == 1 ? n->first : mode == 2 ? n : n->next;
    for (int i = 0; i < argc; i++) {
        Node *c = node_of(args[i]);
        if (!c) {
            JsStr *s;
            TRY(to_string(args[i], &s));
            c = text_node(s->s, s->len);
            if (!c) continue;
        }
        if (c == before) before = before->next;
        TRY(insert_node(parent, c, before));
    }
    if (mode == 4) {
        if (n->parent) detach_node(n);
        orphan_add(n);
    }
    *ret = v_undef();
    return C_NORMAL;
}

NATIVE(dom_remove) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    if (n->parent) {
        detach_node(n);
        orphan_add(n);
    }
    *ret = v_undef();
    return C_NORMAL;
}

static Node *clone_node(Node *n, int deep) {
    Node *c = new_node(n->type, n->type == NODE_ELEMENT ? n->tag : NULL);
    if (!c) return NULL;
    if (n->attrs) c->attrs = copy_of(n->attrs, (int)strlen(n->attrs));
    if (n->text) {
        c->text = copy_of(n->text, n->text_len);
        c->text_len = n->text_len;
    }
    if (n->value) c->value = copy_of(n->value, (int)strlen(n->value));
    c->checked = n->checked;
    c->selected_index = n->selected_index;
    if (deep) {
        for (Node *k = n->first; k; k = k->next) {
            Node *kc = clone_node(k, 1);
            if (kc) append_child(c, kc);
        }
        if (n->content) {
            Node *f = template_content(c);
            for (Node *k = n->content->first; f && k; k = k->next) {
                Node *kc = clone_node(k, 1);
                if (kc) append_child(f, kc);
            }
        }
    }
    return c;
}

NATIVE(dom_clone) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    int import = (self->magic & 0xFFFF) == 1; /* document.importNode(node, deep) */
    if (import) {
        n = node_of(ARG(0));
        if (!n) return throw_type("Failed to execute 'importNode' on 'Document': parameter 1 is not of type 'Node'", NULL, NULL);
    }
    Node *c = clone_node(n, to_boolean(ARG(import ? 1 : 0)));
    if (!c) return throw_error(RangeErrorProto, "out of memory");
    orphan_add(c);
    Node *top = n;
    while (top->parent) top = top->parent;
    if (import || !top->inert) ce_upgrade_tree(c); /* (what is in a template waits until it is imported) */
    *ret = wrap_v(c);
    return C_NORMAL;
}

NATIVE(dom_contains) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    Node *other = node_of(ARG(0));
    *ret = v_bool(other && contains_node(n, other));
    return C_NORMAL;
}

/* a.compareDocumentPosition(b): where b is relative to a, as bits:
   1 disconnected, 2 preceding, 4 following, 8 contains a, 16 inside a. */
NATIVE(dom_compare_position) {
    UNUSED;
    Node *a;
    TRY(this_node(this_v, &a));
    Node *b = node_of(ARG(0));
    if (!b) return throw_type("compareDocumentPosition: not a node", NULL, NULL);
    if (a == b) {
        *ret = v_num(0);
        return C_NORMAL;
    }
    Node *ra = a, *rb = b;
    while (ra->parent) ra = ra->parent;
    while (rb->parent) rb = rb->parent;
    if (ra != rb) { /* in different trees: some fixed order */
        *ret = v_num(1 | 32 | (a < b ? 4 : 2));
        return C_NORMAL;
    }
    if (contains_node(b, a)) {
        *ret = v_num(8 | 2);
        return C_NORMAL;
    }
    if (contains_node(a, b)) {
        *ret = v_num(16 | 4);
        return C_NORMAL;
    }
    /* otherwise by document order: which comes first walking the tree */
    for (Node *n = ra; n; n = next_in_tree(n, ra)) {
        if (n == a) {
            *ret = v_num(4);
            return C_NORMAL;
        }
        if (n == b) {
            *ret = v_num(2);
            return C_NORMAL;
        }
    }
    *ret = v_num(1 | 32);
    return C_NORMAL;
}

/* magic: 0 matches, 1 closest */
NATIVE(dom_matches) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    JsStr *sel;
    TRY(arg_string(args, argc, 0, &sel));
    if ((self->magic & 0xFFFF) == 0) {
        int r;
        TRY(node_matches(n, sel, &r));
        *ret = v_bool(r);
        return C_NORMAL;
    }
    for (Node *p = n; p && p != document; p = p->parent) {
        if (p->type != NODE_ELEMENT) continue;
        int r;
        TRY(node_matches(p, sel, &r));
        if (r) {
            *ret = wrap_v(p);
            return C_NORMAL;
        }
    }
    *ret = v_null();
    return C_NORMAL;
}

/* The names of an element's attributes, in order. */
static int ce_names(Node *n, JsStr **names, int max) {
    int count = 0, len = n->attrs ? (int)strlen(n->attrs) : 0;
    AttrSpan s;
    for (int i = 0; count < max && next_attribute(n->attrs, len, i, &s); i = s.end) {
        char name[128];
        if (s.name_len >= 120) continue;
        for (int k = 0; k < s.name_len; k++) name[k] = (char)tolower((unsigned char)n->attrs[s.name + k]);
        name[s.name_len] = 0;
        JsStr *text = intern_c(name);
        int seen = 0; /* (written twice: the first one counts) */
        for (int k = 0; k < count && !seen; k++) seen = names[k] == text;
        if (!seen) names[count++] = text;
    }
    return count;
}

/* magic: 0 getAttribute, 1 setAttribute, 2 removeAttribute, 3 hasAttribute, 4 toggleAttribute, 5 getAttributeNames */
NATIVE(dom_attribute) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    int mode = self->magic & 0xFFFF;
    if (mode == 5) {
        JsObj *out = new_array(0);
        JsStr *names[256];
        int count = ce_names(n, names, 256);
        for (int i = 0; i < count; i++) arr_push(out, v_str(names[i]));
        *ret = v_obj(out);
        return C_NORMAL;
    }
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    char lname[128];
    int k = 0;
    for (; k < name->len && k < 127; k++) lname[k] = (char)tolower((unsigned char)name->s[k]);
    lname[k] = 0;
    switch (mode) {
    case 0: *ret = attr_value(n, lname); return C_NORMAL;
    case 1: {
        JsStr *v;
        TRY(arg_string(args, argc, 1, &v));
        set_attribute(n, lname, v->s);
        if (is(lname, "value") && (is(n->tag, "input"))) {
            free(n->value);
            n->value = copy_of(v->s, v->len);
        }
        if (is(lname, "checked")) n->checked = 1;
        *ret = v_undef();
        return C_NORMAL;
    }
    case 2:
        remove_attribute(n, lname);
        if (is(lname, "checked")) n->checked = 0;
        *ret = v_undef();
        return C_NORMAL;
    case 3: *ret = v_bool(has_attr(n, lname)); return C_NORMAL;
    case 4: {
        int on = argc > 1 ? to_boolean(args[1]) : !has_attr(n, lname);
        if (on) set_attribute(n, lname, "");
        else remove_attribute(n, lname);
        *ret = v_bool(on);
        return C_NORMAL;
    }
    }
    return C_NORMAL;
}

NATIVE(dom_insert_adjacent) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    JsStr *where, *html;
    TRY(arg_string(args, argc, 0, &where));
    int mode = self->magic & 0xFFFF; /* 0 HTML, 1 element, 2 text */
    Node *parent, *before;
    if (!strncasecmp(where->s, "beforebegin", 11)) parent = n->parent, before = n;
    else if (!strncasecmp(where->s, "afterbegin", 10)) parent = n, before = n->first;
    else if (!strncasecmp(where->s, "beforeend", 9)) parent = n, before = NULL;
    else parent = n->parent, before = n->next;
    if (!parent) {
        *ret = v_undef();
        return C_NORMAL;
    }
    if (mode == 1) {
        Node *c = node_of(ARG(1));
        if (c) TRY(insert_node(parent, c, before));
        *ret = ARG(1);
        return C_NORMAL;
    }
    TRY(arg_string(args, argc, 1, &html));
    if (mode == 2) {
        Node *t = text_node(html->s, html->len);
        if (t) attach_node(parent, t, before);
    } else {
        insert_fragment(parent, parse_fragment(html->s, html->len), before);
    }
    *ret = v_undef();
    return C_NORMAL;
}

static void make_rect(JsObj *r, double x, double y, double w, double h) {
    prop_set_raw(r, intern_c("x"), v_num(x), 0);
    prop_set_raw(r, intern_c("y"), v_num(y), 0);
    prop_set_raw(r, intern_c("left"), v_num(x), 0);
    prop_set_raw(r, intern_c("top"), v_num(y), 0);
    prop_set_raw(r, intern_c("width"), v_num(w), 0);
    prop_set_raw(r, intern_c("height"), v_num(h), 0);
    prop_set_raw(r, intern_c("right"), v_num(x + w), 0);
    prop_set_raw(r, intern_c("bottom"), v_num(y + h), 0);
}

static void coro_on_main_stack(void (*fn)(void *), void *arg); /* (js_coro.c) */
static void relayout_thunk(void *unused) {
    (void)unused;
    relayout();
}

/* A script scrolls the page: it is there at once, shown soon. */
static void page_scroll_to(int y) {
    ensure_layout();
    int most = page_height - PAGE_VIEW_H;
    if (y > most) y = most;
    if (y < 0) y = 0;
    if (y != page_scroll_y) page_scrolled = 1;
    js_scroll_to = page_scroll_y = y;
}

/* Scroll the content of element n (laid out; more than it has: to the end). */
static int scroll_element(Node *n, int x, int y) {
    int most_x = n->scroll_w - (n->w - n->style.border[1] - n->style.border[3]), most_y = n->scroll_h - (n->h - n->style.border[0] - n->style.border[2]);
    if (!cuts_off(n)) return 0;
    if (x > most_x) x = most_x;
    if (y > most_y) y = most_y;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x == n->scroll_left && y == n->scroll_top) return 0;
    n->scroll_left = x;
    n->scroll_top = y;
    n->scrolled = 1;
    elements_scrolled = 1;
    dom_dirty = 1;
    return 1;
}

static void ensure_layout(void) {
    if (dom_dirty) {
        coro_on_main_stack(relayout_thunk, NULL); /* (layout recurses deeply: never on a coroutine's stack) */
        dom_dirty = 0;
        script_laid_out = 1;
    }
}

NATIVE(dom_rect) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    ensure_layout();
    JsObj *r = new_object();
    make_rect(r, n->x, n->y + seen_moved(n, page_scroll_y) - page_scroll_y, n->w, n->h);
    if ((self->magic & 0xFFFF) == 1) { /* getClientRects */
        JsObj *list = new_array(1);
        arr_push(list, v_obj(r));
        *ret = v_obj(list);
        return C_NORMAL;
    }
    *ret = v_obj(r);
    return C_NORMAL;
}

NATIVE(dom_focus) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    int mode = self->magic & 0xFFFF; /* 0 focus, 1 blur, 2 scrollIntoView, 3 select */
    if (mode == 0) focused_node = n;
    else if (mode == 1 && focused_node == n) focused_node = NULL;
    else if (mode == 2) {
        ensure_layout();
        for (Node *a = n->parent; a && a != document; a = a->parent) { /* the scrolling boxes around it first */
            int in_h = a->h - a->style.border[0] - a->style.border[2], in_w = a->w - a->style.border[1] - a->style.border[3];
            if (!cuts_off(a) || (a->scroll_h <= in_h && a->scroll_w <= in_w)) continue;
            int y = n->y - a->y - a->style.border[0], x = n->x - a->x - a->style.border[3];
            scroll_element(a, x < 0 || x + n->w > in_w ? a->scroll_left + x : a->scroll_left, y < 0 || y + n->h > in_h ? a->scroll_top + y : a->scroll_top);
            ensure_layout();
        }
        if (!layers[node_layer(n)].pinned) page_scroll_to(n->y > 0 ? n->y : 0);
    }
    dom_dirty = 1;
    *ret = v_undef();
    return C_NORMAL;
}

static int dispatch_event(JsObj *target, JsObj *event);
static JsObj *new_event(const char *type, int bubbles, int cancelable);

/* (browser.c) */
static void checkbox_clicked(Node *box, int already_toggled, int prevented);
static int activate(Node *n);
static Node *form_of(Node *n);
static void link_by_script(Node *a, const char *url);

NATIVE(dom_click) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    *ret = v_undef();
    char type[16] = "";
    attr(n, "type", type, sizeof(type));
    int control = is(n->tag, "input") || is(n->tag, "button"), box = is(n->tag, "input") && !strcasecmp_word(type, "checkbox");
    if (control && has_attr(n, "disabled")) return C_NORMAL;
    if (box) n->checked = !n->checked; /* (before the click is seen; back again if a script says no) */
    JsObj *e = new_event("click", 1, 1);
    int prevented = dispatch_event(wrap(n), e);
    if (prevented < 0) return C_THROW;
    if (box) {
        checkbox_clicked(n, 1, prevented);
        dom_dirty = 1;
        return C_NORMAL;
    }
    if (prevented) return C_NORMAL;
    /* What a click does by itself. */
    if (is(n->tag, "input") && !strcasecmp_word(type, "radio")) {
        activate(n);
        dom_dirty = 1;
        return C_NORMAL;
    }
    if (is(n->tag, "input") ? !strcasecmp_word(type, "submit") || !strcasecmp_word(type, "image") : control && (!type[0] || !strcasecmp_word(type, "submit"))) {
        Node *form = form_of(n);
        if (!form) return C_NORMAL;
        Value ask, none;
        TRY(get_value(wrap_v(form), intern_c("requestSubmit"), &ask));
        if (ask.t != V_OBJ) return C_NORMAL;
        return call_function(ask.u.o, wrap_v(form), NULL, 0, &none);
    }
    for (Node *a = n; a && a != document; a = a->parent) {
        if (a->type != NODE_ELEMENT || !is(a->tag, "a") || !has_attr(a, "href")) continue;
        char href[2048], full[2048];
        attr(a, "href", href, sizeof(href));
        resolve_url(base_url, href, full, sizeof(full));
        link_by_script(a, full);
        break;
    }
    return C_NORMAL;
}

NATIVE(dom_has_child_nodes) {
    UNUSED;
    Node *n;
    TRY(this_node(this_v, &n));
    *ret = v_bool(n->first != NULL);
    return C_NORMAL;
}

static Node *write_script, *write_end; /* what that script wrote last: the next goes after it */

NATIVE(document_write) {
    UNUSED;
    Buf b = {0};
    for (int i = 0; i < argc; i++) {
        JsStr *s;
        TRY(to_string(args[i], &s));
        buf_add(&b, s->s, s->len);
    }
    if ((self->magic & 0xFFFF) == 1) buf_ch(&b, '\n');
    if (b.len) {
        Node *frag = parse_fragment(b.p, b.len);
        Node *end = frag ? frag->first : NULL;
        while (end && end->next) end = end->next;
        if (current_script && current_script->parent) {
            Node *before = current_script->next;
            if (write_script == current_script && write_end)
                for (Node *n = before; n; n = n->next) if (n == write_end) before = n->next; /* (it may be gone: so looked for) */
            insert_fragment(current_script->parent, frag, before);
            write_script = current_script;
            if (end) write_end = end;
        }
        else insert_fragment(body_element, frag, NULL);
    }
    free(b.p);
    *ret = v_undef();
    return C_NORMAL;
}

/* ---------------------------------------------------------------- style, classList, dataset */

static JsObj *helper_object(JsObj *proto, int cls, Node *n) {
    JsObj *o = obj_new_raw(cls, proto);
    o->node = n;
    return o;
}

/* fontSize -> font-size; cssFloat -> float */
static void css_name(JsStr *key, char *out, int max) {
    int k = 0;
    if (key->len == 8 && !memcmp(key->s, "cssFloat", 8)) {
        strcpy(out, "float");
        return;
    }
    for (int i = 0; i < key->len && k < max - 2; i++) {
        char c = key->s[i];
        if (c >= 'A' && c <= 'Z') {
            out[k++] = '-';
            out[k++] = (char)(c + 32);
        } else {
            out[k++] = c;
        }
    }
    out[k] = 0;
    if (!strncmp(out, "webkit-", 7) || !strncmp(out, "moz-", 4) || !strncmp(out, "ms-", 3)) {
        memmove(out + 1, out, strlen(out) + 1);
        out[0] = '-';
    }
}

/* The value of `prop` in a style attribute's text (into out). */
static int style_lookup(const char *style, const char *prop, char *out, int max) {
    size_t pl = strlen(prop);
    out[0] = 0;
    int found = 0;
    for (const char *p = style; p && *p;) {
        while (is_space(*p) || *p == ';') p++;
        const char *name = p;
        while (*p && *p != ':' && *p != ';') p++;
        const char *name_end = p;
        while (name_end > name && is_space(name_end[-1])) name_end--;
        if (*p != ':') continue;
        p++;
        while (is_space(*p)) p++;
        const char *val = p;
        int depth = 0;
        while (*p && (*p != ';' || depth)) {
            if (*p == '(') depth++;
            if (*p == ')') depth--;
            p++;
        }
        const char *val_end = p;
        while (val_end > val && is_space(val_end[-1])) val_end--;
        if ((size_t)(name_end - name) == pl && strncasecmp(name, prop, pl) == 0) {
            int n = (int)(val_end - val) < max - 1 ? (int)(val_end - val) : max - 1;
            memcpy(out, val, (size_t)n);
            out[n] = 0;
            found = 1;
        }
    }
    return found;
}

static void style_put(Node *n, const char *prop, const char *value) {
    char style[4096] = "";
    attr(n, "style", style, sizeof(style));
    Buf b = {0};
    size_t pl = strlen(prop);
    for (const char *p = style; *p;) {
        while (is_space(*p) || *p == ';') p++;
        if (!*p) break;
        const char *decl = p;
        int depth = 0;
        while (*p && (*p != ';' || depth)) {
            if (*p == '(') depth++;
            if (*p == ')') depth--;
            p++;
        }
        const char *name_end = decl;
        while (name_end < p && *name_end != ':') name_end++;
        const char *ne = name_end;
        while (ne > decl && is_space(ne[-1])) ne--;
        if ((size_t)(ne - decl) == pl && strncasecmp(decl, prop, pl) == 0) continue;
        buf_add(&b, decl, (int)(p - decl));
        buf_c(&b, "; ");
    }
    if (value && value[0]) {
        buf_c(&b, prop);
        buf_c(&b, ": ");
        buf_c(&b, value);
        buf_ch(&b, ';');
    }
    set_attribute(n, "style", b.p ? b.p : "");
    free(b.p);
}

static const char *display_name(int d) {
    switch (d) {
    case D_NONE: return "none";
    case D_BLOCK: return "block";
    case D_INLINE_BLOCK: return "inline-block";
    case D_LIST_ITEM: return "list-item";
    case D_FLEX: return "flex";
    case D_INLINE_FLEX: return "inline-flex";
    case D_GRID: return "grid";
    case D_INLINE_GRID: return "inline-grid";
    case D_TABLE: return "table";
    case D_TABLE_ROW: return "table-row";
    case D_TABLE_CELL: return "table-cell";
    }
    return "inline";
}

static void color_text(unsigned c, char *out) {
    char t[3][8];
    for (int i = 0; i < 3; i++) number_to_text((c >> (16 - 8 * i)) & 255, t[i]);
    unsigned alpha = COLOR_ALPHA(c);
    strcpy(out, alpha < 255 ? "rgba(" : "rgb(");
    strcat(out, t[0]);
    strcat(out, ", ");
    strcat(out, t[1]);
    strcat(out, ", ");
    strcat(out, t[2]);
    if (alpha < 255) { /* ", 0.5" */
        char a[16];
        int hundredths = (int)((alpha * 100 + 127) / 255);
        strcat(out, ", 0.");
        a[0] = (char)('0' + hundredths / 10);
        a[1] = (char)('0' + hundredths % 10);
        a[2] = 0;
        if (a[1] == '0') a[1] = 0;
        strcat(out, a);
    }
    strcat(out, ")");
}

static void px_text(int v, char *out) { snprintf(out, 32, "%dpx", v); }

/* A length as it is written: what is not known in px stays a percentage. */
static void len_text(Len l, const char *none, char *out) {
    if (l.unit == 'p') px_text(l.value, out);
    else if (l.unit == '%') {
        if (l.value % 100) snprintf(out, 32, "%d.%02d%%", l.value / 100, l.value % 100);
        else snprintf(out, 32, "%d%%", l.value / 100);
    } else if (l.unit == 'c') snprintf(out, 64, "calc(%d%% %c %dpx)", l.value / 100, l.px < 0 ? '-' : '+', l.px < 0 ? -l.px : l.px);
    else strcpy(out, l.unit == 'x' ? "max-content" : l.unit == 'm' ? "min-content" : l.unit == 'f' ? "fit-content" : none);
}

/* Which of the four sides "...-top" and so on names; -1 none. */
static int side_named(const char *s) { return !strcmp(s, "top") ? 0 : !strcmp(s, "right") ? 1 : !strcmp(s, "bottom") ? 2 : !strcmp(s, "left") ? 3 : -1; }

/* Four sides in as few words as say it. */
static void four_text(char t[4][40], char *out) {
    int n = strcmp(t[1], t[3]) ? 4 : strcmp(t[0], t[2]) ? 3 : strcmp(t[0], t[1]) ? 2 : 1;
    out[0] = 0;
    for (int i = 0; i < n; i++) strcat(strcat(out, i ? " " : ""), t[i]);
}

/* The width inside the box this one is laid out in. */
static int around_width(const Node *n) {
    const Node *p = n->parent;
    if (!p || p->type != NODE_ELEMENT) return VIEW_W;
    const Style *s = &p->style;
    int base = p->parent && p->parent->type == NODE_ELEMENT ? p->parent->w : VIEW_W; /* (near enough for a percentage of a percentage) */
    int w = p->w - s->border[1] - s->border[3] - resolve(s->padding[1], base, 0) - resolve(s->padding[3], base, 0);
    return w > 0 ? w : 0;
}

/* What the boxes, their sides and their content say; 0: not known here. */
static int computed_box(Node *n, const char *prop, char *out) {
    const Style *s = &n->style;
    char t[4][40];
    int shown = s->display != D_NONE, side;
    if (!strncmp(prop, "--", 2)) {
        const char *v = lookup_var(n, prop, (int)strlen(prop));
        while (v && is_space(*v)) v++;
        if (v) snprintf(out, 512, "%s", v);
        return 1;
    }
    if (!strncmp(prop, "padding", 7) || !strncmp(prop, "margin", 6)) {
        int pad = prop[0] == 'p', base = shown ? around_width(n) : 0;
        const char *rest = prop + (pad ? 7 : 6);
        side = rest[0] == '-' ? side_named(rest + 1) : -1;
        if (rest[0] && side < 0) return 0;
        for (int i = 0; i < 4; i++) {
            Len l = pad ? s->padding[i] : s->margin_len[i];
            if (!shown) len_text(l, pad ? "0px" : "auto", t[i]);
            else if (l.unit == 'a' && i & 1 && s->display != D_INLINE) { /* (what is left over) */
                int both = s->margin_len[4 - i].unit == 'a', room = base - n->w - (both ? 0 : resolve(s->margin_len[4 - i], base, 0));
                px_text(room > 0 ? both ? room / 2 : room : 0, t[i]);
            } else px_text(resolve(l, base, 0), t[i]);
        }
        if (side >= 0) strcpy(out, t[side]);
        else four_text(t, out);
        return 1;
    }
    if (!strncmp(prop, "border-", 7)) {
        const char *rest = prop + 7, *what = strchr(rest, '-');
        if (!strcmp(rest, "collapse")) {
            strcpy(out, s->border_collapse ? "collapse" : "separate");
            return 1;
        }
        if (!strcmp(rest, "spacing")) {
            px_text(s->border_spacing ? s->border_spacing - 1 : 0, out);
            return 1;
        }
        size_t len = strlen(rest);
        if (len >= 6 && !strcmp(rest + len - 6, "radius")) {
            static const char *const corners[] = {"top-left-radius", "top-right-radius", "bottom-right-radius", "bottom-left-radius"};
            side = -1;
            for (int i = 0; i < 4; i++) {
                if (!strcmp(rest, corners[i])) side = i;
                if (s->radius[i] < 0) snprintf(t[i], 40, "%d%%", -s->radius[i]);
                else px_text(s->radius[i], t[i]);
            }
            if (side >= 0) strcpy(out, t[side]);
            else if (len == 6) {
                int k = strcmp(t[1], t[3]) ? 4 : strcmp(t[0], t[2]) ? 3 : strcmp(t[0], t[1]) ? 2 : 1;
                for (int i = 0; i < k; i++) strcat(strcat(out, i ? " " : ""), t[i]);
            } else return 0;
            return 1;
        }
        side = -1;
        if (what) {
            char name[16] = "";
            if (what - rest < 15) memcpy(name, rest, (size_t)(what - rest));
            side = side_named(name);
            if (side < 0) return 0;
            what++;
        } else what = rest;
        for (int i = 0; i < 4; i++) {
            if (!strcmp(what, "width")) px_text(s->border[i], t[i]);
            else if (!strcmp(what, "style")) strcpy(t[i], s->border[i] ? "solid" : "none");
            else if (!strcmp(what, "color")) color_text(s->border_color[i], t[i]);
            else return 0;
        }
        if (side >= 0) strcpy(out, t[side]);
        else four_text(t, out);
        return 1;
    }
    if ((side = side_named(prop)) >= 0) {
        int down = !(side & 1), base = down ? 0 : around_width(n);
        Len l = s->offset[side];
        if (l.unit == 'p' || (!down && l.unit != 'a' && s->position != P_STATIC && shown)) px_text(resolve(l, base, 0), out);
        else len_text(l, "auto", out);
        return 1;
    }
    if (!strncmp(prop, "min-", 4) || !strncmp(prop, "max-", 4)) {
        int max = prop[1] == 'a', w = !strcmp(prop + 4, "width");
        if (!w && strcmp(prop + 4, "height")) return 0;
        len_text(max ? w ? s->max_width : s->max_height : w ? s->min_width : s->min_height, max ? "none" : "0px", out);
        return 1;
    }
    static const char *const sides[] = {"none", "left", "right", "both"};
    static const char *const packs[] = {"normal", "center", "flex-end", "space-between", "space-around", "space-evenly"};
    static const char *const aligns[] = {"normal", "flex-start", "center", "flex-end"};
    static const char *const valigns[] = {"baseline", "middle", "top", "bottom", "text-top", "text-bottom", "sub", "super"};
    static const char *const repeats[] = {"repeat", "no-repeat", "repeat-x", "repeat-y"};
    const char *v = NULL;
    if (!strcmp(prop, "box-sizing")) v = s->box_sizing ? "border-box" : "content-box";
    else if (!strcmp(prop, "float") || !strcmp(prop, "css-float")) v = sides[s->floating & 3];
    else if (!strcmp(prop, "clear")) v = sides[s->clear & 3];
    else if (!strcmp(prop, "cursor")) { static const char *const NAMES[] = CURSOR_NAMES; v = NAMES[s->cursor]; }
    else if (!strcmp(prop, "pointer-events")) v = s->no_pointer ? "none" : "auto";
    else if (!strcmp(prop, "font-style")) v = s->italic ? "italic" : "normal";
    else if (!strcmp(prop, "font-family")) v = s->face == FACE_SERIF ? "serif" : s->face == FACE_MONO ? "monospace" : "sans-serif";
    else if (!strcmp(prop, "white-space")) v = s->pre ? "pre" : s->nowrap ? "nowrap" : "normal";
    else if (!strcmp(prop, "text-transform")) v = s->upper ? "uppercase" : "none";
    else if (!strcmp(prop, "text-decoration-line") || !strcmp(prop, "text-decoration")) v = s->underline ? s->strike ? "underline line-through" : "underline" : s->strike ? "line-through" : "none";
    else if (!strcmp(prop, "flex-direction")) v = s->flex_dir ? s->flex_reverse ? "column-reverse" : "column" : s->flex_reverse ? "row-reverse" : "row";
    else if (!strcmp(prop, "flex-wrap")) v = s->flex_wrap ? "wrap" : "nowrap";
    else if (!strcmp(prop, "justify-content")) v = packs[s->justify <= J_EVENLY ? s->justify : 0];
    else if (!strcmp(prop, "align-items")) v = aligns[s->align_items <= AL_END ? s->align_items : 0];
    else if (!strcmp(prop, "align-self")) v = s->align_self <= AL_END && s->align_self ? aligns[s->align_self] : s->align_self ? "auto" : "stretch";
    else if (!strcmp(prop, "vertical-align") && s->valign < VA_LENGTH) v = valigns[s->valign];
    else if (!strcmp(prop, "background-image")) v = s->bg_image ? s->bg_image : "none";
    else if (!strcmp(prop, "background-repeat")) v = repeats[s->bg_repeat & 3];
    else if (!strcmp(prop, "isolation")) v = s->isolate ? "isolate" : "auto";
    if (v) {
        snprintf(out, 512, "%s", v);
        return 1;
    }
    if (!strcmp(prop, "z-index")) {
        if (s->z_set) snprintf(out, 32, "%d", s->z_index);
        else strcpy(out, "auto");
    } else if (!strcmp(prop, "order")) snprintf(out, 32, "%d", s->order);
    else if (!strcmp(prop, "flex-grow") || !strcmp(prop, "flex-shrink")) {
        int q = prop[5] == 'g' ? s->grow : s->shrink;
        if (q % 100) snprintf(out, 32, "%d.%02d", q / 100, q % 100);
        else snprintf(out, 32, "%d", q / 100);
    } else if (!strcmp(prop, "flex-basis")) len_text(s->basis, "auto", out);
    else if (!strcmp(prop, "row-gap")) px_text(s->gap_row, out);
    else if (!strcmp(prop, "column-gap")) px_text(s->gap_col, out);
    else if (!strcmp(prop, "text-indent")) px_text(s->indent, out);
    else if (!strcmp(prop, "line-height")) {
        if (!s->line_height) strcpy(out, "normal");
        else px_text(s->line_height > 0 ? s->line_height : (-s->line_height * s->size + 50) / 100, out);
    } else if (!strcmp(prop, "transform")) {
        if (!s->translated) strcpy(out, "none");
        else snprintf(out, 80, "matrix(1, 0, 0, 1, %d, %d)", resolve(s->tx, n->w, 0), resolve(s->ty, n->h, 0));
    } else return 0;
    return 1;
}

/* A computed style property (magic 1 on the style object: getComputedStyle). */
static int computed_value(Node *n, const char *prop, char *out) {
    ensure_layout();
    Style *s = &n->style;
    char t[32];
    out[0] = 0;
    if (!strcmp(prop, "display")) strcpy(out, display_name(s->display));
    else if (!strcmp(prop, "visibility")) strcpy(out, s->hidden ? "hidden" : "visible");
    else if (!strcmp(prop, "position")) strcpy(out, s->position == P_ABSOLUTE ? "absolute" : s->position == P_FIXED ? "fixed" : s->sticky ? "sticky" : s->position == P_RELATIVE ? "relative" : "static");
    else if (!strcmp(prop, "width") || !strcmp(prop, "height")) {
        int across = prop[0] == 'w', v = across ? n->w : n->h;
        if (s->display == D_NONE || (s->display == D_INLINE && n->first && !is_replaced_tag(n->tag))) len_text(across ? s->width : s->height, "auto", out);
        else {
            if (!s->box_sizing) { /* (the box is measured with its padding and border) */
                int base = around_width(n);
                for (int i = across; i < 4; i += 2) v -= s->border[i] + resolve(s->padding[i], base, 0);
            }
            px_text(v > 0 ? v : 0, out);
        }
    } else if (!strcmp(prop, "color")) color_text(s->color, out);
    else if (!strcmp(prop, "background-color")) {
        if (s->has_background) color_text(s->background, out);
        else strcpy(out, "rgba(0, 0, 0, 0)");
    } else if (!strcmp(prop, "font-size")) {
        number_to_text(s->size, t);
        strcpy(out, t);
        strcat(out, "px");
    } else if (!strcmp(prop, "font-weight")) strcpy(out, s->bold ? "700" : "400");
    else if (!strcmp(prop, "opacity")) {
        if (s->opacity >= 255) strcpy(out, "1");
        else {
            int hundredths = (s->opacity * 100 + 127) / 255;
            strcpy(out, "0.");
            out[2] = (char)('0' + hundredths / 10);
            out[3] = (char)('0' + hundredths % 10);
            out[4] = 0;
            if (out[3] == '0') out[3] = 0;
            if (!hundredths) strcpy(out, "0");
        }
    }
    else if (!strcmp(prop, "text-align")) strcpy(out, s->align == A_CENTER ? "center" : s->align == A_RIGHT ? "right" : "left");
    else if (!strcmp(prop, "overflow") || !strcmp(prop, "overflow-x") || !strcmp(prop, "overflow-y")) {
        static const char *const ways[] = {"visible", "hidden", "clip", "auto"};
        int a = s->overflow[0], b = s->overflow[1];
        if (a == OV_VISIBLE && (b == OV_HIDDEN || b == OV_SCROLL)) a = OV_SCROLL; /* (visible one way only: it scrolls) */
        if (b == OV_VISIBLE && (a == OV_HIDDEN || a == OV_SCROLL)) b = OV_SCROLL;
        strcpy(out, ways[prop[8] == '-' && prop[9] == 'y' ? b : a]);
        if (!prop[8] && a != b) {
            strcat(out, " ");
            strcat(out, ways[b]);
        }
    }
    else return computed_box(n, prop, out);
    return 1;
}

static int style_get(JsObj *o, JsStr *key, Value *out, int *handled) {
    Node *n = o->node;
    if (!n) {
        *handled = 0;
        return C_NORMAL;
    }
    if (key == K_length) {
        *out = v_num(0);
        return C_NORMAL;
    }
    if (key == K_cssText) {
        *out = attr_or_empty(n, "style");
        return C_NORMAL;
    }
    /* methods live on the prototype */
    if (own_prop(StyleProto, key)) {
        *handled = 0;
        return C_NORMAL;
    }
    char prop[64], val[512];
    css_name(key, prop, sizeof(prop));
    if (o->magic == 1) {
        if (computed_value(n, prop, val)) {
            *out = v_str(str_c(val));
            return C_NORMAL;
        }
    }
    char style[4096] = "";
    attr(n, "style", style, sizeof(style));
    style_lookup(style, prop, val, sizeof(val));
    *out = v_str(str_c(val));
    return C_NORMAL;
}

static int style_set(JsObj *o, JsStr *key, Value v, int *handled) {
    Node *n = o->node;
    if (!n || o->magic == 1) {
        *handled = o->magic == 1; /* computed styles are read-only */
        return C_NORMAL;
    }
    JsStr *s = S_empty;
    if (!is_nullish(v)) TRY(to_string(v, &s));
    if (key == K_cssText) {
        set_attribute(n, "style", s->s);
        return C_NORMAL;
    }
    char prop[64];
    css_name(key, prop, sizeof(prop));
    style_put(n, prop, s->s);
    return C_NORMAL;
}

/* style.setProperty / getPropertyValue / removeProperty: magic 0, 1, 2 */
NATIVE(style_method) {
    UNUSED;
    if (this_v.t != V_OBJ || this_v.u.o->cls != CL_STYLE || !this_v.u.o->node) {
        *ret = v_undef();
        return C_NORMAL;
    }
    Node *n = this_v.u.o->node;
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    int mode = self->magic & 0xFFFF;
    if (mode == 0) {
        JsStr *v;
        TRY(arg_string(args, argc, 1, &v));
        if (this_v.u.o->magic != 1) style_put(n, name->s, v->s);
        *ret = v_undef();
    } else if (mode == 1) {
        char val[512], style[4096] = "";
        if (this_v.u.o->magic == 1 && computed_value(n, name->s, val)) {
            *ret = v_str(str_c(val));
            return C_NORMAL;
        }
        attr(n, "style", style, sizeof(style));
        style_lookup(style, name->s, val, sizeof(val));
        *ret = v_str(str_c(val));
    } else {
        style_put(n, name->s, NULL);
        *ret = v_str(S_empty);
    }
    return C_NORMAL;
}

/* The class list as words. */
static int class_words(Node *n, char words[][64], int max) {
    char buf[1024] = "";
    attr(n, "class", buf, sizeof(buf));
    int count = 0;
    for (const char *p = buf; *p && count < max;) {
        while (is_space(*p)) p++;
        int k = 0;
        while (*p && !is_space(*p)) {
            if (k < 63) words[count][k++] = *p;
            p++;
        }
        words[count][k] = 0;
        if (k) count++;
    }
    return count;
}

static void set_class_words(Node *n, char words[][64], int count) {
    Buf b = {0};
    for (int i = 0; i < count; i++) {
        if (i) buf_ch(&b, ' ');
        buf_c(&b, words[i]);
    }
    set_attribute(n, "class", b.p ? b.p : "");
    free(b.p);
}

/* magic: 0 add, 1 remove, 2 toggle, 3 contains, 4 replace, 5 item, 6 forEach */
NATIVE(classlist_method) {
    UNUSED;
    Node *n = this_v.t == V_OBJ && this_v.u.o->cls == CL_CLASSLIST ? this_v.u.o->node : NULL;
    if (!n) return throw_type("Illegal invocation", NULL, NULL);
    static char words[64][64];
    int count = class_words(n, words, 64), mode = self->magic & 0xFFFF;
    if (mode == 5) {
        double i;
        TRY(arg_int(args, argc, 0, 0, &i));
        *ret = i >= 0 && i < count ? v_str(str_c(words[(int)i])) : v_null();
        return C_NORMAL;
    }
    if (mode == 6) {
        Value fn = ARG(0);
        if (!is_callable(fn)) return throw_type("callback is not a function", NULL, NULL);
        for (int i = 0; i < count; i++) {
            Value cb[2] = {v_str(str_c(words[i])), v_num(i)}, r;
            TRY(call_function(fn.u.o, v_undef(), cb, 2, &r));
        }
        *ret = v_undef();
        return C_NORMAL;
    }
    int changed = 0, result = 0;
    for (int a = 0; a < (mode == 2 || mode == 3 || mode == 4 ? 1 : argc); a++) {
        JsStr *w;
        TRY(arg_string(args, argc, a, &w));
        int at = -1;
        for (int i = 0; i < count; i++) {
            if ((int)strlen(words[i]) == w->len && !memcmp(words[i], w->s, (size_t)w->len)) at = i;
        }
        int want = mode == 0 ? 1 : mode == 1 ? 0 : mode == 2 ? (argc > 1 ? to_boolean(args[1]) : at < 0) : -1;
        if (mode == 3) {
            *ret = v_bool(at >= 0);
            return C_NORMAL;
        }
        if (mode == 4) {
            JsStr *with;
            TRY(arg_string(args, argc, 1, &with));
            if (at >= 0 && with->len < 64) {
                memcpy(words[at], with->s, (size_t)with->len);
                words[at][with->len] = 0;
                changed = result = 1;
            }
            break;
        }
        if (want == 1 && at < 0 && count < 64 && w->len < 64) {
            memcpy(words[count], w->s, (size_t)w->len);
            words[count++][w->len] = 0;
            changed = 1;
        } else if (want == 0 && at >= 0) {
            memmove(words[at], words[at + 1], sizeof(words[0]) * (size_t)(count - at - 1));
            count--;
            changed = 1;
        }
        result = want == 1;
    }
    if (changed) set_class_words(n, words, count);
    *ret = mode == 2 || mode == 4 ? v_bool(result) : v_undef();
    return C_NORMAL;
}

static int classlist_get(JsObj *o, JsStr *key, Value *out, int *handled) {
    Node *n = o->node;
    if (!n) {
        *handled = 0;
        return C_NORMAL;
    }
    char words[64][64];
    if (key == K_length) {
        *out = v_num(class_words(n, words, 64));
        return C_NORMAL;
    }
    if (key == K_value) {
        *out = attr_or_empty(n, "class");
        return C_NORMAL;
    }
    if (key->index >= 0) {
        int count = class_words(n, words, 64);
        *out = key->index < count ? v_str(str_c(words[key->index])) : v_undef();
        return C_NORMAL;
    }
    *handled = 0;
    return C_NORMAL;
}

/* data-foo-bar <-> fooBar */
static void data_name(JsStr *key, char name[96]) {
    strcpy(name, "data-");
    int k = 5;
    for (int i = 0; i < key->len && k < 94; i++) {
        char c = key->s[i];
        if (c >= 'A' && c <= 'Z') {
            name[k++] = '-';
            name[k++] = (char)(c + 32);
        } else {
            name[k++] = c;
        }
    }
    name[k] = 0;
}

static int dataset_get(JsObj *o, JsStr *key, Value *out, int *handled) {
    Node *n = o->node;
    if (!n || own_prop(ObjectProto, key)) {
        *handled = 0;
        return C_NORMAL;
    }
    char name[96];
    data_name(key, name);
    Value v = attr_value(n, name);
    *out = v.t == V_NULL ? v_undef() : v;
    return C_NORMAL;
}

static int dataset_set(JsObj *o, JsStr *key, Value v, int *handled) {
    Node *n = o->node;
    if (!n) {
        *handled = 0;
        return C_NORMAL;
    }
    char name[96];
    data_name(key, name);
    JsStr *s;
    TRY(to_string(v, &s));
    set_attribute(n, name, s->s);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- storage */

/* localStorage / sessionStorage; kept between pages by storage.c. */
static void storage_drop(JsObj *st, int at) {
    const Value *e = st->target->extra;
    Value key = e[2 * at];
    if (key.t == V_STR && e[2 * at + 1].t == V_STR) storage_bytes[st == session_storage] -= (size_t)key.u.s->len + (size_t)e[2 * at + 1].u.s->len;
    map_remove(st->target, at);
    storage_changed(st, key);
}
static int storage_put(JsObj *st, JsStr *key, JsStr *v) {
    int at = map_find(st->target, v_str(key));
    size_t *bytes = &storage_bytes[st == session_storage], had = at >= 0 ? (size_t)key->len + (size_t)((Value *)st->target->extra)[2 * at + 1].u.s->len : 0;
    if (*bytes - had + (size_t)key->len + (size_t)v->len > STORAGE_MOST) return throw_dom("QuotaExceededError", "Failed to execute 'setItem' on 'Storage': the site has stored as much as it may (5 MB).");
    if (at >= 0 && ((Value *)st->target->extra)[2 * at + 1].u.s->len == v->len && !memcmp(((Value *)st->target->extra)[2 * at + 1].u.s->s, v->s, (size_t)v->len)) return C_NORMAL;
    *bytes += (size_t)key->len + (size_t)v->len - had;
    map_put(st->target, v_str(key), v_str(v));
    storage_changed(st, v_str(key));
    return C_NORMAL;
}
NATIVE(storage_method) {
    UNUSED;
    JsObj *st = this_v.t == V_OBJ && this_v.u.o->cls == CL_STORAGE ? this_v.u.o : NULL;
    if (!st) return throw_type("Illegal invocation", NULL, NULL);
    JsObj *map = st->target;
    int mode = self->magic & 0xFFFF; /* 0 getItem, 1 setItem, 2 removeItem, 3 clear, 4 key */
    if (mode == 3) {
        map_clear(map);
        storage_bytes[st == session_storage] = 0;
        storage_changed(st, v_undef());
        *ret = v_undef();
        return C_NORMAL;
    }
    if (mode == 4) {
        double i;
        TRY(arg_int(args, argc, 0, 0, &i));
        Value *e = map->extra;
        int seen = 0;
        for (int k = 0; k < map->extra_len; k++) {
            if (e[2 * k].t == V_UNDEF && e[2 * k + 1].t == V_NULL) continue;
            if (seen++ == (int)i) {
                *ret = e[2 * k];
                return C_NORMAL;
            }
        }
        *ret = v_null();
        return C_NORMAL;
    }
    JsStr *key;
    TRY(arg_string(args, argc, 0, &key));
    Value kv = v_str(key);
    int at = map_find(map, kv);
    if (mode == 0) {
        *ret = at >= 0 ? ((Value *)map->extra)[2 * at + 1] : v_null();
    } else if (mode == 1) {
        JsStr *v;
        TRY(arg_string(args, argc, 1, &v));
        TRY(storage_put(st, key, v));
        *ret = v_undef();
    } else {
        if (at >= 0) storage_drop(st, at);
        *ret = v_undef();
    }
    return C_NORMAL;
}

static int storage_get(JsObj *o, JsStr *key, Value *out, int *handled) {
    if (key == K_length) {
        *out = v_num(map_size(o->target));
        return C_NORMAL;
    }
    if (own_prop(StorageProto, key) || own_prop(ObjectProto, key)) {
        *handled = 0;
        return C_NORMAL;
    }
    int at = map_find(o->target, v_str(key));
    *out = at >= 0 ? ((Value *)o->target->extra)[2 * at + 1] : v_undef();
    return C_NORMAL;
}

/* delete el.dataset.x, delete localStorage.x */
static int dom_delete(JsObj *o, JsStr *key, int *handled) {
    if (o->cls == CL_DATASET && o->node) {
        char name[96];
        data_name(key, name);
        *handled = has_attr(o->node, name);
        if (*handled) remove_attribute(o->node, name);
    } else if (o->cls == CL_STORAGE) {
        int at = map_find(o->target, v_str(key));
        *handled = at >= 0;
        if (at >= 0) storage_drop(o, at);
    }
    return C_NORMAL;
}

/* The names of what they hold. */
static int dom_keys(JsObj *o, JsObj *out) {
    if (o->cls == CL_STORAGE) {
        for (int i = 0; i < o->target->extra_len; i++)
            if (!map_gone(o->target, i)) arr_push(out, map_item(o->target, i, 0));
        return C_NORMAL;
    }
    JsStr *names[256];
    int count = o->node ? ce_names(o->node, names, 256) : 0;
    for (int i = 0; i < count; i++) {
        const char *s = names[i]->s;
        if (strncmp(s, "data-", 5)) continue;
        Buf b = {0};
        for (s += 5; *s; s++) {
            if (*s == '-' && s[1] >= 'a' && s[1] <= 'z') buf_ch(&b, (char)(*++s - 32));
            else buf_ch(&b, *s);
        }
        arr_push(out, v_str(buf_done(&b)));
    }
    return C_NORMAL;
}

static JsObj *storage_new(void) {
    JsObj *st = obj_new_raw(CL_STORAGE, StorageProto);
    st->target = obj_new_raw(CL_MAP, MapProto);
    return st;
}

/* ---------------------------------------------------------------- node properties */

/* a list of nodes: an array that says it is a NodeList or HTMLCollection */
static JsObj *new_list(int collection) {
    JsObj *a = new_array(0);
    Prop *c = own_prop(global_obj, collection ? K_HTMLCollection : K_NodeList);
    Prop *p = c && c->v.t == V_OBJ ? own_prop(c->v.u.o, S_prototype) : NULL;
    if (p && p->v.t == V_OBJ) a->proto = p->v.u.o;
    return a;
}

static int node_list(Node *n, int elements_only, Value *out) {
    JsObj *a = new_list(elements_only);
    for (Node *c = n->first; c; c = c->next) {
        if (!elements_only || c->type == NODE_ELEMENT) arr_push(a, wrap_v(c));
    }
    *out = v_obj(a);
    return C_NORMAL;
}

static Node *element_sibling(Node *n, int forward) {
    for (Node *s = forward ? n->next : n->prev; s; s = forward ? s->next : s->prev) {
        if (s->type == NODE_ELEMENT) return s;
    }
    return NULL;
}

static Node *element_child(Node *n, int last) {
    for (Node *c = last ? n->last : n->first; c; c = last ? c->prev : c->next) {
        if (c->type == NODE_ELEMENT) return c;
    }
    return NULL;
}

static int collect_tag(Node *root, const char *tag, Value *out) {
    JsObj *a = new_list(1);
    for (Node *d = root; d; d = next_in_tree(d, root)) {
        if (d->type == NODE_ELEMENT && is(d->tag, tag)) arr_push(a, wrap_v(d));
    }
    *out = v_obj(a);
    return C_NORMAL;
}

static JsObj *location_obj;

/* Attributes reflected as properties: property name -> attribute name. */
static const char *reflected(JsStr *key) {
    if (key == K_htmlFor) return "for";
    if (key == K_name) return "name";
    if (key == K_alt) return "alt";
    if (key == K_placeholder) return "placeholder";
    if (key == K_rel) return "rel";
    if (key == K_target) return "target";
    if (key == K_action) return "action";
    if (key == K_method) return "method";
    if (key == K_lang) return "lang";
    if (key == K_dir) return "dir";
    if (key == K_role) return "role";
    if (key == K_content) return "content";
    if (key == K_label) return "label";
    return NULL;
}

static Value resolved_attr(Node *n, const char *name) {
    char raw[2048];
    if (!attr(n, name, raw, sizeof(raw))) return v_str(S_empty);
    if (!strncasecmp(raw, "data:", 5)) return attr_value(n, name);
    char full[2048];
    resolve_url(base_url, raw, full, sizeof(full));
    return v_str(str_c(full));
}

static int select_option(Node *select, int index, Node **out) {
    int i = 0;
    *out = NULL;
    for (Node *o = select; o; o = next_in_tree(o, select)) {
        if (o->type == NODE_ELEMENT && is(o->tag, "option")) {
            if (i == index) {
                *out = o;
                return 1;
            }
            i++;
        }
    }
    return 0;
}

static int make_attributes(JsObj *o, Value *out);
static void set_url_parts(JsObj *o, const char *url);

static int is_url_part(JsStr *key) {
    return key == K_protocol || key == K_host || key == K_hostname || key == K_port || key == K_pathname || key == K_search ||
           key == K_hash || key == K_origin;
}

static int iframe_content(Node *n, int document_too, Value *out); /* (js_frames.c) */
static void frames_js_init(JsObj *w);
static void frames_js_mark(void);

static Value attribute_handler(JsObj *target, Node *n, JsStr *type);

/* element.onclick where only the attribute onclick="..." says it. */
static int attribute_on(JsObj *o, JsStr *key, Value *out) {
    if (!o->node || o->node->type != NODE_ELEMENT || own_prop(o, key)) return 0;
    *out = attribute_handler(o, o->node, intern_c(key->s + 2));
    return is_callable(*out);
}

static int node_get(JsObj *o, Node *n, JsStr *key, Value *out, int *handled) {
    if ((key == K_contentWindow || key == K_contentDocument) && n->type == NODE_ELEMENT && is(n->tag, "iframe"))
        return iframe_content(n, key == K_contentDocument, out);
    if (is_url_part(key) && n->type == NODE_ELEMENT && (is(n->tag, "a") || is(n->tag, "area"))) {
        /* a link's address in parts, as location has (a common way to take a URL apart) */
        Value href = resolved_attr(n, "href");
        JsStr *s = href.t == V_STR ? href.u.s : S_empty;
        JsObj *parts = new_object();
        set_url_parts(parts, s->s);
        Prop *p = own_prop(parts, key);
        *out = p ? p->v : v_str(S_empty);
        if (!s->len && key != K_pathname) *out = v_str(S_empty);
        return C_NORMAL;
    }
    int el = n->type == NODE_ELEMENT;
    int other = other_document(n), doc = n == document || other;
    if (key == K_nodeType) *out = v_num(doc ? 9 : el ? (n->tag[0] == '#' ? 11 : 1) : n->type);
    else if (key == K_nodeName || key == K_tagName || key == K_localName) {
        if (!el) *out = key == K_nodeName ? v_str(intern_c(n->type == NODE_COMMENT ? "#comment" : "#text")) : v_undef();
        else if (doc) *out = key == K_nodeName ? v_str(intern_c("#document")) : v_undef();
        else if (n->tag[0] == '#') *out = key == K_nodeName ? v_str(intern_c("#document-fragment")) : v_undef();
        else {
            char up[TAG_MAX];
            int k = 0;
            for (; n->tag[k]; k++) up[k] = key == K_localName ? n->tag[k] : (char)toupper((unsigned char)n->tag[k]);
            up[k] = 0;
            *out = v_str(intern_c(up));
        }
    } else if (key == K_parentNode) *out = wrap_v(n->parent);
    else if (key == K_parentElement) *out = n->parent && n->parent->tag[0] != '#' ? wrap_v(n->parent) : v_null();
    else if (key == K_childNodes) return node_list(n, 0, out);
    else if (key == K_children) return node_list(n, 1, out);
    else if (key == K_firstChild) *out = wrap_v(n->first);
    else if (key == K_lastChild) *out = wrap_v(n->last);
    else if (key == K_firstElementChild) *out = wrap_v(element_child(n, 0));
    else if (key == K_lastElementChild) *out = wrap_v(element_child(n, 1));
    else if (key == K_nextSibling) *out = wrap_v(n->next);
    else if (key == K_previousSibling) *out = wrap_v(n->prev);
    else if (key == K_nextElementSibling) *out = wrap_v(element_sibling(n, 1));
    else if (key == K_previousElementSibling) *out = wrap_v(element_sibling(n, 0));
    else if (key == K_childElementCount) {
        int c = 0;
        for (Node *k = n->first; k; k = k->next) c += k->type == NODE_ELEMENT;
        *out = v_num(c);
    } else if (key == K_ownerDocument) {
        Node *top = n;
        while (top->parent) top = top->parent;
        *out = doc ? v_null() : wrap_v(other_document(top) ? top : document);
    } else if (key == K_isConnected) {
        Node *top = n;
        while (top->parent) top = top->parent;
        *out = v_bool(top == document || other_document(top));
    }
    else if (key == K_namespaceURI) *out = el && n->tag[0] != '#' ? v_str(intern_c(proto_for_node(n) == SVGElementProto ? "http://www.w3.org/2000/svg" : "http://www.w3.org/1999/xhtml")) : v_null();
    else if (key == K_prefix) *out = v_null();
    else if (!el && (key == K_textContent || key == K_nodeValue || key == K_data || key == K_wholeText)) *out = v_str(str_new(n->text ? n->text : "", n->text_len));
    else if (key == K_textContent || key == K_innerText || key == K_outerText || key == K_nodeValue || key == K_data || key == K_text) {
        if (key == K_data && el) { /* (an <object>'s) */
            *out = resolved_attr(n, "data");
            return C_NORMAL;
        }
        if (doc && key != K_text) {
            *out = v_null();
            return C_NORMAL;
        }
        if (el && (key == K_nodeValue || key == K_data)) {
            *out = v_null();
            return C_NORMAL;
        }
        if (key == K_text && el && !is(n->tag, "script") && !is(n->tag, "option") && !is(n->tag, "a") && !is(n->tag, "title")) {
            *handled = 0;
            return C_NORMAL;
        }
        int shown = key == K_innerText || key == K_outerText;
        if (shown) ensure_layout();
        Buf b = {0};
        text_of(n, &b, shown);
        *out = v_str(buf_done(&b));
    } else if (!el) {
        if (key == K_length) *out = v_num(n->text_len);
        else *handled = 0;
    } else if (other) {
        Node *root = n->first;
        while (root && root->type != NODE_ELEMENT) root = root->next;
        if (key == K_documentElement) *out = wrap_v(root);
        else if (key == K_body || key == K_head) {
            Node *c = root && is(root->tag, "html") ? root->first : NULL;
            while (c && !(c->type == NODE_ELEMENT && is(c->tag, key == K_body ? "body" : "head"))) c = c->next;
            *out = wrap_v(c);
        } else if (key == K_title) {
            Node *t = root ? find_element(root, "title") : NULL;
            Buf b = {0};
            if (t) text_of(t, &b, 0);
            *out = v_str(buf_done(&b));
        } else if (key == K_defaultView || key == K_location || key == K_currentScript || key == K_fullscreenElement || key == K_activeElement) *out = v_null();
        else if (key == K_readyState) *out = v_str(intern_c("complete"));
        else if (key == K_URL || key == K_documentURI || key == K_baseURI) *out = v_str(str_c(current_url));
        else if (key == K_cookie || key == K_referrer || key == K_domain) *out = v_str(S_empty);
        else if (key == K_visibilityState) *out = v_str(intern_c("hidden"));
        else if (key == K_hidden) *out = v_bool(1);
        else if (key == K_characterSet || key == K_charset || key == K_inputEncoding) *out = v_str(intern_c("UTF-8"));
        else if (key == K_compatMode) *out = v_str(intern_c("CSS1Compat"));
        else if (key == K_forms) return collect_tag(n, "form", out);
        else if (key == K_images) return collect_tag(n, "img", out);
        else if (key == K_scripts) return collect_tag(n, "script", out);
        else if (key == K_links) return collect_tag(n, "a", out);
        else *handled = 0; /* (contentType is its own property) */
    } else if (doc) {
        if (key == K_body) *out = wrap_v(body_element);
        else if (key == K_head) *out = wrap_v(head_element);
        else if (key == K_documentElement) *out = wrap_v(html_element);
        else if (key == K_readyState) *out = v_str(intern_c(page_loaded ? "complete" : dom_interactive ? "interactive" : "loading"));
        else if (key == K_location) *out = location_obj ? v_obj(location_obj) : v_null();
        else if (key == K_cookie) {
            static char jar[8192];
            mutex_lock(&fetch_lock); /* (what is being fetched sets some, too) */
            cookie_header(current_url, CTX_SAME_SITE, 1, jar, sizeof(jar));
            mutex_unlock(&fetch_lock);
            *out = v_str(str_c(jar));
        }
        else if (key == K_URL || key == K_documentURI || key == K_baseURI) *out = v_str(str_c(current_url));
        else if (key == K_domain) {
            Value loc;
            TRY(get_value(v_obj(location_obj), intern_c("hostname"), &loc));
            *out = loc;
        } else if (key == K_referrer) *out = v_str(S_empty);
        else if (key == K_title) {
            Node *t = find_element(document, "title");
            Buf b = {0};
            if (t) text_of(t, &b, 0);
            *out = v_str(buf_done(&b));
        } else if (key == K_forms) return collect_tag(document, "form", out);
        else if (key == K_images) return collect_tag(document, "img", out);
        else if (key == K_scripts) return collect_tag(document, "script", out);
        else if (key == K_links) return collect_tag(document, "a", out);
        else if (key == K_activeElement) *out = wrap_v(focused_node ? focused_node : body_element);
        else if (key == K_defaultView) *out = v_obj(global_obj);
        else if (key == K_visibilityState) *out = v_str(intern_c(tab_hidden ? "hidden" : "visible"));
        else if (key == K_hidden) *out = v_bool(tab_hidden);
        else if (key == K_webkitVisibilityState) *out = v_str(intern_c(tab_hidden ? "hidden" : "visible"));
        else if (key == K_webkitHidden) *out = v_bool(tab_hidden);
        else if (key == K_characterSet || key == K_charset || key == K_inputEncoding) *out = v_str(intern_c("UTF-8"));
        else if (key == K_compatMode) *out = v_str(intern_c("CSS1Compat"));
        else if (key == K_contentType) *out = v_str(intern_c("text/html"));
        else if (key == K_currentScript) *out = wrap_v(current_script);
        else if (key == K_fullscreenElement) *out = v_null();
        else if (key == K_scrollTop || key == K_scrollLeft) *out = v_num(key == K_scrollTop ? page_scroll_y : 0);
        else *handled = 0;
    } else if (key == K_baseURI) *out = v_str(str_c(base_url));
    else if (key == K_content && is(n->tag, "template")) *out = wrap_v(template_content(n));
    else if (key == K_clientTop || key == K_clientLeft) {
        ensure_layout();
        *out = v_num(0);
    } else if (key == K_id) *out = attr_or_empty(n, "id");
    else if (key == K_attributes && n->type == NODE_ELEMENT) return make_attributes(o, out);
    else if (key == K_className) *out = attr_or_empty(n, "class");
    else if (key == K_classList) {
        Value cached;
        Prop *p = own_prop(o, intern_c("__classList"));
        if (p) cached = p->v;
        else {
            cached = v_obj(helper_object(ClassListProto, CL_CLASSLIST, n));
            prop_set_raw(o, intern_c("__classList"), cached, P_HIDDEN);
        }
        *out = cached;
    } else if (key == K_style) {
        Prop *p = own_prop(o, intern_c("__style"));
        if (p) *out = p->v;
        else {
            *out = v_obj(helper_object(StyleProto, CL_STYLE, n));
            prop_set_raw(o, intern_c("__style"), *out, P_HIDDEN);
        }
    } else if (key == K_dataset) {
        Prop *p = own_prop(o, intern_c("__dataset"));
        if (p) *out = p->v;
        else {
            *out = v_obj(helper_object(DatasetProto, CL_DATASET, n));
            prop_set_raw(o, intern_c("__dataset"), *out, P_HIDDEN);
        }
    } else if (key == K_innerHTML || key == K_outerHTML) {
        Buf b = {0};
        if (key == K_outerHTML) {
            Node holder;
            memset(&holder, 0, sizeof(holder));
            holder.first = holder.last = n;
            Node *saved_next = n->next;
            n->next = NULL;
            serialize(&holder, &b, 0);
            n->next = saved_next;
        } else {
            serialize(is(n->tag, "template") ? template_content(n) : n, &b, is(n->tag, "script") || is(n->tag, "style"));
        }
        *out = v_str(buf_done(&b));
    } else if (key == K_value) {
        if (is(n->tag, "select")) {
            Node *opt;
            if (select_option(n, n->selected_index, &opt)) {
                Value v = attr_value(opt, "value");
                if (v.t == V_NULL) {
                    Buf b = {0};
                    text_of(opt, &b, 0);
                    v = v_str(buf_done(&b));
                }
                *out = v;
            } else {
                *out = v_str(S_empty);
            }
        } else if (is(n->tag, "option")) {
            Value v = attr_value(n, "value");
            if (v.t == V_NULL) {
                Buf b = {0};
                text_of(n, &b, 0);
                v = v_str(buf_done(&b));
            }
            *out = v;
        } else if (is(n->tag, "input") || is(n->tag, "textarea")) {
            if (n->value) *out = v_str(str_c(n->value));
            else *out = attr_or_empty(n, "value");
        } else {
            *out = attr_or_empty(n, "value");
        }
    } else if (key == K_defaultValue) *out = attr_or_empty(n, "value");
    else if (key == K_checked) *out = v_bool(n->checked);
    else if (key == K_defaultChecked) *out = v_bool(has_attr(n, "checked"));
    else if (key == K_selected) {
        int is_sel = 0;
        if (is(n->tag, "option")) {
            Node *sel = n->parent;
            while (sel && !is(sel->tag, "select")) sel = sel->parent;
            Node *opt;
            is_sel = sel && select_option(sel, sel->selected_index, &opt) && opt == n;
        }
        *out = v_bool(is_sel);
    } else if (key == K_disabled || key == K_hidden || key == K_readOnly || key == K_required || key == K_multiple) {
        *out = v_bool(has_attr(n, key == K_readOnly ? "readonly" : key->s));
    } else if (key == K_length) {
        int count = 0;
        for (Node *d = n; d; d = next_in_tree(d, n)) count += d->type == NODE_ELEMENT && is(d->tag, "option");
        *out = v_num(count);
    } else if (key == K_selectedIndex) *out = v_num(n->selected_index);
    else if (key == K_options) {
        JsObj *a = new_array(0);
        for (Node *d = n; d; d = next_in_tree(d, n)) {
            if (d->type == NODE_ELEMENT && is(d->tag, "option")) arr_push(a, wrap_v(d));
        }
        prop_set_raw(a, K_selectedIndex, v_num(n->selected_index), 0);
        *out = v_obj(a);
    } else if (key == K_type) {
        Value v = attr_value(n, "type");
        if (v.t == V_NULL) v = v_str(intern_c(is(n->tag, "input") ? "text" : is(n->tag, "button") ? "submit" : is(n->tag, "select") ? "select-one" : ""));
        *out = v;
    } else if (key == K_href) *out = resolved_attr(n, "href");
    else if (key == K_src) *out = resolved_attr(n, "src");
    else if (key == K_title) *out = attr_or_empty(n, "title");
    else if (key == K_form) {
        Node *f = n->parent;
        while (f && !is(f->tag, "form")) f = f->parent;
        *out = wrap_v(f);
    } else if (key == K_elements) {
        JsObj *a = new_array(0);
        for (Node *d = n; d; d = next_in_tree(d, n)) {
            if (d->type == NODE_ELEMENT && (is(d->tag, "input") || is(d->tag, "select") || is(d->tag, "textarea") || is(d->tag, "button"))) {
                arr_push(a, wrap_v(d));
                char name[128];
                if (attr(d, "name", name, sizeof(name)) && name[0]) prop_set_raw(a, intern_c(name), wrap_v(d), P_HIDDEN);
            }
        }
        *out = v_obj(a);
    } else if (key == K_offsetWidth || key == K_clientWidth || key == K_scrollWidth) {
        ensure_layout();
        int inner = n->w - n->style.border[1] - n->style.border[3];
        *out = v_num(n->style.display == D_NONE || (n->style.display == D_INLINE && key != K_offsetWidth) ? 0
                     : key == K_offsetWidth ? n->w
                     : n == html_element ? PAGE_VIEW_W
                     : key == K_scrollWidth && cuts_off(n) && n->scroll_w > inner ? n->scroll_w : inner);
    } else if (key == K_offsetHeight || key == K_clientHeight || key == K_scrollHeight) {
        ensure_layout();
        int inner = n->h - n->style.border[0] - n->style.border[2], page = n == html_element || n == body_element;
        *out = v_num(n->style.display == D_NONE || (n->style.display == D_INLINE && key != K_offsetHeight) ? 0
                     : key == K_offsetHeight ? n->h
                     : page ? (key == K_scrollHeight ? (page_height > PAGE_VIEW_H ? page_height : PAGE_VIEW_H) : n == html_element ? PAGE_VIEW_H : inner)
                     : key == K_scrollHeight && cuts_off(n) && n->scroll_h > inner ? n->scroll_h : inner);
    } else if (key == K_offsetTop || key == K_offsetLeft || key == K_offsetParent) {
        ensure_layout();
        Node *p = NULL; /* the box its offsets are from */
        if (n != body_element && n != html_element && n->style.position != P_FIXED && n->style.display != D_NONE && contains_node(document, n))
            for (p = n->parent; p && p != document && p != body_element && p->style.position == P_STATIC && !p->style.translated &&
                                !(n->style.position == P_STATIC && (is(p->tag, "td") || is(p->tag, "th") || is(p->tag, "table")));)
                p = p->parent;
        if (p == document) p = NULL;
        if (key == K_offsetParent) *out = p ? wrap_v(p) : v_null();
        else if (key == K_offsetTop) *out = v_num(n->y - (p && p != body_element ? p->y + p->style.border[0] : 0));
        else *out = v_num(n->x - (p && p != body_element ? p->x + p->style.border[3] : 0));
    } else if (key == K_scrollTop || key == K_scrollLeft) {
        ensure_layout();
        *out = v_num(n == html_element || n == body_element ? (key == K_scrollTop ? (js_scroll_to >= 0 ? js_scroll_to : page_scroll_y) : 0)
                     : key == K_scrollTop ? n->scroll_top : n->scroll_left);
    }
    else if (key == K_naturalWidth || key == K_naturalHeight) *out = v_num(n->img_state == 1 ? (key == K_naturalWidth ? n->img_w : n->img_h) : 0);
    else if (key == K_complete) *out = v_bool(n->img_state == 1 || n->img_state == 2 || !has_attr(n, "src"));
    else if ((key == K_width || key == K_height) && is(n->tag, "canvas")) {
        int w, h;
        canvas_size(n, &w, &h);
        *out = v_num(key == K_width ? w : h);
    } else if (key == K_width || key == K_height) {
        if (is(n->tag, "img") || is(n->tag, "video")) {
            int wide = key == K_width;
            Value given = attr_value(n, wide ? "width" : "height");
            if (contains_node(document, n)) ensure_layout();
            if (contains_node(document, n) && n->w > 0) *out = v_num(wide ? n->w - frame_h(n, n->w) : n->h - frame_v(n, n->w));
            else if (given.t == V_STR && atoi(given.u.s->s) > 0) *out = v_num(atoi(given.u.s->s));
            else *out = v_num(is(n->tag, "img") && n->img_state == 1 ? (wide ? n->img_w : n->img_h) : 0); /* (not shown: its own size) */
        } else {
            *handled = 0;
        }
    } else if (key == K_tabIndex) {
        Value v = attr_value(n, "tabindex");
        double d = 0;
        if (v.t == V_STR) d = str_to_number(v.u.s);
        *out = v_num(is_nan(d) ? 0 : d);
    } else if (key == K_colSpan || key == K_rowSpan) {
        Value v = attr_value(n, key == K_colSpan ? "colspan" : "rowspan");
        *out = v_num(v.t == V_STR ? str_to_number(v.u.s) : 1);
    } else if (key == K_maxLength) {
        Value v = attr_value(n, "maxlength");
        *out = v_num(v.t == V_STR ? str_to_number(v.u.s) : -1);
    } else {
        const char *a = reflected(key);
        if (a) *out = attr_or_empty(n, a);
        else *handled = 0;
    }
    return C_NORMAL;
}

static int navigate_to_value(Value v) {
    JsStr *s;
    TRY(to_string(v, &s));
    char full[2048];
    resolve_url(base_url, s->s, full, sizeof(full));
    free(js_navigate);
    js_navigate = copy_of(full, (int)strlen(full));
    return C_NORMAL;
}

/* window.open: a new tab, if the user just clicked something (as other
   browsers do); scripts get null, as they cannot reach the page there. */
NATIVE(window_open) {
    (void)this_v;
    (void)self;
    *ret = v_null();
    if (!user_clicking || argc < 1) return C_NORMAL;
    JsStr *s;
    TRY(to_string(args[0], &s));
    char full[2048];
    resolve_url(base_url, s->s, full, sizeof(full));
    if (!strncasecmp(full, "http", 4)) tab_ask(TAB_OPEN, full);
    return C_NORMAL;
}

/* print(): the window that asks for the paper; only within some seconds of a click or a key. */
NATIVE(window_print) {
    (void)this_v, (void)self, (void)args, (void)argc;
    *ret = v_undef();
    if (user_clicked && uptime_ms() - user_clicked < 5000) print_asked = 1;
    return C_NORMAL;
}

/* Put a text on the clipboard, within some seconds of a click or a key: is it there? */
NATIVE(window_copy) {
    (void)this_v;
    (void)self;
    *ret = v_bool(0);
    if (!user_clicked || uptime_ms() - user_clicked > 5000 || argc < 1) return C_NORMAL;
    JsStr *s;
    TRY(to_string(args[0], &s));
    *ret = v_bool(gui_clipboard_set(s->s, (int)strlen(s->s)) == 0);
    return C_NORMAL;
}

static int node_set(JsObj *o, Node *n, JsStr *key, Value v, int *handled) {
    (void)o;
    int el = n->type == NODE_ELEMENT;
    JsStr *s = NULL;
    if (n == document) {
        if (key == K_title) {
            TRY(to_string(v, &s));
            Node *t = find_element(document, "title");
            if (!t) {
                t = new_node(NODE_ELEMENT, "title");
                if (t) append_child(head_element, t);
            }
            if (t) set_text_children(t, s->s, s->len);
        } else if (key == K_scrollTop) {
            double d;
            TRY(to_number(v, &d));
            page_scroll_to(d > 0 ? (int)d : 0);
        } else if (key == K_cookie) {
            TRY(to_string(v, &s));
            mutex_lock(&fetch_lock);
            cookie_set(current_url, s->s, 1);
            mutex_unlock(&fetch_lock);
        } else if (key == K_location) {
            return navigate_to_value(v);
        } else if (key == K_body) {
            *handled = 0;
        } else {
            *handled = 0;
        }
        return C_NORMAL;
    }
    if (other_document(n)) {
        if (key == K_title) {
            TRY(to_string(v, &s));
            Node *t = find_element(n, "title"), *h = find_element(n, "head");
            if (!t && h) {
                t = new_node(NODE_ELEMENT, "title");
                if (t) append_child(h, t);
            }
            if (t) set_text_children(t, s->s, s->len);
        } else if (key != K_textContent && key != K_nodeValue) *handled = 0;
        return C_NORMAL;
    }
    if (key == K_textContent || key == K_innerText || key == K_nodeValue || key == K_data || (key == K_text && el && !is(n->tag, "body"))) {
        if (is_nullish(v)) s = S_empty;
        else TRY(to_string(v, &s));
        if (!el) {
            int len;
            char *t = page_text(s->s, s->len, &len);
            if (t) {
                Value old = v_str(str_new(n->text ? n->text : "", n->text_len));
                free(n->text);
                n->text = t;
                n->text_len = len;
                text_changed(n, old);
            }
            if (n->type == NODE_TEXT) {
                if (n->parent) style_kids_changed(n->parent, n);
                page_touched(n);
            }
        } else if (key == K_data) {
            set_attribute(n, "data", s->s);
        } else if (key == K_nodeValue) {
            return C_NORMAL;
        } else {
            set_text_children(n, s->s, s->len);
        }
        return C_NORMAL;
    }
    if (!el) {
        *handled = 0;
        return C_NORMAL;
    }
    if (key == K_innerHTML) {
        if (is_nullish(v)) s = S_empty;
        else TRY(to_string(v, &s));
        if (is(n->tag, "template")) {
            Node *f = template_content(n);
            if (!f) return C_NORMAL;
            remove_all_children(f);
            insert_fragment(f, parse_fragment(s->s, s->len), NULL);
            return C_NORMAL;
        }
        remove_all_children(n);
        if (is(n->tag, "script") || is(n->tag, "style") || is(n->tag, "textarea")) {
            set_text_children(n, s->s, s->len);
        } else {
            insert_fragment(n, parse_fragment(s->s, s->len), NULL);
        }
        return C_NORMAL;
    }
    if (key == K_outerHTML) {
        TRY(to_string(v, &s));
        if (n->parent) {
            Node *parent = n->parent, *next = n->next;
            insert_fragment(parent, parse_fragment(s->s, s->len), next);
            detach_node(n);
            orphan_add(n);
        }
        return C_NORMAL;
    }
    if (key == K_scrollTop || key == K_scrollLeft) {
        double d;
        TRY(to_number(v, &d));
        int to = d > 0 ? d > 1e8 ? 100000000 : (int)d : 0;
        if (n == html_element || n == body_element) {
            if (key == K_scrollTop) page_scroll_to(to);
        } else {
            ensure_layout();
            scroll_element(n, key == K_scrollTop ? n->scroll_left : to, key == K_scrollTop ? to : n->scroll_top);
        }
        return C_NORMAL;
    }
    if (key == K_classList) {
        TRY(to_string(v, &s));
        set_attribute(n, "class", s->s);
        return C_NORMAL;
    }
    if (key == K_style) {
        TRY(to_string(v, &s));
        set_attribute(n, "style", s->s);
        return C_NORMAL;
    }
    if (key == K_value) {
        if (is_nullish(v)) s = S_empty;
        else TRY(to_string(v, &s));
        if (is(n->tag, "select")) {
            Node *opt;
            for (int i = 0; select_option(n, i, &opt); i++) {
                Value ov;
                TRY(node_get(wrap(opt), opt, K_value, &ov, handled));
                if (ov.t == V_STR && str_eq(ov.u.s, s)) {
                    n->selected_index = i;
                    break;
                }
            }
            *handled = 1;
        } else if (is(n->tag, "input") || is(n->tag, "textarea")) {
            int len;
            char *t = page_text(s->s, s->len, &len);
            if (t) {
                free(n->value);
                n->value = t;
            }
        } else {
            set_attribute(n, "value", s->s);
        }
        dom_dirty = 1;
        return C_NORMAL;
    }
    if (key == K_checked) {
        n->checked = to_boolean(v);
        dom_dirty = 1;
        return C_NORMAL;
    }
    if (key == K_selectedIndex) {
        double d;
        TRY(to_number(v, &d));
        n->selected_index = is_nan(d) || d < 0 ? 0 : (int)d;
        dom_dirty = 1;
        return C_NORMAL;
    }
    if (key == K_defaultValue) {
        TRY(to_string(v, &s));
        set_attribute(n, "value", s->s);
        return C_NORMAL;
    }
    if (key == K_disabled || key == K_hidden || key == K_readOnly || key == K_required || key == K_multiple || key == K_defaultChecked) {
        if (key == K_defaultChecked) key = K_checked;
        const char *name = key == K_readOnly ? "readonly" : key->s;
        if (to_boolean(v)) set_attribute(n, name, "");
        else remove_attribute(n, name);
        return C_NORMAL;
    }
    if (key == K_selected) {
        if (to_boolean(v)) {
            Node *sel = n->parent;
            while (sel && !is(sel->tag, "select")) sel = sel->parent;
            Node *opt;
            for (int i = 0; sel && select_option(sel, i, &opt); i++) {
                if (opt == n) sel->selected_index = i;
            }
            dom_dirty = 1;
        }
        return C_NORMAL;
    }
    const char *a = key == K_id ? "id" : key == K_className ? "class" : key == K_href ? "href" : key == K_src ? "src" : key == K_title ? "title"
                  : key == K_type ? "type" : key == K_tabIndex ? "tabindex" : key == K_colSpan ? "colspan" : key == K_rowSpan ? "rowspan"
                  : (key == K_width || key == K_height) && (is(n->tag, "img") || is(n->tag, "canvas") || is(n->tag, "video") || is(n->tag, "iframe")) ? key->s
                                                                                                                                                       : reflected(key);
    if (a) {
        if ((key == K_width || key == K_height) && is(n->tag, "canvas")) {
            double d;
            TRY(to_number(v, &d));
            v = v_num(d >= 0 && d < 2147483648.0 ? (double)(int)d : d < 0 ? (key == K_width ? 300 : 150) : 0);
        }
        TRY(to_string(v, &s));
        set_attribute(n, a, s->s);
        return C_NORMAL;
    }
    *handled = 0;
    return C_NORMAL;
}

/* element.attributes: a list of {name, value} (also by name). A snapshot,
   made at each use, rather than live. */
/* attributes.getNamedItem(name) (magic 0), attributes.item(i) (magic 1) */
NATIVE(attributes_method) {
    UNUSED;
    *ret = v_null();
    if (this_v.t != V_OBJ) return C_NORMAL;
    if ((self->magic & 0xFFFF) == 1) {
        Value v;
        TRY(get_index(this_v, ARG(0), &v));
        if (v.t == V_OBJ) *ret = v;
        return C_NORMAL;
    }
    JsStr *k;
    TRY(to_key(ARG(0), &k));
    Prop *p = own_prop(this_v.u.o, k);
    if (p && p->v.t == V_OBJ) *ret = p->v;
    return C_NORMAL;
}

/* The lists made last, used again while the element's attributes are the
   same (loops ask for element.attributes at every step). Forgotten at each
   garbage collection. */
static struct {
    JsObj *element, *list;
    char *text;
} attribute_lists[16];

static void attribute_lists_forget(void) {
    for (int i = 0; i < 16; i++) {
        attribute_lists[i].element = attribute_lists[i].list = NULL;
        free(attribute_lists[i].text);
        attribute_lists[i].text = NULL;
    }
}

static int build_attributes(JsObj *o, Value *out);

static int make_attributes(JsObj *o, Value *out) {
    const char *text = o->node && o->node->attrs ? o->node->attrs : "";
    int at = (int)((unsigned long long)o >> 6 & 15);
    if (attribute_lists[at].element == o && attribute_lists[at].text && !strcmp(attribute_lists[at].text, text)) {
        *out = v_obj(attribute_lists[at].list);
        return C_NORMAL;
    }
    TRY(build_attributes(o, out));
    text = o->node && o->node->attrs ? o->node->attrs : "";
    free(attribute_lists[at].text);
    attribute_lists[at].text = copy_of(text, (int)strlen(text));
    attribute_lists[at].element = o;
    attribute_lists[at].list = out->u.o;
    return C_NORMAL;
}

static int build_attributes(JsObj *o, Value *out) {
    Value names_fn, getter, names;
    TRY(get_value(v_obj(o), intern_c("getAttributeNames"), &names_fn));
    TRY(get_value(v_obj(o), intern_c("getAttribute"), &getter));
    JsObj *list = new_array(0);
    *out = v_obj(list);
    define_method(list, "getNamedItem", attributes_method, 1, 0);
    define_method(list, "item", attributes_method, 1, 1);
    if (!is_callable(names_fn) || !is_callable(getter)) return C_NORMAL;
    TRY(call_function(names_fn.u.o, v_obj(o), NULL, 0, &names));
    for (int i = 0; names.t == V_OBJ && i < names.u.o->alen; i++) {
        Value name = names.u.o->arr[i], value;
        TRY(call_function(getter.u.o, v_obj(o), &name, 1, &value));
        JsObj *a = new_object();
        prop_set_raw(a, S_name, name, 0);
        prop_set_raw(a, intern_c("value"), value, 0);
        prop_set_raw(a, intern_c("nodeName"), name, 0);
        prop_set_raw(a, intern_c("localName"), name, 0);
        prop_set_raw(a, intern_c("nodeValue"), value, 0);
        prop_set_raw(a, intern_c("nodeType"), v_num(2), 0);
        prop_set_raw(a, intern_c("specified"), v_bool(1), 0);
        prop_set_raw(a, intern_c("ownerElement"), v_obj(o), 0);
        arr_push(list, v_obj(a));
        JsStr *k;
        TRY(to_key(name, &k));
        if (k->index < 0) prop_set_raw(list, k, v_obj(a), P_HIDDEN);
    }
    return C_NORMAL;
}

static int dom_get(JsObj *o, JsStr *key, Value *out, int *handled) {
    *handled = 1;
    switch (o->cls) {
    case CL_NODE:
        if (o->node) return node_get(o, o->node, key, out, handled);
        break;
    case CL_STYLE: return style_get(o, key, out, handled);
    case CL_CLASSLIST: return classlist_get(o, key, out, handled);
    case CL_DATASET: return dataset_get(o, key, out, handled);
    case CL_STORAGE: return storage_get(o, key, out, handled);
    }
    *handled = 0;
    return C_NORMAL;
}

static int dom_set(JsObj *o, JsStr *key, Value v, int *handled);

/* The get / set (magic 1) half of a DOM property's accessor: self->this_val
   is the property's name. */
NATIVE(dom_accessor) {
    UNUSED;
    JsStr *key = self->this_val.u.s;
    *ret = v_undef();
    if (this_v.t != V_OBJ) return C_NORMAL;
    int handled = 0;
    if (self->magic & 0xFFFF) return dom_set(this_v.u.o, key, ARG(0), &handled); /* (read-only ones: nothing) */
    TRY(dom_get(this_v.u.o, key, ret, &handled));
    if (!handled) *ret = v_undef();
    return C_NORMAL;
}

/* Which interface has which property, as in browsers: scripts see them as
   accessors on the prototypes (and classes under them may have their own
   in front). */
static const char *const DOM_PROPS[][2] = {
    {"Node", "nodeType nodeName parentNode parentElement childNodes firstChild lastChild nextSibling previousSibling ownerDocument "
             "isConnected nodeValue textContent baseURI"},
    {"Element", "tagName localName namespaceURI prefix id className classList innerHTML outerHTML children firstElementChild "
                "lastElementChild childElementCount nextElementSibling previousElementSibling attributes clientWidth clientHeight "
                "clientTop clientLeft scrollTop scrollLeft scrollWidth scrollHeight role"},
    {"HTMLElement", "style dataset innerText outerText title hidden lang dir tabIndex offsetWidth offsetHeight offsetTop offsetLeft offsetParent"},
    {"SVGElement", "style dataset tabIndex"},
    {"CharacterData", "data length nextElementSibling previousElementSibling"},
    {"Text", "wholeText"},
    {"DocumentFragment", "children firstElementChild lastElementChild childElementCount"},
    {"ShadowRoot", "innerHTML activeElement"},
    {"Document", "body head documentElement readyState location cookie URL documentURI domain referrer title forms images links scripts "
                 "activeElement defaultView visibilityState hidden characterSet charset inputEncoding currentScript compatMode contentType "
                 "fullscreenElement children firstElementChild lastElementChild childElementCount webkitHidden webkitVisibilityState dir"},
    {"HTMLAnchorElement", "href target rel protocol host hostname port pathname search hash origin text type name"},
    {"HTMLAreaElement", "href target rel protocol host hostname port pathname search hash origin alt"},
    {"HTMLImageElement", "src alt width height naturalWidth naturalHeight complete name"},
    {"HTMLInputElement", "value defaultValue checked defaultChecked disabled readOnly required multiple type name placeholder maxLength form src alt width height"},
    {"HTMLTextAreaElement", "value defaultValue disabled readOnly required name placeholder maxLength form type"},
    {"HTMLSelectElement", "value disabled required multiple name options selectedIndex form type length"},
    {"HTMLOptionElement", "value disabled selected text label form"},
    {"HTMLOptGroupElement", "disabled label"},
    {"HTMLButtonElement", "value disabled name type form"},
    {"HTMLFormElement", "name action method target elements rel"},
    {"HTMLFieldSetElement", "disabled name form elements"},
    {"HTMLLabelElement", "htmlFor form"},
    {"HTMLOutputElement", "htmlFor form name"},
    {"HTMLScriptElement", "src type text"},
    {"HTMLStyleElement", "type disabled"},
    {"HTMLLinkElement", "href rel type disabled"},
    {"HTMLBaseElement", "href target"},
    {"HTMLMetaElement", "content name"},
    {"HTMLTitleElement", "text"},
    {"HTMLTemplateElement", "content"},
    {"HTMLIFrameElement", "src name width height contentWindow contentDocument"},
    {"HTMLCanvasElement", "width height"},
    {"HTMLVideoElement", "width height"},
    {"HTMLSourceElement", "src type"},
    {"HTMLEmbedElement", "src type width height"},
    {"HTMLObjectElement", "data type name width height form"},
    {"HTMLTrackElement", "src label"},
    {"HTMLParamElement", "name value"},
    {"HTMLDataElement", "value"},
    {"HTMLLIElement", "value"},
    {"HTMLMapElement", "name"},
    {"HTMLSlotElement", "name"},
    {"HTMLTableCellElement", "colSpan rowSpan"},
};

static void dom_accessors_make(void) {
    for (size_t i = 0; i < sizeof(DOM_PROPS) / sizeof(DOM_PROPS[0]); i++) {
        Prop *c = own_prop(global_obj, intern_c(DOM_PROPS[i][0]));
        Prop *pp = c && c->v.t == V_OBJ ? own_prop(c->v.u.o, S_prototype) : NULL;
        if (!pp || pp->v.t != V_OBJ) continue;
        JsObj *proto = pp->v.u.o;
        for (const char *s = DOM_PROPS[i][1]; *s;) {
            char name[32];
            int k = 0;
            while (*s && *s != ' ') name[k++] = *s++;
            while (*s == ' ') s++;
            name[k] = 0;
            JsStr *key = intern_c(name);
            if (own_prop(proto, key)) continue;
            JsObj *g = make_native(name, dom_accessor, 0, 0), *st = make_native(name, dom_accessor, 1, 1);
            g->this_val = st->this_val = v_str(key);
            Prop *p = prop_add(proto, key);
            p->flags = P_ACCESSOR;
            p->get = g;
            p->set = st;
        }
    }
}

static int dom_set(JsObj *o, JsStr *key, Value v, int *handled) {
    *handled = 1;
    switch (o->cls) {
    case CL_NODE:
        if (o->node) return node_set(o, o->node, key, v, handled);
        break;
    case CL_STYLE: return style_set(o, key, v, handled);
    case CL_DATASET: return dataset_set(o, key, v, handled);
    case CL_STORAGE: {
        if (own_prop(StorageProto, key)) break;
        JsStr *s;
        TRY(to_string(v, &s));
        return storage_put(o, key, s);
    }
    }
    *handled = 0;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- events */

/* The kinds of event: name, what it is under, and its own fields with
   what they start as ("0", "''", "null", "false"). What every event has
   (type, target, bubbles...) is kept under hidden names and read through
   accessors on Event.prototype. */
static const struct { const char *name, *parent, *fields; } EVENT_KINDS[] = {
    {"Event", NULL, ""},
    {"CustomEvent", "Event", "detail=null"},
    {"UIEvent", "Event", "view=null detail=0"},
    {"MouseEvent", "UIEvent", "screenX=0 screenY=0 clientX=0 clientY=0 pageX=0 pageY=0 offsetX=0 offsetY=0 x=0 y=0 movementX=0 movementY=0 "
                              "ctrlKey=false shiftKey=false altKey=false metaKey=false button=0 buttons=0 which=1 relatedTarget=null"},
    {"PointerEvent", "MouseEvent", "pointerId=1 width=1 height=1 pressure=0 tiltX=0 tiltY=0 pointerType='mouse' isPrimary=true"},
    {"WheelEvent", "MouseEvent", "deltaX=0 deltaY=0 deltaZ=0 deltaMode=0"},
    {"DragEvent", "MouseEvent", "dataTransfer=null"},
    {"KeyboardEvent", "UIEvent", "key='' code='' location=0 ctrlKey=false shiftKey=false altKey=false metaKey=false repeat=false "
                                 "isComposing=false keyCode=0 charCode=0 which=0"},
    {"FocusEvent", "UIEvent", "relatedTarget=null"},
    {"InputEvent", "UIEvent", "data=null inputType='' isComposing=false"},
    {"CompositionEvent", "UIEvent", "data=''"},
    {"ProgressEvent", "Event", "lengthComputable=false loaded=0 total=0"},
    {"ErrorEvent", "Event", "message='' filename='' lineno=0 colno=0 error=null"},
    {"PopStateEvent", "Event", "state=null"},
    {"HashChangeEvent", "Event", "oldURL='' newURL=''"},
    {"TransitionEvent", "Event", "propertyName='' elapsedTime=0 pseudoElement=''"},
    {"AnimationEvent", "Event", "animationName='' elapsedTime=0 pseudoElement=''"},
    {"StorageEvent", "Event", "key=null oldValue=null newValue=null url='' storageArea=null"},
    {"PageTransitionEvent", "Event", "persisted=false"},
    {"SubmitEvent", "Event", "submitter=null"},
    {"ClipboardEvent", "Event", "clipboardData=null"},
    {"PromiseRejectionEvent", "Event", "promise=null reason=null"},
    {"CloseEvent", "Event", "wasClean=false code=0 reason=''"},
    {"MediaQueryListEvent", "Event", "media='' matches=false"},
    {"MessageEvent", "Event", "data=null origin='' lastEventId='' source=null ports=null"},
    {"BeforeUnloadEvent", "Event", ""},
    {"SecurityPolicyViolationEvent", "Event", "blockedURI='' violatedDirective=''"},
};
#define EVENT_KIND_COUNT ((int)(sizeof(EVENT_KINDS) / sizeof(EVENT_KINDS[0])))
static JsObj *event_protos[EVENT_KIND_COUNT];

static int event_kind(const char *name) {
    for (int i = 0; i < EVENT_KIND_COUNT; i++)
        if (!strcmp(EVENT_KINDS[i].name, name)) return i;
    return 0;
}

/* The kind the browser's own events of a type are. */
static int event_kind_for(const char *type) {
    static const struct { const char *types, *kind; } table[] = {
        {" click auxclick contextmenu pointerdown pointerup pointermove pointerover pointerout pointerenter pointerleave pointercancel ", "PointerEvent"},
        {" dblclick mousedown mouseup mousemove mouseover mouseout mouseenter mouseleave ", "MouseEvent"},
        {" keydown keyup keypress ", "KeyboardEvent"},
        {" wheel ", "WheelEvent"},
        {" focus blur focusin focusout ", "FocusEvent"},
        {" input beforeinput ", "InputEvent"},
        {" submit ", "SubmitEvent"},
        {" popstate ", "PopStateEvent"},
        {" hashchange ", "HashChangeEvent"},
        {" pageshow pagehide ", "PageTransitionEvent"},
        {" progress loadstart loadend ", "ProgressEvent"},
        {" message messageerror ", "MessageEvent"},
        {" beforeunload ", "BeforeUnloadEvent"},
    };
    char want[80] = " ";
    strncat_safe(want, type, 70);
    strncat_safe(want, " ", 2);
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        if (strstr(table[i].types, want)) return event_kind(table[i].kind);
    return 0;
}

/* Give e the fields of its kind (and those under it), from opts or as they start. */
static int event_fields(JsObj *e, int kind, Value opts) {
    if (EVENT_KINDS[kind].parent) TRY(event_fields(e, event_kind(EVENT_KINDS[kind].parent), opts));
    for (const char *s = EVENT_KINDS[kind].fields; *s;) {
        char name[32], value[16];
        int k = 0;
        while (*s != '=') name[k++] = *s++;
        name[k] = 0;
        s++;
        k = 0;
        while (*s && *s != ' ') value[k++] = *s++;
        value[k] = 0;
        while (*s == ' ') s++;
        Value v = v_undef();
        JsStr *key = intern_c(name);
        if (opts.t == V_OBJ) TRY(get_value(opts, key, &v));
        if (v.t == V_UNDEF) {
            if (value[0] == '\'') {
                value[k - 1] = 0;
                v = v_str(intern_c(value + 1));
            } else v = value[0] == 'n' ? v_null() : value[0] == 'f' ? v_bool(0) : value[0] == 't' ? v_bool(1) : v_num(value[0] - '0');
        }
        prop_set_raw(e, key, v, 0);
    }
    return C_NORMAL;
}

static JsObj *event_make(int kind, JsStr *type, int bubbles, int cancelable) {
    JsObj *e = obj_new_raw(CL_EVENT, event_protos[kind] ? event_protos[kind] : EventProto);
    prop_set_raw(e, E_type, v_str(type), P_HIDDEN);
    prop_set_raw(e, E_bubbles, v_bool(bubbles), P_HIDDEN);
    prop_set_raw(e, E_cancelable, v_bool(cancelable), P_HIDDEN);
    prop_set_raw(e, E_time, v_num((double)uptime_ms()), P_HIDDEN);
    return e;
}

/* An event of the browser's own. */
static JsObj *new_event(const char *type, int bubbles, int cancelable) {
    int kind = event_kind_for(type);
    JsObj *e = event_make(kind, intern_c(type), bubbles, cancelable);
    event_fields(e, kind, v_undef());
    prop_set_raw(e, E_composed, v_bool(1), P_HIDDEN);
    prop_set_raw(e, intern_c("isTrusted"), v_bool(1), 0);
    return e;
}

/* event.type, .target...: self->this_val is the hidden name (magic: what
   it is when not set: 0 null, 1 false, 2 "", 3 zero) */
NATIVE(event_get) {
    UNUSED;
    Prop *p = this_v.t == V_OBJ ? own_prop(this_v.u.o, self->this_val.u.s) : NULL;
    int m = self->magic & 0xFFFF;
    *ret = p ? p->v : m == 1 ? v_bool(0) : m == 2 ? v_str(S_empty) : m == 3 ? v_num(0) : v_null();
    return C_NORMAL;
}

/* event.returnValue, event.cancelBubble (get, and set: magic | 4) */
NATIVE(event_old_flag) {
    UNUSED;
    int m = self->magic & 0xFFFF;
    *ret = v_undef();
    if (this_v.t != V_OBJ) return C_NORMAL;
    JsObj *e = this_v.u.o;
    JsStr *key = (m & 3) ? E_stop : E_prevented;
    if (!(m & 4)) {
        Prop *p = own_prop(e, key);
        *ret = v_bool((m & 3) ? p != NULL : !(p && to_boolean(p->v)));
    } else if ((m & 3) ? to_boolean(ARG(0)) : !to_boolean(ARG(0))) {
        prop_set_raw(e, key, v_bool(1), P_HIDDEN);
    }
    return C_NORMAL;
}

/* The listeners object of an event target (created on demand). */
static JsObj *listeners_of(JsObj *target, int create) {
    Prop *p = own_prop(target, K_listeners);
    if (p && p->v.t == V_OBJ) return p->v.u.o;
    if (!create) return NULL;
    JsObj *l = new_object();
    prop_set_raw(target, K_listeners, v_obj(l), P_HIDDEN);
    return l;
}

enum { L_ONCE = 1, L_CAPTURE = 2, L_PASSIVE = 4 };

/* magic: 0 add, 1 remove. A listener is [function, flags, signal]. */
NATIVE(event_listener) {
    UNUSED;
    JsObj *target = this_v.t == V_OBJ ? this_v.u.o : global_obj;
    JsStr *type;
    TRY(arg_string(args, argc, 0, &type));
    type = interned(type);
    Value fn = ARG(1), signal = v_undef();
    *ret = v_undef();
    if (fn.t != V_OBJ) return C_NORMAL;
    int flags = 0;
    if (ARG(2).t == V_OBJ) {
        Value o;
        TRY(get_value(ARG(2), intern_c("once"), &o));
        if (to_boolean(o)) flags |= L_ONCE;
        TRY(get_value(ARG(2), intern_c("capture"), &o));
        if (to_boolean(o)) flags |= L_CAPTURE;
        TRY(get_value(ARG(2), intern_c("passive"), &o));
        if (to_boolean(o)) flags |= L_PASSIVE;
        TRY(get_value(ARG(2), intern_c("signal"), &signal));
    } else if (to_boolean(ARG(2))) flags |= L_CAPTURE;
    JsObj *l = listeners_of(target, (self->magic & 0xFFFF) == 0);
    if (!l) return C_NORMAL;
    Prop *p = own_prop(l, type);
    JsObj *list;
    if (p && p->v.t == V_OBJ) list = p->v.u.o;
    else {
        if (self->magic & 0xFFFF) return C_NORMAL;
        list = new_array(0);
        prop_set_raw(l, type, v_obj(list), 0);
    }
    for (int i = 0; i < list->alen; i++) {
        JsObj *entry = list->arr[i].u.o;
        if (strict_equals(entry->arr[0], fn) && !(((int)entry->arr[1].u.n ^ flags) & L_CAPTURE)) {
            if (self->magic & 0xFFFF) {
                memmove(list->arr + i, list->arr + i + 1, sizeof(Value) * (size_t)(list->alen - i - 1));
                list->alen--;
                entry->arr[2] = v_bool(1); /* (taken off: not called by a dispatch going on) */
            }
            return C_NORMAL;
        }
    }
    if (self->magic & 0xFFFF) return C_NORMAL;
    JsObj *entry = new_array(3);
    arr_push(entry, fn);
    arr_push(entry, v_num(flags));
    arr_push(entry, signal.t == V_OBJ ? signal : v_undef());
    arr_push(list, v_obj(entry));
    return C_NORMAL;
}

/* Call one handler; errors are reported, not passed on (unless the script must stop). */
static int call_handler(Value fn, Value this_v, JsObj *event, int old_style) {
    Value ev = v_obj(event), r = v_undef();
    int code;
    if (is_callable(fn)) {
        Prop *what = old_style && this_v.t == V_OBJ && this_v.u.o == global_obj ? own_prop(event, K_error) : NULL;
        if (what) { /* window.onerror(message, address, line, column, error); true: it has been dealt with */
            Value five[5] = {v_undef(), v_undef(), v_undef(), v_undef(), what->v};
            static const char *names[] = {"message", "filename", "lineno", "colno"};
            for (int i = 0; i < 4; i++) TRY(get_value(ev, intern_c(names[i]), &five[i]));
            code = call_function(fn.u.o, this_v, five, 5, &r);
            if (code == C_NORMAL) r = v_bool(!(r.t == V_BOOL && r.u.b));
        } else {
            code = call_function(fn.u.o, this_v, &ev, 1, &r);
        }
    } else if (fn.t == V_OBJ) { /* an object with handleEvent */
        Value h;
        code = get_value(fn, S_handleEvent, &h);
        if (code == C_NORMAL && is_callable(h)) code = call_function(h.u.o, fn, &ev, 1, &r);
        else return 0;
    } else {
        return 0;
    }
    if (code == C_THROW) {
        if (js_abort) return -1;
        window_error(js_exception, NULL);
        js_errors++;
        js_exception = v_undef();
        return 0;
    }
    if (old_style && r.t == V_BOOL && !r.u.b) prop_set_raw(event, E_prevented, v_bool(1), P_HIDDEN); /* "return false" from an onxxx handler */
    return 0;
}

/* In such a handler the element's own properties can be named alone:
   oninput="total.textContent = value". (There is no `with` here: a name
   that is one of the element's is written as element.name.) */
static void handler_names(Buf *out, const char *code, JsObj *element) {
    int member = 0; /* after a dot */
    for (const char *p = code; *p;) {
        if (*p == '"' || *p == '\'' || *p == '`') {
            const char *q = p + 1;
            while (*q && *q != *p) q += *q == '\\' && q[1] ? 2 : 1;
            if (*q) q++;
            buf_add(out, p, (int)(q - p));
            p = q;
            member = 0;
            continue;
        }
        if ((*p >= '0' && *p <= '9') || *p == '_' || *p == '$' || (unsigned)((*p | 32) - 'a') < 26u) {
            const char *q = p;
            while ((*q >= '0' && *q <= '9') || *q == '_' || *q == '$' || (unsigned)((*q | 32) - 'a') < 26u) q++;
            const char *after = q;
            while (*after == ' ') after++;
            int has = 0;
            if (!member && !(*p >= '0' && *p <= '9') && *after != ':' && q - p < 40) {
                JsStr *name = intern(p, (int)(q - p));
                if (strcmp(name->s, "event") && has_prop(element, name, &has) != C_NORMAL) has = 0;
            }
            if (has) buf_c(out, "__element.");
            buf_add(out, p, (int)(q - p));
            p = q;
            member = 0;
            continue;
        }
        if (*p == '.') member = 1;
        else if (*p != ' ' && *p != '\n') member = 0;
        buf_add(out, p++, 1);
    }
}

/* The handler from an attribute such as onclick="...", compiled once. */
static Value attribute_handler(JsObj *target, Node *n, JsStr *type) {
    if (!n || n->type != NODE_ELEMENT) return v_undef();
    char name[64] = "on";
    strncat_safe(name, type->s, 60);
    static char code[8192];
    if (!attr(n, name, code, sizeof(code)) || !code[0]) return v_undef();
    char cache_name[80] = "__attr_";
    strncat_safe(cache_name, name, 70);
    JsStr *ck = intern_c(cache_name);
    Prop *cached = own_prop(target, ck);
    if (cached) return cached->v;
    Buf src = {0};
    buf_c(&src, "(function(event){var __element=this;");
    handler_names(&src, code, target);
    buf_c(&src, "\n})");
    Ast *program = parse_script(src.p, src.len);
    if (!program) { /* (a variable of its own is named so) */
        src.len = 0;
        buf_c(&src, "(function(event){");
        buf_c(&src, code);
        buf_c(&src, "\n})");
        program = parse_script(src.p, src.len);
    }
    free(src.p);
    Value fn = v_undef();
    if (program && program->list && program->list->type == N_EXPR) {
        Frame f;
        memset(&f, 0, sizeof(f));
        f.env = global_lex;
        f.var_env = global_env;
        f.this_v = v_obj(global_obj);
        if (eval(program->list->a, &f, &fn) != C_NORMAL) fn = v_undef();
    } else if (!program) {
        js_report(parse_error);
        js_errors++;
    }
    prop_set_raw(target, ck, fn, P_HIDDEN);
    return fn;
}

/* Call t's listeners for the event: capture 1 those asked for with capture, 0 the others. */
static int call_listeners(JsObj *t, JsObj *event, JsStr *type, JsStr *on_key, int capture, int phase) {
    prop_set_raw(event, E_currentTarget, v_obj(t), P_HIDDEN);
    prop_set_raw(event, E_phase, v_num(phase), P_HIDDEN);
    JsObj *l = listeners_of(t, 0);
    Prop *p = l ? own_prop(l, type) : NULL;
    if (p && p->v.t == V_OBJ && p->v.u.o->alen) {
        JsObj *list = p->v.u.o;
        /* a copy: handlers may add or remove listeners */
        JsObj *copy = new_array(list->alen);
        for (int k = 0; k < list->alen; k++) arr_push(copy, list->arr[k]);
        for (int k = 0; k < copy->alen; k++) {
            JsObj *entry = copy->arr[k].u.o;
            int flags = (int)entry->arr[1].u.n;
            if (((flags & L_CAPTURE) != 0) != capture || entry->arr[2].t == V_BOOL) continue;
            if (entry->arr[2].t == V_OBJ) { /* its AbortSignal */
                Value gone;
                if (get_value(entry->arr[2], intern_c("aborted"), &gone) == C_NORMAL && to_boolean(gone)) continue;
            }
            if (flags & L_ONCE) { /* remove before calling */
                for (int q = 0; q < list->alen; q++) {
                    if (list->arr[q].u.o == entry) {
                        memmove(list->arr + q, list->arr + q + 1, sizeof(Value) * (size_t)(list->alen - q - 1));
                        list->alen--;
                        break;
                    }
                }
            }
            if (flags & L_PASSIVE) prop_set_raw(event, E_passive, v_bool(1), P_HIDDEN);
            int r = call_handler(entry->arr[0], v_obj(t), event, 0);
            if (flags & L_PASSIVE) prop_set_raw(event, E_passive, v_bool(0), P_HIDDEN);
            if (r < 0) return -1;
            if (own_prop(event, E_stop_now)) break;
        }
    }
    if (capture || own_prop(event, E_stop_now)) return 0;
    /* on<type> property, or attribute */
    Prop *handler = own_prop(t, on_key);
    Value h = handler ? handler->v : v_undef();
    if (!handler && t->cls != CL_NODE && t != global_obj && get_value(v_obj(t), on_key, &h) != C_NORMAL) h = v_undef();
    if (!is_callable(h)) h = attribute_handler(t, t->cls == CL_NODE ? t->node : NULL, type);
    return is_callable(h) ? call_handler(h, v_obj(t), event, 1) : 0;
}

/* Dispatch an event at a target: down to it (the listeners that capture),
   then, if it bubbles, up to the document and window. Returns 1 if a
   handler called preventDefault(), 0 if not, -1 if the scripts must stop. */
static int dispatch_event(JsObj *target, JsObj *event) {
    Value type_v, bubbles;
    if (get_value(v_obj(event), K_type, &type_v) != C_NORMAL || type_v.t != V_STR) return 0;
    JsStr *type = interned(type_v.u.s);
    if (get_value(v_obj(event), intern_c("bubbles"), &bubbles) != C_NORMAL) return 0;
    prop_set_raw(event, E_target, v_obj(target), P_HIDDEN);
    if (event->cls != CL_EVENT) prop_set_raw(event, K_target, v_obj(target), 0);
    JsObj *path = new_array(16);
    arr_push(path, v_obj(target));
    if (target->cls == CL_NODE && target->node) {
        for (Node *p = target->node->parent; p; p = p->parent) arr_push(path, v_obj(wrap(p)));
        if (contains_node(document, target->node) && strcmp(type->s, "load")) arr_push(path, v_obj(global_obj));
    }
    prop_set_raw(event, E_path, v_obj(path), P_HIDDEN);
    char on_name[64] = "on";
    strncat_safe(on_name, type->s, 60);
    JsStr *on_key = intern_c(on_name);
    int bubble = to_boolean(bubbles), count = path->alen, r = 0;
    for (int i = count - 1; i > 0 && !r && !own_prop(event, E_stop); i--) r = call_listeners(path->arr[i].u.o, event, type, on_key, 1, 1);
    if (!r && !own_prop(event, E_stop)) r = call_listeners(target, event, type, on_key, 1, 2);
    if (!r && !own_prop(event, E_stop_now) && !(count > 1 && own_prop(event, E_stop))) r = call_listeners(target, event, type, on_key, 0, 2);
    for (int i = 1; bubble && i < count && !r && !own_prop(event, E_stop); i++) r = call_listeners(path->arr[i].u.o, event, type, on_key, 0, 3);
    prop_set_raw(event, E_phase, v_num(0), P_HIDDEN);
    prop_set_raw(event, E_currentTarget, v_null(), P_HIDDEN);
    if (r < 0) return -1;
    Prop *prevented = own_prop(event, E_prevented);
    return prevented && to_boolean(prevented->v);
}

/* magic: 0 preventDefault, 1 stopPropagation, 2 stopImmediatePropagation, 3 composedPath */
NATIVE(event_method) {
    UNUSED;
    *ret = v_undef();
    if (this_v.t != V_OBJ) return C_NORMAL;
    JsObj *e = this_v.u.o;
    int mode = self->magic & 0xFFFF;
    if (mode == 0) {
        Prop *c = own_prop(e, E_cancelable), *passive = own_prop(e, E_passive);
        if (c && to_boolean(c->v) && !(passive && to_boolean(passive->v))) prop_set_raw(e, E_prevented, v_bool(1), P_HIDDEN);
    } else if (mode == 3) {
        Prop *p = own_prop(e, E_path), *now = own_prop(e, E_currentTarget);
        JsObj *out = new_array(0);
        if (p && now && now->v.t == V_OBJ)
            for (int i = 0; i < p->v.u.o->alen; i++) arr_push(out, p->v.u.o->arr[i]);
        *ret = v_obj(out);
    } else {
        prop_set_raw(e, E_stop, v_bool(1), P_HIDDEN);
        if (mode == 2) prop_set_raw(e, E_stop_now, v_bool(1), P_HIDDEN);
    }
    return C_NORMAL;
}

/* new Event(type, {bubbles, cancelable...}) and the others (magic: which kind) */
NATIVE(event_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Please use the 'new' operator, this DOM object constructor cannot be called as a function", NULL, NULL);
    if (!argc) return throw_type("Failed to construct 'Event': 1 argument required, but only 0 present", NULL, NULL);
    JsStr *type;
    TRY(arg_string(args, argc, 0, &type));
    Value opts = ARG(1), b = v_undef(), c = v_undef(), composed = v_undef();
    if (opts.t == V_OBJ) {
        TRY(get_value(opts, intern_c("bubbles"), &b));
        TRY(get_value(opts, intern_c("cancelable"), &c));
        TRY(get_value(opts, intern_c("composed"), &composed));
    }
    int kind = self->magic & 0xFFFF;
    JsObj *e = event_make(kind, interned(type), to_boolean(b), to_boolean(c));
    TRY(event_fields(e, kind, opts));
    if (to_boolean(composed)) prop_set_raw(e, E_composed, v_bool(1), P_HIDDEN);
    prop_set_raw(e, intern_c("isTrusted"), v_bool(0), 0);
    *ret = v_obj(e);
    return C_NORMAL;
}

/* document.createEvent("MouseEvents") */
NATIVE(create_event) {
    UNUSED;
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    char want[40];
    int k = 0;
    for (; k < name->len && k < 39; k++) want[k] = name->s[k];
    if (k > 1 && (want[k - 1] == 's' || want[k - 1] == 'S')) k--; /* ("MouseEvents", "Events") */
    want[k] = 0;
    if (!strncasecmp(want, "HTMLEvent", 10)) strcpy(want, "Event");
    int kind = -1;
    for (int i = 0; i < EVENT_KIND_COUNT && kind < 0; i++)
        if (!strncasecmp(EVENT_KINDS[i].name, want, 40)) kind = i;
    if (kind < 0) return throw_error(ErrorProto, "NotSupportedError: Failed to execute 'createEvent' on 'Document': The provided event type is invalid");
    JsObj *e = event_make(kind, S_empty, 0, 0);
    TRY(event_fields(e, kind, v_undef()));
    prop_set_raw(e, intern_c("isTrusted"), v_bool(0), 0);
    *ret = v_obj(e);
    return C_NORMAL;
}

/* The old way to fill an event in: initEvent(type, bubbles, cancelable),
   and with more after that (magic: which) */
NATIVE(init_event) {
    UNUSED;
    *ret = v_undef();
    if (this_v.t != V_OBJ) return C_NORMAL;
    JsObj *e = this_v.u.o;
    JsStr *type;
    TRY(arg_string(args, argc, 0, &type));
    prop_set_raw(e, E_type, v_str(interned(type)), P_HIDDEN);
    prop_set_raw(e, E_bubbles, v_bool(to_boolean(ARG(1))), P_HIDDEN);
    prop_set_raw(e, E_cancelable, v_bool(to_boolean(ARG(2))), P_HIDDEN);
    static const char *const more[] = {"", "detail", "view detail", "view detail screenX screenY clientX clientY ctrlKey altKey shiftKey metaKey button relatedTarget",
                                       "view key location", "data origin lastEventId source"};
    int at = 3;
    for (const char *s = more[self->magic & 0xFFFF]; *s; at++) {
        char name[24];
        int k = 0;
        while (*s && *s != ' ') name[k++] = *s++;
        while (*s == ' ') s++;
        name[k] = 0;
        if (at < argc) prop_set_raw(e, intern_c(name), args[at], 0);
    }
    return C_NORMAL;
}

NATIVE(dispatch_event_native) {
    UNUSED;
    JsObj *target = this_v.t == V_OBJ ? this_v.u.o : global_obj;
    if (ARG(0).t != V_OBJ) return throw_type("Failed to execute 'dispatchEvent' on 'EventTarget': parameter 1 is not of type 'Event'", NULL, NULL);
    JsObj *e = ARG(0).u.o;
    Prop *again = own_prop(e, E_stop);
    if (again) { /* (dispatched before) */
        prop_delete(e, E_stop);
        prop_delete(e, E_stop_now);
    }
    int r = dispatch_event(target, e);
    if (r < 0) return C_THROW;
    *ret = v_bool(!r);
    return C_NORMAL;
}

static void events_start(JsObj *w) {
    for (int i = 0; i < EVENT_KIND_COUNT; i++) {
        event_protos[i] = i ? obj_new_raw(CL_OBJECT, event_protos[event_kind(EVENT_KINDS[i].parent)]) : EventProto;
        JsObj *c = make_ctor(EVENT_KINDS[i].name, event_ctor, 1, i, event_protos[i]);
        if (i) c->proto = own_prop(w, intern_c(EVENT_KINDS[event_kind(EVENT_KINDS[i].parent)].name))->v.u.o;
    }
    static const struct { const char *name; JsStr **key; int empty; } fields[] = {
        {"type", &E_type, 2}, {"target", &E_target, 0}, {"srcElement", &E_target, 0}, {"currentTarget", &E_currentTarget, 0},
        {"bubbles", &E_bubbles, 1}, {"cancelable", &E_cancelable, 1}, {"composed", &E_composed, 1}, {"defaultPrevented", &E_prevented, 1},
        {"eventPhase", &E_phase, 3}, {"timeStamp", &E_time, 3}};
    for (int i = 0; i < 10; i++) {
        define_getter(EventProto, fields[i].name, event_get, NULL, fields[i].empty);
        Prop *p = own_prop(EventProto, intern_c(fields[i].name));
        p->get->this_val = v_str(*fields[i].key);
        p->flags = P_ACCESSOR;
    }
    for (int i = 0; i < 2; i++) {
        const char *name = i ? "cancelBubble" : "returnValue";
        define_getter(EventProto, name, event_old_flag, event_old_flag, i);
        own_prop(EventProto, intern_c(name))->set->magic = (i | 4) | 1 << 16;
    }
    define_method(EventProto, "preventDefault", event_method, 0, 0);
    define_method(EventProto, "stopPropagation", event_method, 0, 1);
    define_method(EventProto, "stopImmediatePropagation", event_method, 0, 2);
    define_method(EventProto, "composedPath", event_method, 0, 3);
    static const char *phases[] = {"NONE", "CAPTURING_PHASE", "AT_TARGET", "BUBBLING_PHASE"};
    for (int i = 0; i < 4; i++) {
        define_hidden(EventProto, phases[i], v_num(i));
        define_hidden(own_prop(w, intern_c("Event"))->v.u.o, phases[i], v_num(i));
    }
    static const struct { const char *kind, *name; } inits[] = {{"Event", "initEvent"}, {"CustomEvent", "initCustomEvent"}, {"UIEvent", "initUIEvent"},
                                                                {"MouseEvent", "initMouseEvent"}, {"KeyboardEvent", "initKeyboardEvent"}};
    for (int i = 0; i < 5; i++) define_method(event_protos[event_kind(inits[i].kind)], inits[i].name, init_event, 3, i);
}

/* ---------------------------------------------------------------- timers */

typedef struct {
    int id;
    u64 due;
    int interval; /* ms; 0: once */
    int frame;    /* requestAnimationFrame */
    Value fn;     /* a function, or code as a string */
    JsObj *args;
} Timer;

static Timer *timers;
static int timer_count, timer_cap, next_timer_id = 1;

/* magic: 0 setTimeout, 1 setInterval, 2 requestAnimationFrame */
NATIVE(set_timer) {
    UNUSED;
    int mode = self->magic & 0xFFFF;
    Value fn = ARG(0);
    double delay = mode == 2 ? 16 : 0;
    if (mode != 2 && argc > 1) TRY(to_number(args[1], &delay));
    if (is_nan(delay) || delay < 0) delay = 0;
    if (mode == 1 && delay < 4) delay = 4;
    if (delay > 2147483647.0) delay = 2147483647.0;
    if (!grow((void **)&timers, &timer_cap, timer_count + 1, sizeof(Timer))) return throw_error(RangeErrorProto, "out of memory");
    Timer *t = &timers[timer_count++];
    t->id = next_timer_id++;
    t->due = uptime_ms() + (u64)delay;
    t->frame = mode == 2;
    if (mode == 2) t->due = ((t->due - 16) * 60 / 1000 + 1) * 1000 / 60 + 1; /* (all that ask during a frame: at the next, 60 a second) */
    t->interval = mode == 1 ? (int)delay : 0;
    t->fn = fn;
    t->args = new_array(0);
    for (int i = 2; mode != 2 && i < argc; i++) arr_push(t->args, args[i]);
    *ret = v_num(t->id);
    return C_NORMAL;
}

NATIVE(clear_timer) {
    UNUSED;
    double id;
    TRY(arg_number(args, argc, 0, &id));
    for (int i = 0; i < timer_count; i++) {
        if (timers[i].id == (int)id) {
            timers[i] = timers[--timer_count];
            break;
        }
    }
    *ret = v_undef();
    return C_NORMAL;
}

static int render_wanted(void);
static int net_next(void); /* (net.c) */
static int media_next(void); /* (video.c) */
static void media_run(void);
static void media_mark(void);
static void media_wanted(Node *n);
static void media_page_start(JsObj *w);
static void media_page_end(void);
static void net_mark(void);
static void net_page_start(JsObj *w);
static void net_page_end(void);
static void net_deliver(void);
static void sockets_page_start(JsObj *w); /* (socket.c) */
static void sockets_page_end(void);
static void sockets_deliver(void);
static int sockets_next(void);
static int waiting_scripts_n;
static int images_due; /* pictures fetched with the page have load events due */
static int load_wanted; /* the load event is due, once the scripts being fetched have run */
static void page_finish(void);
static int waiting_images_n;
static int frames_waiting(void); /* (realm.c) */
/* All that the load event waits for has come? */
static int load_ready(void) { return !waiting_scripts_n && !waiting_images_n && !frames_waiting(); }
static void image_events(void);
static void render_observers(void);
static void scroll_events(void);
static int js_fire(Node *target, const char *type, int bubbles, int cancelable);

/* Milliseconds until the next timer (-1: none). */
static int js_next_timer(void) {
    if (images_due || render_wanted() || page_scrolled || elements_scrolled || (load_wanted && load_ready())) return 0;
    int net = net_next(), media = media_next(), stay = sockets_next();
    if (stay >= 0 && (net < 0 || stay < net)) net = stay;
    if (media >= 0 && (net < 0 || media < net)) net = media;
    if (!timer_count && !refresh_due) return net;
    u64 now = uptime_ms(), soonest = refresh_due ? refresh_due : timers[0].due;
    for (int i = 0; i < timer_count; i++) {
        if (timers[i].due < soonest) soonest = timers[i].due;
    }
    int wait = soonest <= now ? 0 : (int)(soonest - now > 60000 ? 60000 : soonest - now);
    return net >= 0 && net < wait ? net : wait;
}

/* Run the timers that are due. Returns how many ran. (After a while the
   rest wait: the user may have clicked or typed.) */
#define TIMERS_MS 40
static int js_run_timers(void) {
    storage_save(0);
    net_deliver();
    sockets_deliver();
    media_run();
    if (images_due) image_events();
    if (load_wanted && load_ready()) page_finish();
    if (page_scrolled || elements_scrolled) scroll_events();
    if (render_wanted()) render_observers();
    u64 now = uptime_ms();
    int ran = 0;
    if (refresh_due && now >= refresh_due && !js_navigate) { /* <meta http-equiv=refresh> */
        refresh_due = 0;
        js_navigate = copy_of(refresh_url, (int)strlen(refresh_url));
        return 1;
    }
    for (int pass = 0; pass < 64; pass++) {
        int found = -1;
        for (int i = 0; i < timer_count; i++) {
            if (timers[i].due <= now && (found < 0 || timers[i].due < timers[found].due || /* (as many at once: in the order they were set) */
                                         (timers[i].due == timers[found].due && timers[i].id < timers[found].id))) found = i;
        }
        if (found < 0) break;
        Timer t = timers[found];
        if (t.interval) {
            timers[found].due = now + (u64)t.interval;
        } else {
            timers[found] = timers[--timer_count];
        }
        if (t.frame && t.args) t.args->alen = 0, arr_push(t.args, v_num((double)now)); /* (the same time for all of a frame) */
        if (t.fn.t == V_STR) {
            js_run_script(t.fn.u.s->s, t.fn.u.s->len, "timer");
        } else if (js_call_toplevel(t.fn, v_obj(global_obj), t.args ? t.args->arr : NULL, t.args ? t.args->alen : 0, NULL) != 0) {
            js_errors++;
        }
        run_microtasks();
        ran++;
        if (uptime_ms() - now >= TIMERS_MS) break;
    }
    return ran;
}

/* ---------------------------------------------------------------- window, location, fetch */

NATIVE(window_alert) {
    UNUSED;
    JsStr *s = S_empty;
    if (argc) TRY(to_string(args[0], &s));
    int mode = self->magic & 0xFFFF; /* 0 alert, 1 confirm, 2 prompt */
    strcpy(js_alert, mode == 0 ? "Alert: " : mode == 1 ? "Confirm (answered OK): " : "Prompt (answered nothing): ");
    strncat_safe(js_alert, s->s, sizeof(js_alert) - strlen(js_alert) - 1);
    buf_c(&console_text, js_alert);
    buf_ch(&console_text, '\n');
    if (console_echo) printf("[%s]\n", js_alert);
    *ret = mode == 0 ? v_undef() : mode == 1 ? v_bool(1) : v_null();
    return C_NORMAL;
}

NATIVE(window_scroll) {
    UNUSED;
    double x = 0, y = 0;
    Value a = ARG(0);
    if (a.t == V_OBJ) {
        Value top;
        TRY(get_value(a, intern_c("top"), &top));
        if (top.t != V_UNDEF) TRY(to_number(top, &y));
    } else {
        TRY(arg_number(args, argc, 0, &x));
        TRY(arg_number(args, argc, 1, &y));
    }
    if ((self->magic & 0xFFFF) == 1) y += page_scroll_y; /* scrollBy */
    if (!is_nan(y)) page_scroll_to(y < 0 ? 0 : (int)y);
    *ret = v_undef();
    return C_NORMAL;
}

NATIVE(window_get_computed_style) {
    UNUSED;
    Node *n = node_of(ARG(0));
    if (!n) return throw_type("parameter 1 is not of type 'Element'", NULL, NULL);
    JsObj *s = helper_object(StyleProto, CL_STYLE, n);
    s->magic = 1;
    *ret = v_obj(s);
    return C_NORMAL;
}

NATIVE(window_match_media) {
    UNUSED;
    JsStr *q;
    TRY(arg_string(args, argc, 0, &q));
    JsObj *m = new_object();
    prop_set_raw(m, intern_c("matches"), v_bool(media_applies(q->s, q->len)), 0);
    prop_set_raw(m, intern_c("media"), v_str(q), 0);
    define_method(m, "addListener", noop, 1, 0);
    define_method(m, "removeListener", noop, 1, 0);
    define_method(m, "addEventListener", noop, 2, 0);
    define_method(m, "removeEventListener", noop, 2, 0);
    *ret = v_obj(m);
    return C_NORMAL;
}

NATIVE(performance_now) {
    UNUSED;
    *ret = v_num((double)(time_us() / 100) / 10);
    return C_NORMAL;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* magic: 0 btoa, 1 atob */
NATIVE(base64) {
    UNUSED;
    JsStr *s;
    TRY(arg_string(args, argc, 0, &s));
    Buf b = {0};
    if ((self->magic & 0xFFFF) == 0) {
        int n = str_units(s);
        unsigned char *p = malloc((size_t)n + 1);
        if (!p) return throw_error(RangeErrorProto, "out of memory");
        for (int i = 0; i < n; i++) {
            unsigned c = str_unit(s, i);
            if (c > 255) {
                free(p);
                return throw_error(ErrorProto, "InvalidCharacterError: The string contains characters outside of the Latin1 range.");
            }
            p[i] = (unsigned char)c;
        }
        for (int i = 0; i < n; i += 3) {
            unsigned v = (unsigned)p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
            buf_ch(&b, B64[v >> 18 & 63]);
            buf_ch(&b, B64[v >> 12 & 63]);
            buf_ch(&b, i + 1 < n ? B64[v >> 6 & 63] : '=');
            buf_ch(&b, i + 2 < n ? B64[v & 63] : '=');
        }
        free(p);
    } else {
        unsigned acc = 0;
        int bits = 0;
        for (int i = 0; i < s->len; i++) {
            const char *at = strchr(B64, s->s[i]);
            if (!at || !s->s[i]) {
                if (s->s[i] == '=' || is_space(s->s[i])) continue;
                free(b.p);
                return throw_error(ErrorProto, "InvalidCharacterError: The string to be decoded is not correctly encoded.");
            }
            acc = acc << 6 | (unsigned)(at - B64);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                put_utf8(&b, acc >> bits & 255); /* (each byte is a character) */
            }
        }
    }
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* Split a URL into location-like parts on object o. */
static void set_url_parts(JsObj *o, const char *url) {
    char protocol[16] = "", host[256] = "", hostname[256] = "", port[16] = "", path[2048] = "/", search[2048] = "", hash[URL_MAX] = "";
    const char *p = url, *colon = strchr(url, ':');
    if (colon && colon - url < 15) {
        memcpy(protocol, url, (size_t)(colon - url + 1));
        protocol[colon - url + 1] = 0;
        p = colon + 1;
    }
    if (p[0] == '/' && p[1] == '/') {
        p += 2;
        int k = 0;
        while (*p && *p != '/' && *p != '?' && *p != '#' && k < 255) host[k++] = *p++;
        host[k] = 0;
        strcpy(hostname, host);
        char *pc = strchr(hostname, ':');
        if (pc) {
            strncpy(port, pc + 1, sizeof(port) - 1);
            *pc = 0;
        }
    }
    int k = 0;
    if (*p && *p != '?' && *p != '#') {
        while (*p && *p != '?' && *p != '#' && k < 2047) path[k++] = *p++;
        path[k] = 0;
    }
    k = 0;
    if (*p == '?') {
        while (*p && *p != '#' && k < 2047) search[k++] = *p++;
        search[k] = 0;
    }
    k = 0;
    if (*p == '#') {
        while (*p && k < URL_MAX - 1) hash[k++] = *p++;
        hash[k] = 0;
    }
    char origin[300] = "";
    if (host[0]) {
        strcpy(origin, protocol);
        strcat(origin, "//");
        strncat_safe(origin, host, 255);
    } else {
        strcpy(origin, "null");
    }
    prop_set_raw(o, K_href, v_str(str_c(url)), 0);
    prop_set_raw(o, intern_c("protocol"), v_str(str_c(protocol)), 0);
    prop_set_raw(o, intern_c("host"), v_str(str_c(host)), 0);
    prop_set_raw(o, intern_c("hostname"), v_str(str_c(hostname)), 0);
    prop_set_raw(o, intern_c("port"), v_str(str_c(port)), 0);
    prop_set_raw(o, intern_c("pathname"), v_str(str_c(path)), 0);
    prop_set_raw(o, intern_c("search"), v_str(str_c(search)), 0);
    prop_set_raw(o, intern_c("hash"), v_str(str_c(hash)), 0);
    prop_set_raw(o, intern_c("origin"), v_str(str_c(origin)), 0);
}

/* location.assign / replace (magic 0), reload (1), toString (2) */
NATIVE(location_method) {
    UNUSED;
    int mode = self->magic & 0xFFFF;
    if (mode == 2) {
        Value href;
        TRY(get_value(this_v, K_href, &href));
        *ret = href;
        return C_NORMAL;
    }
    *ret = v_undef();
    if (mode == 1) return navigate_to_value(v_str(str_c(current_url)));
    return navigate_to_value(ARG(0));
}

NATIVE(window_location_get) {
    UNUSED;
    *ret = location_obj ? v_obj(location_obj) : v_null();
    return C_NORMAL;
}

NATIVE(window_location_set) {
    UNUSED;
    *ret = v_undef();
    return navigate_to_value(ARG(0));
}

/* Setting location.href (or location itself) navigates. */
NATIVE(location_href_set) {
    UNUSED;
    *ret = v_undef();
    return navigate_to_value(ARG(0));
}

NATIVE(location_href_get) {
    UNUSED;
    *ret = v_str(str_c(current_url));
    return C_NORMAL;
}

NATIVE(history_method) {
    UNUSED;
    int mode = self->magic & 0xFFFF; /* 0 pushState/replaceState, 1 back, 2 forward */
    if (mode == 0 && argc >= 3 && !is_nullish(args[2])) {
        JsStr *u;
        TRY(to_string(args[2], &u));
        char full[URL_MAX];
        resolve_url(base_url, u->s, full, sizeof(full));
        strcpy(current_url, full); /* the address bar shows it; nothing is loaded */
        set_url_parts(location_obj, full);
        define_getter(location_obj, "href", location_href_get, location_href_set, 0);
    } else if (mode == 1) {
        free(js_navigate);
        js_navigate = copy_of("rdx-back:", 9);
    }
    *ret = v_undef();
    return C_NORMAL;
}

/* Is a script on this page allowed to fetch `url`? Pages from the web may
   not read files on this machine. */
static int fetch_allowed(const char *url) {
    int page_web = !strncasecmp(current_url, "http://", 7) || !strncasecmp(current_url, "https://", 8);
    int target_web = !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8) || !strncasecmp(url, "blob:", 5);
    return target_web || !page_web;
}

static int random_uuid(JsObj *self, Value this_v, Value *args, int argc, Value *ret);

/* The bytes of an ArrayBuffer, typed array or DataView (or a string's). */
static int bytes_of(Value v, JsStr **out) {
    if (v.t == V_OBJ && v.u.o->cls == CL_BUFFER) {
        *out = str_new(v.u.o->extra, v.u.o->extra_len);
        return C_NORMAL;
    }
    if (v.t == V_OBJ && is_typed(v.u.o)) {
        *out = str_new((char *)typed_bytes(v.u.o), typed_len(v.u.o) * TYPED_BYTES[v.u.o->fn_kind]);
        return C_NORMAL;
    }
    if (v.t == V_OBJ && v.u.o->cls == CL_DATAVIEW) {
        *out = str_new((char *)v.u.o->target->extra + v.u.o->magic, v.u.o->extra_len);
        return C_NORMAL;
    }
    return to_string(v, out);
}

/* (for the prelude) __rdxBytes(x): x's bytes as a string (only to pass on: it may not be text);
   __rdxBuffer(s): an ArrayBuffer of a string's bytes; __rdxText(x): x's bytes read as text */
NATIVE(rdx_bytes) {
    UNUSED;
    JsStr *s;
    TRY(bytes_of(ARG(0), &s));
    if ((self->magic & 0xFFFF) != 1) {
        *ret = v_str((self->magic & 0xFFFF) == 2 ? utf8_clean(s->s, s->len) : s);
        return C_NORMAL;
    }
    JsObj *b = buffer_new(s->len);
    if (b->extra_len == s->len && s->len) memcpy(b->extra, s->s, (size_t)s->len);
    *ret = v_obj(b);
    return C_NORMAL;
}

static unsigned crc32_of(const unsigned char *p, int n) {
    unsigned c = 0xFFFFFFFFu;
    for (int i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

/* (for the prelude's CompressionStream) __rdxZip(bytes, format, 0 compress
   / 1 decompress): the result's bytes, or null if they could not be
   unpacked. Packing stores the data in "stored" deflate blocks: valid
   gzip / zlib / deflate that any reader accepts, just not smaller. */
NATIVE(rdx_zip) {
    UNUSED;
    JsStr *in, *format;
    TRY(to_string(ARG(0), &in));
    TRY(to_string(ARG(1), &format));
    int gzip = !strcmp(format->s, "gzip"), zlib = !strcmp(format->s, "deflate");
    const unsigned char *p = (const unsigned char *)in->s;
    int n = in->len;
    if (to_boolean(ARG(2))) {
        unsigned char *out = NULL;
        size_t out_len = 0;
        int r = gzip ? gzip_decompress(p, (size_t)n, &out, &out_len, 0)
                : zlib ? zlib_decompress(p, (size_t)n, &out, &out_len, 0)
                       : inflate_raw(p, (size_t)n, &out, &out_len, 0);
        if (r != 0) {
            *ret = v_null();
            return C_NORMAL;
        }
        *ret = v_str(str_new((const char *)out, (int)out_len));
        free(out);
        return C_NORMAL;
    }
    Buf b = {0};
    if (gzip) buf_add(&b, "\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
    if (zlib) buf_add(&b, "\x78\x01", 2);
    int at = 0;
    do {
        int chunk = n - at > 65535 ? 65535 : n - at;
        unsigned char head[5] = {(unsigned char)(at + chunk >= n), (unsigned char)chunk, (unsigned char)(chunk >> 8),
                                 (unsigned char)~chunk, (unsigned char)(~chunk >> 8)};
        buf_add(&b, (const char *)head, 5);
        buf_add(&b, (const char *)p + at, chunk);
        at += chunk;
    } while (at < n);
    if (gzip) {
        unsigned tail[2] = {crc32_of(p, n), (unsigned)n};
        buf_add(&b, (const char *)tail, 8);
    }
    if (zlib) {
        unsigned a = 1, c = 0;
        for (int i = 0; i < n; i++) {
            a = (a + p[i]) % 65521;
            c = (c + a) % 65521;
        }
        unsigned adler = (c << 16) | a;
        unsigned char be[4] = {(unsigned char)(adler >> 24), (unsigned char)(adler >> 16), (unsigned char)(adler >> 8), (unsigned char)adler};
        buf_add(&b, (const char *)be, 4);
    }
    *ret = v_str(b.p ? str_new(b.p, b.len) : S_empty);
    free(b.p);
    return C_NORMAL;
}

/* URL.createObjectURL(blob) (magic 0) / URL.revokeObjectURL(url) (1) */
NATIVE(object_url) {
    UNUSED;
    if ((self->magic & 0xFFFF) == 1) {
        JsStr *u;
        TRY(to_string(ARG(0), &u));
        blob_revoke(u->s);
        *ret = v_undef();
        return C_NORMAL;
    }
    Value text, type;
    if (ARG(0).t != V_OBJ) return throw_type("Failed to execute 'createObjectURL' on 'URL': Overload resolution failed.", NULL, NULL);
    TRY(get_value(ARG(0), intern_c("_text"), &text));
    TRY(get_value(ARG(0), intern_c("type"), &type));
    JsStr *data = S_empty, *t = S_empty;
    if (text.t == V_STR) data = text.u.s;
    if (type.t == V_STR) t = type.u.s;
    /* blob:<the page's origin>/<a random id> */
    char url[300] = "blob:";
    const char *p = strstr(current_url, "://");
    if (p && (!strncasecmp(current_url, "http", 4))) {
        p += 3;
        while (*p && *p != '/' && *p != '?' && *p != '#') p++;
        size_t n = (size_t)(p - current_url);
        if (n > 200) n = 200;
        memcpy(url + 5, current_url, n);
        url[5 + n] = 0;
    } else {
        strcat(url, "null");
    }
    Value id;
    TRY(random_uuid(self, v_undef(), NULL, 0, &id));
    strcat(url, "/");
    if (id.t == V_STR) strncat_safe(url, id.u.s->s, 60);
    blob_put(url, data->s, (size_t)data->len, t->s);
    *ret = v_str(str_c(url));
    return C_NORMAL;
}

static JsObj *SearchParamsProto;

/* A request header a script may set (not the ones the browser itself
   vouches for: cookies, where the request comes from, ...). */
static int header_allowed(const char *name) {
    static const char *forbidden[] = {"cookie", "cookie2", "host", "content-length", "connection", "keep-alive", "referer",
                                      "origin", "accept-encoding", "te", "trailer", "transfer-encoding", "upgrade", "via",
                                      "date", "expect", "dnt", "content-type", NULL};
    if (!name[0] || !strncasecmp(name, "proxy-", 6) || !strncasecmp(name, "sec-", 4)) return 0;
    for (const char *p = name; *p; p++) {
        if (*p == ':' || *p == '\r' || *p == '\n' || *p == ' ') return 0;
    }
    for (int i = 0; forbidden[i]; i++) {
        if (same_text_nocase(name, forbidden[i])) return 0;
    }
    return 1;
}

/* Add "name: value" to a list of request headers (Content-Type goes to `type`). */
static void add_request_header(char *headers, size_t max, char *type, size_t type_max, JsStr *name, JsStr *value) {
    for (int i = 0; i < value->len; i++) {
        if (value->s[i] == '\r' || value->s[i] == '\n') return;
    }
    if (same_text_nocase(name->s, "content-type")) {
        if ((size_t)value->len < type_max) strcpy(type, value->s);
        return;
    }
    if (!header_allowed(name->s) || strlen(headers) + (size_t)name->len + (size_t)value->len + 5 >= max) return;
    strcat(headers, name->s);
    strcat(headers, ": ");
    strcat(headers, value->s);
    strcat(headers, "\r\n");
}

/* URLSearchParams over a query string: get, has, getAll, set, append, delete, toString, forEach */
static void parse_query(JsObj *list, const char *q) {
    if (*q == '?') q++;
    while (*q) {
        const char *amp = strchr(q, '&');
        int len = amp ? (int)(amp - q) : (int)strlen(q);
        if (len) {
            const char *eq = memchr_safe(q, len, '=') ? strchr(q, '=') : NULL;
            int kl = eq && eq < q + len ? (int)(eq - q) : len;
            Buf k = {0}, v = {0};
            for (int pass = 0; pass < 2; pass++) {
                const char *s = pass ? q + kl + 1 : q;
                int n = pass ? len - kl - 1 : kl;
                Buf *b = pass ? &v : &k;
                for (int i = 0; i < n; i++) {
                    if (s[i] == '+') buf_ch(b, ' ');
                    else if (s[i] == '%' && i + 2 < n && hex_digit(s[i + 1]) >= 0 && hex_digit(s[i + 2]) >= 0) {
                        buf_ch(b, (char)(hex_digit(s[i + 1]) * 16 + hex_digit(s[i + 2])));
                        i += 2;
                    } else {
                        buf_ch(b, s[i]);
                    }
                }
                if (!pass && kl >= len) break;
            }
            JsObj *pair = new_array(2);
            arr_push(pair, v_str(buf_done(&k)));
            arr_push(pair, v_str(buf_done(&v)));
            arr_push(list, v_obj(pair));
        }
        if (!amp) break;
        q = amp + 1;
    }
}

static JsObj *SearchParamsProto, *UrlProto;

NATIVE(search_params_ctor) {
    UNUSED;
    JsObj *o = obj_new_raw(CL_OBJECT, SearchParamsProto);
    JsObj *list = new_array(0);
    Value init = ARG(0);
    if (init.t == V_STR) parse_query(list, init.u.s->s);
    else if (init.t == V_OBJ) {
        JsObj *keys = new_array(0);
        enumerable_keys(init.u.o, keys, 1);
        for (int i = 0; i < keys->alen; i++) {
            Value v;
            TRY(get_value(init, interned(keys->arr[i].u.s), &v));
            JsStr *vs;
            TRY(to_string(v, &vs));
            JsObj *pair = new_array(2);
            arr_push(pair, keys->arr[i]);
            arr_push(pair, v_str(vs));
            arr_push(list, v_obj(pair));
        }
    }
    prop_set_raw(o, intern_c("__list"), v_obj(list), P_HIDDEN);
    *ret = v_obj(o);
    return C_NORMAL;
}

NATIVE(search_params_method) {
    UNUSED;
    Value lv;
    TRY(get_value(this_v, intern_c("__list"), &lv));
    if (lv.t != V_OBJ) return throw_type("Illegal invocation", NULL, NULL);
    JsObj *list = lv.u.o;
    int mode = self->magic & 0xFFFF; /* 0 get, 1 has, 2 getAll, 3 set, 4 append, 5 delete, 6 toString, 7 forEach */
    if (mode == 6) {
        Buf b = {0};
        for (int i = 0; i < list->alen; i++) {
            JsObj *pair = list->arr[i].u.o;
            if (i) buf_ch(&b, '&');
            for (int k = 0; k < 2; k++) {
                if (k) buf_ch(&b, '=');
                JsStr *s = pair->arr[k].u.s;
                for (int j = 0; j < s->len; j++) {
                    unsigned char c = (unsigned char)s->s[j];
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-_.*", c)) buf_ch(&b, (char)c);
                    else if (c == ' ') buf_ch(&b, '+');
                    else {
                        char t[4] = {'%', "0123456789ABCDEF"[c >> 4], "0123456789ABCDEF"[c & 15], 0};
                        buf_c(&b, t);
                    }
                }
            }
        }
        *ret = v_str(buf_done(&b));
        return C_NORMAL;
    }
    if (mode == 7) {
        if (!is_callable(ARG(0))) return throw_type("callback is not a function", NULL, NULL);
        for (int i = 0; i < list->alen; i++) {
            JsObj *pair = list->arr[i].u.o;
            Value cb[2] = {pair->arr[1], pair->arr[0]}, r;
            TRY(call_function(ARG(0).u.o, v_undef(), cb, 2, &r));
        }
        *ret = v_undef();
        return C_NORMAL;
    }
    JsStr *name;
    TRY(arg_string(args, argc, 0, &name));
    JsObj *all = new_array(0);
    *ret = mode == 0 ? v_null() : mode == 1 ? v_bool(0) : v_undef();
    for (int i = 0; i < list->alen; i++) {
        JsObj *pair = list->arr[i].u.o;
        if (!str_eq(pair->arr[0].u.s, name)) continue;
        if (mode == 0) {
            *ret = pair->arr[1];
            return C_NORMAL;
        }
        if (mode == 1) {
            *ret = v_bool(1);
            return C_NORMAL;
        }
        if (mode == 2) arr_push(all, pair->arr[1]);
        if (mode == 3 || mode == 5) {
            memmove(list->arr + i, list->arr + i + 1, sizeof(Value) * (size_t)(list->alen - i - 1));
            list->alen--;
            i--;
        }
    }
    if (mode == 2) *ret = v_obj(all);
    if (mode == 3 || mode == 4) {
        JsStr *v;
        TRY(arg_string(args, argc, 1, &v));
        JsObj *pair = new_array(2);
        arr_push(pair, v_str(name));
        arr_push(pair, v_str(v));
        arr_push(list, v_obj(pair));
    }
    return C_NORMAL;
}

NATIVE(url_ctor) {
    UNUSED;
    JsStr *u, *base = NULL;
    TRY(arg_string(args, argc, 0, &u));
    if (argc > 1 && !is_nullish(args[1])) TRY(to_string(args[1], &base));
    char full[2048];
    if (!strstr(u->s, "://") && !base && strncasecmp(u->s, "data:", 5) && strncasecmp(u->s, "blob:", 5) && strncasecmp(u->s, "mailto:", 7))
        return throw_type("Failed to construct 'URL': Invalid URL", NULL, NULL);
    resolve_url(base ? base->s : current_url, u->s, full, sizeof(full));
    /* keep a #fragment from the input */
    const char *hash = strchr(u->s, '#');
    if (hash && !strchr(full, '#')) strncat_safe(full, hash, sizeof(full) - strlen(full) - 1);
    JsObj *o = obj_new_raw(CL_OBJECT, UrlProto);
    set_url_parts(o, full);
    Value search;
    TRY(get_value(v_obj(o), intern_c("search"), &search));
    Value sp;
    TRY(search_params_ctor(self, v_undef(), &search, 1, &sp));
    prop_set_raw(o, intern_c("searchParams"), sp, 0);
    *ret = v_obj(o);
    return C_NORMAL;
}

NATIVE(url_to_string) {
    UNUSED;
    return get_value(this_v, K_href, ret);
}

/* __rdxRenderSoon(f): f looks at what the page's ResizeObservers and
   IntersectionObservers watch (prelude_dom.js); it is called after each
   layout and scroll, and soon after a call with nothing. */
static Value render_hook;
static int render_due, render_scroll_seen;
NATIVE(render_soon) {
    UNUSED;
    if (is_callable(ARG(0))) render_hook = ARG(0);
    else render_due = 1;
    *ret = v_undef();
    return C_NORMAL;
}

/* __rdxAll(object): it is document.all */
NATIVE(rdx_all) {
    UNUSED;
    html_all = ARG(0).t == V_OBJ ? ARG(0).u.o : NULL;
    *ret = v_undef();
    return C_NORMAL;
}

static int render_wanted(void) { return is_callable(render_hook) && (render_due || page_scroll_y != render_scroll_seen); }

/* Tell scripts what has scrolled. */
static void scroll_events(void) {
    if (page_scrolled) {
        page_scrolled = 0;
        js_fire(document, "scroll", 1, 0);
    }
    while (elements_scrolled) {
        elements_scrolled = 0;
        for (Node *n = document; n; n = next_in_tree(n, document))
            if (n->scrolled) {
                n->scrolled = 0;
                js_fire(n, "scroll", 0, 0);
                elements_scrolled = 1; /* (look again: scripts may have changed the tree) */
                break;
            }
    }
}

/* document.elementFromPoint */
NATIVE(element_from_point) {
    UNUSED;
    double x, y;
    TRY(arg_number(args, argc, 0, &x));
    TRY(arg_number(args, argc, 1, &y));
    *ret = v_null();
    if (is_nan(x) || is_nan(y) || x < 0 || y < 0 || x >= PAGE_VIEW_W || y >= PAGE_VIEW_H) return C_NORMAL;
    ensure_layout();
    Node *n = node_at((int)x, (int)y + page_scroll_y, page_scroll_y);
    *ret = wrap_v(n ? n : html_element);
    return C_NORMAL;
}

static void render_observers(void) {
    ensure_layout();
    render_due = 0;
    render_scroll_seen = page_scroll_y;
    if (js_call_toplevel(render_hook, v_undef(), NULL, 0, NULL) != 0) js_errors++;
    run_microtasks();
}

/* CSS.supports (the condition as in @supports) */
NATIVE(css_supports) {
    UNUSED;
    JsStr *s;
    TRY(arg_string(args, argc, 0, &s));
    *ret = v_bool(supports_applies(s->s, s->len));
    return C_NORMAL;
}

/* PerformanceObserver: nothing is reported. */
NATIVE(observer_ctor) {
    UNUSED;
    *ret = this_v;
    return C_NORMAL;
}

/* ---------------------------------------------------------------- scripts in the page */

static int script_runs(Node *n) {
    char type[64] = "";
    if (!attr(n, "type", type, sizeof(type)) || !type[0]) return 1;
    return !strcasecmp_word(type, "text/javascript") || !strcasecmp_word(type, "application/javascript") ||
           !strcasecmp_word(type, "text/ecmascript") || !strcasecmp_word(type, "application/x-javascript") ||
           !strcasecmp_word(type, "javascript");
}

#define SCRIPT_DONE 3 /* img_state of a <script> that has run */

/* What a page's scripts may use while it loads; beyond it, the rest are skipped. */
#define PAGE_SCRIPT_MS 25000
#define PAGE_SCRIPT_BYTES (64 * 1024 * 1024)
#define SCRIPT_TREE_FACTOR 4             /* parsed (function bodies wait until called), script takes about this many times its size */
/* kept free for laying out and drawing the page, and the stack: 48 MB, or a tenth of a small machine's memory */
#define MEMORY_RESERVE(total) ((total) / 10 < (48ull << 20) ? (total) / 10 : (48ull << 20))
static u64 page_script_start;
static size_t page_script_bytes;
static int page_scripts_skipped;

/* A page's scripts, fetched in parallel (then run in order). */
static PrefetchSet *script_prefetch;

static void prefetch_scripts(void) {
    int count = 0;
    char src[2048], url[2048];
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type == NODE_ELEMENT && is(n->tag, "script") && script_runs(n) && attr(n, "src", src, sizeof(src)) && src[0]) count++;
    }
    if (count < 2) return;
    script_prefetch = prefetch_begin(count);
    if (!script_prefetch) return;
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT || !is(n->tag, "script") || !script_runs(n) || !attr(n, "src", src, sizeof(src)) || !src[0]) continue;
        resolve_url(base_url, src, url, sizeof(url));
        if (fetch_allowed(url)) prefetch_add(script_prefetch, url);
    }
    prefetch_go(script_prefetch);
}

static int script_budget_left(void) {
    return uptime_ms() - page_script_start < PAGE_SCRIPT_MS && page_script_bytes < PAGE_SCRIPT_BYTES && !js_oom;
}

static int memory_low; /* a script was skipped: not enough memory to run it */

/* BROWSER_TIMING: where the memory is */
static void memory_report(const char *when) {
    size_t objects = 0, strings = 0, envs = 0, n_obj = 0, props = 0, arrays = 0;
    for (int at = 0; at < heap_n; at++) {
            Gc *g = heap_blocks[at];
        size_t sz = (g->size + 8 + 15) & ~15u; /* (the allocator's piece) */
        if (g->kind == K_OBJ) {
            JsObj *o = (JsObj *)g;
            objects += sz;
            n_obj++;
            if (o->pcap) {
                size_t p = (sizeof(Prop) * (size_t)o->pcap + 8 + 15) & ~(size_t)15;
                props += p;
            }
            if (o->arr) arrays += sizeof(Value) * (size_t)o->alen;
        } else if (g->kind == K_STR) {
            strings += sz;
        } else {
            envs += sz;
        }
    }
    printf("[memory] %s: heap %d KiB (%d KiB free blocks); objects %d KiB (%d of them) + their properties %d KiB + array items %d KiB, "
           "strings %d KiB, scopes %d KiB, trees %d KiB, kept source %d KiB\n",
           when, heap_kib(), (int)(heap_free_bytes() / 1024), (int)(objects / 1024), (int)n_obj,
           (int)(props / 1024), (int)(arrays / 1024), (int)(strings / 1024), (int)(envs / 1024), arena_chunks * 64, (int)(kept_bytes / 1024));
}
static u64 page_script_fetch_ms;
static int page_script_fetches;

/* Is there memory to run a script of `len` bytes, with some to spare? */
static int memory_for_script(size_t len) {
    sys_info si;
    if (sysinfo(&si) != 0 || si.mem_total <= si.mem_used) return 1; /* (unknown: try) */
    u64 free_bytes = si.mem_total - si.mem_used + heap_free_bytes() / 2; /* (half: free blocks are of fixed sizes) */
    if (free_bytes >= (u64)len * SCRIPT_TREE_FACTOR + MEMORY_RESERVE(si.mem_total)) return 1;
    js_gc_during(); /* short: collect garbage first (safe even with scripts on the stack), then look again */
    if (sysinfo(&si) == 0 && si.mem_total > si.mem_used) {
        free_bytes = si.mem_total - si.mem_used + heap_free_bytes() / 2;
        if (free_bytes >= (u64)len * SCRIPT_TREE_FACTOR + MEMORY_RESERVE(si.mem_total)) return 1;
    }
    if (!memory_low && getenv("BROWSER_TIMING")) {
        size_t in_free_lists = heap_free_bytes();
        printf("[memory] skipping: %d KiB free; heap %d KiB (%d KiB of it free blocks), trees %d KiB, kept source %d KiB, js heap %d objects\n",
               (int)(free_bytes / 1024), heap_kib(), (int)(in_free_lists / 1024),
               arena_chunks * 64, (int)(kept_bytes / 1024), (int)heap_live);
    }
    memory_low = 1;
    return 0;
}

static void script_arrived(Node *n, const char *url, Fetched *f, int ok, const char *error);
static void script_wait(Node *n, const char *url); /* (net.c) */
static int js_dispatch(Node *target, JsObj *event);

/* Run a <script>. One put in by a script (inserted) is fetched in the
   background and run later. */
static void run_script_element(Node *n, int inserted) {
    if (!js_enabled || n->img_state == SCRIPT_DONE || !script_runs(n)) return;
    n->img_state = SCRIPT_DONE;
    if (!inserted && !script_budget_left()) {
        page_scripts_skipped++;
        return;
    }
    char src[2048];
    if (attr(n, "src", src, sizeof(src)) && src[0]) {
        char url[2048], error[400] = "";
        resolve_url(base_url, src, url, sizeof(url));
        if (inserted && fetch_allowed(url)) {
            script_wait(n, url);
            return;
        }
        Fetched f;
        u64 fetch_t0 = uptime_ms();
        int taken = prefetch_take(script_prefetch, url, &f);
        /* (fetched in the background, or now; one that failed there is tried again here) */
        int ok = taken == 1 || (fetch_allowed(url) && fetch_url(url, NULL, &f, error) == 0);
        page_script_fetch_ms += uptime_ms() - fetch_t0;
        page_script_fetches++;
        script_arrived(n, url, &f, ok, error);
        return;
    }
    Node *saved = current_script;
    current_script = n;
    if (n->first && n->first->type == NODE_TEXT) {
        page_script_bytes += (size_t)n->first->text_len;
        if (!memory_for_script((size_t)n->first->text_len)) page_scripts_skipped++;
        else if (js_run_script(n->first->text, n->first->text_len, "inline") != 0) js_errors++;
    }
    current_script = saved;
    run_microtasks();
}

/* A <script src>'s text (or that it could not be had): run it, and tell the element. */
static void script_arrived(Node *n, const char *url, Fetched *f, int ok, const char *error) {
    Node *saved = current_script;
    current_script = n;
    int ran = 0;
    if (ok) {
        page_script_bytes += f->len;
        if (f->status >= 400) {
            char msg[600] = "could not load a script (HTTP error) from ";
            strncat_safe(msg, url, 500);
            js_report(msg);
        } else if (page_script_bytes >= PAGE_SCRIPT_BYTES || !memory_for_script(f->len)) {
            page_scripts_skipped++;
        } else {
            ran = 1;
            if (js_run_script(f->body, (int)f->len, url) != 0) js_errors++;
        }
        free(f->body);
    } else {
        char msg[1000] = "could not load a script from ";
        strncat_safe(msg, url, 500);
        if (error[0]) {
            strncat_safe(msg, ": ", 3);
            strncat_safe(msg, error, 400);
        }
        js_report(msg);
        js_errors++;
    }
    current_script = saved;
    run_microtasks();
    js_dispatch(n, new_event(ran ? "load" : "error", 0, 0));
}

/* Scripts put into the page by other scripts run when inserted. The
   scripts are listed first (and given wrappers, so that nothing frees them
   while we hold them): a script may change the page around it. */
static void run_inserted_scripts(Node *root) {
    if (!contains_node(document, root)) return;
    int count = 0;
    for (Node *d = root; d; d = next_in_tree(d, root)) count += d->type == NODE_ELEMENT && is(d->tag, "script") && d->img_state != SCRIPT_DONE;
    if (!count) return;
    Node **list = malloc(sizeof(Node *) * (size_t)count);
    if (!list) return;
    int k = 0;
    for (Node *d = root; d && k < count; d = next_in_tree(d, root)) {
        if (d->type == NODE_ELEMENT && is(d->tag, "script") && d->img_state != SCRIPT_DONE) {
            wrap(d);
            list[k++] = d;
        }
    }
    for (int i = 0; i < k; i++) {
        if (contains_node(document, list[i])) run_script_element(list[i], 1);
    }
    free(list);
}

/* ---------------------------------------------------------------- the garbage collector */

static Gc **gc_stack;
static int gc_top, gc_cap;

static int gc_overflow; /* the mark stack could not grow: this collection frees nothing */

static void gc_mark(Gc *g) {
    if (!g || g->mark || g->perm) return;
    g->mark = 1;
    if (gc_top == gc_cap) {
        int cap = gc_cap ? gc_cap * 2 : 4096;
        Gc **s = realloc(gc_stack, sizeof(Gc *) * (size_t)cap);
        if (!s) {
            gc_overflow = 1;
            return;
        }
        gc_stack = s;
        gc_cap = cap;
    }
    gc_stack[gc_top++] = g;
}

/* Marking is mostly waiting for memory: what is found waits here for a few
   turns while the processor fetches it. */
static Gc *gc_soon[16];
static unsigned gc_soon_at;

static void gc_push(Gc *g) {
    if (!g) return;
    __builtin_prefetch(g, 1);
    __builtin_prefetch((char *)g + 64);
    Gc **place = &gc_soon[gc_soon_at++ & 15];
    Gc *old = *place;
    *place = g;
    gc_mark(old);
}

static void gc_push_rest(void) {
    for (int i = 0; i < 16; i++) {
        Gc *g = gc_soon[i];
        gc_soon[i] = NULL;
        gc_mark(g);
    }
}

static void gc_value(Value v) {
    if (v.t == V_STR || v.t == V_BIG) gc_push(&v.u.s->gc);
    else if (v.t == V_OBJ) gc_push(&v.u.o->gc);
}

static void coro_free(void *p); /* (js_coro.c) */
static void coro_gc_mark(void *p);
static int coro_any(void);
static int gc_index_fresh; /* gc_index lists the heap as it is now (set while collecting) */

/* A node a script can reach keeps the whole tree it is in: everything
   there can be reached from it. */
static unsigned gc_round;

static void mark_tree(Node *root) {
    root->gc_seen = gc_round;
    for (Node *d = root; d; d = next_in_tree(d, root)) {
        if (d->js) gc_push(&((JsObj *)d->js)->gc);
        if (d->content) mark_tree(d->content);
    }
}

static void mark_tree_of(Node *n) {
    for (;;) {
        if (n->parent) n = n->parent;
        else if (n->host) n = n->host;
        else break;
    }
    if (n->gc_seen != gc_round) mark_tree(n);
}

static void wasm_free(JsObj *o); /* (js_wasm.c) */
static void wasm_children(JsObj *o);
static void wasm_mark(void);
static void wasm_mark_running(void);
static void wasm_page_start(void);
static void webgl_free(JsObj *o); /* (js_webgl.c) */
static void webgl_children(JsObj *o);
static void webgl_mark(void);
static void webgl_page_start(void);
static void gc_children(Gc *g) {
    if (g->kind == K_OBJ) {
        JsObj *o = (JsObj *)g;
        if (o->proto) gc_push(&o->proto->gc);
        if (o->node && o->cls >= CL_NODE) mark_tree_of(o->node);
        for (int i = 0; i < o->nprops; i++) {
            gc_value(o->props[i].v);
            if (o->props[i].get) gc_push(&o->props[i].get->gc);
            if (o->props[i].set) gc_push(&o->props[i].set->gc);
        }
        for (int i = 0; i < o->alen; i++) gc_value(o->arr[i]);
        if (o->scope) gc_push(&o->scope->gc);
        gc_value(o->this_val);
        if (o->target) gc_push(&o->target->gc);
        if (o->home) gc_push(&o->home->gc);
        for (int i = 0; i < o->nbound; i++) gc_value(o->bound[i]);
        if (o->cls == CL_WASM) wasm_children(o);
        if (o->cls == CL_WEBGL) webgl_children(o);
        if (o->cls == CL_GENERATOR && o->extra) coro_gc_mark(o->extra); /* (its stack too; magic 2: an await's hold on it) */
        if ((o->cls == CL_MAP || o->cls == CL_SET) && o->extra) {
            Value *e = o->extra;
            for (int i = 0; i < 2 * o->extra_len; i++) gc_value(e[i]);
        }
    } else if (g->kind == K_ENV) {
        Env *e = (Env *)g;
        if (e->parent) gc_push(&e->parent->gc);
        if (e->object) gc_push(&e->object->gc);
        for (int i = 0; i < e->n; i++) gc_value(e->vals[i]);
    }
}

static void canvas_free(JsObj *o); /* (js_canvas.c) */
static void canvas_mark(void);
static void canvas_page_start(JsObj *w);
static void gc_free(Gc *g) {
    if (g->kind == K_OBJ) {
        JsObj *o = (JsObj *)g;
        free(o->props);
        free(o->hidx);
        free(o->arr);
        free(o->bound);
        if (o->cls == CL_REGEXP) regex_free(o->extra);
        else if (o->cls == CL_MAP || o->cls == CL_SET || o->cls == CL_TYPED || (o->cls == CL_BUFFER && !o->magic)) free(o->extra);
        else if (o->cls == CL_CANVAS) canvas_free(o);
        else if (o->cls == CL_WASM) wasm_free(o);
        else if (o->cls == CL_WEBGL) webgl_free(o);
        else if (o->cls == CL_GENERATOR && o->magic != 2) coro_free(o->extra); /* (magic 2: an await's holder, not the owner) */
        if (o->node && o->cls == CL_NODE && o->node->js == o) o->node->js = NULL;
    } else if (g->kind == K_ENV) {
        Env *e = (Env *)g;
        if (env_vals_own(e)) free(e->vals);
        free(e->index);
    } else {
        free(((JsStr *)g)->wide);
    }
    free(g);
}

/* Mark from the roots: the global scope, prototypes, timers, the page's nodes. */
static void coro_gc_roots(int scan_stacks); /* (js_coro.c) */
static void gc_scan_range(const char *lo, const char *hi);
static int gc_build_index(void);
static char *js_stack_top;

static void gc_mark_roots(void) {
    attribute_lists_forget();
    gc_top = 0;
    gc_overflow = 0;
    gc_round++;
    gc_push(&global_obj->gc);
    gc_push(&global_env->gc);
    gc_push(&global_lex->gc);
    JsObj *roots[] = {RegExpStringIteratorProto, RegExpCtor, URIErrorProto, ObjectProto, FunctionProto, ArrayProto, StringProto, NumberProto, BooleanProto, ErrorProto, TypeErrorProto,
                      RangeErrorProto, SyntaxErrorProto, ReferenceErrorProto, DateProto, RegExpProto, MapProto, SetProto,
                      PromiseProto, NodeProto, EventProto, DocumentProto, StyleProto, ClassListProto, DatasetProto, StorageProto,
                      microtasks, rejected, location_obj, local_storage, session_storage, local_changed, SearchParamsProto, UrlProto,
                      TypedArrayProto, IteratorProto, SymbolProto, ArrayBufferProto, BigIntProto, DataViewProto, TextEncoderProto, TextDecoderProto,
                      GeneratorProto, AsyncGeneratorProto, GeneratorFunctionProto, AsyncFunctionProto, AsyncGeneratorFunctionProto,
                      ArrayIteratorProto, StringIteratorProto, MapIteratorProto, SetIteratorProto, ArrayCtor, template_objects};
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        if (roots[i]) gc_push(&roots[i]->gc);
    }
    for (int i = 0; i < 12; i++) {
        if (TypedProtos[i]) gc_push(&TypedProtos[i]->gc);
        if (TypedCtors[i]) gc_push(&TypedCtors[i]->gc);
    }
    frames_js_mark();
    net_mark();
    media_mark();
    canvas_mark();
    wasm_mark();
    webgl_mark();
    JsObj *dom_roots[] = {ElementProto, HTMLElementProto, SVGElementProto, CharacterDataProto, TextProto, CommentProto, FragmentProto,
                          ShadowRootProto, EventTargetProto};
    for (size_t i = 0; i < sizeof(dom_roots) / sizeof(dom_roots[0]); i++)
        if (dom_roots[i]) gc_push(&dom_roots[i]->gc);
    for (int i = 0; i < IFACE_COUNT; i++)
        if (tag_protos[i]) gc_push(&tag_protos[i]->gc);
    gc_value(js_exception);
    gc_value(render_hook);
    if (html_all) gc_push(&html_all->gc);
    if (legacy_text) gc_push(&legacy_text->gc);
    for (int i = 0; i < timer_count; i++) {
        gc_value(timers[i].fn);
        if (timers[i].args) gc_push(&timers[i].args->gc);
    }
    if (document) mark_tree(document);
    if (current_script) mark_tree_of(current_script);
    if (focused_node) mark_tree_of(focused_node);
    for (int i = 0; i < EVENT_KIND_COUNT; i++)
        if (event_protos[i]) gc_push(&event_protos[i]->gc);
    elements_mark();
    if (native_new_target) gc_push(&native_new_target->gc);
}

/* When to collect next, with `bytes` alive. */
static void gc_trigger_set(size_t bytes) {
    /* As much again as is alive, so that clean-ups cost a big page no more
       than a small one; but no more than a sixteenth of the free memory
       when that is short. */
    sys_info memory;
    size_t most = GC_TRIGGER_MAX;
    if (bytes > most && sysinfo(&memory) == 0 && memory.mem_total > memory.mem_used && (memory.mem_total - memory.mem_used) / 16 > most)
        most = (memory.mem_total - memory.mem_used) / 16;
    size_t least = GC_TRIGGER_MIN;
    static size_t all;
    sys_info si;
    if (!all) all = sysinfo(&si) == 0 && si.mem_total ? (size_t)si.mem_total : (size_t)1 << 40;
    if (all / 8 < least) least = all / 8 < (size_t)3 << 20 ? (size_t)3 << 20 : all / 8; /* (a small machine: sooner) */
    if (all / 4 < most) most = all / 4 < least ? least : all / 4;
    gc_trigger = bytes < least ? least : bytes > most ? most : bytes;
}

/* Trace from what is marked, then free what is not. */
static void gc_finish(void) {
    do {
        gc_push_rest();
        while (gc_top > 0) {
            gc_children(gc_stack[--gc_top]);
            if (!gc_top) gc_push_rest();
        }
    } while (watches_mark());
    if (!gc_overflow) watches_sweep();
    size_t live = 0, bytes = 0;
    int kept = 0;
    for (int at = 0; at < heap_n; at++) {
        Gc *g = heap_blocks[at];
        HEAP_AHEAD(at);
        if (g->mark || gc_overflow) {
            g->mark = 0;
            heap_blocks[kept++] = g;
            live++;
            bytes += g->size;
        } else {
            gc_free(g);
        }
    }
    heap_n = kept;
    heap_live = live;
    gc_trigger_set(bytes);
    heap_since_gc = 0;
    gc_index_fresh = 0;
}

/* (freed only after the list has been gone through: one may hold another) */
static Node **doomed;
static int doomed_n, doomed_cap;
static void doomed_push(Node *n) {
    if (grow((void **)&doomed, &doomed_cap, doomed_n + 1, sizeof(Node *))) doomed[doomed_n++] = n;
}
static void doomed_free(void) {
    for (int i = 0; i < doomed_n; i++) tree_bury(doomed[i], 1);
    doomed_n = 0;
}

/* Collect garbage. Only call when no script is running. */
static void js_gc(void) {
    if (!global_obj) return;
    /* stopped generators and async functions hold values on their stacks:
       scanning them needs the index (no index, no collecting) */
    if (coro_any() && !gc_build_index()) return;
    gc_mark_roots();
    coro_gc_roots(1);
    gc_finish();
    if (gc_overflow) return;
    /* trees out of the page that nothing can reach any more */
    int k = 0, freed = 0;
    for (int i = 0; i < orphan_count; i++) {
        Node *n = orphans[i];
        if (n->parent) {
            n->orphan = 0;
            continue;
        }
        if (n->gc_seen == gc_round || n == document) {
            orphans[k++] = n;
            continue;
        }
        n->gc_seen = 0;
        doomed_push(n);
        freed++;
    }
    orphan_count = k;
    if (freed) {
        dom_epoch++;
        doomed_free();
    }
}

/* ---- collecting while a script runs ----
   Values the running code holds are on the C stack (and in registers):
   any word there that points into a heap block keeps that block alive
   (conservatively). */

/* (js_stack_top: the top of the main stack, set by main) */
static int gc_running;
static Gc **gc_index;        /* every heap block, by address */
static int gc_index_n, gc_index_cap;

static int gc_build_index(void) {
    int n = heap_n;
    static Gc **spare; /* (as big as the index: the sort goes from one to the other and back) */
    if (n > gc_index_cap) {
        free(gc_index);
        free(spare);
        gc_index = malloc(sizeof(Gc *) * (size_t)(n + n / 4 + 1024));
        spare = malloc(sizeof(Gc *) * (size_t)(n + n / 4 + 1024));
        gc_index_cap = gc_index && spare ? n + n / 4 + 1024 : 0;
        if (!gc_index_cap) {
            free(gc_index);
            free(spare);
            gc_index = spare = NULL;
            return 0;
        }
    }
    n = 0;
    unsigned long long low = ~0ull, high = 0;
    for (int i = 0; i < heap_n; i++) {
        Gc *g = gc_index[n++] = heap_blocks[i];
        if ((unsigned long long)g < low) low = (unsigned long long)g;
        if ((unsigned long long)g > high) high = (unsigned long long)g;
    }
    /* Radix sort by address, 11 bits at a time (blocks are 8 bytes apart or more). */
    for (int shift = 3; n && (high - low) >> shift; shift += 11) {
        static int at[2048];
        memset(at, 0, sizeof(at));
        for (int i = 0; i < n; i++) at[((unsigned long long)gc_index[i] - low) >> shift & 2047]++;
        for (int i = 0, sum = 0; i < 2048; i++) {
            int here = at[i];
            at[i] = sum;
            sum += here;
        }
        for (int i = 0; i < n; i++) spare[at[((unsigned long long)gc_index[i] - low) >> shift & 2047]++] = gc_index[i];
        Gc **swap = gc_index;
        gc_index = spare;
        spare = swap;
    }
    gc_index_n = n;
    gc_index_fresh = 1;
    return 1;
}

__attribute__((no_sanitize("address"))) /* (it reads all of a stack, whatever is there: tools/fuzz) */
static void gc_scan_range(const char *lo, const char *hi) {
    if (!gc_index_n) return;
    unsigned long long first = (unsigned long long)gc_index[0];
    unsigned long long last = (unsigned long long)gc_index[gc_index_n - 1] + gc_index[gc_index_n - 1]->size;
    for (const char *p = (const char *)(((unsigned long long)lo + 7) & ~7ull); p + 8 <= hi; p += 8) {
        unsigned long long w = *(const unsigned long long *)p;
        if (w < first || w >= last) continue;
        int a = 0, b = gc_index_n - 1;
        while (a < b) { /* the last block starting at or below w */
            int m = (a + b + 1) / 2;
            if ((unsigned long long)gc_index[m] <= w) a = m;
            else b = m - 1;
        }
        Gc *g = gc_index[a];
        if (w >= (unsigned long long)g && w < (unsigned long long)g + g->size) gc_push(g);
    }
}

static char *current_coro_top(void); /* (js_coro.c) */

__attribute__((noinline)) static void js_gc_during(void) {
    if (gc_running || !js_stack_top || !global_obj) {
        heap_since_gc = 0; /* (not now; ask again after more allocation) */
        return;
    }
    gc_running = 1;
    /* the registers that may hold pointers, onto the stack */
    unsigned long long regs[8 + 20] __attribute__((aligned(16)));
    __asm__ volatile("mov %%rbx, 0(%0)\n\tmov %%rbp, 8(%0)\n\tmov %%rsi, 16(%0)\n\tmov %%rdi, 24(%0)\n\t"
                     "mov %%r12, 32(%0)\n\tmov %%r13, 40(%0)\n\tmov %%r14, 48(%0)\n\tmov %%r15, 56(%0)\n\t"
                     "movdqu %%xmm6, 64(%0)\n\tmovdqu %%xmm7, 80(%0)\n\tmovdqu %%xmm8, 96(%0)\n\tmovdqu %%xmm9, 112(%0)\n\t"
                     "movdqu %%xmm10, 128(%0)\n\tmovdqu %%xmm11, 144(%0)\n\tmovdqu %%xmm12, 160(%0)\n\t"
                     "movdqu %%xmm13, 176(%0)\n\tmovdqu %%xmm14, 192(%0)\n\tmovdqu %%xmm15, 208(%0)"
                     :
                     : "r"(regs)
                     : "memory");
    if (gc_build_index()) {
        gc_mark_roots();
        gc_scan_range((const char *)regs, current_coro_top()); /* the stack this runs on */
        wasm_mark_running();
        coro_gc_roots(1);
        for (int i = 0; i < gc_extra_n; i++) gc_scan_range(gc_extra_lo[i], gc_extra_hi[i]);
        gc_finish();
        if (getenv("BROWSER_TIMING")) printf("[gc] while a script runs: %d blocks alive\n", (int)heap_live);
    } else {
        heap_since_gc = 0;
    }
    gc_running = 0;
}

static int gc_runs;

#pragma clang section bss="" data=""
static u64 user_input_at; /* when the user last did something (shared by all realms) */
#pragma clang section bss=".rlmb$m" data=".rlmd$m"

/* Going through a big page takes long: not for a few megabytes, and not
   while the user scrolls or types, unless it would soon happen anyway. */
static void js_maybe_gc(void) {
    u64 now = uptime_ms();
    if (heap_since_gc > (now - user_input_at < 1000 ? gc_trigger / 8 * 7 : gc_trigger / 4 * 3)) {
        js_gc();
        gc_runs++;
        if (getenv("BROWSER_TIMING")) printf("[gc] collection %d: %d objects alive, %d ms\n", gc_runs, (int)heap_live, (int)(uptime_ms() - now));
    }
}

/* ---------------------------------------------------------------- the page's life */

static const char *window_events[] = {"onload", "onunload", "onbeforeunload", "onerror", "onresize", "onscroll", "onclick",
                                          "ondblclick", "onsubmit", "onreset", "onchange", "oninput", "onfocus", "onblur",
                                          "onkeydown", "onkeyup", "onkeypress", "onmousedown", "onmouseup", "onmousemove",
                                          "onmouseover", "onmouseout", "onmouseenter", "onmouseleave", "onwheel", "onhashchange",
                                          "onpopstate", "onmessage", "onstorage", "onpageshow", "onpagehide", "oncontextmenu",
                                          "onanimationend", "ontransitionend", "onselect", "onabort", "onpointerdown",
                                          "onpointerup", "onpointermove", NULL};

static void define_dom_methods(void) {
    define_method(NodeProto, "appendChild", dom_child_op, 1, 0);
    define_method(NodeProto, "insertBefore", dom_child_op, 2, 1);
    define_method(NodeProto, "removeChild", dom_child_op, 1, 2);
    define_method(NodeProto, "replaceChild", dom_child_op, 2, 3);
    define_method(NodeProto, "cloneNode", dom_clone, 1, 0);
    define_method(NodeProto, "contains", dom_contains, 1, 0);
    define_method(NodeProto, "compareDocumentPosition", dom_compare_position, 1, 0);
    define_method(NodeProto, "hasChildNodes", dom_has_child_nodes, 0, 0);
    define_method(ElementProto, "querySelector", dom_query, 1, 0);
    define_method(DocumentProto, "querySelector", dom_query, 1, 0);
    define_method(FragmentProto, "querySelector", dom_query, 1, 0);
    define_method(ElementProto, "querySelectorAll", dom_query, 1, 1);
    define_method(DocumentProto, "querySelectorAll", dom_query, 1, 1);
    define_method(FragmentProto, "querySelectorAll", dom_query, 1, 1);
    define_method(ElementProto, "append", dom_insert_many, 1, 0);
    define_method(DocumentProto, "append", dom_insert_many, 1, 0);
    define_method(FragmentProto, "append", dom_insert_many, 1, 0);
    define_method(ElementProto, "prepend", dom_insert_many, 1, 1);
    define_method(DocumentProto, "prepend", dom_insert_many, 1, 1);
    define_method(FragmentProto, "prepend", dom_insert_many, 1, 1);
    define_method(ElementProto, "replaceChildren", dom_insert_many, 1, 5);
    define_method(DocumentProto, "replaceChildren", dom_insert_many, 1, 5);
    define_method(FragmentProto, "replaceChildren", dom_insert_many, 1, 5);
    define_method(ElementProto, "getElementsByTagName", dom_get_elements, 1, 0);
    define_method(DocumentProto, "getElementsByTagName", dom_get_elements, 1, 0);
    define_method(ElementProto, "getElementsByClassName", dom_get_elements, 1, 1);
    define_method(DocumentProto, "getElementsByClassName", dom_get_elements, 1, 1);
    define_method(ElementProto, "before", dom_insert_many, 1, 2);
    define_method(CharacterDataProto, "before", dom_insert_many, 1, 2);
    define_method(ElementProto, "after", dom_insert_many, 1, 3);
    define_method(CharacterDataProto, "after", dom_insert_many, 1, 3);
    define_method(ElementProto, "replaceWith", dom_insert_many, 1, 4);
    define_method(CharacterDataProto, "replaceWith", dom_insert_many, 1, 4);
    define_method(ElementProto, "remove", dom_remove, 0, 0);
    define_method(CharacterDataProto, "remove", dom_remove, 0, 0);
    define_method(DocumentProto, "getElementById", dom_get_element_by_id, 1, 0);
    define_method(FragmentProto, "getElementById", dom_get_element_by_id, 1, 0);
    define_method(DocumentProto, "getElementsByName", dom_get_elements, 1, 2);
    define_method(DocumentProto, "createElement", dom_create_element, 1, 0);
    define_method(DocumentProto, "createElementNS", dom_create_element, 2, 4);
    define_method(DocumentProto, "createTextNode", dom_create_element, 1, 1);
    define_method(DocumentProto, "createDocumentFragment", dom_create_element, 0, 2);
    define_method(DocumentProto, "createComment", dom_create_element, 1, 3);
    define_method(DocumentProto, "write", document_write, 1, 0);
    define_method(DocumentProto, "writeln", document_write, 1, 1);
    define_method(DocumentProto, "hasFocus", noop, 0, 0);
    define_method(ElementProto, "matches", dom_matches, 1, 0);
    define_method(ElementProto, "webkitMatchesSelector", dom_matches, 1, 0);
    define_method(ElementProto, "closest", dom_matches, 1, 1);
    define_method(ElementProto, "getAttribute", dom_attribute, 1, 0);
    define_method(ElementProto, "setAttribute", dom_attribute, 2, 1);
    define_method(ElementProto, "removeAttribute", dom_attribute, 1, 2);
    define_method(ElementProto, "hasAttribute", dom_attribute, 1, 3);
    define_method(ElementProto, "toggleAttribute", dom_attribute, 1, 4);
    define_method(ElementProto, "getAttributeNames", dom_attribute, 0, 5);
    define_method(ElementProto, "insertAdjacentHTML", dom_insert_adjacent, 2, 0);
    define_method(ElementProto, "insertAdjacentElement", dom_insert_adjacent, 2, 1);
    define_method(ElementProto, "insertAdjacentText", dom_insert_adjacent, 2, 2);
    define_method(ElementProto, "getBoundingClientRect", dom_rect, 0, 0);
    define_method(ElementProto, "getClientRects", dom_rect, 0, 1);
    define_method(ElementProto, "scrollIntoView", dom_focus, 0, 2);
    define_method(HTMLElementProto, "focus", dom_focus, 0, 0);
    define_method(SVGElementProto, "focus", dom_focus, 0, 0);
    define_method(HTMLElementProto, "blur", dom_focus, 0, 1);
    define_method(SVGElementProto, "blur", dom_focus, 0, 1);
    define_method(HTMLElementProto, "click", dom_click, 0, 0);
    define_method(EventTargetProto, "addEventListener", event_listener, 2, 0);
    define_method(EventTargetProto, "removeEventListener", event_listener, 2, 1);
    define_method(EventTargetProto, "dispatchEvent", dispatch_event_native, 1, 0);
    define_method(DocumentProto, "importNode", dom_clone, 2, 1);
    define_method(DocumentProto, "createEvent", create_event, 1, 0);
    /* the window's event handler properties (pages test for them: "onsubmit" in window).
       Not the touch ones: those would say this is a phone. */
    for (int i = 0; window_events[i]; i++) {
        if (!own_prop(global_obj, intern_c(window_events[i]))) define_hidden(global_obj, window_events[i], v_null());
    }

    static const char *positions[] = {"DOCUMENT_POSITION_DISCONNECTED", "DOCUMENT_POSITION_PRECEDING", "DOCUMENT_POSITION_FOLLOWING",
                                      "DOCUMENT_POSITION_CONTAINS", "DOCUMENT_POSITION_CONTAINED_BY", "DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC"};
    for (int i = 0; i < 6; i++) define_hidden(NodeProto, positions[i], v_num(1 << i));
    define_method(StyleProto, "setProperty", style_method, 2, 0);
    define_method(StyleProto, "getPropertyValue", style_method, 1, 1);
    define_method(StyleProto, "removeProperty", style_method, 1, 2);
    static const char *cl[] = {"add", "remove", "toggle", "contains", "replace", "item", "forEach"};
    for (int i = 0; i < 7; i++) define_method(ClassListProto, cl[i], classlist_method, 1, i);
    static const char *st[] = {"getItem", "setItem", "removeItem", "clear", "key"};
    for (int i = 0; i < 5; i++) define_method(StorageProto, st[i], storage_method, 1, i);
    static const char *sp[] = {"get", "has", "getAll", "set", "append", "delete", "toString", "forEach"};
    for (int i = 0; i < 8; i++) define_method(SearchParamsProto, sp[i], search_params_method, 1, i);
    define_method(UrlProto, "toString", url_to_string, 0, 0);
    define_method(UrlProto, "toJSON", url_to_string, 0, 0);
}

/* A constructor-like function for instanceof checks (HTMLElement, Node...). */
static void dom_interface(const char *name, JsObj *proto) {
    int html = !strncmp(name, "HTML", 4) && strstr(name, "Element");
    JsObj *f = make_native(name, html ? html_element_ctor : noop, 0, 0);
    f->fn_kind = FN_NORMAL;
    prop_set_raw(f, S_prototype, v_obj(proto), P_HIDDEN);
    if (proto != global_obj && !own_prop(proto, S_constructor)) define_hidden(proto, "constructor", v_obj(f));
    define_hidden(global_obj, name, v_obj(f));
}

/* Set up the scripting world for the page now in `document`. */
/* crypto.randomUUID(): a random (version 4) UUID */
NATIVE(random_uuid) {
    UNUSED;
    unsigned char b[16];
    getrandom(b, sizeof(b));
    b[6] = (unsigned char)((b[6] & 0x0F) | 0x40);
    b[8] = (unsigned char)((b[8] & 0x3F) | 0x80);
    static const char hex[] = "0123456789abcdef";
    char text[37];
    int k = 0;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) text[k++] = '-';
        text[k++] = hex[b[i] >> 4];
        text[k++] = hex[b[i] & 15];
    }
    text[k] = 0;
    *ret = v_str(str_c(text));
    return C_NORMAL;
}

static void js_page_start(void) {
    js_init_builtins();
    gc_trigger_set(0);
    init_dom_names();
    NodeProto = obj_new_raw(CL_OBJECT, ObjectProto);
    DocumentProto = obj_new_raw(CL_OBJECT, NodeProto);
    EventProto = obj_new_raw(CL_OBJECT, ObjectProto);
    StyleProto = obj_new_raw(CL_OBJECT, ObjectProto);
    ClassListProto = obj_new_raw(CL_OBJECT, ObjectProto);
    DatasetProto = obj_new_raw(CL_OBJECT, ObjectProto);
    StorageProto = obj_new_raw(CL_OBJECT, ObjectProto);
    SearchParamsProto = obj_new_raw(CL_OBJECT, ObjectProto);
    UrlProto = obj_new_raw(CL_OBJECT, ObjectProto);
    EventTargetProto = obj_new_raw(CL_OBJECT, ObjectProto);
    NodeProto->proto = EventTargetProto;
    ElementProto = obj_new_raw(CL_OBJECT, NodeProto);
    HTMLElementProto = obj_new_raw(CL_OBJECT, ElementProto);
    SVGElementProto = obj_new_raw(CL_OBJECT, ElementProto);
    CharacterDataProto = obj_new_raw(CL_OBJECT, NodeProto);
    TextProto = obj_new_raw(CL_OBJECT, CharacterDataProto);
    CommentProto = obj_new_raw(CL_OBJECT, CharacterDataProto);
    FragmentProto = obj_new_raw(CL_OBJECT, NodeProto);
    ShadowRootProto = obj_new_raw(CL_OBJECT, FragmentProto);
    define_dom_methods();
    JsObj *w = global_obj;
    define_hidden(w, "window", v_obj(w));
    define_hidden(w, "self", v_obj(w));
    define_hidden(w, "top", v_obj(w));
    define_hidden(w, "parent", v_obj(w));
    define_hidden(w, "frames", v_obj(w));
    define_hidden(w, "document", wrap_v(document));
    define_hidden(w, "name", v_str(S_empty));
    define_hidden(w, "closed", v_bool(0));
    define_hidden(w, "isSecureContext", v_bool(!strncasecmp(current_url, "https://", 8)));
    define_hidden(w, "origin", v_str(S_empty));
    define_hidden(w, "devicePixelRatio", v_num(page_zoom / 100.0));
    define_hidden(w, "scrollX", v_num(0));
    define_hidden(w, "pageXOffset", v_num(0));
    define_hidden(w, "onload", v_null());
    location_obj = new_object();
    set_url_parts(location_obj, current_url);
    define_getter(location_obj, "href", location_href_get, location_href_set, 0);
    define_method(location_obj, "assign", location_method, 1, 0);
    define_method(location_obj, "replace", location_method, 1, 0);
    define_method(location_obj, "reload", location_method, 0, 1);
    define_method(location_obj, "toString", location_method, 0, 2);
    define_getter(w, "location", window_location_get, window_location_set, 0);
    JsObj *nav = new_object();
    define_hidden(w, "navigator", v_obj(nav));
    Prop *doc_prop = own_prop(w, intern_c("document"));
    missing_document = doc_prop && doc_prop->v.t == V_OBJ ? doc_prop->v.u.o : NULL;
    prop_set_raw(nav, intern_c("userAgent"), v_str(intern_c("Mozilla/5.0 (RDX; x86_64) RDX-Browser/0.4")), 0);
    prop_set_raw(nav, intern_c("appName"), v_str(intern_c("Netscape")), 0);
    prop_set_raw(nav, intern_c("appVersion"), v_str(intern_c("5.0 (RDX)")), 0);
    prop_set_raw(nav, intern_c("platform"), v_str(intern_c("RDX x86_64")), 0);
    prop_set_raw(nav, intern_c("vendor"), v_str(S_empty), 0);
    prop_set_raw(nav, intern_c("language"), v_str(intern_c("en-US")), 0);
    JsObj *langs = new_array(2);
    arr_push(langs, v_str(intern_c("en-US")));
    arr_push(langs, v_str(intern_c("en")));
    prop_set_raw(nav, intern_c("languages"), v_obj(langs), 0);
    prop_set_raw(nav, intern_c("cookieEnabled"), v_bool(1), 0);
    prop_set_raw(nav, intern_c("onLine"), v_bool(1), 0);
    prop_set_raw(nav, intern_c("hardwareConcurrency"), v_num(1), 0);
    prop_set_raw(nav, intern_c("maxTouchPoints"), v_num(0), 0);
    prop_set_raw(nav, intern_c("webdriver"), v_bool(0), 0);
    define_method(nav, "vibrate", noop, 1, 0);
    JsObj *screen = new_object();
    define_hidden(w, "screen", v_obj(screen));
    prop_set_raw(screen, intern_c("width"), v_num(1280), 0);
    prop_set_raw(screen, intern_c("height"), v_num(800), 0);
    prop_set_raw(screen, intern_c("availWidth"), v_num(1280), 0);
    prop_set_raw(screen, intern_c("availHeight"), v_num(770), 0);
    prop_set_raw(screen, intern_c("colorDepth"), v_num(24), 0);
    JsObj *hist = new_object();
    define_hidden(w, "history", v_obj(hist));
    define_method(hist, "pushState", history_method, 3, 0);
    define_method(hist, "replaceState", history_method, 3, 0);
    define_method(hist, "back", history_method, 0, 1);
    define_method(hist, "go", history_method, 1, 2);
    define_method(hist, "forward", history_method, 0, 2);
    prop_set_raw(hist, K_length, v_num(1), 0);
    prop_set_raw(hist, intern_c("state"), v_null(), 0);
    JsObj *perf = new_object();
    define_hidden(w, "performance", v_obj(perf));
    define_method(perf, "now", performance_now, 0, 0);
    if (!local_storage) local_storage = storage_new();
    session_storage = storage_new();
    local_changed = obj_new_raw(CL_MAP, MapProto);
    storage_fill();
    define_hidden(w, "localStorage", v_obj(local_storage));
    define_hidden(w, "sessionStorage", v_obj(session_storage));
    define_method(w, "setTimeout", set_timer, 2, 0);
    define_method(w, "setInterval", set_timer, 2, 1);
    define_method(w, "requestAnimationFrame", set_timer, 1, 2);
    define_method(w, "setImmediate", set_timer, 1, 0);
    define_method(w, "clearTimeout", clear_timer, 1, 0);
    define_method(w, "clearInterval", clear_timer, 1, 0);
    define_method(w, "cancelAnimationFrame", clear_timer, 1, 0);
    define_method(w, "cancelIdleCallback", clear_timer, 1, 0);
    define_method(w, "addEventListener", event_listener, 2, 0);
    define_method(w, "removeEventListener", event_listener, 2, 1);
    define_method(w, "dispatchEvent", dispatch_event_native, 1, 0);
    define_method(w, "alert", window_alert, 1, 0);
    define_method(w, "confirm", window_alert, 1, 1);
    define_method(w, "prompt", window_alert, 1, 2);
    define_method(w, "scrollTo", window_scroll, 2, 0);
    define_method(w, "scroll", window_scroll, 2, 0);
    define_method(w, "scrollBy", window_scroll, 2, 1);
    define_method(w, "getComputedStyle", window_get_computed_style, 1, 0);
    define_method(w, "matchMedia", window_match_media, 1, 0);
    define_method(w, "btoa", base64, 1, 0);
    define_method(w, "atob", base64, 1, 1);
    define_method(w, "focus", noop, 0, 0);
    define_method(w, "blur", noop, 0, 0);
    define_method(w, "open", window_open, 1, 0);
    define_method(w, "__copy", window_copy, 1, 0);
    define_method(w, "close", noop, 0, 0);
    define_method(w, "print", window_print, 0, 0);
    frames_js_init(w);
    make_ctor("URLSearchParams", search_params_ctor, 1, 0, SearchParamsProto);
    JsObj *url_c = make_ctor("URL", url_ctor, 2, 0, UrlProto);
    define_method(url_c, "createObjectURL", object_url, 1, 0);
    define_method(url_c, "revokeObjectURL", object_url, 1, 1);
    net_page_start(w);
    sockets_page_start(w);
    media_page_start(w);
    define_method(w, "__rdxBytes", rdx_bytes, 1, 0);
    define_method(w, "__rdxBuffer", rdx_bytes, 1, 1);
    define_method(w, "__rdxText", rdx_bytes, 1, 2);
    define_method(w, "__rdxZip", rdx_zip, 3, 0);
    define_method(w, "__rdxDocument", dom_create_element, 0, 5);
    events_start(w);
    JsObj *po = make_ctor("PerformanceObserver", observer_ctor, 1, 0, NULL);
    JsObj *ObsProto = own_prop(po, S_prototype)->v.u.o;
    define_method(ObsProto, "observe", noop, 1, 0);
    define_method(ObsProto, "disconnect", noop, 0, 0);
    define_method(ObsProto, "takeRecords", array_of, 0, 0);
    define_hidden(po, "supportedEntryTypes", v_obj(new_array(0)));
    dom_interface("EventTarget", EventTargetProto);
    dom_interface("Node", NodeProto);
    dom_interface("Element", ElementProto);
    dom_interface("HTMLElement", HTMLElementProto);
    dom_interface("SVGElement", SVGElementProto);
    dom_interface("SVGSVGElement", SVGElementProto);
    dom_interface("CharacterData", CharacterDataProto);
    dom_interface("Text", TextProto);
    dom_interface("Comment", CommentProto);
    dom_interface("DocumentFragment", FragmentProto);
    dom_interface("ShadowRoot", ShadowRootProto);
    define_method(ElementProto, "attachShadow", dom_attach_shadow, 1, 0);
    define_hidden(ElementProto, "shadowRoot", v_null());
    for (int i = 0; i < IFACE_COUNT; i++) {
        tag_protos[i] = HTMLElementProto;
        if (!strcmp(IFACE_TAGS[i][1], "HTMLElement")) continue;
        for (int k = 0; k < i; k++) /* (one prototype per interface: h1..h6, td/th share) */
            if (!strcmp(IFACE_TAGS[k][1], IFACE_TAGS[i][1])) tag_protos[i] = tag_protos[k];
        if (tag_protos[i] != HTMLElementProto) continue;
        tag_protos[i] = obj_new_raw(CL_OBJECT, HTMLElementProto);
        dom_interface(IFACE_TAGS[i][1], tag_protos[i]);
    }
    static const struct { const char *tag, *name; Native fn; int magic; } own_methods[] = {
        {"input", "select", dom_focus, 3}, {"textarea", "select", dom_focus, 3}, {"form", "submit", noop, 0}, {"form", "reset", noop, 0}};
    for (int i = 0; i < IFACE_COUNT; i++)
        for (int k = 0; k < 4; k++)
            if (!strcmp(IFACE_TAGS[i][0], own_methods[k].tag)) define_method(tag_protos[i], own_methods[k].name, own_methods[k].fn, 0, own_methods[k].magic);
    dom_interface("Document", DocumentProto);
    dom_interface("HTMLDocument", DocumentProto);
    dom_interface("Window", global_obj);
    dom_accessors_make();
    canvas_page_start(w);
    wasm_page_start();
    webgl_page_start();
    elements_start(w);
    define_method(w, "__rdxRenderSoon", render_soon, 1, 0);
    define_method(w, "__rdxAll", rdx_all, 1, 0);
    define_method(DocumentProto, "elementFromPoint", element_from_point, 2, 0);
    define_method(w, "__rdxSupports", css_supports, 1, 0);
    for (int i = 0; i < (int)(sizeof(window_events) / sizeof(window_events[0])) - 1; i++)
        if (!own_prop(HTMLElementProto, intern_c(window_events[i]))) define_hidden(HTMLElementProto, window_events[i], v_null());
    JsObj *crypto = new_object();
    define_hidden(w, "crypto", v_obj(crypto));
    define_method(crypto, "randomUUID", random_uuid, 0, 0);
    define_method(crypto, "getRandomValues", get_random_values, 1, 0);
    current_script = NULL;
    page_loaded = 0;
    /* the features written in JavaScript (web/prelude.js) */
    missing_on = 0;
    if (js_enabled) js_run_script(JS_PRELUDE, (int)sizeof(JS_PRELUDE) - 1, "the browser's prelude");
    if (getenv("BROWSER_MISSING")) { /* everything made so far is the browser's own */
        for (int i = 0; i < heap_n; i++) heap_blocks[i]->builtin = 1;
        missing_on = 1;
    }
    js_errors = 0;
    dom_dirty = 0;
    free(js_navigate);
    js_navigate = NULL;
    js_alert[0] = 0;
}

/* Free everything scripts made: called before the next page. */
static void js_page_end(void) {
    storage_save(1);
    attribute_lists_forget();
    while (heap_n) {
        Gc *g = heap_blocks[--heap_n];
        if (g->kind == K_OBJ) {
            JsObj *o = (JsObj *)g;
            if (o->cls == CL_NODE && o->node) o->node->js = NULL;
        }
        gc_free(g);
    }
    heap_since_gc = 0;
    local_storage = session_storage = local_changed = NULL;
    global_obj = NULL;
    location_obj = NULL;
    elements_end();
    sockets_page_end();
    net_page_end();
    media_page_end();
    load_wanted = dom_interactive = 0;
    render_hook = v_undef();
    html_all = NULL;
    render_due = 0;
    memset(event_protos, 0, sizeof(event_protos));
    ElementProto = NULL; /* (the next page makes its own) */
    timer_count = 0;
    arena_free_all();
    /* free the nodes scripts took out of the page */
    for (int i = 0; i < orphan_count; i++) {
        if (orphans[i]->parent || orphans[i] == document) orphans[i]->orphan = 0;
        else doomed_push(orphans[i]);
    }
    orphan_count = 0;
    doomed_free();
    js_oom = 0;
    console_text.len = 0;
    if (console_text.p) console_text.p[0] = 0;
}

/* Run the page's scripts in order, then DOMContentLoaded. */
static void js_run_page_scripts(void) {
    if (!js_enabled) return;
    page_script_start = uptime_ms();
    page_script_bytes = 0;
    page_scripts_skipped = 0;
    memory_low = 0;
    page_script_fetch_ms = 0;
    page_script_fetches = 0;
    /* a snapshot of the <script> elements: scripts may add more (those run when inserted) */
    int count = 0;
    for (Node *d = document; d; d = next_in_tree(d, document)) count += d->type == NODE_ELEMENT && is(d->tag, "script");
    if (!count) return;
    Node **list = malloc(sizeof(Node *) * (size_t)count);
    if (!list) return;
    int k = 0;
    for (Node *d = document; d && k < count; d = next_in_tree(d, document)) {
        if (d->type == NODE_ELEMENT && is(d->tag, "script")) {
            wrap(d); /* (pinned: a script removing it cannot free it) */
            list[k++] = d;
        }
    }
    prefetch_scripts();
    for (int later = 0; later < 2 && !js_navigate; later++) { /* those with async or defer after the others */
        for (int i = 0; i < k && !js_navigate; i++) {
            char t[8];
            int defer = attr(list[i], "src", t, sizeof(t)) && (attr(list[i], "defer", t, sizeof(t)) || attr(list[i], "async", t, sizeof(t)));
            if (defer == later && contains_node(document, list[i])) run_script_element(list[i], 0);
        }
    }
    prefetch_end(script_prefetch);
    script_prefetch = NULL;
    free(list);
    if (getenv("BROWSER_TIMING")) memory_report("after the page's scripts");
    if (getenv("BROWSER_TIMING"))
        printf("[timing] %d scripts fetched in %d ms, %d KiB of script\n", page_script_fetches, (int)page_script_fetch_ms, (int)(page_script_bytes / 1024));
    if (getenv("BROWSER_TIMING"))
        printf("[timing] connections: %d new (%d ms), %d reused; waiting for replies %d ms, unpacking %d ms\n", stat_conn_new, (int)stat_connect_ms, stat_conn_reused, (int)stat_wait_ms, (int)stat_unpack_ms);
    if (page_scripts_skipped) {
        char msg[120] = "the page has more script than RDX can run: ";
        char n[12];
        number_to_text(page_scripts_skipped, n);
        strncat_safe(msg, n, 10);
        strncat_safe(msg, " scripts were skipped", 30);
        strncat_safe(msg, js_oom || memory_low ? " (not enough memory)" : uptime_ms() - page_script_start >= PAGE_SCRIPT_MS ? " (out of time)" : " (too much script)", 30);
        js_report(msg);
        js_errors++;
    }
}

static int js_dispatch(Node *target, JsObj *event);

/* An error nothing caught (or, with a promise, a rejection nothing listened
   to): the page hears of it, and the console unless it says not to. */
static void window_error(Value e, JsObj *promise) {
    static int busy;
    Value before = js_exception;
    js_exception = e;
    char text[512];
    strcpy(text, promise ? "in a promise: " : "");
    describe_exception(text + strlen(text), sizeof(text) - 20);
    js_exception = before;
    strncpy(js_last_error, text, sizeof(js_last_error) - 1);
    int dealt_with = 0;
    if (!busy && !js_abort && !js_oom && document) {
        busy = 1;
        JsObj *ev = new_event(promise ? "unhandledrejection" : "error", 0, 1);
        if (promise) {
            prop_set_raw(ev, intern_c("promise"), v_obj(promise), 0);
            prop_set_raw(ev, intern_c("reason"), e, 0);
        } else {
            Buf m = {0};
            buf_c(&m, "Uncaught ");
            buf_c(&m, text);
            prop_set_raw(ev, intern_c("message"), v_str(buf_done(&m)), 0);
            prop_set_raw(ev, intern_c("filename"), v_str(str_c(current_url)), 0);
            prop_set_raw(ev, intern_c("lineno"), v_num(js_exec_line), 0);
            prop_set_raw(ev, K_error, e, 0);
        }
        dealt_with = js_dispatch(NULL, ev);
        busy = 0;
    }
    if (js_trace_throws && promise) printf("[rejected] %s\n", text);
    if (!dealt_with) js_report(text);
}

/* Dispatch an event from the browser (a click, a key...): returns 1 if a
   script prevented the default action. */
static int js_dispatch(Node *target, JsObj *event) {
    if (!js_enabled || !global_obj) return 0;
    char here;
    js_set_stack_base(&here);
    JsRun run;
    js_run_begin(&run, SCRIPT_MS);
    int r = dispatch_event(target ? wrap(target) : global_obj, event);
    if (r < 0) {
        describe_exception(js_last_error, sizeof(js_last_error));
        js_report(js_last_error);
        js_errors++;
        js_abort = 0;
        r = 0;
    }
    js_run_end(&run);
    run_microtasks();
    return r;
}

static int js_fire(Node *target, const char *type, int bubbles, int cancelable) {
    if (!js_enabled || !global_obj) return 0;
    return js_dispatch(target, new_event(type, bubbles, cancelable));
}

/* The page's text is there and its own scripts have run. */
static void page_interactive(void) {
    dom_interactive = 1;
    js_fire(document, "readystatechange", 0, 0);
    js_fire(document, "DOMContentLoaded", 1, 0);
}

/* Pictures fetched with the page: tell their elements. */
static void image_events(void) {
    while (images_due) {
        images_due = 0;
        for (Node *n = document; n; n = next_in_tree(n, document))
            if (n->img_event) {
                n->img_event = 0;
                js_fire(n, n->img_state == 1 ? "load" : "error", 0, 0);
                images_due = 1; /* (look again: scripts may have changed the tree) */
                break;
            }
    }
}

/* Everything the page came with is there: the load event (later, if
   scripts it put in are still being fetched). */
static void page_finish(void) {
    if (images_due) image_events();
    load_wanted = !load_ready();
    if (load_wanted || page_loaded) return;
    page_loaded = 1;
    js_fire(document, "readystatechange", 0, 0);
    js_fire(NULL, "load", 0, 0);
}

