/* web/js_canvas.c - <canvas> and its "2d" context, OffscreenCanvas,
   ImageBitmap, ImageData, Path2D. Part of the browser (included after
   svg.c). The drawing itself is in draw2d.c. */

/* What a canvas's pixels are in. The element, its context and pictures made
   from it hold on to it. */
typedef struct Surface {
    int refs, w, h;
    unsigned *px;             /* 0xAARRGGBB; NULL: none yet (or no memory) */
    unsigned char opaque;     /* its context was asked for with alpha: false */
    unsigned char tainted;    /* something from another site was drawn: scripts may not read it */
    unsigned char dirty;      /* drawn on since it was last shown */
    unsigned char bitmap;     /* an ImageBitmap, not a canvas */
    struct Gl *gl;            /* WebGL draws on it: px is only brought up to date when asked for */
} Surface;
static void surface_fresh(Surface *s, int shown); /* (js_webgl.c) */
static JsObj *webgl_new(Surface *s, int version, Value opts);

enum { CK_SURFACE = 1, CK_2D, CK_PAINT, CK_PATH }; /* fn_kind of CL_CANVAS objects */
enum { TA_START, TA_END, TA_LEFT, TA_RIGHT, TA_CENTER };
enum { TB_ALPHABETIC, TB_TOP, TB_HANGING, TB_MIDDLE, TB_IDEOGRAPHIC, TB_BOTTOM };

typedef struct {              /* what save() saves besides draw2d's */
    unsigned color[2], shadow;
    char *font;               /* as it is told back; NULL: 10px sans-serif */
    unsigned char face, bold, italic, align, baseline, rtl, quality;
    int size64;
    double letter, word;
} TextState;

typedef struct {
    Surface *s;
    Draw2D *d;
    TextState *st;            /* [d2_depth] is in use */
    int room;
} Ctx2D;

#define CANVAS_MOST (64 << 20) /* pixels */
static JsObj *CanvasCtxProto, *CanvasGradientProto, *CanvasPatternProto, *Path2DProto, *OffscreenProto, *BitmapProto, *ImageDataProto, *TextMetricsProto;
static int canvas_drawn;      /* one of this page's was drawn on: show it */

static Surface *surface_new(int w, int h) {
    Surface *s = calloc(1, sizeof(Surface));
    if (!s) return NULL;
    s->refs = 1, s->w = w, s->h = h;
    if (w > 0 && h > 0 && (long long)w * h <= CANVAS_MOST) s->px = calloc((size_t)w * (size_t)h, 4);
    if (s->px) heap_since_gc += (size_t)w * (size_t)h * 4;
    return s;
}
static void surface_drop(void *p) {
    Surface *s = p;
    if (!s || --s->refs) return;
    free(s->px);
    free(s);
}

static int throw_dom(const char *name, const char *msg) {
    Prop *p = own_prop(global_obj, intern_c("DOMException"));
    Value args[2] = {v_str(str_new(msg, (int)strlen(msg))), v_str(intern_c(name))}, e;
    if (!p || p->v.t != V_OBJ) return throw_error(ErrorProto, msg);
    TRY(construct(p->v.u.o, args, 2, p->v.u.o, &e));
    js_exception = e;
    return C_THROW;
}

/* The width and height attributes. */
static void canvas_size(Node *n, int *w, int *h) {
    char v[32];
    for (int i = 0; i < 2; i++) {
        int *to = i ? h : w;
        *to = i ? 150 : 300;
        if (!attr(n, i ? "height" : "width", v, sizeof(v))) continue;
        const char *p = v;
        while (is_space(*p)) p++;
        if (*p == '+') p++;
        if (*p < '0' || *p > '9') continue;
        long long k = 0;
        for (; *p >= '0' && *p <= '9'; p++) if (k < 1 << 30) k = k * 10 + (*p - '0');
        *to = k > 0x7FFFFFFF ? (i ? 150 : 300) : (int)k;
    }
}

static void texts_free(Ctx2D *c) {
    for (int i = 0; i < c->room; i++) free(c->st[i].font);
}

static void canvas_free(JsObj *o) { /* (collected) */
    if (o->fn_kind == CK_SURFACE) surface_drop(o->extra);
    else if (o->fn_kind == CK_PAINT) d2_paint_free(o->extra);
    else if (o->fn_kind == CK_PATH) d2_shape_free(o->extra);
    else if (o->extra) {
        Ctx2D *c = o->extra;
        d2_free(c->d);
        texts_free(c);
        free(c->st);
        surface_drop(c->s);
        free(c);
    }
}

/* Everything as at first: the size was set, or reset() was called. */
static void context_reset(JsObj *o) {
    Ctx2D *c = o->extra;
    d2_pixels(c->d, c->s->px, c->s->w, c->s->h);
    texts_free(c);
    memset(c->st, 0, sizeof(TextState) * (size_t)c->room);
    c->st[0] = (TextState){.color = {0xFF000000u, 0xFF000000u}, .face = FACE_SANS, .size64 = 640};
    for (int i = 0; i < o->nbound; i++) o->bound[i] = v_undef();
}

static void surface_changed(Surface *s) {
    s->dirty = 1;
    canvas_drawn = 1;
}

/* The element's width or height was set: a new, empty picture. */
static void canvas_resized(Node *n) {
    Surface *s = n->surface;
    if (!s) return;
    int w, h;
    canvas_size(n, &w, &h);
    if (w == s->w && h == s->h && s->px) memset(s->px, 0, (size_t)w * (size_t)h * 4);
    else {
        free(s->px);
        s->px = NULL;
        s->w = w, s->h = h;
        if (w > 0 && h > 0 && (long long)w * h <= CANVAS_MOST) s->px = calloc((size_t)w * (size_t)h, 4);
        if (s->px) heap_since_gc += (size_t)w * (size_t)h * 4;
    }
    s->tainted = 0;
    JsObj *o = n->js;
    if (s->gl) gl_resize(s->gl, w, h);
    if (o && o->target && o->target->cls == CL_CANVAS) context_reset(o->target);
    surface_changed(s);
}

NATIVE(illegal_ctor) {
    UNUSED;
    *ret = v_undef();
    return throw_type("Illegal constructor", NULL, NULL);
}

/* What a canvas without alpha shows: all of it on black. */
static void mix_black(unsigned *p) {
    unsigned a = *p >> 24;
    if (a == 255) return;
    *p = 0xFF000000u | ((*p >> 16 & 255) * a / 255) << 16 | ((*p >> 8 & 255) * a / 255) << 8 | (*p & 255) * a / 255;
}

static unsigned *video_frame(const Node *n, int *w, int *h); /* (video.c) */

static JsObj *canvas_obj(int kind, JsObj *proto, void *extra) {
    JsObj *o = obj_new_raw(CL_CANVAS, proto);
    o->fn_kind = (unsigned char)kind;
    o->extra = extra;
    return o;
}

static void *canvas_of(Value v, int kind) { return v.t == V_OBJ && v.u.o->cls == CL_CANVAS && v.u.o->fn_kind == kind ? v.u.o->extra : NULL; }

static JsObj *context_new(Surface *s) {
    Ctx2D *c = calloc(1, sizeof(Ctx2D));
    if (!c) return NULL;
    c->room = 8;
    c->st = calloc((size_t)c->room, sizeof(TextState));
    c->d = c->st ? d2_new(s->px, s->w, s->h) : NULL;
    if (!c->d) {
        free(c->st);
        free(c);
        return NULL;
    }
    s->refs++;
    c->s = s;
    JsObj *o = canvas_obj(CK_2D, CanvasCtxProto, c);
    context_reset(o);
    return o;
}

static int option(Value opts, const char *name, int otherwise) {
    Value v;
    if (opts.t != V_OBJ || get_value(opts, intern_c(name), &v) != C_NORMAL || v.t == V_UNDEF) return otherwise;
    return to_boolean(v);
}

/* canvas.getContext(kind, options) (an element's and an OffscreenCanvas's) */
NATIVE(canvas_get_context) {
    UNUSED;
    JsStr *kind;
    *ret = v_null();
    TRY(to_string(ARG(0), &kind));
    JsObj *me = this_v.t == V_OBJ ? this_v.u.o : NULL;
    int element = me && me->cls == CL_NODE && is(me->node->tag, "canvas");
    if (!element && !canvas_of(this_v, CK_SURFACE)) return throw_type("Illegal invocation", NULL, NULL);
    int gl = !strcmp(kind->s, "webgl") || !strcmp(kind->s, "experimental-webgl") ? 1 : !strcmp(kind->s, "webgl2") ? 2 : 0;
    if (!gl && strcmp(kind->s, "2d")) return C_NORMAL;
    if (me->target) { /* (the first kind asked for stays the only one) */
        int is_gl = me->target->cls == CL_WEBGL ? ((Gl *)me->target->extra)->version : 0;
        if (is_gl == gl) *ret = v_obj(me->target);
        return C_NORMAL;
    }
    Surface *s = element ? me->node->surface : me->extra;
    if (!s) {
        int w, h;
        canvas_size(me->node, &w, &h);
        if (!(s = me->node->surface = surface_new(w, h))) return C_NORMAL;
    }
    JsObj *o = gl ? webgl_new(s, gl, ARG(1)) : context_new(s);
    if (!o) return C_NORMAL;
    if (!gl) s->opaque = !option(ARG(1), "alpha", 1);
    o->node = element ? me->node : NULL;
    define_hidden(o, "canvas", v_obj(me));
    me->target = o;
    *ret = v_obj(o);
    return C_NORMAL;
}

#define CTX                                                                      \
    UNUSED;                                                                      \
    Ctx2D *c = canvas_of(this_v, CK_2D);                                         \
    if (!c) return throw_type("Illegal invocation", NULL, NULL);                 \
    TextState *st = &c->st[d2_depth(c->d)];                                      \
    (void)st;                                                                    \
    *ret = v_undef()
#define NUMBERS(n)                                                               \
    double v[(n) + 1];                                                           \
    int finite = 1;                                                              \
    if (argc < (n)) return few_arguments(n, argc);                               \
    for (int i_ = 0; i_ < (n); i_++) {                                           \
        TRY(to_number(args[i_], &v[i_]));                                        \
        finite &= isfinite(v[i_]) != 0;                                          \
    }

static int few_arguments(int want, int have) {
    char msg[80];
    snprintf(msg, sizeof(msg), "%d arguments required, but only %d present.", want, have);
    return throw_error(TypeErrorProto, msg);
}

/* ---------------------------------------------------------------- the state */

/* fillStyle (0) or strokeStyle (1), as objects: gradients and patterns */
static Value *style_slot(JsObj *o, int stroke) {
    Ctx2D *c = o->extra;
    int at = d2_depth(c->d) * 2 + stroke;
    if (at >= o->nbound) {
        Value *b = realloc(o->bound, sizeof(Value) * (size_t)(at + 9));
        if (!b) return NULL;
        for (int i = o->nbound; i < at + 9; i++) b[i] = v_undef();
        o->bound = b;
        o->nbound = at + 9;
    }
    return &o->bound[at];
}

/* save (0), restore (1), reset (2) */
NATIVE(ctx_state) {
    CTX;
    int what = self->magic & 0xFFFF, depth = d2_depth(c->d);
    JsObj *o = this_v.u.o;
    if (what == 2) {
        if (c->s->px) memset(c->s->px, 0, (size_t)c->s->w * (size_t)c->s->h * 4);
        context_reset(o);
        surface_changed(c->s);
        return C_NORMAL;
    }
    if (what == 1) {
        if (depth) {
            for (int k = 0; k < 2; k++) *style_slot(o, k) = v_undef();
            free(st->font);
            st->font = NULL;
            d2_restore(c->d);
        }
        return C_NORMAL;
    }
    if (depth + 1 >= c->room) {
        TextState *more = realloc(c->st, sizeof(TextState) * (size_t)c->room * 2);
        if (!more) return C_NORMAL;
        memset(more + c->room, 0, sizeof(TextState) * (size_t)c->room);
        c->st = more;
        c->room *= 2;
    }
    Value now[2] = {*style_slot(o, 0), *style_slot(o, 1)};
    d2_save(c->d);
    if (d2_depth(c->d) == depth) return C_NORMAL;
    c->st[depth + 1] = c->st[depth];
    if (c->st[depth].font) c->st[depth + 1].font = copy_of(c->st[depth].font, (int)strlen(c->st[depth].font));
    for (int k = 0; k < 2; k++) *style_slot(o, k) = now[k];
    return C_NORMAL;
}

static Value color_told(unsigned c) {
    char t[64];
    if (c >> 24 == 255) snprintf(t, sizeof(t), "#%06x", c & 0xFFFFFF);
    else {
        int a = (int)(c >> 24), k = (a * 100 + 127) / 255, m = 100;
        if ((k * 255 + 50) / 100 != a) k = (a * 1000 + 127) / 255, m = 1000;
        char part[8];
        snprintf(part, sizeof(part), m == 100 ? "%02d" : "%03d", k);
        for (int i = (int)strlen(part) - 1; i > 0 && part[i] == '0'; i--) part[i] = 0;
        snprintf(t, sizeof(t), "rgba(%d, %d, %d, %s%s)", (int)(c >> 16 & 255), (int)(c >> 8 & 255), (int)(c & 255), k ? "0." : "0", k ? part : "");
    }
    return v_str(str_new(t, (int)strlen(t)));
}

static int canvas_color(Ctx2D *c, JsObj *o, Value v, unsigned *out) { /* 0: not understood */
    JsStr *s;
    if (to_string(v, &s) != C_NORMAL) return -1;
    unsigned color = 0;
    (void)c;
    if (word_is(s->s, "currentcolor")) {
        *out = o->node ? (o->node->style.color & 0xFFFFFF) | 0xFF000000u : 0xFF000000u;
        return 1;
    }
    int got = parse_color(s->s, &color);
    if (!got) return 0;
    *out = got == 2 ? 0 : color ^ 0xFF000000u;
    return 1;
}

NATIVE(ctx_style_get) {
    CTX;
    int which = self->magic & 0xFFFF; /* 2: shadowColor */
    Value *slot = which < 2 ? style_slot(this_v.u.o, which) : NULL;
    *ret = slot && slot->t == V_OBJ ? *slot : color_told(which < 2 ? st->color[which] : st->shadow);
    return C_NORMAL;
}
NATIVE(ctx_style_set) {
    CTX;
    int which = self->magic & 0xFFFF;
    D2Paint *p = which < 2 ? canvas_of(ARG(0), CK_PAINT) : NULL;
    if (p) {
        Value *slot = style_slot(this_v.u.o, which);
        if (slot) *slot = ARG(0);
        d2_paint(c->d, which, p);
        if (ARG(0).u.o->magic) c->s->tainted = 1; /* (a pattern of another site's picture) */
        return C_NORMAL;
    }
    unsigned color;
    int got = canvas_color(c, this_v.u.o, ARG(0), &color);
    if (got < 0) return C_THROW;
    if (!got) return C_NORMAL;
    if (which == 2) {
        st->shadow = color;
        d2_shadow(c->d, color);
        return C_NORMAL;
    }
    Value *slot = style_slot(this_v.u.o, which);
    if (slot) *slot = v_undef();
    st->color[which] = color;
    d2_color(c->d, which, color);
    return C_NORMAL;
}

NATIVE(ctx_number_get) {
    CTX;
    double v = d2_get(c->d, self->magic & 0xFFFF);
    *ret = (self->magic & 0xFFFF) == D2_SMOOTH ? v_bool(v != 0) : v_num(v);
    return C_NORMAL;
}
NATIVE(ctx_number_set) {
    CTX;
    int what = self->magic & 0xFFFF;
    double v;
    if (what == D2_SMOOTH) {
        d2_set(c->d, what, to_boolean(ARG(0)));
        return C_NORMAL;
    }
    TRY(to_number(ARG(0), &v));
    if (!isfinite(v) || (what == D2_ALPHA && (v < 0 || v > 1)) || ((what == D2_WIDTH || what == D2_MITER) && v <= 0) || (what == D2_SHADOW_BLUR && v < 0)) return C_NORMAL;
    d2_set(c->d, what, v);
    return C_NORMAL;
}

/* Settings that are one of some words */
static const char *const CAPS[] = {"butt", "round", "square", NULL}, *const JOINS[] = {"miter", "round", "bevel", NULL}, *const ALIGNS[] = {"start", "end", "left", "right", "center", NULL},
                  *const BASELINES[] = {"alphabetic", "top", "hanging", "middle", "ideographic", "bottom", NULL}, *const DIRECTIONS[] = {"ltr", "rtl", "inherit", NULL},
                  *const QUALITIES[] = {"low", "medium", "high", NULL};
enum { CW_CAP, CW_JOIN, CW_OP, CW_ALIGN, CW_BASELINE, CW_DIRECTION, CW_QUALITY };
static const char *const *const CANVAS_WORDS[] = {CAPS, JOINS, D2_OPS, ALIGNS, BASELINES, DIRECTIONS, QUALITIES};

NATIVE(ctx_word_get) {
    CTX;
    int w = self->magic & 0xFFFF;
    int at = w == CW_CAP ? (int)d2_get(c->d, D2_CAP) : w == CW_JOIN ? (int)d2_get(c->d, D2_JOIN) : w == CW_OP ? (int)d2_get(c->d, D2_OP)
           : w == CW_ALIGN ? st->align : w == CW_BASELINE ? st->baseline : w == CW_DIRECTION ? st->rtl : st->quality;
    *ret = v_str(intern_c(CANVAS_WORDS[w][at]));
    return C_NORMAL;
}
NATIVE(ctx_word_set) {
    CTX;
    int w = self->magic & 0xFFFF, at = 0;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    while (CANVAS_WORDS[w][at] && strcmp(CANVAS_WORDS[w][at], s->s)) at++;
    if (!CANVAS_WORDS[w][at]) return C_NORMAL;
    if (w <= CW_OP) d2_set(c->d, w == CW_CAP ? D2_CAP : w == CW_JOIN ? D2_JOIN : D2_OP, at);
    else if (w == CW_ALIGN) st->align = (unsigned char)at;
    else if (w == CW_BASELINE) st->baseline = (unsigned char)at;
    else if (w == CW_DIRECTION) st->rtl = at == 1;
    else st->quality = (unsigned char)at;
    return C_NORMAL;
}

/* setLineDash (0), getLineDash (1) */
NATIVE(ctx_dash) {
    CTX;
    double v[16];
    if (self->magic & 0xFFFF) {
        int n = d2_dashes(c->d, v);
        JsObj *a = new_array(0);
        for (int i = 0; i < n; i++) arr_push(a, v_num(v[i]));
        *ret = v_obj(a);
        return C_NORMAL;
    }
    Value len;
    double n = 0;
    if (ARG(0).t != V_OBJ) return throw_type("The provided value cannot be converted to a sequence.", NULL, NULL);
    TRY(get_value(ARG(0), S_length, &len));
    TRY(to_number(len, &n));
    if (!(n >= 0)) n = 0;
    if (n > 16) n = 16;
    for (int i = 0; i < (int)n; i++) {
        Value e;
        TRY(get_index(ARG(0), v_num(i), &e));
        TRY(to_number(e, &v[i]));
        if (!(v[i] >= 0) || !isfinite(v[i])) return C_NORMAL;
    }
    int k = (int)n;
    if (k & 1 && k <= 8) {
        for (int i = 0; i < k; i++) v[k + i] = v[i];
        k *= 2;
    }
    d2_dash(c->d, v, k);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- the transform */

/* A matrix from an object with a to f (or m11 ...). */
static int matrix_of(Value v, double m[6]) {
    static const char *const NAMES[6][2] = {{"a", "m11"}, {"b", "m12"}, {"c", "m21"}, {"d", "m22"}, {"e", "m41"}, {"f", "m42"}};
    for (int i = 0; i < 6; i++) {
        Value x;
        m[i] = i == 0 || i == 3;
        if (v.t != V_OBJ) continue;
        TRY(get_value(v, intern_c(NAMES[i][0]), &x));
        if (x.t == V_UNDEF) TRY(get_value(v, intern_c(NAMES[i][1]), &x));
        if (x.t != V_UNDEF) TRY(to_number(x, &m[i]));
    }
    return C_NORMAL;
}

/* translate, scale, rotate, transform, setTransform, resetTransform, getTransform */
NATIVE(ctx_transform) {
    CTX;
    int what = self->magic & 0xFFFF;
    double m[6] = {1, 0, 0, 1, 0, 0};
    if (what == 6) {
        d2_matrix(c->d, m);
        JsObj *a = new_array(0);
        for (int i = 0; i < 6; i++) arr_push(a, v_num(m[i]));
        Prop *p = own_prop(global_obj, intern_c("DOMMatrix"));
        Value init = v_obj(a);
        if (!p || p->v.t != V_OBJ) return C_NORMAL;
        return construct(p->v.u.o, &init, 1, p->v.u.o, ret);
    }
    if (what == 5 || (what == 4 && (!argc || args[0].t == V_OBJ || args[0].t == V_UNDEF))) {
        if (what == 4) TRY(matrix_of(ARG(0), m));
        d2_matrix_set(c->d, m);
        return C_NORMAL;
    }
    NUMBERS(what < 2 ? 2 : what == 2 ? 1 : 6);
    if (!finite) return C_NORMAL;
    if (what == 0) m[4] = v[0], m[5] = v[1];
    else if (what == 1) m[0] = v[0], m[3] = v[1];
    else if (what == 2) m[0] = m[3] = cos(v[0]), m[1] = sin(v[0]), m[2] = -m[1];
    else memcpy(m, v, sizeof(m));
    if (what == 4) d2_matrix_set(c->d, m);
    else d2_transform(c->d, m);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- paths */

/* The shape a path method adds to: the context's (through its matrix), or a
   Path2D's own. */
static D2Shape *path_target(Value v, double m[6], const double **through) {
    Ctx2D *c = canvas_of(v, CK_2D);
    *through = NULL;
    if (c) {
        d2_matrix(c->d, m);
        *through = m;
        return d2_path(c->d);
    }
    return canvas_of(v, CK_PATH);
}

enum { PM_BEGIN, PM_CLOSE, PM_MOVE, PM_LINE, PM_CURVE, PM_QUAD, PM_ARC, PM_ELLIPSE, PM_ARC_TO, PM_RECT, PM_ROUND };

static int round_radii(Value v, double w, double h, double r[8]) {
    double q[8];
    int n = 1;
    JsObj *list = v.t == V_OBJ && v.u.o->cls == CL_ARRAY ? v.u.o : NULL;
    if (list) {
        n = list->alen;
        if (n < 1 || n > 4) return throw_error(RangeErrorProto, "1 to 4 radii are needed.");
    }
    for (int i = 0; i < n; i++) {
        Value e = list ? list->arr[i] : v, x;
        double *to = &q[i * 2];
        to[0] = to[1] = 0;
        if (e.t == V_OBJ) {
            for (int k = 0; k < 2; k++) {
                TRY(get_value(e, intern_c(k ? "y" : "x"), &x));
                if (x.t != V_UNDEF) TRY(to_number(x, &to[k]));
            }
        } else if (e.t != V_UNDEF) {
            TRY(to_number(e, &to[0]));
            to[1] = to[0];
        }
        if (to[0] < 0 || to[1] < 0) return throw_error(RangeErrorProto, "A radius is negative.");
        if (!isfinite(to[0]) || !isfinite(to[1])) to[0] = to[1] = 0;
    }
    static const char FROM[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
    for (int i = 0; i < 4; i++) r[i * 2] = q[FROM[n - 1][i] * 2], r[i * 2 + 1] = q[FROM[n - 1][i] * 2 + 1];
    double f = 1, sums[4] = {r[0] + r[2], r[3] + r[5], r[4] + r[6], r[7] + r[1]};
    w = fabs(w), h = fabs(h);
    for (int i = 0; i < 4; i++) {
        double side = i & 1 ? h : w;
        if (sums[i] > side && side / sums[i] < f) f = side / sums[i];
    }
    for (int i = 0; i < 8; i++) r[i] *= f;
    return C_NORMAL;
}

NATIVE(path_method) {
    UNUSED;
    static const char WANTS[] = {0, 0, 2, 2, 6, 4, 5, 7, 5, 4, 4};
    int what = self->magic & 0xFFFF;
    double m[6];
    const double *t;
    D2Shape *s = path_target(this_v, m, &t);
    *ret = v_undef();
    if (!s) return throw_type("Illegal invocation", NULL, NULL);
    NUMBERS(WANTS[what]);
    if (!finite) return C_NORMAL;
    switch (what) {
    case PM_BEGIN: d2_begin(s); break;
    case PM_CLOSE: d2_close(s); break;
    case PM_MOVE: d2_move(s, t, v[0], v[1]); break;
    case PM_LINE: d2_line(s, t, v[0], v[1]); break;
    case PM_CURVE: d2_curve(s, t, v[0], v[1], v[2], v[3], v[4], v[5]); break;
    case PM_QUAD: d2_quad(s, t, v[0], v[1], v[2], v[3]); break;
    case PM_ARC:
        if (v[2] < 0) return throw_dom("IndexSizeError", "The radius provided is negative.");
        d2_ellipse(s, t, v[0], v[1], v[2], v[2], 0, v[3], v[4], to_boolean(ARG(5)));
        break;
    case PM_ELLIPSE:
        if (v[2] < 0 || v[3] < 0) return throw_dom("IndexSizeError", "The radius provided is negative.");
        d2_ellipse(s, t, v[0], v[1], v[2], v[3], v[4], v[5], v[6], to_boolean(ARG(7)));
        break;
    case PM_ARC_TO:
        if (v[4] < 0) return throw_dom("IndexSizeError", "The radius provided is negative.");
        d2_arc_to(s, t, v[0], v[1], v[2], v[3], v[4]);
        break;
    case PM_RECT: d2_box(s, t, v[0], v[1], v[2], v[3], NULL); d2_move(s, t, v[0], v[1]); break;
    case PM_ROUND: {
        double r[8] = {0};
        TRY(round_radii(ARG(4), v[2], v[3], r));
        d2_box(s, t, v[0], v[1], v[2], v[3], r);
        d2_move(s, t, v[0], v[1]);
        break;
    }
    }
    return C_NORMAL;
}

/* new Path2D(), Path2D(another), Path2D("M 0 0 ...") */
NATIVE(path2d_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Constructor Path2D requires 'new'", NULL, NULL);
    D2Shape *s = d2_shape(), *from = canvas_of(ARG(0), CK_PATH);
    JsObj *o = canvas_obj(CK_PATH, Path2DProto, s);
    *ret = v_obj(o);
    if (!s || ARG(0).t == V_UNDEF) return C_NORMAL;
    if (from) {
        d2_shape_add(s, from, NULL);
        return C_NORMAL;
    }
    JsStr *d;
    TRY(to_string(ARG(0), &d));
    Outline line = {0};
    path_outline(d->s, (Mat){8, 0, 0, 8, 0, 0}, &line); /* (eight times as large: finer curves) */
    for (int i = 0; i < line.nsub; i++) {
        int a = line.start[i], b = i + 1 < line.nsub ? line.start[i + 1] : line.n;
        for (int k = a; k < b; k++) (k == a ? d2_move : d2_line)(s, NULL, line.p[k].x / 8, line.p[k].y / 8);
        if (line.closed[i]) d2_close(s);
    }
    free(line.p), free(line.start), free(line.closed);
    return C_NORMAL;
}
/* path.addPath(path, matrix) */
NATIVE(path2d_add) {
    UNUSED;
    D2Shape *s = canvas_of(this_v, CK_PATH), *more = canvas_of(ARG(0), CK_PATH);
    *ret = v_undef();
    if (!s || !more) return throw_type("parameter 1 is not of type 'Path2D'", NULL, NULL);
    double m[6];
    TRY(matrix_of(ARG(1), m));
    if (s == more) {
        D2Shape *copy = d2_shape();
        if (copy) d2_shape_add(copy, more, NULL), d2_shape_add(s, copy, m);
        d2_shape_free(copy);
    } else d2_shape_add(s, more, m);
    return C_NORMAL;
}

/* fill (0), stroke (1), clip (2), isPointInPath (3), isPointInStroke (4) */
NATIVE(ctx_paint) {
    CTX;
    int what = self->magic & 0xFFFF, at = 0;
    D2Shape *s = canvas_of(ARG(0), CK_PATH);
    if (s) at = 1;
    double p[2] = {0, 0};
    if (what >= 3) {
        if (argc < at + 2) return few_arguments(at + 2, argc);
        for (int i = 0; i < 2; i++) TRY(to_number(args[at + i], &p[i]));
        at += 2;
    }
    JsStr *rule = NULL;
    if (what != 1 && what != 4 && ARG(at).t != V_UNDEF) TRY(to_string(ARG(at), &rule));
    int even = rule && !strcmp(rule->s, "evenodd");
    if (rule && !even && strcmp(rule->s, "nonzero")) return throw_type("the fill rule is not 'nonzero' or 'evenodd'", NULL, NULL);
    if (what >= 3) {
        *ret = v_bool(isfinite(p[0]) && isfinite(p[1]) && d2_inside(c->d, s, p[0], p[1], even, what == 4));
        return C_NORMAL;
    }
    if (what == 2) d2_clip(c->d, s, even);
    else {
        if (what) d2_stroke(c->d, s);
        else d2_fill(c->d, s, even);
        surface_changed(c->s);
    }
    return C_NORMAL;
}

/* fillRect (0), strokeRect (1), clearRect (2) */
NATIVE(ctx_rect) {
    CTX;
    NUMBERS(4);
    if (!finite) return C_NORMAL;
    int what = self->magic & 0xFFFF;
    if (what == 0) d2_fill_box(c->d, v[0], v[1], v[2], v[3]);
    else if (what == 2) d2_clear_box(c->d, v[0], v[1], v[2], v[3]);
    else if (v[2] != 0 || v[3] != 0) {
        D2Shape *s = d2_shape();
        if (!s) return C_NORMAL;
        if (v[2] != 0 && v[3] != 0) d2_box(s, NULL, v[0], v[1], v[2], v[3], NULL);
        else d2_move(s, NULL, v[0], v[1]), d2_line(s, NULL, v[0] + v[2], v[1] + v[3]);
        d2_stroke(c->d, s);
        d2_shape_free(s);
    }
    surface_changed(c->s);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- gradients, patterns, pictures */

/* createLinearGradient (1), createRadialGradient (2), createConicGradient (3) */
NATIVE(ctx_gradient) {
    CTX;
    int kind = self->magic & 0xFFFF;
    NUMBERS(kind == 1 ? 4 : kind == 2 ? 6 : 3);
    if (!finite) return throw_type("The provided double value is non-finite.", NULL, NULL);
    if (kind == 2 && (v[2] < 0 || v[5] < 0)) return throw_dom("IndexSizeError", "The radius provided is less than 0.");
    *ret = v_obj(canvas_obj(CK_PAINT, CanvasGradientProto, d2_gradient(kind, v)));
    return C_NORMAL;
}
NATIVE(gradient_stop) {
    UNUSED;
    D2Paint *p = canvas_of(this_v, CK_PAINT);
    double at;
    unsigned color;
    *ret = v_undef();
    if (!p) return throw_type("Illegal invocation", NULL, NULL);
    if (argc < 2) return few_arguments(2, argc);
    TRY(to_number(args[0], &at));
    if (!(at >= 0 && at <= 1)) return throw_dom("IndexSizeError", "The provided offset is outside the range (0.0, 1.0).");
    int got = canvas_color(NULL, this_v.u.o, args[1], &color);
    if (got < 0) return C_THROW;
    if (!got) return throw_dom("SyntaxError", "The value provided could not be parsed as a color.");
    d2_stop(p, at, color);
    return C_NORMAL;
}

/* Something to draw: a picture, a canvas, a video, a bitmap. */
typedef struct { const unsigned *px; int w, h, tainted; unsigned *made; } Source;

static int source_of(Value v, Source *s) { /* px NULL: nothing there (yet) */
    memset(s, 0, sizeof(*s));
    Surface *b = canvas_of(v, CK_SURFACE);
    if (!b && v.t == V_OBJ && v.u.o->cls == CL_NODE && is(v.u.o->node->tag, "canvas")) {
        if (!(b = v.u.o->node->surface)) {
            canvas_size(v.u.o->node, &s->w, &s->h);
            if (!s->w || !s->h) return throw_dom("InvalidStateError", "The canvas is empty.");
            return C_NORMAL;
        }
    }
    if (b) {
        surface_fresh(b, 0);
        s->px = b->px, s->w = b->w, s->h = b->h, s->tainted = b->tainted;
        if (!b->w || !b->h) return throw_dom("InvalidStateError", b->bitmap ? "The bitmap was closed." : "The canvas is empty.");
        if (b->opaque && b->px && (s->made = malloc((size_t)b->w * (size_t)b->h * 4))) {
            for (size_t i = 0; i < (size_t)b->w * (size_t)b->h; i++) s->made[i] = b->px[i], mix_black(&s->made[i]);
            s->px = s->made;
        }
        return C_NORMAL;
    }
    Node *n = v.t == V_OBJ && v.u.o->cls == CL_NODE ? v.u.o->node : NULL;
    if (n && is(n->tag, "img")) {
        if (n->img_state == 2 && has_attr(n, "src")) return throw_dom("InvalidStateError", "The HTMLImageElement provided is in the 'broken' state.");
        if (n->img_state != 1 || !n->img) return C_NORMAL;
        const image *i = n->img;
        char src[URL_MAX], url[URL_MAX];
        s->px = i->pixels, s->w = i->width, s->h = i->height;
        if (attr(n, "src", src, sizeof(src)) && !has_attr(n, "crossorigin")) {
            resolve_url(base_url, src, url, sizeof(url));
            s->tainted = !strncasecmp(url, "http", 4) && !same_origin(current_url, url);
        }
        return C_NORMAL;
    }
    if (n && is(n->tag, "video")) {
        s->made = video_frame(n, &s->w, &s->h);
        s->px = s->made;
        return C_NORMAL;
    }
    return throw_type("The provided value is not of type '(CSSImageValue or HTMLCanvasElement or HTMLImageElement or HTMLVideoElement or ImageBitmap or OffscreenCanvas)'", NULL, NULL);
}

/* drawImage(source, x, y), (..., w, h), (source, sx, sy, sw, sh, x, y, w, h) */
NATIVE(ctx_draw_image) {
    CTX;
    double v[8];
    if (argc < 3) return few_arguments(3, argc);
    int n = argc >= 9 ? 8 : argc >= 5 ? 4 : 2;
    for (int i = 0; i < n; i++) TRY(to_number(args[i + 1], &v[i]));
    Source s;
    TRY(source_of(args[0], &s));
    if (!s.px) return C_NORMAL;
    if (n < 8) {
        double w = n == 4 ? v[2] : s.w, h = n == 4 ? v[3] : s.h;
        double all[8] = {0, 0, s.w, s.h, v[0], v[1], w, h};
        memcpy(v, all, sizeof(v));
    }
    unsigned *copy = NULL;
    if (s.px == c->s->px && (copy = malloc((size_t)s.w * (size_t)s.h * 4))) /* (a canvas onto itself) */
        memcpy(copy, s.px, (size_t)s.w * (size_t)s.h * 4);
    d2_picture(c->d, copy ? copy : s.px, s.w, s.h, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    free(copy);
    free(s.made);
    if (s.tainted) c->s->tainted = 1;
    surface_changed(c->s);
    return C_NORMAL;
}

NATIVE(ctx_pattern) {
    CTX;
    JsStr *how = NULL;
    Source s;
    if (argc < 2) return few_arguments(2, argc);
    if (args[1].t != V_NULL) TRY(to_string(args[1], &how));
    const char *h = how ? how->s : "";
    int repeat = !*h || !strcmp(h, "repeat") ? 3 : !strcmp(h, "repeat-x") ? 1 : !strcmp(h, "repeat-y") ? 2 : !strcmp(h, "no-repeat") ? 0 : -1;
    if (repeat < 0) return throw_dom("SyntaxError", "The provided type is not one of 'repeat', 'no-repeat', 'repeat-x', or 'repeat-y'.");
    TRY(source_of(args[0], &s));
    *ret = v_null();
    D2Paint *p = s.px ? d2_pattern(s.px, s.w, s.h, repeat) : NULL;
    free(s.made);
    if (!p) return C_NORMAL;
    JsObj *o = canvas_obj(CK_PAINT, CanvasPatternProto, p);
    o->magic = s.tainted;
    *ret = v_obj(o);
    return C_NORMAL;
}
NATIVE(pattern_transform) {
    UNUSED;
    D2Paint *p = canvas_of(this_v, CK_PAINT);
    double m[6];
    *ret = v_undef();
    TRY(matrix_of(ARG(0), m));
    if (p) d2_pattern_matrix(p, m);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- pixels */

#define KIND_CLAMPED 3 /* Uint8ClampedArray */

static JsObj *image_data(int w, int h, JsObj *data) {
    JsObj *o = obj_new_raw(CL_OBJECT, ImageDataProto);
    if (!data) data = typed_new(KIND_CLAMPED, w * h * 4);
    prop_set_raw(o, intern_c("data"), v_obj(data), P_READONLY);
    prop_set_raw(o, intern_c("width"), v_num(w), P_READONLY);
    prop_set_raw(o, intern_c("height"), v_num(h), P_READONLY);
    prop_set_raw(o, intern_c("colorSpace"), v_str(intern_c("srgb")), P_READONLY);
    return o;
}
/* The bytes and size of an ImageData. */
static int image_data_of(Value v, JsObj **data, int *w, int *h) {
    Prop *d = v.t == V_OBJ ? own_prop(v.u.o, intern_c("data")) : NULL, *pw = d ? own_prop(v.u.o, intern_c("width")) : NULL, *ph = d ? own_prop(v.u.o, intern_c("height")) : NULL;
    if (!pw || !ph || d->v.t != V_OBJ || !is_typed(d->v.u.o) || pw->v.t != V_NUM || ph->v.t != V_NUM) return throw_type("parameter 1 is not of type 'ImageData'.", NULL, NULL);
    *data = d->v.u.o;
    double a = pw->v.u.n, b = ph->v.u.n;
    if (!(a >= 1 && b >= 1 && a * b * 4 <= typed_len(d->v.u.o))) return throw_dom("InvalidStateError", "The source data has been detached.");
    *w = (int)a, *h = (int)b;
    return C_NORMAL;
}

NATIVE(image_data_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Constructor ImageData requires 'new'", NULL, NULL);
    if (argc < 2) return few_arguments(2, argc);
    JsObj *data = args[0].t == V_OBJ && is_typed(args[0].u.o) ? args[0].u.o : NULL;
    double w, h = 0;
    TRY(to_number(args[data ? 1 : 0], &w));
    if (!data || ARG(2).t != V_UNDEF) TRY(to_number(args[data ? 2 : 1], &h));
    w = floor(w), h = floor(h);
    if (!(w >= 1)) return throw_dom("IndexSizeError", "The source width is zero or not a number.");
    if (data) {
        double n = typed_len(data);
        if (n < 4 || fmod(n, 4 * w) != 0) return throw_dom(n < 4 || fmod(n, 4) != 0 ? "InvalidStateError" : "IndexSizeError", "The input data length is not a multiple of (4 * width).");
        if (ARG(2).t == V_UNDEF) h = n / 4 / w;
        else if (h * w * 4 != n) return throw_dom("IndexSizeError", "The input data length is not equal to (4 * width * height).");
    }
    if (!(h >= 1)) return throw_dom("IndexSizeError", "The source height is zero or not a number.");
    if (w * h > CANVAS_MOST) return throw_error(RangeErrorProto, "Out of memory at ImageData creation");
    *ret = v_obj(image_data((int)w, (int)h, data));
    return C_NORMAL;
}

/* createImageData (0), getImageData (1) */
NATIVE(ctx_image_data) {
    CTX;
    int get = self->magic & 0xFFFF;
    if (!get && ARG(0).t == V_OBJ) {
        JsObj *d;
        int w, h;
        TRY(image_data_of(ARG(0), &d, &w, &h));
        *ret = v_obj(image_data(w, h, NULL));
        return C_NORMAL;
    }
    double v[4] = {0};
    if (argc < (get ? 4 : 2)) return few_arguments(get ? 4 : 2, argc);
    for (int i = 0; i < (get ? 4 : 2); i++) {
        TRY(to_number(args[i], &v[get ? i : i + 2]));
        if (!isfinite(v[get ? i : i + 2])) v[get ? i : i + 2] = 0;
    }
    for (int i = 0; i < 4; i++) v[i] = v[i] < 0 ? ceil(v[i]) : floor(v[i]);
    if (v[2] == 0 || v[3] == 0) return throw_dom("IndexSizeError", v[2] == 0 ? "The source width is 0." : "The source height is 0.");
    if (v[2] < 0) v[0] += v[2], v[2] = -v[2];
    if (v[3] < 0) v[1] += v[3], v[3] = -v[3];
    if (v[2] * v[3] > CANVAS_MOST) return throw_error(RangeErrorProto, "Out of memory at ImageData creation");
    if (get && c->s->tainted) return throw_dom("SecurityError", "The canvas has been tainted by cross-origin data.");
    int w = (int)v[2], h = (int)v[3];
    JsObj *o = image_data(w, h, NULL), *data = own_prop(o, intern_c("data"))->v.u.o;
    *ret = v_obj(o);
    if (!get || !c->s->px || typed_len(data) < w * h * 4 || fabs(v[0]) > 1e9 || fabs(v[1]) > 1e9) return C_NORMAL;
    int x = (int)v[0], y = (int)v[1], from = x < 0 ? -x : 0, to = x + (long long)w > c->s->w ? c->s->w - x : w;
    unsigned *out = (unsigned *)typed_bytes(data), solid = c->s->opaque;
    for (int j = 0; j < h; j++) {
        if (y + (long long)j < 0 || y + (long long)j >= c->s->h) continue;
        const unsigned *row = c->s->px + (size_t)(y + j) * (size_t)c->s->w + x;
        unsigned *q = out + (size_t)j * (size_t)w;
        for (int i = from; i < to; i++) {
            unsigned p = row[i];
            if (solid) mix_black(&p);
            q[i] = p >> 24 ? (p & 0xFF00FF00u) | (p >> 16 & 255) | (p & 255) << 16 : 0;
        }
    }
    return C_NORMAL;
}

static void put_pixels(Surface *s, JsObj *data, int w, int h, double dx, double dy, double x0, double y0, double x1, double y1) {
    const unsigned *in = (const unsigned *)typed_bytes(data);
    if (!s->px || !(fabs(dx) < 1e9 && fabs(dy) < 1e9)) return;
    int ox = (int)dx, oy = (int)dy;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x0 < -ox) x0 = -ox;
    if (y0 < -oy) y0 = -oy;
    if (x1 > s->w - ox) x1 = s->w - ox;
    if (y1 > s->h - oy) y1 = s->h - oy;
    for (int j = (int)y0; j < (int)y1; j++) {
        const unsigned *row = in + (size_t)j * (size_t)w;
        unsigned *to = s->px + (size_t)(oy + j) * (size_t)s->w + ox;
        for (int i = (int)x0; i < (int)x1; i++) {
            unsigned p = row[i];
            to[i] = (p & 0xFF00FF00u) | (p >> 16 & 255) | (p & 255) << 16;
        }
    }
}

/* putImageData(data, x, y [, dirty x, y, w, h]) */
NATIVE(ctx_put_image_data) {
    CTX;
    JsObj *data;
    int w, h;
    double v[6];
    if (argc < 3) return few_arguments(3, argc);
    TRY(image_data_of(args[0], &data, &w, &h));
    v[2] = v[3] = 0, v[4] = w, v[5] = h;
    for (int i = 0; i < (argc >= 7 ? 6 : 2); i++) {
        TRY(to_number(args[i + 1], &v[i]));
        if (!isfinite(v[i])) v[i] = 0;
        v[i] = v[i] < 0 ? ceil(v[i]) : floor(v[i]);
    }
    if (v[4] < 0) v[2] += v[4], v[4] = -v[4];
    if (v[5] < 0) v[3] += v[5], v[5] = -v[5];
    put_pixels(c->s, data, w, h, v[0], v[1], v[2], v[3], v[2] + v[4], v[3] + v[5]);
    surface_changed(c->s);
    return C_NORMAL;
}

/* __rdxCanvasFile(canvas, as): its PNG file's bytes as an ArrayBuffer, or (as 1) as a data: address; null: it has no pixels */
NATIVE(canvas_file) {
    UNUSED;
    Source s;
    *ret = v_null();
    TRY(source_of(ARG(0), &s));
    if (s.tainted) return free(s.made), throw_dom("SecurityError", "Tainted canvases may not be exported.");
    unsigned *blank = NULL;
    if (!s.px && s.w > 0 && s.h > 0 && (long long)s.w * s.h <= CANVAS_MOST) s.px = blank = calloc((size_t)s.w * (size_t)s.h, 4);
    size_t len = 0;
    unsigned char *file = s.px ? png_encode(s.px, s.w, s.h, s.w, 1, &len) : NULL;
    if (file && len < 0x40000000 && to_boolean(ARG(1))) {
        static const char HEAD[] = "data:image/png;base64,", DIGITS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t k = sizeof(HEAD) - 1;
        char *text = malloc(k + (len + 2) / 3 * 4);
        if (text) {
            memcpy(text, HEAD, k);
            for (size_t i = 0; i < len; i += 3) {
                unsigned v = (unsigned)file[i] << 16 | (i + 1 < len ? (unsigned)file[i + 1] << 8 : 0) | (i + 2 < len ? file[i + 2] : 0);
                text[k++] = DIGITS[v >> 18], text[k++] = DIGITS[v >> 12 & 63];
                text[k++] = i + 1 < len ? DIGITS[v >> 6 & 63] : '=', text[k++] = i + 2 < len ? DIGITS[v & 63] : '=';
            }
            *ret = v_str(str_new(text, (int)k));
        }
        free(text);
    } else if (file && len < 0x7FFFFFFF) {
        JsObj *b = buffer_new((int)len);
        if (b->extra_len == (int)len) memcpy(b->extra, file, len);
        *ret = v_obj(b);
    }
    free(file);
    free(blank);
    free(s.made);
    return C_NORMAL;
}

/* __rdxBitmap(source, sx, sy, sw, sh, w, h, flip, smooth): an ImageBitmap of (part of) it */
NATIVE(canvas_bitmap) {
    UNUSED;
    Source s;
    double v[8];
    JsObj *data = NULL;
    Prop *p = ARG(0).t == V_OBJ && ARG(0).u.o->cls == CL_OBJECT ? own_prop(ARG(0).u.o, intern_c("data")) : NULL;
    memset(&s, 0, sizeof(s));
    if (p) {
        TRY(image_data_of(ARG(0), &data, &s.w, &s.h));
        if (!(s.made = malloc((size_t)s.w * (size_t)s.h * 4))) return throw_error(RangeErrorProto, "out of memory");
        Surface t = {.w = s.w, .h = s.h, .px = s.made};
        put_pixels(&t, data, s.w, s.h, 0, 0, 0, 0, s.w, s.h);
        s.px = s.made;
    } else TRY(source_of(ARG(0), &s));
    if (!s.px) return free(s.made), throw_dom("InvalidStateError", "The source image could not be decoded.");
    double all[8] = {0, 0, s.w, s.h, 0, 0, 0, 1};
    for (int i = 0; i < 8; i++) {
        v[i] = all[i];
        if (ARG(i + 1).t != V_UNDEF && to_number(ARG(i + 1), &v[i]) != C_NORMAL) return free(s.made), C_THROW;
    }
    if (v[2] < 0) v[0] += v[2], v[2] = -v[2];
    if (v[3] < 0) v[1] += v[3], v[3] = -v[3];
    if (!v[4]) v[4] = v[5] ? ceil(v[5] * v[2] / v[3]) : v[2];
    if (!v[5]) v[5] = ceil(v[4] * v[3] / v[2]);
    if (!(v[2] >= 1 && v[3] >= 1 && v[4] >= 1 && v[5] >= 1)) return free(s.made), throw_error(RangeErrorProto, "The crop rect or the size is 0.");
    if (v[4] * v[5] > CANVAS_MOST) return free(s.made), throw_error(RangeErrorProto, "The bitmap is too large.");
    Surface *b = surface_new((int)v[4], (int)v[5]);
    Draw2D *d = b && b->px ? d2_new(b->px, b->w, b->h) : NULL;
    if (d) {
        double turn[6] = {1, 0, 0, -1, 0, b->h};
        if (v[6]) d2_matrix_set(d, turn);
        d2_set(d, D2_SMOOTH, v[7]);
        d2_picture(d, s.px, s.w, s.h, v[0], v[1], v[2], v[3], 0, 0, b->w, b->h);
        d2_free(d);
        b->tainted = (unsigned char)s.tainted;
        b->bitmap = 1;
    }
    free(s.made);
    if (!d) return surface_drop(b), throw_error(RangeErrorProto, "out of memory");
    *ret = v_obj(canvas_obj(CK_SURFACE, BitmapProto, b));
    return C_NORMAL;
}

/* An OffscreenCanvas's or ImageBitmap's width (0), height (1); close() (2);
   transferToImageBitmap() (3) */
NATIVE(surface_info) {
    UNUSED;
    Surface *s = canvas_of(this_v, CK_SURFACE);
    int what = self->magic & 0xFFFF;
    *ret = v_undef();
    if (!s) return throw_type("Illegal invocation", NULL, NULL);
    if (what < 2) *ret = v_num(what ? s->h : s->w);
    else if (what == 2) {
        free(s->px);
        s->px = NULL;
        s->w = s->h = 0;
    } else {
        JsObj *ctx = this_v.u.o->target;
        if (!ctx) return throw_dom("InvalidStateError", "Cannot transfer an ImageBitmap from an OffscreenCanvas with no context");
        Surface *b = surface_new(0, 0);
        if (!b) return throw_error(RangeErrorProto, "out of memory");
        surface_fresh(s, 1);
        b->px = s->px, b->w = s->w, b->h = s->h, b->tainted = s->tainted, b->opaque = s->opaque, b->bitmap = 1;
        s->px = s->w > 0 && s->h > 0 ? calloc((size_t)s->w * (size_t)s->h, 4) : NULL;
        if (ctx->cls == CL_CANVAS) d2_target(((Ctx2D *)ctx->extra)->d, s->px);
        heap_since_gc += (size_t)s->w * (size_t)s->h * 4;
        *ret = v_obj(canvas_obj(CK_SURFACE, BitmapProto, b));
    }
    return C_NORMAL;
}
NATIVE(surface_size_set) {
    UNUSED;
    Surface *s = canvas_of(this_v, CK_SURFACE);
    double v;
    *ret = v_undef();
    if (!s || s->bitmap) return C_NORMAL;
    TRY(to_number(ARG(0), &v));
    if (!(v >= 0 && v < 1 << 30)) v = 0;
    if (self->magic & 0xFFFF) s->h = (int)v;
    else s->w = (int)v;
    free(s->px);
    s->px = s->w > 0 && s->h > 0 && (long long)s->w * s->h <= CANVAS_MOST ? calloc((size_t)s->w * (size_t)s->h, 4) : NULL;
    s->tainted = 0;
    if (s->gl) gl_resize(s->gl, s->w, s->h);
    else if (this_v.u.o->target) context_reset(this_v.u.o->target);
    return C_NORMAL;
}
NATIVE(offscreen_ctor) {
    UNUSED;
    if (!native_new_target) return throw_type("Constructor OffscreenCanvas requires 'new'", NULL, NULL);
    NUMBERS(2);
    if (!finite || v[0] < 0 || v[1] < 0 || v[0] > 1 << 30 || v[1] > 1 << 30) return throw_type("Value is outside the 'unsigned long long' value range.", NULL, NULL);
    *ret = v_obj(canvas_obj(CK_SURFACE, OffscreenProto, surface_new((int)v[0], (int)v[1])));
    return C_NORMAL;
}

/* ---------------------------------------------------------------- text */

NATIVE(ctx_font_get) {
    CTX;
    *ret = v_str(st->font ? str_new(st->font, (int)strlen(st->font)) : intern_c("10px sans-serif"));
    return C_NORMAL;
}
NATIVE(ctx_font_set) {
    CTX;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    if ((st->font && !strcmp(st->font, s->s)) || s->len > 400) return C_NORMAL;
    Style style;
    Borders b;
    char decl[448];
    if (strchr(s->s, ';') || strchr(s->s, '{') || word_is(s->s, "inherit") || word_is(s->s, "initial") || word_is(s->s, "unset")) return C_NORMAL;
    memset(&style, 0, sizeof(style));
    memset(&b, 0, sizeof(b));
    style.size = -1, style.size64 = 0, style.face = 255;
    int parent = this_v.u.o->node && this_v.u.o->node->styled ? this_v.u.o->node->style.size : 10;
    snprintf(decl, sizeof(decl), "font: %s", s->s);
    apply_all(&style, &b, decl, 0, parent > 0 ? parent : 10);
    if (style.size64 <= 0) return C_NORMAL; /* (not a font) */
    /* The families: what comes after the size. */
    const char *p = s->s, *family = NULL;
    char weight[12] = "", size[24];
    int small_caps = 0;
    while (*p) {
        while (is_space(*p)) p++;
        const char *e = p;
        while (*e && !is_space(*e)) e++;
        int n = (int)(e - p), digits = 0;
        while (digits < n && p[digits] >= '0' && p[digits] <= '9') digits++;
        if (!n) break;
        if (digits == n && n < 5) snprintf(weight, sizeof(weight), "%.*s", n, p);
        else if (n == 4 && !strncasecmp(p, "bold", 4)) strcpy(weight, "bold");
        else if ((n == 6 && !strncasecmp(p, "bolder", 6)) || (n == 7 && !strncasecmp(p, "lighter", 7))) snprintf(weight, sizeof(weight), "%.*s", n, p);
        else if (n == 10 && !strncasecmp(p, "small-caps", 10)) small_caps = 1;
        else if (!((n == 6 && (!strncasecmp(p, "normal", 6) || !strncasecmp(p, "italic", 6))) || (n >= 7 && !strncasecmp(p, "oblique", 7)))) {
            while (is_space(*e)) e++;
            if (*e == '/') { /* a line height apart */
                e++;
                while (is_space(*e)) e++;
                while (*e && !is_space(*e)) e++;
                while (is_space(*e)) e++;
            }
            family = e;
            break;
        }
        p = e;
    }
    if (!family || !*family) return C_NORMAL;
    if (!strcmp(weight, "400")) weight[0] = 0;
    else if (!strcmp(weight, "700")) strcpy(weight, "bold");
    JsStr *told_size;
    TRY(to_string(v_num(style.size64 / 64.0), &told_size));
    snprintf(size, sizeof(size), "%s", told_size->s);
    char told[520];
    snprintf(told, sizeof(told), "%s%s%s%s%spx %s", style.italic ? "italic " : "", small_caps ? "small-caps " : "", weight, weight[0] ? " " : "", size, family);
    free(st->font);
    st->font = copy_of(told, (int)strlen(told));
    st->face = style.face == 255 ? FACE_SANS : style.face;
    st->bold = style.bold, st->italic = style.italic;
    st->size64 = style.size64;
    return C_NORMAL;
}

/* letterSpacing (0), wordSpacing (1): "3px" */
NATIVE(ctx_spacing_get) {
    CTX;
    double v = self->magic & 0xFFFF ? st->word : st->letter;
    JsStr *n;
    TRY(to_string(v_num(v), &n));
    char t[48];
    snprintf(t, sizeof(t), "%spx", n->s);
    *ret = v_str(str_new(t, (int)strlen(t)));
    return C_NORMAL;
}
NATIVE(ctx_spacing_set) {
    CTX;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    int used = 0, n = number100(s->s, &used);
    if (!used) return C_NORMAL;
    double v = n / 100.0, size = st->size64 / 64.0;
    if (!strcmp(s->s + used, "em")) v *= size;
    else if (strcmp(s->s + used, "px") && !(n == 0 && !s->s[used])) return C_NORMAL;
    if (self->magic & 0xFFFF) st->word = v;
    else st->letter = v;
    return C_NORMAL;
}

/* Text as the canvas wants it: every space of any kind is one blank. */
static char *canvas_text(const JsStr *s) {
    char *t = copy_of(s->s, s->len);
    for (int i = 0; t && i < s->len; i++) if (t[i] == '\n' || t[i] == '\t' || t[i] == '\r' || t[i] == '\f' || t[i] == '\v') t[i] = ' ';
    return t;
}

/* The text's letters as outlines, or (out NULL) only its width and the box
   around its ink. m: from the text's own measure to pixels. */
typedef struct { double width, left, right, top, bottom; } TextBox;

static double text_run(const TextState *st, const char *t, int len, TextBox *box, const double *m, Ctx2D *paint, D2Shape *stroke) {
    Font *f = font_get(st->face, st->bold, st->italic);
    double pen = 0, size = st->size64 / 64.0;
    int any = 0;
    if (!f) return len * size / 2;
    font_seg_count = 0;
    font_keep_flat = stroke != NULL;
    for (int i = 0; i < len;) {
        unsigned adv, g, code;
        const Font *used = font_next_glyph(f, t, len, &i, &code, &g, &adv);
        double k = size / used->units;
        if (code != ' ' && g) {
            unsigned layer, count = used->colr ? font_layers(used, g, &layer) : 0;
            double own[6] = {1, 0, 0, 1, 0, 0};
            if (!m) m = own;
            float to[6] = {(float)(m[0] * k), (float)(m[1] * k), (float)(-m[2] * k), (float)(-m[3] * k), (float)(m[0] * pen + m[4]), (float)(m[1] * pen + m[5])};
            int from = font_seg_count;
            if (count && paint) { /* letters of several colours, one on top of the other */
                unsigned keep = st->color[0];
                if (from) d2_fill_lines(paint->d, (const float *)font_segs, from);
                for (unsigned q = 0; q < count && q < 64; q++) {
                    unsigned at = layer + q * 4, tint = font_palette(used, ft_u16(used, at + 2), (keep & 0xFFFFFF) | (255 - (keep >> 24)) << 24);
                    font_seg_count = 0;
                    font_outline(used, ft_u16(used, at), to, 0);
                    d2_color(paint->d, 0, tint ^ 0xFF000000u);
                    d2_fill_lines(paint->d, (const float *)font_segs, font_seg_count);
                }
                d2_color(paint->d, 0, keep);
                font_seg_count = 0;
            } else font_outline(used, g, to, 0);
            if (box) for (int q = from; q < font_seg_count; q++) {
                const FontSeg *e = &font_segs[q];
                double x[2] = {e->x0, e->x1}, y[2] = {e->y0, e->y1};
                for (int z = 0; z < 2; z++) {
                    if (!any++) box->left = box->right = x[z], box->top = box->bottom = y[z];
                    if (x[z] < box->left) box->left = x[z];
                    if (x[z] > box->right) box->right = x[z];
                    if (y[z] < box->top) box->top = y[z];
                    if (y[z] > box->bottom) box->bottom = y[z];
                }
            }
            if (box) font_seg_count = 0, any = any ? 1 : 0;
        }
        pen += adv * k + st->letter + (code == ' ' ? st->word : 0);
        if (font_seg_count > 50000 && paint) d2_fill_lines(paint->d, (const float *)font_segs, font_seg_count), font_seg_count = 0;
    }
    if (paint && font_seg_count) d2_fill_lines(paint->d, (const float *)font_segs, font_seg_count);
    if (stroke) { /* lines that go on from one another are one outline */
        float x = 0, y = 0;
        for (int i = 0; i < font_seg_count; i++) {
            const FontSeg *e = &font_segs[i];
            if (!i || e->x0 != x || e->y0 != y) {
                if (i) d2_close(stroke);
                d2_move(stroke, NULL, e->x0, e->y0);
            }
            d2_line(stroke, NULL, x = e->x1, y = e->y1);
        }
        d2_close(stroke);
    }
    font_keep_flat = 0;
    return pen;
}

static double text_width(const TextState *st, const char *t, int len) {
    double w = (double)font_width64(st->face, st->bold, st->italic, st->size64, t, len) / 64;
    if (st->letter != 0 || st->word != 0)
        for (int i = 0; i < len; i++) if ((t[i] & 0xC0) != 0x80) w += st->letter + (t[i] == ' ' ? st->word : 0);
    return w;
}

static double text_drop(const TextState *st) { /* from the wanted line down to the letters' own */
    int a, d, g;
    font_metrics(st->face, st->bold, st->italic, st->size64, &a, &d, &g);
    switch (st->baseline) {
    case TB_TOP: return a;
    case TB_HANGING: return a * 0.8;
    case TB_MIDDLE: return (a - d) / 2.0;
    case TB_IDEOGRAPHIC: case TB_BOTTOM: return -d;
    }
    return 0;
}

/* fillText (0), strokeText (1): (text, x, y, most) */
NATIVE(ctx_text) {
    CTX;
    JsStr *s;
    double x, y, most = -1;
    if (argc < 3) return few_arguments(3, argc);
    TRY(to_string(args[0], &s));
    TRY(to_number(args[1], &x));
    TRY(to_number(args[2], &y));
    if (ARG(3).t != V_UNDEF) {
        TRY(to_number(args[3], &most));
        if (!(most > 0)) return C_NORMAL;
    }
    if (!isfinite(x) || !isfinite(y) || !s->len) return C_NORMAL;
    char *t = canvas_text(s);
    if (!t) return C_NORMAL;
    double w = text_width(st, t, s->len), squeeze = most > 0 && w > most ? most / w : 1, m[6];
    int align = st->align == TA_START ? (st->rtl ? TA_RIGHT : TA_LEFT) : st->align == TA_END ? (st->rtl ? TA_LEFT : TA_RIGHT) : st->align;
    w *= squeeze;
    x -= align == TA_RIGHT ? w : align == TA_CENTER ? w / 2 : 0;
    y += text_drop(st);
    if (self->magic & 0xFFFF) {
        double place[6] = {squeeze, 0, 0, 1, x, y}, fine[6];
        for (int i = 0; i < 6; i++) fine[i] = place[i] * 8; /* (the curves are cut for the size they are made in) */
        D2Shape *big = d2_shape(), *shape = d2_shape();
        const double back[6] = {0.125, 0, 0, 0.125, 0, 0};
        if (big && shape) {
            text_run(st, t, s->len, NULL, fine, NULL, big);
            d2_shape_add(shape, big, back);
            d2_stroke(c->d, shape);
        }
        d2_shape_free(big);
        d2_shape_free(shape);
    } else {
        d2_matrix(c->d, m);
        m[4] += m[0] * x + m[2] * y, m[5] += m[1] * x + m[3] * y;
        m[0] *= squeeze, m[1] *= squeeze;
        if (isfinite(m[4]) && isfinite(m[5]) && fabs(m[4]) < 1e6 && fabs(m[5]) < 1e6) text_run(st, t, s->len, NULL, m, c, NULL);
    }
    free(t);
    surface_changed(c->s);
    return C_NORMAL;
}

NATIVE(ctx_measure) {
    CTX;
    JsStr *s;
    TRY(to_string(ARG(0), &s));
    char *t = canvas_text(s);
    if (!t) return C_NORMAL;
    TextBox b = {0};
    double w = text_width(st, t, s->len), drop = text_drop(st);
    text_run(st, t, s->len, &b, NULL, NULL, NULL);
    free(t);
    int align = st->align == TA_START ? (st->rtl ? TA_RIGHT : TA_LEFT) : st->align == TA_END ? (st->rtl ? TA_LEFT : TA_RIGHT) : st->align, a, d, g;
    double shift = align == TA_RIGHT ? w : align == TA_CENTER ? w / 2 : 0;
    font_metrics(st->face, st->bold, st->italic, st->size64, &a, &d, &g);
    JsObj *o = obj_new_raw(CL_OBJECT, TextMetricsProto);
    const struct { const char *name; double v; } FIELDS[] = {{"width", w}, {"actualBoundingBoxLeft", shift - b.left}, {"actualBoundingBoxRight", b.right - shift},
        {"actualBoundingBoxAscent", -b.top - drop}, {"actualBoundingBoxDescent", b.bottom + drop}, {"fontBoundingBoxAscent", a - drop}, {"fontBoundingBoxDescent", d + drop},
        {"emHeightAscent", a - drop}, {"emHeightDescent", d + drop}, {"hangingBaseline", a * 0.8 - drop}, {"alphabeticBaseline", -drop}, {"ideographicBaseline", -d - drop}};
    for (size_t i = 0; i < sizeof(FIELDS) / sizeof(FIELDS[0]); i++) prop_set_raw(o, intern_c(FIELDS[i].name), v_num(FIELDS[i].v == 0 ? 0 : FIELDS[i].v), 0);
    *ret = v_obj(o);
    return C_NORMAL;
}

/* isContextLost, getContextAttributes, drawFocusIfNeeded */
NATIVE(ctx_other) {
    CTX;
    int what = self->magic & 0xFFFF;
    if (what == 0) *ret = v_bool(0);
    else if (what == 1) {
        JsObj *o = new_object();
        prop_set_raw(o, intern_c("alpha"), v_bool(!c->s->opaque), 0);
        prop_set_raw(o, intern_c("colorSpace"), v_str(intern_c("srgb")), 0);
        prop_set_raw(o, intern_c("desynchronized"), v_bool(0), 0);
        prop_set_raw(o, intern_c("willReadFrequently"), v_bool(0), 0);
        *ret = v_obj(o);
    }
    return C_NORMAL;
}

/* ---------------------------------------------------------------- on the page */

static void canvas_draw(canvas *v, const Node *n, int x, int y, int w, int h) {
    Surface *s = n->surface;
    if (!s) return;
    surface_fresh(s, 1);
    s->dirty = 0;
    if (!s->px || w <= 0 || h <= 0) return;
    int px = x, py = y, pw = w, ph = h;
    fit_box(n->style.object_fit, s->w, s->h, &px, &py, &pw, &ph);
    int l = x > 0 ? x : 0, t = y > 0 ? y : 0, r = x + w < v->width ? x + w : v->width, b = y + h < v->height ? y + h : v->height;
    if (l < px) l = px;
    if (t < py) t = py;
    if (r > px + pw) r = px + pw;
    if (b > py + ph) b = py + ph;
    int same = pw == s->w && ph == s->h, smooth = !same && !n->style.pixelated;
    unsigned solid = s->opaque && paint_opacity == 255;
    long long stepx = ((long long)s->w << 16) / pw, stepy = ((long long)s->h << 16) / ph;
    for (int j = t; j < b; j++) {
        unsigned *to = v->pixels + (size_t)j * (size_t)v->stride;
        long long at = smooth ? (long long)(j - py) * stepy + stepy / 2 - 32768 : (long long)(j - py) * stepy + (same ? 0 : stepy / 2);
        int sy = (int)(at >> 16), sy2 = sy + 1, fy = (int)(at & 0xFFFF) >> 8;
        if (sy < 0) sy = 0;
        if (sy2 >= s->h) sy2 = s->h - 1;
        if (sy >= s->h) sy = s->h - 1;
        const unsigned *row = s->px + (size_t)sy * (size_t)s->w, *row2 = s->px + (size_t)sy2 * (size_t)s->w;
        for (int i = l; i < r; i++) {
            unsigned p;
            if (same) p = row[i - px];
            else if (!smooth) p = row[((long long)(i - px) * stepx + stepx / 2) >> 16];
            else {
                long long ax = (long long)(i - px) * stepx + stepx / 2 - 32768;
                int sx = (int)(ax >> 16), sx2 = sx + 1, fx = (int)(ax & 0xFFFF) >> 8;
                if (sx < 0) sx = 0;
                if (sx2 >= s->w) sx2 = s->w - 1;
                unsigned q[4] = {row[sx], row[sx2], row2[sx], row2[sx2]};
                if (q[0] == q[1] && q[2] == q[3] && q[0] == q[2]) p = q[0];
                else {
                    unsigned k[4] = {(unsigned)((256 - fx) * (256 - fy)), (unsigned)(fx * (256 - fy)), (unsigned)((256 - fx) * fy), (unsigned)(fx * fy)};
                    if ((q[0] & q[1] & q[2] & q[3]) >> 24 == 255) {
                        unsigned R = 0, G = 0, B = 0;
                        for (int z = 0; z < 4; z++) R += (q[z] >> 16 & 255) * k[z], G += (q[z] >> 8 & 255) * k[z], B += (q[z] & 255) * k[z];
                        p = 0xFF000000u | (R >> 16) << 16 | (G >> 16) << 8 | B >> 16;
                    } else {
                        unsigned long long A = 0, R = 0, G = 0, B = 0;
                        for (int z = 0; z < 4; z++) {
                            unsigned long long a = (unsigned long long)(q[z] >> 24) * k[z];
                            A += a, R += (q[z] >> 16 & 255) * a, G += (q[z] >> 8 & 255) * a, B += (q[z] & 255) * a;
                        }
                        p = !A ? 0 : (unsigned)(A >> 16) << 24 | (unsigned)(R / A) << 16 | (unsigned)(G / A) << 8 | (unsigned)(B / A);
                    }
                }
            }
            if (s->opaque) mix_black(&p);
            if (solid || p >> 24 == 255) {
                if (paint_opacity == 255) {
                    to[i] = p & 0xFFFFFF;
                    continue;
                }
            }
            if (p >> 24) blend_px(&to[i], p & 0xFFFFFF, (p >> 24) * paint_opacity / 255);
        }
    }
}

/* Which canvas of the shown page has something new? (As media_picture_due.) */
static Node *canvas_due(int *several) {
    Node *due = NULL;
    *several = 0;
    if (!canvas_drawn) return NULL;
    canvas_drawn = 0;
    if (!document) return NULL;
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        Surface *s = n->surface;
        if (!s || !s->dirty) continue;
        s->dirty = 0;
        if (n->w <= 0 || n->h <= 0) continue;
        if (due) *several = 1;
        due = n;
    }
    return due;
}

static void canvas_page_start(JsObj *w) {
    (void)w;
    canvas_drawn = 0;
    CanvasCtxProto = obj_new_raw(CL_OBJECT, ObjectProto);
    CanvasGradientProto = obj_new_raw(CL_OBJECT, ObjectProto);
    CanvasPatternProto = obj_new_raw(CL_OBJECT, ObjectProto);
    Path2DProto = obj_new_raw(CL_OBJECT, ObjectProto);
    OffscreenProto = obj_new_raw(CL_OBJECT, EventTargetProto ? EventTargetProto : ObjectProto);
    BitmapProto = obj_new_raw(CL_OBJECT, ObjectProto);
    ImageDataProto = obj_new_raw(CL_OBJECT, ObjectProto);
    TextMetricsProto = obj_new_raw(CL_OBJECT, ObjectProto);
    const struct { JsObj *proto; const char *name; Native make; int args; } CLASSES[] = {
        {CanvasCtxProto, "CanvasRenderingContext2D", illegal_ctor, 0}, {CanvasGradientProto, "CanvasGradient", illegal_ctor, 0}, {CanvasPatternProto, "CanvasPattern", illegal_ctor, 0},
        {Path2DProto, "Path2D", path2d_ctor, 0}, {OffscreenProto, "OffscreenCanvas", offscreen_ctor, 2}, {BitmapProto, "ImageBitmap", illegal_ctor, 0},
        {ImageDataProto, "ImageData", image_data_ctor, 2}, {TextMetricsProto, "TextMetrics", illegal_ctor, 0}};
    for (size_t i = 0; i < sizeof(CLASSES) / sizeof(CLASSES[0]); i++) {
        make_ctor(CLASSES[i].name, CLASSES[i].make, CLASSES[i].args, 0, CLASSES[i].proto);
        define_tag(CLASSES[i].proto, CLASSES[i].name);
    }
    JsObj *p = CanvasCtxProto;
    static const struct { const char *name; Native fn; int args, magic; } METHODS[] = {
        {"save", ctx_state, 0, 0}, {"restore", ctx_state, 0, 1}, {"reset", ctx_state, 0, 2}, {"setLineDash", ctx_dash, 1, 0}, {"getLineDash", ctx_dash, 0, 1},
        {"translate", ctx_transform, 2, 0}, {"scale", ctx_transform, 2, 1}, {"rotate", ctx_transform, 1, 2}, {"transform", ctx_transform, 6, 3}, {"setTransform", ctx_transform, 0, 4},
        {"resetTransform", ctx_transform, 0, 5}, {"getTransform", ctx_transform, 0, 6}, {"beginPath", path_method, 0, PM_BEGIN},
        {"fill", ctx_paint, 0, 0}, {"stroke", ctx_paint, 0, 1}, {"clip", ctx_paint, 0, 2}, {"isPointInPath", ctx_paint, 2, 3}, {"isPointInStroke", ctx_paint, 2, 4},
        {"fillRect", ctx_rect, 4, 0}, {"strokeRect", ctx_rect, 4, 1}, {"clearRect", ctx_rect, 4, 2},
        {"createLinearGradient", ctx_gradient, 4, 1}, {"createRadialGradient", ctx_gradient, 6, 2}, {"createConicGradient", ctx_gradient, 3, 3}, {"createPattern", ctx_pattern, 2, 0},
        {"drawImage", ctx_draw_image, 3, 0}, {"createImageData", ctx_image_data, 1, 0}, {"getImageData", ctx_image_data, 4, 1}, {"putImageData", ctx_put_image_data, 3, 0},
        {"fillText", ctx_text, 3, 0}, {"strokeText", ctx_text, 3, 1}, {"measureText", ctx_measure, 1, 0},
        {"isContextLost", ctx_other, 0, 0}, {"getContextAttributes", ctx_other, 0, 1}, {"drawFocusIfNeeded", ctx_other, 1, 2}};
    for (size_t i = 0; i < sizeof(METHODS) / sizeof(METHODS[0]); i++) define_method(p, METHODS[i].name, METHODS[i].fn, METHODS[i].args, METHODS[i].magic);
    static const struct { const char *name; int args, magic; } PATHS[] = {{"closePath", 0, PM_CLOSE}, {"moveTo", 2, PM_MOVE}, {"lineTo", 2, PM_LINE}, {"bezierCurveTo", 6, PM_CURVE},
        {"quadraticCurveTo", 4, PM_QUAD}, {"arc", 5, PM_ARC}, {"ellipse", 7, PM_ELLIPSE}, {"arcTo", 5, PM_ARC_TO}, {"rect", 4, PM_RECT}, {"roundRect", 4, PM_ROUND}};
    for (size_t i = 0; i < sizeof(PATHS) / sizeof(PATHS[0]); i++) {
        define_method(p, PATHS[i].name, path_method, PATHS[i].args, PATHS[i].magic);
        define_method(Path2DProto, PATHS[i].name, path_method, PATHS[i].args, PATHS[i].magic);
    }
    define_method(Path2DProto, "addPath", path2d_add, 1, 0);
    static const struct { const char *name; Native get, set; int magic; } SETTINGS[] = {
        {"fillStyle", ctx_style_get, ctx_style_set, 0}, {"strokeStyle", ctx_style_get, ctx_style_set, 1}, {"shadowColor", ctx_style_get, ctx_style_set, 2},
        {"globalAlpha", ctx_number_get, ctx_number_set, D2_ALPHA}, {"lineWidth", ctx_number_get, ctx_number_set, D2_WIDTH}, {"miterLimit", ctx_number_get, ctx_number_set, D2_MITER},
        {"lineDashOffset", ctx_number_get, ctx_number_set, D2_DASH_AT}, {"imageSmoothingEnabled", ctx_number_get, ctx_number_set, D2_SMOOTH},
        {"shadowOffsetX", ctx_number_get, ctx_number_set, D2_SHADOW_X}, {"shadowOffsetY", ctx_number_get, ctx_number_set, D2_SHADOW_Y}, {"shadowBlur", ctx_number_get, ctx_number_set, D2_SHADOW_BLUR},
        {"lineCap", ctx_word_get, ctx_word_set, CW_CAP}, {"lineJoin", ctx_word_get, ctx_word_set, CW_JOIN}, {"globalCompositeOperation", ctx_word_get, ctx_word_set, CW_OP},
        {"textAlign", ctx_word_get, ctx_word_set, CW_ALIGN}, {"textBaseline", ctx_word_get, ctx_word_set, CW_BASELINE}, {"direction", ctx_word_get, ctx_word_set, CW_DIRECTION},
        {"imageSmoothingQuality", ctx_word_get, ctx_word_set, CW_QUALITY}, {"font", ctx_font_get, ctx_font_set, 0},
        {"letterSpacing", ctx_spacing_get, ctx_spacing_set, 0}, {"wordSpacing", ctx_spacing_get, ctx_spacing_set, 1}};
    for (size_t i = 0; i < sizeof(SETTINGS) / sizeof(SETTINGS[0]); i++) define_getter(p, SETTINGS[i].name, SETTINGS[i].get, SETTINGS[i].set, SETTINGS[i].magic);
    define_method(CanvasGradientProto, "addColorStop", gradient_stop, 2, 0);
    define_method(CanvasPatternProto, "setTransform", pattern_transform, 0, 0);
    define_method(OffscreenProto, "getContext", canvas_get_context, 1, 0);
    define_method(OffscreenProto, "transferToImageBitmap", surface_info, 0, 3);
    define_method(BitmapProto, "close", surface_info, 0, 2);
    for (int i = 0; i < 2; i++) {
        define_getter(OffscreenProto, i ? "height" : "width", surface_info, surface_size_set, i);
        define_getter(BitmapProto, i ? "height" : "width", surface_info, NULL, i);
    }
    for (int i = 0; i < IFACE_COUNT; i++) if (!strcmp(IFACE_TAGS[i][0], "canvas") && tag_protos[i]) define_method(tag_protos[i], "getContext", canvas_get_context, 1, 0);
    define_method(global_obj, "__rdxCanvasFile", canvas_file, 2, 0);
    define_method(global_obj, "__rdxBitmap", canvas_bitmap, 1, 0);
}

static void canvas_mark(void) {
    JsObj *all[] = {CanvasCtxProto, CanvasGradientProto, CanvasPatternProto, Path2DProto, OffscreenProto, BitmapProto, ImageDataProto, TextMetricsProto};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) if (all[i]) gc_push(&all[i]->gc);
}
