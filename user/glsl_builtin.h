/* glsl_builtin.h - the functions every shader has; part of glsl.c. */

enum { B_NONE, B_RADIANS, B_DEGREES, B_SIN, B_COS, B_TAN, B_ASIN, B_ACOS, B_ATAN, B_SINH, B_COSH, B_TANH, B_ASINH, B_ACOSH, B_ATANH, B_EXP, B_LOG, B_EXP2, B_LOG2, B_SQRT, B_RSQ, B_ABS, B_SIGN,
       B_FLOOR, B_TRUNC, B_ROUND, B_CEIL, B_FRACT, B_ISNAN, B_ISINF, B_BITS_I, B_BITS_U, B_FROM_BITS, B_DDX, B_DDY, B_FWIDTH, B_POW, B_MOD, B_MIN, B_MAX, B_STEP, B_CLAMP, B_MIX, B_SMOOTH, B_MODF,
       B_LENGTH, B_DISTANCE, B_DOT, B_CROSS, B_NORMALIZE, B_FACE, B_REFLECT, B_REFRACT, B_MATMUL, B_OUTER, B_TRANSPOSE, B_DET, B_INVERSE, B_LT, B_LE, B_GT, B_GE, B_EQ, B_NE, B_ANY, B_ALL, B_NOT,
       B_PACK_SN, B_PACK_UN, B_PACK_HALF, B_UNPACK_SN, B_UNPACK_UN, B_UNPACK_HALF };
/* n: how many arguments; +10: version 3.00 only */
static const struct { const char *name; unsigned char id, n; } BUILTINS[] = {
    {"radians", B_RADIANS, 1}, {"degrees", B_DEGREES, 1}, {"sin", B_SIN, 1}, {"cos", B_COS, 1}, {"tan", B_TAN, 1}, {"asin", B_ASIN, 1}, {"acos", B_ACOS, 1}, {"atan", B_ATAN, 1}, {"atan", B_ATAN, 2},
    {"sinh", B_SINH, 11}, {"cosh", B_COSH, 11}, {"tanh", B_TANH, 11}, {"asinh", B_ASINH, 11}, {"acosh", B_ACOSH, 11}, {"atanh", B_ATANH, 11}, {"exp", B_EXP, 1}, {"log", B_LOG, 1}, {"exp2", B_EXP2, 1}, {"log2", B_LOG2, 1},
    {"sqrt", B_SQRT, 1}, {"inversesqrt", B_RSQ, 1}, {"abs", B_ABS, 1}, {"sign", B_SIGN, 1}, {"floor", B_FLOOR, 1}, {"trunc", B_TRUNC, 11}, {"round", B_ROUND, 11}, {"roundEven", B_ROUND, 11}, {"ceil", B_CEIL, 1}, {"fract", B_FRACT, 1},
    {"isnan", B_ISNAN, 11}, {"isinf", B_ISINF, 11}, {"floatBitsToInt", B_BITS_I, 11}, {"floatBitsToUint", B_BITS_U, 11}, {"intBitsToFloat", B_FROM_BITS, 11}, {"uintBitsToFloat", B_FROM_BITS, 11},
    {"dFdx", B_DDX, 1}, {"dFdy", B_DDY, 1}, {"fwidth", B_FWIDTH, 1}, {"pow", B_POW, 2}, {"mod", B_MOD, 2}, {"min", B_MIN, 2}, {"max", B_MAX, 2}, {"step", B_STEP, 2}, {"clamp", B_CLAMP, 3}, {"mix", B_MIX, 3}, {"smoothstep", B_SMOOTH, 3}, {"modf", B_MODF, 12},
    {"length", B_LENGTH, 1}, {"distance", B_DISTANCE, 2}, {"dot", B_DOT, 2}, {"cross", B_CROSS, 2}, {"normalize", B_NORMALIZE, 1}, {"faceforward", B_FACE, 3}, {"reflect", B_REFLECT, 2}, {"refract", B_REFRACT, 3},
    {"matrixCompMult", B_MATMUL, 2}, {"outerProduct", B_OUTER, 12}, {"transpose", B_TRANSPOSE, 11}, {"determinant", B_DET, 11}, {"inverse", B_INVERSE, 11},
    {"lessThan", B_LT, 2}, {"lessThanEqual", B_LE, 2}, {"greaterThan", B_GT, 2}, {"greaterThanEqual", B_GE, 2}, {"equal", B_EQ, 2}, {"notEqual", B_NE, 2}, {"any", B_ANY, 1}, {"all", B_ALL, 1}, {"not", B_NOT, 1},
    {"packSnorm2x16", B_PACK_SN, 11}, {"packUnorm2x16", B_PACK_UN, 11}, {"packHalf2x16", B_PACK_HALF, 11}, {"unpackSnorm2x16", B_UNPACK_SN, 11}, {"unpackUnorm2x16", B_UNPACK_UN, 11}, {"unpackHalf2x16", B_UNPACK_HALF, 11}};

static int dot_of(C *c, const int *a, const int *b, int n) {
    int r = op2(c, O_MUL, a[0], b[0]);
    for (int i = 1; i < n; i++) r = op3(c, O_MAD, a[i], b[i], r);
    return r;
}
static int minor_of(C *c, const int *m, int n, int col, int row);
static int det_of(C *c, const int *m, int n) { /* (by columns) */
    if (n == 1) return m[0];
    if (n == 2) return op2(c, O_SUB, op2(c, O_MUL, m[0], m[3]), op2(c, O_MUL, m[2], m[1]));
    int r = 0;
    for (int i = 0; i < n; i++) {
        int t = op2(c, O_MUL, m[i * n], minor_of(c, m, n, i, 0));
        r = !i ? t : op2(c, i & 1 ? O_SUB : O_ADD, r, t);
    }
    return r;
}
static int minor_of(C *c, const int *m, int n, int col, int row) {
    int s[9], k = 0;
    for (int x = 0; x < n; x++) for (int y = 0; y < n; y++) if (x != col && y != row) s[k++] = m[x * n + y];
    return det_of(c, s, n - 1);
}
static int square_root(C *c, int s) { return op1(c, O_SQRT, s); }

/* The numbers of a texture call, in a row: see O_TEX. */
static Val texture_call(C *c, Node *n, const char *name, Val *a) {
    Val none = {0};
    const char *s = name;
    int cube = 0, plain = 0, fetch = 0, size = 0;
    if (!strncmp(s, "texture2D", 9) && !c->v300) s += 9;
    else if (!strncmp(s, "textureCube", 11) && !c->v300) s += 11, cube = 1;
    else if (!c->v300) return none;
    else if (!strncmp(s, "texelFetch", 10)) s += 10, plain = fetch = 1;
    else if (!strcmp(s, "textureSize")) s += 11, plain = size = 1;
    else if (!strncmp(s, "texture", 7)) s += 7, plain = 1;
    else return none;
    int proj = 0, lod = 0, grad = 0, offset = 0;
    if (!strncmp(s, "Proj", 4)) proj = 1, s += 4;
    if (!strncmp(s, "Lod", 3)) lod = 1, s += 3;
    else if (!strncmp(s, "Grad", 4)) grad = 1, s += 4;
    if (!plain && (grad || (lod && !c->vertex))) { /* (an extension's) */
        if (strcmp(s, "EXT") || c->vertex || !(c->uses & GLSL_LOD)) return none;
        s += 3;
    }
    if (plain && !strncmp(s, "Offset", 6)) offset = 1, s += 6;
    if (*s || n->n < 1 || a[0].t.base < G_SAMPLER2D || a[0].t.array) return none;
    int type = a[0].t.base, shadow = type == G_SAMPLER2DSHADOW || type == G_SAMPLERCUBESHADOW || type == G_SAMPLER2DARRAYSHADOW;
    if (!plain && (type != (cube ? G_SAMPLERCUBE : G_SAMPLER2D) || (cube && proj))) return none;
    int flat = type == G_SAMPLER2D || type == G_ISAMPLER2D || type == G_USAMPLER2D || type == G_SAMPLER2DSHADOW, dims = flat ? 2 : 3, spots = dims + (shadow && !flat);
    if (type == G_SAMPLER2DARRAYSHADOW || type == G_SAMPLERCUBESHADOW) spots = 4;
    else if (shadow) spots = 3;
    int k = 1, group = slots_new(c, 11), kind = lod ? 1 : grad ? 2 : 0;
    int put_[11] = {0};
    if (c->bad) return none;
    if (size) {
        if (n->n != 2 || !same(a[1].t, INT1)) return none;
        put_[4] = a[1].s[0], kind = 4;
    } else {
        if (n->n < 2 || a[1].t.cols != 1 || a[1].t.base != (fetch ? G_INT : G_FLOAT) || a[1].t.array) return none;
        int have = a[1].t.rows;
        if (proj) {
            if (!(have == spots + 1 || (have == 4 && !shadow && flat)) || (!flat && type != G_SAMPLER3D && type != G_ISAMPLER3D && type != G_USAMPLER3D)) return none;
            int by = a[1].s[have - 1];
            for (int i = 0; i < spots; i++) put_[i] = op2(c, O_DIV, a[1].s[i], by);
        } else {
            if (have != spots) return none;
            for (int i = 0; i < spots; i++) put_[i] = a[1].s[i];
        }
        if (shadow) put_[3] = put_[spots - 1], put_[spots - 1] = spots == 4 ? put_[3] : 0;
        k = 2;
        if (fetch) {
            if (k >= n->n || !same(a[k].t, INT1)) return none;
            put_[4] = a[k++].s[0], kind = 3;
        } else if (lod) {
            if (k >= n->n || !same(a[k].t, FLOAT1)) return none;
            put_[4] = a[k++].s[0];
        } else if (grad) {
            int cubes = type == G_SAMPLERCUBE || type == G_ISAMPLERCUBE || type == G_USAMPLERCUBE || type == G_SAMPLERCUBESHADOW || type == G_SAMPLER3D || type == G_ISAMPLER3D || type == G_USAMPLER3D, want_ = cubes ? 3 : 2;
            for (int q = 0; q < 2; q++, k++) {
                if (k >= n->n || a[k].t.base != G_FLOAT || a[k].t.cols != 1 || a[k].t.rows != want_) return none;
                for (int i = 0; i < want_; i++) put_[5 + q * 3 + i] = a[k].s[i];
            }
        }
    }
    int moved[3] = {16, 16, 16};
    if (offset) {
        int want_ = type == G_SAMPLER3D || type == G_ISAMPLER3D || type == G_USAMPLER3D ? 3 : 2;
        if (k >= n->n || a[k].t.base != G_INT || a[k].t.rows != want_) return none;
        for (int i = 0; i < want_; i++) {
            if (!c->slots[a[k].s[i]].konst) return fail(c, n->t->line, name, "the offset has to be constant"), none;
            int v = (int)c->slots[a[k].s[i]].v;
            if (v < -8 || v > 7) return fail(c, n->t->line, name, "the offset is out of range"), none;
            moved[i] = v + 16;
        }
        k++;
    }
    if (!kind && k < n->n && same(a[k].t, FLOAT1)) put_[4] = a[k++].s[0]; /* bias */
    if (k != n->n && !size) return none;
    for (int i = 0; i < 11; i++) if (put_[i]) move(c, group + i, put_[i]);
    if (!put_[4]) move(c, group + 4, konst(c, 0));
    int d = slots_new(c, 4);
    int at = emit(c, O_TEX, d, group, a[0].s[0], kind | (type << 3) | moved[0] << 8 | moved[1] << 13 | moved[2] << 18);
    if (c->bad) return none;
    c->code[at].x = a[0].dyn;
    GlslType t = {type >= G_USAMPLER2D ? G_UINT : type >= G_ISAMPLER2D ? G_INT : G_FLOAT, 1, 4, 0, 0, 0};
    if (shadow) t.rows = 1;
    if (size) t.base = G_INT, t.rows = (unsigned char)(type == G_SAMPLER2D || type == G_ISAMPLER2D || type == G_USAMPLER2D || type == G_SAMPLER2DSHADOW || type == G_SAMPLERCUBE || type == G_ISAMPLERCUBE || type == G_USAMPLERCUBE || type == G_SAMPLERCUBESHADOW ? 2 : 3);
    Val r = val(c, t);
    for (int i = 0; i < t.rows; i++) r.s[i] = d + i;
    return r;
}

static Val builtin(C *c, Node *n, Val *a) {
    const char *name = name_of(c, n->t->id);
    Val none = {0};
    int id = 0;
    for (int i = 0; i < n->n; i++) if (a[i].t.base < G_SAMPLER2D) a[i] = (!strcmp(name, "modf") && i == 1) ? a[i] : value(c, a[i]);
    if (!strncmp(name, "tex", 3)) return texture_call(c, n, name, a);
    int old = !c->v300 && !(c->uses & GLSL_DERIVATIVES);
    for (size_t i = 0; i < sizeof(BUILTINS) / sizeof(BUILTINS[0]) && !id; i++) if (!(old && BUILTINS[i].id >= B_DDX && BUILTINS[i].id <= B_FWIDTH) && (BUILTINS[i].n % 10 == n->n && (BUILTINS[i].n < 10 || c->v300) && !strcmp(name, BUILTINS[i].name))) id = BUILTINS[i].id;
    if (!id) return none;
    GlslType t = a[0].t;
    int rows = t.rows, real = t.base == G_FLOAT, vector = t.cols == 1 && !t.array && t.base != G_STRUCT && t.base != G_VOID;
    if (!vector && id < B_MATMUL) return none;
    if (id == B_STEP || id == B_SMOOTH) t = a[n->n - 1].t, rows = t.rows;
    Val r = val(c, t);
#define SAMEV(i) same(a[i].t, t)
#define ONEV(i) (is_scalar(a[i].t) && a[i].t.base == t.base)
#define AT(i, k) a[i].s[a[i].t.rows == 1 ? 0 : (k)]
#define ALLV for (int i = 0; i < rows; i++)
    switch (id) {
    case B_ABS: case B_SIGN:
        if (!real && !(c->v300 && t.base == G_INT)) return none;
        ALLV {
            int x = a[0].s[i];
            if (real) r.s[i] = op1(c, id == B_ABS ? O_ABS : O_SIGN, x);
            else if (id == B_ABS) r.s[i] = op3(c, O_SEL, op2(c, O_ILT, x, konst(c, 0)), op2(c, O_ISUB, konst(c, 0), x), x);
            else r.s[i] = op3(c, O_SEL, op2(c, O_ILT, x, konst(c, 0)), konst(c, ~0u), op3(c, O_SEL, op2(c, O_IEQ, x, konst(c, 0)), x, konst(c, 1)));
        }
        return r;
    case B_MIN: case B_MAX: case B_CLAMP:
        if (t.base == G_BOOL || (!real && !c->v300)) return none;
        for (int k = 1; k < n->n; k++) if (!SAMEV(k) && !ONEV(k)) return none;
        if (n->n == 3 && !same(a[1].t, a[2].t)) return none;
        ALLV {
            int x = a[0].s[i];
            for (int k = 1; k < n->n; k++) {
                int y = AT(k, i), lower = id == B_MIN || k == 2;
                if (real) x = op2(c, lower ? O_MIN : O_MAX, x, y);
                else x = op3(c, O_SEL, op2(c, t.base == G_INT ? O_ILT : O_ULT, lower ? y : x, lower ? x : y), y, x);
            }
            r.s[i] = x;
        }
        return r;
    case B_ISNAN: case B_ISINF: case B_BITS_I: case B_BITS_U:
        if (!real) return none;
        r.t.base = id == B_BITS_I ? G_INT : id == B_BITS_U ? G_UINT : G_BOOL;
        ALLV r.s[i] = id == B_ISNAN ? op2(c, O_NE, a[0].s[i], a[0].s[i]) : id == B_ISINF ? op2(c, O_EQ, op1(c, O_ABS, a[0].s[i]), konst(c, 0x7F800000)) : a[0].s[i];
        return r;
    case B_FROM_BITS:
        if (t.base != (name[0] == 'u' ? G_UINT : G_INT)) return none;
        r.t.base = G_FLOAT;
        ALLV r.s[i] = a[0].s[i];
        return r;
    case B_LT: case B_LE: case B_GT: case B_GE: case B_EQ: case B_NE:
        if (rows < 2 || !SAMEV(1) || (t.base == G_BOOL && id < B_EQ)) return none;
        r.t.base = G_BOOL;
        ALLV {
            int x = a[0].s[i], y = a[1].s[i];
            if (id >= B_EQ) r.s[i] = op2(c, id == B_EQ ? (real ? O_EQ : O_IEQ) : real ? O_NE : O_INE, x, y);
            else {
                int eq = id == B_LE || id == B_GE, o = real ? (eq ? O_LE : O_LT) : t.base == G_INT ? (eq ? O_ILE : O_ILT) : eq ? O_ULE : O_ULT;
                r.s[i] = id >= B_GT ? op2(c, o, y, x) : op2(c, o, x, y);
            }
        }
        return r;
    case B_ANY: case B_ALL: {
        if (t.base != G_BOOL || rows < 2) return none;
        int s = a[0].s[0];
        for (int i = 1; i < rows; i++) s = op2(c, id == B_ANY ? O_OR : O_AND, s, a[0].s[i]);
        return single(c, BOOL1, s);
    }
    case B_NOT:
        if (t.base != G_BOOL || rows < 2) return none;
        ALLV r.s[i] = op1(c, O_NOT, a[0].s[i]);
        return r;
    case B_MIX:
        if (c->v300 && a[2].t.base == G_BOOL && SAMEV(1) && a[2].t.rows == rows && a[2].t.cols == 1) {
            ALLV r.s[i] = op3(c, O_SEL, a[2].s[i], a[1].s[i], a[0].s[i]);
            return r;
        }
        if (!real || !SAMEV(1) || (!SAMEV(2) && !ONEV(2))) return none;
        ALLV r.s[i] = op3(c, O_MAD, op2(c, O_SUB, a[1].s[i], a[0].s[i]), AT(2, i), a[0].s[i]);
        return r;
    case B_UNPACK_SN: case B_UNPACK_UN: case B_UNPACK_HALF:
        if (!same(t, UINT1)) return none;
        r = val(c, (GlslType)T(G_FLOAT, 2));
        for (int i = 0; i < 2; i++) {
            int x = i ? op2(c, O_USHR, a[0].s[0], konst(c, 16)) : op2(c, O_AND, a[0].s[0], konst(c, 0xFFFF));
            if (id == B_UNPACK_HALF) r.s[i] = op1(c, O_H2F, x);
            else if (id == B_UNPACK_UN) r.s[i] = op2(c, O_DIV, op1(c, O_U2F, x), kf(c, 65535));
            else r.s[i] = op2(c, O_MAX, op2(c, O_DIV, op1(c, O_I2F, op2(c, O_SHR, op2(c, O_SHL, x, konst(c, 16)), konst(c, 16))), kf(c, 32767)), kf(c, -1));
        }
        return r;
    case B_PACK_SN: case B_PACK_UN: case B_PACK_HALF: {
        int p[2];
        if (!real || rows != 2) return none;
        for (int i = 0; i < 2; i++) {
            int x = a[0].s[i];
            if (id == B_PACK_HALF) p[i] = op1(c, O_F2H, x);
            else p[i] = op2(c, O_AND, op1(c, O_F2I, op1(c, O_ROUND, op2(c, O_MUL, op2(c, O_MIN, op2(c, O_MAX, x, kf(c, id == B_PACK_SN ? -1 : 0)), kf(c, 1)), kf(c, id == B_PACK_SN ? 32767 : 65535)))), konst(c, 0xFFFF));
        }
        return single(c, UINT1, op2(c, O_OR, p[0], op2(c, O_SHL, p[1], konst(c, 16))));
    }
    }
    for (int i = 0; i < n->n; i++) if (a[i].t.base != G_FLOAT || a[i].t.array) return none;
    static const unsigned char ONE[] = {[B_SIN] = O_SIN, [B_COS] = O_COS, [B_ASIN] = O_ASIN, [B_ACOS] = O_ACOS, [B_EXP2] = O_EXP2, [B_LOG2] = O_LOG2, [B_SQRT] = O_SQRT, [B_RSQ] = O_RSQ, [B_FLOOR] = O_FLOOR, [B_TRUNC] = O_TRUNC,
                                        [B_ROUND] = O_ROUND, [B_CEIL] = O_CEIL, [B_FRACT] = O_FRACT, [B_DDX] = O_DDX, [B_DDY] = O_DDY, [B_POW] = O_POW, [B_MOD] = O_MOD};
    const int k0 = kf(c, 0), k1 = kf(c, 1), half = kf(c, 0.5f), ln2 = kf(c, 0.693147180559945f);
    switch (id) {
    case B_ATAN:
        if (n->n == 1) { ALLV r.s[i] = op1(c, O_ATAN, a[0].s[i]); return r; } /* fall through */
    case B_POW:
        if (!SAMEV(1)) return none;
        ALLV r.s[i] = op2(c, id == B_ATAN ? O_ATAN2 : O_POW, a[0].s[i], a[1].s[i]);
        return r;
    case B_MOD:
        if (!SAMEV(1) && !ONEV(1)) return none;
        ALLV r.s[i] = op2(c, O_MOD, a[0].s[i], AT(1, i));
        return r;
    case B_MODF:
        if (!SAMEV(1) || !a[1].can) return none;
        ALLV r.s[i] = op1(c, O_TRUNC, a[0].s[i]);
        {
            Val whole = r;
            r = val(c, t);
            ALLV r.s[i] = op2(c, O_SUB, a[0].s[i], whole.s[i]);
            store(c, a[1], whole);
        }
        return r;
    case B_STEP:
        if (!SAMEV(0) && !ONEV(0)) return none;
        ALLV r.s[i] = op2(c, O_AND, op2(c, O_LE, AT(0, i), a[1].s[i]), k1);
        return r;
    case B_SMOOTH:
        if (!same(a[0].t, a[1].t) || (!SAMEV(0) && !ONEV(0))) return none;
        ALLV {
            int lo = AT(0, i), x = op2(c, O_DIV, op2(c, O_SUB, a[2].s[i], lo), op2(c, O_SUB, AT(1, i), lo));
            x = op2(c, O_MIN, op2(c, O_MAX, x, k0), k1);
            r.s[i] = op2(c, O_MUL, op2(c, O_MUL, x, x), op2(c, O_SUB, kf(c, 3), op2(c, O_ADD, x, x)));
        }
        return r;
    case B_DISTANCE: {
        if (!SAMEV(1)) return none;
        int d[4];
        ALLV d[i] = op2(c, O_SUB, a[0].s[i], a[1].s[i]);
        return single(c, FLOAT1, rows == 1 ? op1(c, O_ABS, d[0]) : square_root(c, dot_of(c, d, d, rows)));
    }
    case B_LENGTH: return single(c, FLOAT1, rows == 1 ? op1(c, O_ABS, a[0].s[0]) : square_root(c, dot_of(c, a[0].s, a[0].s, rows)));
    case B_DOT:
        if (!SAMEV(1)) return none;
        return single(c, FLOAT1, dot_of(c, a[0].s, a[1].s, rows));
    case B_NORMALIZE: {
        if (rows == 1) return single(c, FLOAT1, op1(c, O_SIGN, a[0].s[0]));
        int by = op1(c, O_RSQ, dot_of(c, a[0].s, a[0].s, rows));
        ALLV r.s[i] = op2(c, O_MUL, a[0].s[i], by);
        return r;
    }
    case B_CROSS:
        if (rows != 3 || !SAMEV(1)) return none;
        ALLV r.s[i] = op2(c, O_SUB, op2(c, O_MUL, a[0].s[(i + 1) % 3], a[1].s[(i + 2) % 3]), op2(c, O_MUL, a[0].s[(i + 2) % 3], a[1].s[(i + 1) % 3]));
        return r;
    case B_FACE: {
        if (!SAMEV(1) || !SAMEV(2)) return none;
        int b = op2(c, O_LT, dot_of(c, a[2].s, a[1].s, rows), k0);
        ALLV r.s[i] = op3(c, O_SEL, b, a[0].s[i], op1(c, O_NEG, a[0].s[i]));
        return r;
    }
    case B_REFLECT: {
        if (!SAMEV(1)) return none;
        int d = op2(c, O_MUL, kf(c, -2), dot_of(c, a[1].s, a[0].s, rows));
        ALLV r.s[i] = op3(c, O_MAD, d, a[1].s[i], a[0].s[i]);
        return r;
    }
    case B_REFRACT: {
        if (!SAMEV(1) || !same(a[2].t, FLOAT1)) return none;
        int eta = a[2].s[0], d = dot_of(c, a[1].s, a[0].s, rows), k = op2(c, O_SUB, k1, op2(c, O_MUL, op2(c, O_MUL, eta, eta), op2(c, O_SUB, k1, op2(c, O_MUL, d, d))));
        int in = op2(c, O_LE, k0, k), f = op3(c, O_MAD, eta, d, square_root(c, op2(c, O_MAX, k, k0)));
        ALLV r.s[i] = op2(c, O_AND, in, op2(c, O_SUB, op2(c, O_MUL, eta, a[0].s[i]), op2(c, O_MUL, f, a[1].s[i])));
        return r;
    }
    case B_MATMUL:
        if (t.cols < 2 || a[1].t.cols != t.cols || a[1].t.rows != t.rows) return none;
        r.t.row_major = 0;
        for (int i = 0; i < t.cols * t.rows; i++) r.s[i] = op2(c, O_MUL, a[0].s[i], a[1].s[i]);
        return r;
    case B_OUTER:
        if (t.cols > 1 || a[1].t.cols > 1 || t.rows < 2 || a[1].t.rows < 2) return none;
        r = val(c, (GlslType){G_FLOAT, a[1].t.rows, t.rows, 0, 0, 0});
        for (int x = 0; x < a[1].t.rows; x++) for (int y = 0; y < t.rows; y++) r.s[x * t.rows + y] = op2(c, O_MUL, a[0].s[y], a[1].s[x]);
        return r;
    case B_TRANSPOSE:
        if (t.cols < 2) return none;
        r = val(c, (GlslType){G_FLOAT, t.rows, t.cols, 0, 0, 0});
        for (int x = 0; x < t.cols; x++) for (int y = 0; y < t.rows; y++) r.s[y * t.cols + x] = a[0].s[x * t.rows + y];
        return r;
    case B_DET:
        if (t.cols < 2 || t.cols != t.rows) return none;
        return single(c, FLOAT1, det_of(c, a[0].s, t.cols));
    case B_INVERSE: {
        if (t.cols < 2 || t.cols != t.rows) return none;
        int m = t.cols, by = op2(c, O_DIV, k1, det_of(c, a[0].s, m));
        r.t.row_major = 0;
        for (int x = 0; x < m; x++)
            for (int y = 0; y < m; y++) {
                int e = op2(c, O_MUL, minor_of(c, a[0].s, m, x, y), by);
                r.s[y * m + x] = (x + y) & 1 ? op1(c, O_NEG, e) : e;
            }
        return r;
    }
    }
    if (n->n != 1) return none;
    ALLV {
        int x = a[0].s[i], e, f;
        switch (id) {
        case B_RADIANS: x = op2(c, O_MUL, x, kf(c, 0.017453292519943295f)); break;
        case B_DEGREES: x = op2(c, O_MUL, x, kf(c, 57.29577951308232f)); break;
        case B_TAN: x = op2(c, O_DIV, op1(c, O_SIN, x), op1(c, O_COS, x)); break;
        case B_EXP: x = op1(c, O_EXP2, op2(c, O_MUL, x, kf(c, 1.4426950408889634f))); break;
        case B_LOG: x = op2(c, O_MUL, op1(c, O_LOG2, x), ln2); break;
        case B_FWIDTH: x = op2(c, O_ADD, op1(c, O_ABS, op1(c, O_DDX, x)), op1(c, O_ABS, op1(c, O_DDY, x))); break;
        case B_SINH: case B_COSH: case B_TANH:
            f = op2(c, O_MUL, op2(c, O_MIN, op2(c, O_MAX, x, kf(c, id == B_TANH ? -20 : -200)), kf(c, id == B_TANH ? 20 : 200)), kf(c, 1.4426950408889634f));
            e = op1(c, O_EXP2, f), f = op1(c, O_EXP2, op1(c, O_NEG, f));
            if (id == B_COSH) x = op2(c, O_MUL, op2(c, O_ADD, e, f), half);
            else {
                /* near 0 the difference has no digits left: x + x^3 / 6, x - x^3 / 3 */
                int near = op3(c, O_MAD, op2(c, O_MUL, op2(c, O_MUL, x, x), x), kf(c, id == B_SINH ? 1 / 6.0f : -1 / 3.0f), x);
                int far = id == B_SINH ? op2(c, O_MUL, op2(c, O_SUB, e, f), half) : op2(c, O_DIV, op2(c, O_SUB, e, f), op2(c, O_ADD, e, f));
                x = op3(c, O_SEL, op2(c, O_LT, op1(c, O_ABS, x), kf(c, 0.05f)), near, far);
            }
            break;
        case B_ASINH:
            e = op1(c, O_ABS, x);
            e = op2(c, O_MUL, op1(c, O_LOG2, op2(c, O_ADD, e, square_root(c, op3(c, O_MAD, e, e, k1)))), ln2);
            x = op2(c, O_MUL, e, op1(c, O_SIGN, x));
            break;
        case B_ACOSH: x = op2(c, O_MUL, op1(c, O_LOG2, op2(c, O_ADD, x, square_root(c, op2(c, O_SUB, op2(c, O_MUL, x, x), k1)))), ln2); break;
        case B_ATANH: x = op2(c, O_MUL, op1(c, O_LOG2, op2(c, O_DIV, op2(c, O_ADD, k1, x), op2(c, O_SUB, k1, x))), op2(c, O_MUL, ln2, half)); break;
        default:
            if (id >= (int)sizeof(ONE) || !ONE[id]) return none;
            x = op1(c, ONE[id], x);
        }
        r.s[i] = x;
    }
    return r;
#undef SAMEV
#undef ONEV
#undef AT
#undef ALLV
}
