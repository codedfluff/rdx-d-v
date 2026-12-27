/* glsl_run.h - the instructions of compiled shaders and what does them; part
   of glsl.c. Registers hold GLSL_LANES numbers; `n` is how many fours of
   them are in use. */

typedef float V __attribute__((vector_size(16)));
typedef int VI __attribute__((vector_size(16)));
typedef unsigned VU __attribute__((vector_size(16)));

/* What an instruction reads (A, B, C: registers; D: its target, too) and
   whether it only works something out (P: it may be left out, moved ahead,
   or done while compiling). */
enum { R_A = 1, R_B = 2, R_C = 4, R_D = 8, W_D = 16, PURE = 32 };
#define P1 (R_A | W_D | PURE)
#define P2 (R_A | R_B | W_D | PURE)
#define P3 (R_A | R_B | R_C | W_D | PURE)
#define GLSL_OPS(X) \
    X(END, 0) X(LABEL, 0) X(JUMP, 0) X(JUMPZ, R_A) X(DEAD, R_A) \
    X(MOV, R_A | W_D | PURE) X(MOVM, R_A | R_B | R_D | W_D) X(ANDN, R_A | R_D | W_D) X(ORD, R_A | R_D | W_D) \
    X(LOADD, R_A | R_B | W_D | PURE) X(STORED, R_A | R_B | R_C | R_D | W_D) X(UNI, W_D | PURE) X(UNID, R_A | W_D | PURE) X(TEX, R_A | W_D) \
    X(ADD, P2) X(SUB, P2) X(MUL, P2) X(DIV, P2) X(MAD, P3) X(NEG, P1) X(ABS, P1) X(SIGN, P1) X(FLOOR, P1) X(CEIL, P1) X(FRACT, P1) X(TRUNC, P1) X(ROUND, P1) \
    X(MIN, P2) X(MAX, P2) X(MOD, P2) X(SQRT, P1) X(RSQ, P1) X(SIN, P1) X(COS, P1) X(ASIN, P1) X(ACOS, P1) X(ATAN, P1) X(ATAN2, P2) X(EXP2, P1) X(LOG2, P1) X(POW, P2) \
    X(LT, P2) X(LE, P2) X(EQ, P2) X(NE, P2) X(SEL, P3) X(DDX, R_A | W_D | PURE) X(DDY, R_A | W_D | PURE) \
    X(IADD, P2) X(ISUB, P2) X(IMUL, P2) X(IDIV, P2) X(IMOD, P2) X(UDIV, P2) X(UMOD, P2) X(AND, P2) X(OR, P2) X(XOR, P2) X(NOT, P1) X(SHL, P2) X(SHR, P2) X(USHR, P2) \
    X(IEQ, P2) X(INE, P2) X(ILT, P2) X(ILE, P2) X(ULT, P2) X(ULE, P2) X(F2I, P1) X(F2U, P1) X(I2F, P1) X(U2F, P1) X(F2H, P1) X(H2F, P1)
enum {
#define X(n, f) O_##n,
    GLSL_OPS(X)
#undef X
    O_COUNT
};
static const unsigned char OP_FLAGS[] = {
#define X(n, f) f,
    GLSL_OPS(X)
#undef X
};

static inline V v1(float x) { return (V){x, x, x, x}; }
static inline V pick(VI m, V a, V b) { return (V)(((VI)a & m) | ((VI)b & ~m)); }
static inline V vabs(V x) { return (V)((VI)x & 0x7FFFFFFF); }
static inline V vsqrt(V x) { return __builtin_elementwise_sqrt(x); }
static inline VI vint(V x) { return __builtin_ia32_cvttps2dq(x); }
static inline V vfloat(VI x) { return __builtin_convertvector(x, V); }
static inline int any(VI m) { return __builtin_ia32_movmskps((V)m); }
static inline V vtrunc(V x) { return pick(vabs(x) < v1(8388608), (V)((VI)vfloat(vint(x)) | ((VI)x & (int)0x80000000)), x); }
static inline V vfloor(V x) { V t = vtrunc(x); return t - (V)((t > x) & (VI)v1(1)); }
static inline V vround(V x) { /* halves to the even one */
    V big = (V)((VI)v1(8388608) | ((VI)x & (int)0x80000000));
    return pick(vabs(x) < v1(8388608), (x + big) - big, x);
}

static inline V sine(V x, int cosine) {
    if (any(vabs(x) > v1(8000))) /* the turns taken off exactly */
        for (int i = 0; i < 4; i++) {
            double d = x[i], t = d * 0.15915494309189534;
            if (t > -4e18 && t < 4e18) x[i] = (float)(d - (double)(long long)t * 6.283185307179586);
        }
    V q = vround(x * v1(0.636619772f));
    VI k = vint(q) + cosine;
    x = ((x - q * v1(1.5703125f)) - q * v1(4.837512969970703125e-4f)) - q * v1(7.54978995489188216e-8f);
    V z = x * x;
    V s = ((v1(-1.9515295891e-4f) * z + v1(8.3321608736e-3f)) * z + v1(-1.6666654611e-1f)) * z * x + x;
    V c = ((v1(2.443315711809948e-5f) * z + v1(-1.388731625493765e-3f)) * z + v1(4.166664568298827e-2f)) * z * z - v1(0.5f) * z + v1(1);
    V r = pick((k & 1) != 0, c, s);
    return (V)((VI)r ^ ((k & 2) << 30));
}
static V exp2of(V x) {
    V y = pick(x > v1(-150), x, v1(-150));
    y = pick(y < v1(129), y, v1(129));
    V i = vround(y), f = y - i;
    V p = ((((((v1(1.52527338e-5f) * f + v1(1.54035304e-4f)) * f + v1(1.33335581e-3f)) * f + v1(9.61812911e-3f)) * f + v1(5.55041087e-2f)) * f + v1(0.240226507f)) * f + v1(0.693147181f)) * f + v1(1);
    VI e = vint(i), half = e >> 1;
    p = p * (V)((half + 127) << 23) * (V)((e - half + 127) << 23);
    return pick(x == x, p, x);
}
static V log2of(V x) {
    VI small = x < v1(1.17549435e-38f);
    V y = pick(small, x * v1(8388608), x);
    VI b = (VI)y, e = ((b - 0x3F3504F3) >> 23);
    V m = (V)(b - (e << 23)) - v1(1), z = m * m;
    V p = ((((((((v1(7.0376836292e-2f) * m - v1(1.1514610310e-1f)) * m + v1(1.1676998740e-1f)) * m - v1(1.2420140846e-1f)) * m + v1(1.4249322787e-1f)) * m - v1(1.6668057665e-1f)) * m + v1(2.0000714765e-1f)) * m - v1(2.4999993993e-1f)) * m + v1(3.3333331174e-1f)) * m * z - v1(0.5f) * z;
    V r = p * v1(0.44269504f) + m * v1(0.44269504f) + p + m + vfloat(e) - (V)(small & (VI)v1(23));
    r = pick(x > v1(0), r, pick(x == v1(0), v1(-__builtin_inff()), v1(__builtin_nanf(""))));
    return pick(x == v1(__builtin_inff()), x, r);
}
static V atanof(V x) {
    VI sign = (VI)x & (int)0x80000000;
    x = vabs(x);
    VI far = x > v1(2.414213562373095f), mid = ~far & (x > v1(0.4142135623730950f));
    V y = pick(far, v1(1.570796326794897f), pick(mid, v1(0.7853981633974483f), v1(0)));
    x = pick(far, v1(-1) / x, pick(mid, (x - v1(1)) / (x + v1(1)), x));
    V z = x * x;
    y += (((v1(8.05374449538e-2f) * z - v1(1.38776856032e-1f)) * z + v1(1.99777106478e-1f)) * z - v1(3.33329491539e-1f)) * z * x + x;
    return (V)((VI)y ^ sign);
}
static V asinof(V x) {
    VI sign = (VI)x & (int)0x80000000;
    V a = vabs(x);
    VI big = a > v1(0.5f);
    V z = pick(big, v1(0.5f) * (v1(1) - a), a * a), s = pick(big, vsqrt(z), a);
    V p = ((((v1(4.2163199048e-2f) * z + v1(2.4181311049e-2f)) * z + v1(4.5470025998e-2f)) * z + v1(7.4953002686e-2f)) * z + v1(1.6666752422e-1f)) * z * s + s;
    return (V)((VI)pick(big, v1(1.570796326794897f) - (p + p), p) ^ sign);
}
static inline V acosof(V x) {
    V near = asinof(vsqrt(pick(x < v1(1), v1(0.5f) * (v1(1) - vabs(x)), v1(0)))) * v1(2);
    return pick(vabs(x) > v1(0.5f), pick(x > v1(0), near, v1(3.14159265358979f) - near), v1(1.570796326794897f) - asinof(x));
}
static inline V atan2of(V y, V x) {
    VI flat = (y == v1(0)) & (x == v1(0));
    V r = atanof(y / x) + (V)((x < v1(0)) & ((VI)v1(3.14159265358979f) | ((VI)y & (int)0x80000000)));
    return pick(flat, v1(0), r);
}
static unsigned half_of(float x) {
    unsigned b;
    __builtin_memcpy(&b, &x, 4);
    unsigned s = b >> 16 & 0x8000, a = b & 0x7FFFFFFF;
    if (a > 0x7F800000) return s | 0x7E00;
    if (a >= 0x47800000) return s | 0x7C00;
    if (a < 0x38800000) { /* small: a multiple of 2^-24 */
        float f;
        __builtin_memcpy(&f, &a, 4);
        f = f * 16777216.0f;
        unsigned n = (unsigned)f;
        float rest = f - (float)n;
        return s | (n + (rest > 0.5f || (rest == 0.5f && (n & 1))));
    }
    unsigned h = (a - 0x38000000) >> 13, rest = a & 0x1FFF;
    return s | (h + (rest > 0x1000 || (rest == 0x1000 && (h & 1))));
}
static float of_half(unsigned h) {
    unsigned e = h >> 10 & 31, m = h & 1023, b;
    float f;
    if (!e) f = (float)m / 16777216.0f;
    else {
        b = e == 31 ? 0x7F800000 | m << 13 : (e + 112) << 23 | m << 13;
        __builtin_memcpy(&f, &b, 4);
    }
    return h & 0x8000 ? -f : f;
}

#ifndef GLSL_VECTORS_ONLY /* (the renderer uses only the above) */
/* Runs `ins` up to END. */
static void run(const GlslIns *ins, V *r, GlslRun *env, int n, int vertex) {
    static const void *const WHERE[] = {
#define X(o, f) &&L_##o,
        GLSL_OPS(X)
#undef X
    };
    const GlslIns *p = ins;
#define GO goto *WHERE[p->op]
#define NEXT do { p++; GO; } while (0)
#define D(i) r[p->d + i]
#define A(i) r[p->a + i]
#define B(i) r[p->b + i]
#define C(i) r[p->c + i]
#define F(o, e) L_##o: for (int i = 0; i < n; i++) { V x = A(i); D(i) = (V)(e); } NEXT;
#define F2(o, e) L_##o: for (int i = 0; i < n; i++) { V x = A(i), y = B(i); D(i) = (V)(e); } NEXT;
#define I2(o, e) L_##o: for (int i = 0; i < n; i++) { VI x = (VI)A(i), y = (VI)B(i); D(i) = (V)(e); } NEXT;
    GO;
L_LABEL: NEXT;
L_JUMP:
    if (--env->fuel < 0) return;
    p = ins + p->c;
    GO;
L_JUMPZ: {
    VI m = (VI)A(0);
    for (int i = 1; i < n; i++) m |= (VI)A(i);
    if (any(m)) NEXT;
    p = ins + p->c;
    GO;
}
L_DEAD: {
    VI m = (VI)A(0);
    for (int i = 1; i < n; i++) m &= (VI)A(i);
    if (any(m) == 15) return;
    NEXT;
}
    F(MOV, x)
L_MOVM: for (int i = 0; i < n; i++) D(i) = pick((VI)B(i), A(i), D(i));
    NEXT;
L_ANDN: for (int i = 0; i < n; i++) D(i) = (V)((VI)D(i) & ~(VI)A(i));
    NEXT;
L_ORD: for (int i = 0; i < n; i++) D(i) = (V)((VI)D(i) | (VI)A(i));
    NEXT;
L_LOADD: { /* from the register so many after a */
    const VI *at = (const VI *)&B(0);
    const float *from = (const float *)&A(0);
    float *to = (float *)&D(0);
    for (int i = 0; i < n * 4; i++) to[i] = from[((const int *)at)[i] * GLSL_LANES + i];
    NEXT;
}
L_STORED: {
    const int *at = (const int *)&B(0), *mask = (const int *)&C(0);
    const float *from = (const float *)&A(0);
    float *to = (float *)&D(0);
    for (int i = 0; i < n * 4; i++) if (mask[i]) to[at[i] * GLSL_LANES + i] = from[i];
    NEXT;
}
L_UNI: {
    const unsigned *from = p->x ? env->blocks[p->x - 1] : env->uniforms;
    unsigned v = !p->x || (from && (unsigned)p->a < env->blocks_words[p->x - 1]) ? from[p->a] : 0;
    VU all = {v, v, v, v};
    for (int i = 0; i < n; i++) D(i) = (V)all;
    NEXT;
}
L_UNID: {
    const unsigned *from = p->x ? env->blocks[p->x - 1] : env->uniforms;
    unsigned most = p->x ? env->blocks_words[p->x - 1] : 0x7FFFFFFF;
    const unsigned *at = (const unsigned *)&A(0);
    unsigned *to = (unsigned *)&D(0);
    for (int i = 0; i < n * 4; i++) {
        unsigned k = at[i] + (unsigned)p->b;
        to[i] = from && k < most ? from[k] : 0;
    }
    NEXT;
}
L_TEX: { /* c: kind, type, offsets; b: the word that says which unit; x: moved by so many */
    GlslTexture t = {0};
    const float *a = (const float *)&A(0);
    t.kind = p->c & 7, t.type = p->c >> 3 & 31, t.groups = n;
    if (vertex && t.kind == 0) t.kind = 5;
    for (int i = 0; i < 3; i++) t.offset[i] = (p->c >> (8 + 5 * i) & 31) - 16, t.dx[i] = a + (5 + i) * GLSL_LANES, t.dy[i] = a + (8 + i) * GLSL_LANES;
    for (int i = 0; i < 4; i++) t.at[i] = a + i * GLSL_LANES, t.out[i] = (float *)&D(i * (GLSL_LANES / 4));
    t.lod = a + 4 * GLSL_LANES;
    if (!p->x) t.unit = (int)env->uniforms[p->b], env->texture(env, &t);
    else { /* the lanes may want different ones */
        const int *move = (const int *)(r + p->x * (GLSL_LANES / 4));
        unsigned done[GLSL_LANES] = {0};
        float keep[4][GLSL_LANES];
        for (int i = 0; i < n * 4; i++) {
            if (done[i]) continue;
            t.unit = (int)env->uniforms[p->b + move[i]];
            for (int k = 0; k < 4; k++) t.out[k] = keep[k];
            env->texture(env, &t);
            for (int j = i; j < n * 4; j++) if (move[j] == move[i]) for (int k = done[j] = 1, q = 0; q < 4; q++) (void)k, ((float *)&D(q * (GLSL_LANES / 4)))[j] = keep[q][j];
        }
    }
    NEXT;
}
    F2(ADD, x + y) F2(SUB, x - y) F2(MUL, x * y) F2(DIV, x / y)
L_MAD: for (int i = 0; i < n; i++) D(i) = A(i) * B(i) + C(i);
    NEXT;
    F(NEG, (VI)x ^ (int)0x80000000) F(ABS, vabs(x)) F(SIGN, ((x > v1(0)) & (VI)v1(1)) | ((x < v1(0)) & (VI)v1(-1))) F(FLOOR, vfloor(x)) F(CEIL, -vfloor(-x)) F(FRACT, x - vfloor(x)) F(TRUNC, vtrunc(x)) F(ROUND, vround(x))
    F2(MIN, pick(y < x, y, x)) F2(MAX, pick(x < y, y, x)) F2(MOD, x - y * vfloor(x / y))
    F(SQRT, vsqrt(x)) F(RSQ, v1(1) / vsqrt(x)) F(SIN, sine(x, 0)) F(COS, sine(x, 1)) F(ASIN, asinof(x)) F(ACOS, acosof(x)) F(ATAN, atanof(x)) F2(ATAN2, atan2of(x, y))
    F(EXP2, exp2of(x)) F(LOG2, log2of(x)) F2(POW, pick(y == v1(0), v1(1), exp2of(y * log2of(x))))
    F2(LT, x < y) F2(LE, x <= y) F2(EQ, x == y) F2(NE, x != y)
L_SEL: for (int i = 0; i < n; i++) D(i) = pick((VI)A(i), B(i), C(i));
    NEXT;
    F(DDX, __builtin_shufflevector(x, x, 1, 1, 3, 3) - __builtin_shufflevector(x, x, 0, 0, 2, 2))
    F(DDY, __builtin_shufflevector(x, x, 2, 3, 2, 3) - __builtin_shufflevector(x, x, 0, 1, 0, 1))
    I2(IADD, (VU)x + (VU)y) I2(ISUB, (VU)x - (VU)y) I2(IMUL, (VU)x * (VU)y) I2(AND, x & y) I2(OR, x | y) I2(XOR, x ^ y)
    I2(IEQ, x == y) I2(INE, x != y) I2(ILT, x < y) I2(ILE, x <= y) I2(ULT, (VU)x < (VU)y) I2(ULE, (VU)x <= (VU)y)
L_NOT: for (int i = 0; i < n; i++) D(i) = (V) ~(VI)A(i);
    NEXT;
#define EACH(o, T, e) L_##o: { const T *xs = (const T *)&A(0), *ys = (const T *)&B(0); T *to = (T *)&D(0); for (int i = 0; i < n * 4; i++) { T x = xs[i], y = ys[i]; to[i] = (T)(e); } NEXT; }
    EACH(IDIV, int, y == 0 ? 0 : y == -1 ? (int)(0u - (unsigned)x) : x / y) EACH(IMOD, int, y == 0 || y == -1 ? 0 : x % y)
    EACH(UDIV, unsigned, y ? x / y : 0) EACH(UMOD, unsigned, y ? x % y : 0)
    EACH(SHL, unsigned, x << (y & 31)) EACH(SHR, int, x >> (y & 31)) EACH(USHR, unsigned, x >> (y & 31))
    F(F2I, vint(x))
L_F2U: { const float *xs = (const float *)&A(0); unsigned *to = (unsigned *)&D(0); for (int i = 0; i < n * 4; i++) to[i] = (unsigned)(long long)xs[i]; NEXT; }
L_I2F: for (int i = 0; i < n; i++) D(i) = vfloat((VI)A(i));
    NEXT;
L_U2F: { const unsigned *xs = (const unsigned *)&A(0); float *to = (float *)&D(0); for (int i = 0; i < n * 4; i++) to[i] = (float)xs[i]; NEXT; }
L_F2H: { const float *xs = (const float *)&A(0); unsigned *to = (unsigned *)&D(0); for (int i = 0; i < n * 4; i++) to[i] = half_of(xs[i]); NEXT; }
L_H2F: { const unsigned *xs = (const unsigned *)&A(0); float *to = (float *)&D(0); for (int i = 0; i < n * 4; i++) to[i] = of_half(xs[i]); NEXT; }
L_END:
    return;
#undef GO
#undef NEXT
#undef A
#undef B
#undef C
#undef D
#undef F
#undef F2
#undef I2
#undef EACH
}
#endif
