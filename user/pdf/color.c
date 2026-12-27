/* pdf/color.c - functions (numbers in, numbers out) and colours: every kind
   of colour becomes red, green and blue. Included from pdffile.c. */

#define FN_MAX 32 /* numbers in or out */

typedef struct Fn Fn;
struct Fn {
    int kind, in, out;
    float domain[FN_MAX * 2], range[FN_MAX * 2];
    int has_range;
    int size[4];                    /* 0: samples */
    float encode[FN_MAX * 2], decode[FN_MAX * 2], *samples;
    float c0[FN_MAX], c1[FN_MAX];   /* 2: from one to the other */
    double power;
    Fn **parts;                     /* 3: one after the other; -1: one for each number out */
    int count;
    float *bounds;
    struct Step *code;              /* 4: a small program */
    int steps;
};
struct Step { unsigned char op; int to; float num; };

static float clampf(float v, float lo, float hi) { return !(v >= lo) ? lo : v > hi ? hi : v; }

static const char *const PS_WORDS[] = {"", "{", "}", "abs", "add", "atan", "ceiling", "cos", "cvi", "cvr", "div", "exp", "floor", "idiv", "ln", "log", "mod", "mul", "neg", "round", "sin", "sqrt",
    "sub", "truncate", "and", "bitshift", "eq", "false", "ge", "gt", "le", "lt", "ne", "not", "or", "true", "xor", "if", "ifelse", "copy", "dup", "exch", "index", "pop", "roll"};
enum { PS_NUM, PS_OPEN, PS_CLOSE, PS_ABS, PS_ADD, PS_ATAN, PS_CEIL, PS_COS, PS_CVI, PS_CVR, PS_DIV, PS_EXP, PS_FLOOR, PS_IDIV, PS_LN, PS_LOG, PS_MOD, PS_MUL, PS_NEG, PS_ROUND, PS_SIN, PS_SQRT,
    PS_SUB, PS_TRUNC, PS_AND, PS_SHIFT, PS_EQ, PS_FALSE, PS_GE, PS_GT, PS_LE, PS_LT, PS_NE, PS_NOT, PS_OR, PS_TRUE, PS_XOR, PS_IF, PS_IFELSE, PS_COPY, PS_DUP, PS_EXCH, PS_INDEX, PS_POP, PS_ROLL, PS_WORD_COUNT };

static int fn_program(Pdf *p, Arena *a, Fn *f, const unsigned char *d, size_t n) {
    Lex l = {p, a, d, 0, n, 0, 0, 0};
    int room = 0, open[32], depth = 0, before[33] = {0}; /* before: where the block that just closed begins */
    for (;;) {
        skip_space(&l);
        if (l.at >= l.end) break;
        struct Step s = {0};
        int c = l.d[l.at];
        if (c == '{' || c == '}') s.op = c == '{' ? PS_OPEN : PS_CLOSE, l.at++;
        else {
            Obj *o = read_obj(&l, 0);
            if (!o) return 0;
            if (o->type == O_NUM) s.num = (float)o->num;
            else if (o->type == O_BOOL) s.op = o->num ? PS_TRUE : PS_FALSE;
            else if (o->type == O_OP) {
                for (int i = 3; i < PS_WORD_COUNT; i++) if (!strcmp(o->s, PS_WORDS[i])) s.op = (unsigned char)i;
                if (!s.op) return 0;
            } else return 0;
        }
        if (f->steps == room) {
            int more = room ? room * 2 : 64;
            struct Step *b = more > 100000 ? NULL : take(a, sizeof(struct Step) * (size_t)more);
            if (!b) return 0;
            if (room) memcpy(b, f->code, sizeof(struct Step) * (size_t)room);
            f->code = b;
            room = more;
        }
        if (s.op == PS_OPEN) {
            if (depth >= 32) return 0;
            open[depth++] = f->steps;
        } else if (s.op == PS_CLOSE) {
            if (!depth) return 0;
            f->code[open[--depth]].to = f->steps;
            before[depth] = open[depth];
        }
        f->code[f->steps++] = s;
        if (!depth) break;
    }
    return !depth && f->steps > 1;
}

typedef struct { float s[100]; int n, left; } PsRun;

static void ps_run(const Fn *f, PsRun *r, int from, int to) {
    for (int i = from; i < to && r->left-- > 0; i++) {
        const struct Step *s = &f->code[i];
        float *t = r->s + r->n; /* above the top */
        int n = r->n, op = s->op;
        if (op == PS_NUM || op == PS_TRUE || op == PS_FALSE) {
            if (n < 100) r->s[r->n++] = op == PS_NUM ? s->num : op == PS_TRUE;
            continue;
        }
        if (op == PS_OPEN) { /* a block: what comes after it says what it is for */
            int end = s->to, two = end + 1 < to && f->code[end + 1].op == PS_OPEN, end2 = two ? f->code[end + 1].to : 0, then = two ? end2 + 1 : end + 1;
            if (then >= to || !n) return;
            int yes = t[-1] != 0;
            r->n--;
            if (yes) ps_run(f, r, i + 1, end);
            else if (two) ps_run(f, r, end + 2, end2);
            i = then;
            continue;
        }
        int need = op == PS_ADD || op == PS_SUB || op == PS_MUL || op == PS_DIV || op == PS_IDIV || op == PS_MOD || op == PS_ATAN || op == PS_EXP || op == PS_AND || op == PS_OR || op == PS_XOR ||
                   op == PS_SHIFT || (op >= PS_EQ && op <= PS_NE && op != PS_FALSE) || op == PS_EXCH || op == PS_ROLL ? 2 : 1;
        if (n < need) return;
        float x = t[-1], y = need == 2 ? t[-2] : 0;
        int ix = (int)clampf(x, -2e9f, 2e9f), iy = (int)clampf(y, -2e9f, 2e9f);
        switch (op) {
        case PS_ABS: t[-1] = x < 0 ? -x : x; break;
        case PS_CEIL: t[-1] = (float)ceil(x); break;
        case PS_FLOOR: t[-1] = (float)floor(x); break;
        case PS_ROUND: t[-1] = (float)floor(x + 0.5); break;
        case PS_CVI: case PS_TRUNC: t[-1] = (float)ix; break;
        case PS_NEG: t[-1] = -x; break;
        case PS_SQRT: t[-1] = x > 0 ? (float)sqrt(x) : 0; break;
        case PS_SIN: t[-1] = (float)sin(x * M_PI / 180); break;
        case PS_COS: t[-1] = (float)cos(x * M_PI / 180); break;
        case PS_LN: t[-1] = x > 0 ? (float)log(x) : 0; break;
        case PS_LOG: t[-1] = x > 0 ? (float)log10(x) : 0; break;
        case PS_NOT: t[-1] = x == 0; break;
        case PS_ADD: t[-2] = y + x, r->n--; break;
        case PS_SUB: t[-2] = y - x, r->n--; break;
        case PS_MUL: t[-2] = y * x, r->n--; break;
        case PS_DIV: t[-2] = x != 0 ? y / x : 0, r->n--; break;
        case PS_IDIV: t[-2] = ix ? (float)((long long)iy / ix) : 0, r->n--; break;
        case PS_MOD: t[-2] = ix ? (float)((long long)iy % ix) : 0, r->n--; break;
        case PS_ATAN: {
            double v = atan2(y, x) * 180 / M_PI;
            t[-2] = (float)(v < 0 ? v + 360 : v), r->n--;
            break;
        }
        case PS_EXP: t[-2] = y > 0 || x == (float)ix ? (float)pow(y, x) : 0, r->n--; break;
        case PS_AND: t[-2] = (float)(iy & ix), r->n--; break;
        case PS_OR: t[-2] = (float)(iy | ix), r->n--; break;
        case PS_XOR: t[-2] = (float)(iy ^ ix), r->n--; break;
        case PS_SHIFT: t[-2] = ix >= 0 ? (float)(int)((unsigned)iy << (ix & 31)) : (float)(iy >> (-ix & 31)), r->n--; break;
        case PS_EQ: t[-2] = y == x, r->n--; break;
        case PS_NE: t[-2] = y != x, r->n--; break;
        case PS_GE: t[-2] = y >= x, r->n--; break;
        case PS_GT: t[-2] = y > x, r->n--; break;
        case PS_LE: t[-2] = y <= x, r->n--; break;
        case PS_LT: t[-2] = y < x, r->n--; break;
        case PS_DUP: if (n < 100) t[0] = x, r->n++; break;
        case PS_POP: r->n--; break;
        case PS_EXCH: t[-1] = y, t[-2] = x; break;
        case PS_COPY:
            r->n--;
            if (ix > 0 && ix <= n - 1 && n - 1 + ix <= 100) memcpy(r->s + n - 1, r->s + n - 1 - ix, sizeof(float) * (size_t)ix), r->n += ix;
            break;
        case PS_INDEX: t[-1] = ix >= 0 && ix < n - 1 ? r->s[n - 2 - ix] : 0; break;
        case PS_ROLL: {
            r->n -= 2;
            int count = iy, by = ix;
            if (count < 1 || count > r->n) break;
            float keep[100], *base = r->s + r->n - count;
            by = (by % count + count) % count;
            memcpy(keep, base, sizeof(float) * (size_t)count);
            for (int k = 0; k < count; k++) base[(k + by) % count] = keep[k];
            break;
        }
        }
    }
}

static Fn *fn_read(Pdf *p, Arena *a, Obj *o, int depth) {
    if (depth > 8) return NULL;
    Fn *f = take(a, sizeof(Fn));
    if (!f) return NULL;
    if (o->type == O_ARR) {
        f->kind = -1;
        f->count = f->out = o->len > FN_MAX ? FN_MAX : o->len;
        f->parts = take(a, sizeof(Fn *) * (size_t)(f->count + 1));
        if (!f->parts || !f->count) return NULL;
        for (int i = 0; i < f->count; i++) if (!(f->parts[i] = fn_read(p, a, item(p, o, i), depth + 1))) return NULL;
        f->in = f->parts[0]->in;
        return f;
    }
    if (!is_dict(o)) return NULL;
    Obj *domain = get(p, o, "Domain"), *range = get(p, o, "Range");
    f->kind = int_of(p, o, "FunctionType", -9);
    f->in = domain->len / 2;
    if (domain->type != O_ARR || f->in < 1 || f->in > FN_MAX) return NULL;
    for (int i = 0; i < f->in * 2; i++) f->domain[i] = (float)num_at(p, domain, i, i & 1);
    f->has_range = range->type == O_ARR;
    if (f->has_range) {
        f->out = range->len / 2;
        if (f->out < 1 || f->out > FN_MAX) return NULL;
        for (int i = 0; i < f->out * 2; i++) f->range[i] = (float)num_at(p, range, i, i & 1);
    }
    if (f->kind == 0) {
        if (!f->has_range || f->in > 4) return NULL;
        Obj *size = get(p, o, "Size"), *encode = get(p, o, "Encode"), *decode = get(p, o, "Decode");
        int bits = int_of(p, o, "BitsPerSample", 8);
        size_t all = (size_t)f->out, n;
        for (int i = 0; i < f->in; i++) {
            f->size[i] = integer(item(p, size, i), 0);
            if (f->size[i] < 1 || f->size[i] > 65536) return NULL;
            all *= (size_t)f->size[i];
            if (all > 4000000) return NULL;
            f->encode[i * 2] = (float)num_at(p, encode, i * 2, 0);
            f->encode[i * 2 + 1] = (float)num_at(p, encode, i * 2 + 1, f->size[i] - 1);
        }
        for (int i = 0; i < f->out * 2; i++) f->decode[i] = (float)num_at(p, decode, i, f->range[i]);
        if (bits < 1 || bits > 32) return NULL;
        unsigned char *d = stream_data(p, o, &n, NULL, NULL);
        f->samples = d ? take(a, sizeof(float) * all) : NULL;
        if (!f->samples) {
            free(d);
            return NULL;
        }
        double most = bits == 32 ? 4294967295.0 : (double)((1ull << bits) - 1);
        for (size_t i = 0; i < all; i++) {
            size_t at = i * (size_t)bits;
            unsigned long long v = 0;
            for (int b = 0; b < 5; b++) v = v << 8 | (at / 8 + (size_t)b < n ? d[at / 8 + (size_t)b] : 0);
            v = v << (24 + at % 8) >> (64 - bits);
            int c = (int)(i % (size_t)f->out);
            f->samples[i] = f->decode[c * 2] + (float)((double)v / most) * (f->decode[c * 2 + 1] - f->decode[c * 2]);
        }
        free(d);
    } else if (f->kind == 2) {
        Obj *c0 = get(p, o, "C0"), *c1 = get(p, o, "C1");
        f->out = c0->type == O_ARR ? c0->len : c1->type == O_ARR ? c1->len : 1;
        if (f->out < 1 || f->out > FN_MAX) return NULL;
        for (int i = 0; i < f->out; i++) f->c0[i] = (float)num_at(p, c0, i, 0), f->c1[i] = (float)num_at(p, c1, i, 1);
        f->power = num_of(p, o, "N", 1);
    } else if (f->kind == 3) {
        Obj *parts = get(p, o, "Functions"), *bounds = get(p, o, "Bounds"), *encode = get(p, o, "Encode");
        f->count = parts->type == O_ARR ? parts->len : 0;
        if (f->count < 1 || f->count > 4000) return NULL;
        f->parts = take(a, sizeof(Fn *) * (size_t)f->count);
        f->bounds = take(a, sizeof(float) * (size_t)(f->count * 3 + 1));
        if (!f->parts || !f->bounds) return NULL;
        for (int i = 0; i < f->count; i++) {
            if (!(f->parts[i] = fn_read(p, a, item(p, parts, i), depth + 1))) return NULL;
            f->bounds[i] = i + 1 < f->count ? (float)num_at(p, bounds, i, 0) : f->domain[1];
            f->bounds[f->count + i * 2] = (float)num_at(p, encode, i * 2, 0);
            f->bounds[f->count + i * 2 + 1] = (float)num_at(p, encode, i * 2 + 1, 1);
            if (f->parts[i]->out > f->out) f->out = f->parts[i]->out;
        }
    } else if (f->kind == 4) {
        size_t n;
        unsigned char *d = f->has_range ? stream_data(p, o, &n, NULL, NULL) : NULL;
        int fine = d && fn_program(p, a, f, d, n);
        free(d);
        if (!fine) return NULL;
    } else return NULL;
    return f;
}

static void fn_run(const Fn *f, const float *given, float *out) {
    float in[FN_MAX];
    if (f->kind == -1) {
        float v[FN_MAX];
        for (int i = 0; i < f->count; i++) {
            v[0] = 0;
            fn_run(f->parts[i], given, v);
            out[i] = v[0];
        }
        return;
    }
    for (int i = 0; i < f->in; i++) in[i] = clampf(given[i], f->domain[i * 2], f->domain[i * 2 + 1]);
    if (f->kind == 0) {
        int low[4], high[4];
        float part[4];
        for (int i = 0; i < f->in; i++) {
            float span = f->domain[i * 2 + 1] - f->domain[i * 2], e = f->encode[i * 2] + (span != 0 ? (in[i] - f->domain[i * 2]) / span : 0) * (f->encode[i * 2 + 1] - f->encode[i * 2]);
            e = clampf(e, 0, (float)(f->size[i] - 1));
            low[i] = (int)e;
            high[i] = low[i] + 1 < f->size[i] ? low[i] + 1 : low[i];
            part[i] = e - (float)low[i];
        }
        for (int c = 0; c < f->out; c++) out[c] = 0;
        for (int corner = 0; corner < 1 << f->in; corner++) {
            size_t at = 0, step = 1;
            float share = 1;
            for (int i = 0; i < f->in; i++) {
                int up = corner >> i & 1;
                at += (size_t)(up ? high[i] : low[i]) * step;
                step *= (size_t)f->size[i];
                share *= up ? part[i] : 1 - part[i];
            }
            if (share != 0) for (int c = 0; c < f->out; c++) out[c] += share * f->samples[at * (size_t)f->out + (size_t)c];
        }
    } else if (f->kind == 2) {
        float x = f->power == 1 ? in[0] : in[0] <= 0 && f->power <= 0 ? 0 : (float)pow(in[0], f->power);
        for (int i = 0; i < f->out; i++) out[i] = f->c0[i] + x * (f->c1[i] - f->c0[i]);
    } else if (f->kind == 3) {
        int k = 0;
        while (k + 1 < f->count && in[0] >= f->bounds[k]) k++;
        float from = k ? f->bounds[k - 1] : f->domain[0], to = f->bounds[k], e0 = f->bounds[f->count + k * 2], e1 = f->bounds[f->count + k * 2 + 1];
        float x[FN_MAX] = {to != from ? e0 + (in[0] - from) / (to - from) * (e1 - e0) : e0};
        fn_run(f->parts[k], x, out);
    } else {
        PsRun r;
        r.n = 0;
        r.left = 20000;
        for (int i = 0; i < f->in; i++) r.s[r.n++] = in[i];
        ps_run(f, &r, 1, f->steps - 1);
        for (int i = 0; i < f->out; i++) out[i] = r.n - f->out + i >= 0 ? r.s[r.n - f->out + i] : 0;
    }
    if (f->has_range) for (int i = 0; i < f->out; i++) out[i] = clampf(out[i], f->range[i * 2], f->range[i * 2 + 1]);
}

/* ---------------------------------------------------------------- colours */

enum { C_GRAY, C_RGB, C_CMYK, C_LAB, C_INDEXED, C_TINT, C_PATTERN };

typedef struct Space Space;
struct Space {
    int kind, n;            /* n: numbers in a colour */
    Space *base;            /* C_INDEXED, C_TINT; C_PATTERN: of patterns without colours */
    unsigned char *table;
    int last;               /* C_INDEXED */
    Fn *tint;
    int none;               /* C_TINT: "None" is not printed at all */
    float white[3], range[4];
};

static Space GRAY = {C_GRAY, 1, 0, 0, 0, 0, 0, {0}, {0}}, RGB = {C_RGB, 3, 0, 0, 0, 0, 0, {0}, {0}}, CMYK = {C_CMYK, 4, 0, 0, 0, 0, 0, {0}, {0}}, PATTERN = {C_PATTERN, 0, 0, 0, 0, 0, 0, {0}, {0}};

static unsigned rgb_of(float r, float g, float b) {
    return (unsigned)(clampf(r, 0, 1) * 255 + 0.5f) << 16 | (unsigned)(clampf(g, 0, 1) * 255 + 0.5f) << 8 | (unsigned)(clampf(b, 0, 1) * 255 + 0.5f);
}

/* Printing inks: what the 16 mixtures of full inks look like on paper, and
   everything between them. */
static unsigned rgb_of_inks(float c, float m, float y, float k) {
    static const unsigned char LOOKS[16][3] = {{255, 255, 255}, {0, 174, 239}, {236, 0, 140}, {46, 49, 146}, {255, 242, 0}, {0, 166, 81}, {237, 28, 36}, {54, 54, 57},
                                               {35, 31, 32},    {0, 20, 28},   {32, 0, 12},   {8, 6, 18},     {30, 26, 0},   {0, 18, 6},   {30, 4, 4},    {0, 0, 0}};
    float ink[4] = {clampf(c, 0, 1), clampf(m, 0, 1), clampf(y, 0, 1), clampf(k, 0, 1)}, out[3] = {0, 0, 0};
    for (int i = 0; i < 16; i++) {
        float share = 1;
        for (int b = 0; b < 4; b++) share *= i >> b & 1 ? ink[b] : 1 - ink[b];
        if (share > 0) for (int j = 0; j < 3; j++) out[j] += share * (float)LOOKS[i][j];
    }
    return (unsigned)(out[0] + 0.5f) << 16 | (unsigned)(out[1] + 0.5f) << 8 | (unsigned)(out[2] + 0.5f);
}

static float lab_part(float t) { return t >= 6.0f / 29 ? t * t * t : 108.0f / 841 * (t - 4.0f / 29); }
static float screen_curve(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * (float)pow(v, 1 / 2.4) - 0.055f; }

static unsigned rgb_in(const Space *s, const float *v) {
    switch (s->kind) {
    case C_GRAY: return rgb_of(v[0], v[0], v[0]);
    case C_RGB: return rgb_of(v[0], v[1], v[2]);
    case C_CMYK: return rgb_of_inks(v[0], v[1], v[2], v[3]);
    case C_LAB: {
        float l = (clampf(v[0], 0, 100) + 16) / 116, a = clampf(v[1], s->range[0], s->range[1]), b = clampf(v[2], s->range[2], s->range[3]);
        /* (to the white of the screen: only the shares matter) */
        float x = lab_part(l + a / 500) * 0.9505f, y = lab_part(l), z = lab_part(l - b / 200) * 1.089f;
        return rgb_of(screen_curve(3.2406f * x - 1.5372f * y - 0.4986f * z), screen_curve(-0.9689f * x + 1.8758f * y + 0.0415f * z), screen_curve(0.0557f * x - 0.2040f * y + 1.0570f * z));
    }
    case C_INDEXED: {
        int i = (int)clampf(v[0], 0, (float)s->last);
        float w[FN_MAX];
        for (int k = 0; k < s->base->n; k++) {
            w[k] = (float)s->table[i * s->base->n + k] / 255;
            if (s->base->kind == C_LAB) w[k] = k ? s->base->range[k * 2 - 2] + w[k] * (s->base->range[k * 2 - 1] - s->base->range[k * 2 - 2]) : w[k] * 100;
        }
        return rgb_in(s->base, w);
    }
    case C_TINT: {
        float w[FN_MAX] = {0};
        if (s->tint) fn_run(s->tint, v, w);
        return rgb_in(s->base, w);
    }
    }
    return 0;
}

static Space *space_read(Pdf *p, Arena *a, Obj *o, Obj *resources, int depth) {
    if (depth > 6) return &GRAY;
    if (o->type == O_NAME) {
        const char *s = o->s;
        if (!strcmp(s, "DeviceGray") || !strcmp(s, "G") || !strcmp(s, "CalGray")) return &GRAY;
        if (!strcmp(s, "DeviceRGB") || !strcmp(s, "RGB") || !strcmp(s, "CalRGB")) return &RGB;
        if (!strcmp(s, "DeviceCMYK") || !strcmp(s, "CMYK")) return &CMYK;
        if (!strcmp(s, "Pattern")) return &PATTERN;
        Obj *named = get(p, get(p, resources, "ColorSpace"), s);
        return named->type && !(named->type == O_NAME && !strcmp(named->s, s)) ? space_read(p, a, named, resources, depth + 1) : NULL;
    }
    if (o->type != O_ARR || !o->len) return NULL;
    Obj *kind = item(p, o, 0), *second = item(p, o, 1);
    if (kind->type != O_NAME) return NULL;
    const char *s = kind->s;
    if (o->len == 1 || !strcmp(s, "CalGray") || !strcmp(s, "CalRGB")) return space_read(p, a, kind, resources, depth + 1);
    if (!strcmp(s, "ICCBased")) {
        int n = int_of(p, second, "N", 0);
        Obj *instead = get(p, second, "Alternate");
        if (instead->type) {
            Space *sp = space_read(p, a, instead, resources, depth + 1);
            if (sp && sp->n == n && sp->kind != C_PATTERN) return sp;
        }
        return n == 1 ? &GRAY : n == 4 ? &CMYK : &RGB;
    }
    Space *sp = take(a, sizeof(Space));
    if (!sp) return NULL;
    if (!strcmp(s, "Lab")) {
        sp->kind = C_LAB, sp->n = 3;
        Obj *r = get(p, second, "Range");
        for (int i = 0; i < 4; i++) sp->range[i] = (float)num_at(p, r, i, i & 1 ? 100 : -100);
        return sp;
    }
    if (!strcmp(s, "Pattern")) {
        sp->kind = C_PATTERN;
        sp->base = space_read(p, a, second, resources, depth + 1);
        if (sp->base && sp->base->kind == C_PATTERN) sp->base = NULL;
        sp->n = sp->base ? sp->base->n : 0;
        return sp;
    }
    if (!strcmp(s, "Indexed") || !strcmp(s, "I")) {
        sp->kind = C_INDEXED, sp->n = 1;
        sp->base = space_read(p, a, second, resources, depth + 1);
        sp->last = integer(item(p, o, 2), 0);
        if (!sp->base || sp->base->kind == C_PATTERN || sp->base->kind == C_INDEXED || sp->last < 0 || sp->last > 255) return NULL;
        size_t need = (size_t)(sp->last + 1) * (size_t)sp->base->n, n = 0;
        sp->table = take(a, need + 1);
        Obj *t = item(p, o, 3);
        unsigned char *d = t->type == O_STREAM ? stream_data(p, t, &n, NULL, NULL) : NULL;
        if (t->type == O_STR) n = (size_t)t->len;
        if (n > need) n = need;
        if (sp->table && n) memcpy(sp->table, d ? (const char *)d : t->s, n);
        free(d);
        return sp->table ? sp : NULL;
    }
    if (!strcmp(s, "Separation") || !strcmp(s, "DeviceN")) {
        sp->kind = C_TINT;
        sp->n = second->type == O_ARR ? second->len : 1;
        sp->none = is_name(second, "None");
        sp->base = space_read(p, a, item(p, o, 2), resources, depth + 1);
        sp->tint = fn_read(p, a, item(p, o, 3), 0);
        if (!sp->base || sp->base->kind == C_PATTERN || sp->n < 1 || sp->n > FN_MAX) return NULL;
        if (sp->tint && sp->tint->in > sp->n) sp->tint = NULL;
        return sp;
    }
    return NULL;
}

/* The colour a space begins with. */
static void space_first(const Space *s, float *v) {
    for (int i = 0; i < FN_MAX; i++) v[i] = s->kind == C_TINT ? 1 : 0;
    if (s->kind == C_CMYK) v[3] = 1;
}
