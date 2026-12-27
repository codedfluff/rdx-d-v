/* webasm.c - see webasm.h.

   A function is checked as the standard says; the first time it is called
   it is made into instructions of this file's own kind. WebAssembly works
   with a stack; how high it is is known at every place, so each entry has a
   fixed cell in the function's frame, after its parameters and locals. The
   instructions here name the cells they read and write, and values that are
   only a local or a constant are not moved about at all:
       local.get 0, i32.const 1, i32.add, local.set 0
   is one instruction, "cell 0 = cell 0 + 1". */
#include "webasm.h"
#include "libc/math.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned u32;
typedef int i32;

typedef struct {
    u16 op, a, b, c;         /* mostly: a = b op c */
    union {
        u64 u;
        i64 i;
        struct { i32 to; u32 x; }; /* to: how many instructions on */
    };
} Ins;

typedef struct { Ins *ins; int n, frame, locals, params, results; } Code;

typedef struct { const u8 *at, *end; const WasmType *type; Code *code; } FuncDef;
typedef struct { int mode; /* 0 active, 1 passive, 2 declared */ int table, type; const u8 *offset, *offset_end; int n; const u8 **init; /* const expressions */ int *funcs; } Elem;
typedef struct { int mode; const u8 *offset, *offset_end; const u8 *bytes; u32 len; } Data;
typedef struct { int type, mutable; const u8 *init, *init_end; } GlobalDef;
typedef struct { const char *name; const u8 *data; size_t len; } Custom;

struct WasmModule {
    u8 *bytes;
    size_t len;
    const WasmType **types;
    WasmImport *imports;
    WasmExport *exports;
    const WasmType **funcs;  /* all of them, the imported ones first */
    FuncDef *defs;
    WasmLimits *table_limits;
    int *table_types;
    GlobalDef *globals;
    WasmLimits memory;
    Elem *elems;
    Data *datas;
    Custom *customs;
    u8 *declared;            /* functions ref.func may name */
    int types_n, imports_n, exports_n, funcs_n, tables_n, globals_n, memories_n, elems_n, datas_n, customs_n;
    int import_funcs, import_tables, import_globals, import_memories, start, data_count;
    char **names;
    int names_n;
};

int (*wasm_stop)(void);
void (*wasm_memory_moved)(WasmMemory *m);

/* ---------------------------------------------------------------- types */

static WasmType *all_types;
const WasmType *wasm_type(const u8 *params, int np, const u8 *results, int nr) {
    for (WasmType *t = all_types; t; t = t->next)
        if (t->params == np && t->results == nr && !memcmp(t->types, params, (size_t)np) && !memcmp(t->types + np, results, (size_t)nr)) return t;
    WasmType *t = malloc(sizeof(WasmType) + (size_t)(np + nr) + 1);
    if (!t) return NULL;
    *t = (WasmType){np, nr, (u8 *)(t + 1), all_types};
    memcpy(t->types, params, (size_t)np);
    memcpy(t->types + np, results, (size_t)nr);
    return all_types = t;
}

/* ---------------------------------------------------------------- reading */

typedef struct { const u8 *p, *end, *start; char *error; int bad; } Reader;

static void fail(Reader *r, const char *why) {
    if (r->bad) return;
    r->bad = 1;
    snprintf(r->error, 160, "%s @+%d", why, (int)(r->p - r->start));
    r->p = r->end;
}
static u8 get8(Reader *r) {
    if (r->p >= r->end) return fail(r, "the module ends too early"), 0;
    return *r->p++;
}
static u64 leb(Reader *r, int bits, int sign) {
    u64 v = 0;
    for (int shift = 0;; shift += 7) {
        u8 b = get8(r);
        if (r->bad) return 0;
        int left = bits - shift;
        if (left < 7) { /* the last byte: what does not fit must be 0 (or the sign) */
            int rest = b & 0x7F, top = rest >> (left - (sign ? 1 : 0)), all = 0x7F >> (left - (sign ? 1 : 0));
            if (b & 0x80 || (top != 0 && !(sign && top == all))) return fail(r, b & 0x80 ? "a number is too long" : "a number is too large"), 0;
        }
        v |= (u64)(b & 0x7F) << shift;
        if (!(b & 0x80)) {
            if (sign && shift + 7 < 64 && b & 0x40) v |= ~(u64)0 << (shift + 7);
            return v;
        }
    }
}
static u32 get_u32(Reader *r) { return (u32)leb(r, 32, 0); }
static i32 get_i32(Reader *r) { return (i32)leb(r, 32, 1); }
static i64 get_i64(Reader *r) { return (i64)leb(r, 64, 1); }
static const u8 *get_bytes(Reader *r, size_t n) {
    if ((size_t)(r->end - r->p) < n) return fail(r, "the module ends too early"), r->p;
    r->p += n;
    return r->p - n;
}
static int get_count(Reader *r, int most) { /* how many follow (each takes a byte at least) */
    u32 n = get_u32(r);
    if (!r->bad && (n > (u32)most || n > (size_t)(r->end - r->p))) return fail(r, "too many of something"), 0;
    return (int)n;
}
static int utf8_ok(const u8 *s, size_t n) {
    for (size_t i = 0; i < n;) {
        u32 c = s[i++], k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 9, least = k == 1 ? 0x80 : k == 2 ? 0x800 : 0x10000;
        if (k == 9 || i + k > n) return 0;
        if (!k) continue;
        c &= 0x3Fu >> k;
        for (u32 j = 0; j < k; j++, i++) {
            if ((s[i] & 0xC0) != 0x80) return 0;
            c = c << 6 | (s[i] & 0x3F);
        }
        if (c < least || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return 0;
    }
    return 1;
}
static const char *get_name(Reader *r, WasmModule *m) {
    u32 n = get_u32(r);
    const u8 *s = get_bytes(r, n);
    if (r->bad) return "";
    if (!utf8_ok(s, n)) return fail(r, "a name is not UTF-8"), "";
    char *t = malloc((size_t)n + 1);
    char **more = (m->names_n & 63) ? m->names : realloc(m->names, sizeof(char *) * (size_t)(m->names_n + 64));
    if (more) m->names = more;
    if (!t || !more) return free(t), fail(r, "out of memory"), "";
    memcpy(t, s, n);
    t[n] = 0;
    return m->names[m->names_n++] = t;
}
static int is_ref(int t) { return t == WASM_FUNCREF || t == WASM_EXTERNREF; }
static int is_type(int t) { return (t >= WASM_F64 && t <= WASM_I32) || is_ref(t); }
static int get_type(Reader *r) {
    int t = get8(r);
    if (!r->bad && !is_type(t)) fail(r, t == 0x7B ? "vectors (SIMD) are not supported" : "an unknown type");
    return t;
}
static int get_ref(Reader *r) {
    int t = get8(r);
    if (!r->bad && !is_ref(t)) fail(r, "not a type of references");
    return t;
}
static WasmLimits get_limits(Reader *r, u32 most) {
    WasmLimits l = {0, 0, 0};
    int flags = get8(r);
    if (flags > 1) return fail(r, flags < 8 ? "shared or 64-bit memory is not supported" : "wrong limits"), l;
    l.min = get_u32(r);
    if ((l.has_max = flags & 1)) l.max = get_u32(r);
    if (!r->bad && l.has_max && l.max < l.min) fail(r, "the largest size is below the smallest");
    if (!r->bad && (l.min > most || (l.has_max && l.max > most))) fail(r, most == 65536 ? "memory size must be at most 65536 pages (4GiB)" : "a table is too large");
    return l;
}
#define NEW(r, p, n) (((p) = calloc((size_t)(n) + 1, sizeof(*(p)))) ? 1 : (fail(r, "out of memory"), 0))

/* ---------------------------------------------------------------- instructions */

/* The first operand is x, the second y. */
#define INT_BINARY(X, T, S, B) \
    X(T##_add, x + y) X(T##_sub, x - y) X(T##_mul, x * y) X(T##_and, x & y) X(T##_or, x | y) X(T##_xor, x ^ y) \
    X(T##_shl, x << (y & (B - 1))) X(T##_shr_s, (S)x >> (y & (B - 1))) X(T##_shr_u, x >> (y & (B - 1))) \
    X(T##_rotl, x << (y & (B - 1)) | x >> (-y & (B - 1))) X(T##_rotr, x >> (y & (B - 1)) | x << (-y & (B - 1)))
/* (each beside its opposite) */
#define INT_COMPARE(X, T, S) \
    X(T##_eq, x == y) X(T##_ne, x != y) X(T##_lt_s, (S)x < (S)y) X(T##_ge_s, (S)x >= (S)y) X(T##_lt_u, x < y) X(T##_ge_u, x >= y) \
    X(T##_gt_s, (S)x > (S)y) X(T##_le_s, (S)x <= (S)y) X(T##_gt_u, x > y) X(T##_le_u, x <= y)
#define FLOAT_COMPARE(X, T) X(T##_eq, x == y) X(T##_ne, x != y) X(T##_lt, x < y) X(T##_gt, x > y) X(T##_le, x <= y) X(T##_ge, x >= y)
#define FLOAT_BINARY(X, T) X(T##_add, x + y) X(T##_sub, x - y) X(T##_mul, x * y) X(T##_div, x / y) X(T##_min, min_##T(x, y)) X(T##_max, max_##T(x, y)) X(T##_copysign, sign_##T(x, y))
#define DIVIDE(X) X(i32_div_s) X(i32_div_u) X(i32_rem_s) X(i32_rem_u) X(i64_div_s) X(i64_div_u) X(i64_rem_s) X(i64_rem_u)
/* name, what it reads, what it writes */
#define UNARY(X) \
    X(i32_clz, U32, U32, x ? (u32)__builtin_clz(x) : 32) X(i32_ctz, U32, U32, x ? (u32)__builtin_ctz(x) : 32) X(i32_popcnt, U32, U32, (u32)__builtin_popcount(x)) \
    X(i64_clz, U64, U64, x ? (u64)__builtin_clzll(x) : 64) X(i64_ctz, U64, U64, x ? (u64)__builtin_ctzll(x) : 64) X(i64_popcnt, U64, U64, (u64)__builtin_popcountll(x)) \
    X(i64_eqz, U64, U32, x == 0) X(i32_wrap, U64, U32, (u32)x) X(i64_extend_s, U32, U64, (u64)(i64)(i32)x) X(i64_extend_u, U32, U64, x) \
    X(i32_extend8, U32, U32, (u32)(i32)(signed char)x) X(i32_extend16, U32, U32, (u32)(i32)(short)x) \
    X(i64_extend8, U64, U64, (u64)(i64)(signed char)x) X(i64_extend16, U64, U64, (u64)(i64)(short)x) X(i64_extend32, U64, U64, (u64)(i64)(i32)x) \
    X(f32_abs, U32, U32, x & 0x7FFFFFFF) X(f32_neg, U32, U32, x ^ 0x80000000u) X(f64_abs, U64, U64, x & ~(1ull << 63)) X(f64_neg, U64, U64, x ^ 1ull << 63) \
    X(f32_ceil, F32, F32, (float)up(x)) X(f32_floor, F32, F32, (float)down(x)) X(f32_trunc, F32, F32, (float)cut(x)) X(f32_nearest, F32, F32, (float)near_even(x)) X(f32_sqrt, F32, F32, root_f32(x)) \
    X(f64_ceil, F64, F64, up(x)) X(f64_floor, F64, F64, down(x)) X(f64_trunc, F64, F64, cut(x)) X(f64_nearest, F64, F64, near_even(x)) X(f64_sqrt, F64, F64, root_f64(x)) \
    X(f32_from_i32_s, U32, F32, (float)(i32)x) X(f32_from_i32_u, U32, F32, (float)x) X(f32_from_i64_s, U64, F32, (float)(i64)x) X(f32_from_i64_u, U64, F32, (float)x) X(f32_demote, F64, F32, (float)x) \
    X(f64_from_i32_s, U32, F64, (double)(i32)x) X(f64_from_i32_u, U32, F64, (double)x) X(f64_from_i64_s, U64, F64, (double)(i64)x) X(f64_from_i64_u, U64, F64, (double)x) X(f64_promote, F32, F64, (double)x) \
    X(i32_sat_s, F64, U32, (u32)(i32)(x != x ? 0 : x <= -2147483648.0 ? -2147483647 - 1 : x >= 2147483647.0 ? 2147483647 : (i32)x)) \
    X(i32_sat_u, F64, U32, !(x > 0) ? 0u : x >= 4294967295.0 ? 0xFFFFFFFFu : (u32)x) \
    X(i64_sat_s, F64, U64, (u64)(x != x ? 0 : x <= -9223372036854775808.0 ? (i64)(1ull << 63) : x >= 9223372036854775808.0 ? 0x7FFFFFFFFFFFFFFFll : (i64)x)) \
    X(i64_sat_u, F64, U64, !(x > 0) ? 0ull : x >= 18446744073709551616.0 ? ~0ull : (u64)x)
/* (an f32 is made an f64 first: that is exact) */
#define TO_INT(X) X(i32_trunc_s, U32, (u32)(i32)x, x > -2147483649.0 && x < 2147483648.0) X(i32_trunc_u, U32, (u32)x, x > -1.0 && x < 4294967296.0) \
    X(i64_trunc_s, U64, (u64)(i64)x, x >= -9223372036854775808.0 && x < 9223372036854775808.0) X(i64_trunc_u, U64, (u64)x, x > -1.0 && x < 18446744073709551616.0)
#define LOAD(X) X(load32, u32, u32) X(load64, u64, u64) X(load8_s32, signed char, u32)(i32) X(load8_u, u8, u32) X(load16_s32, short, u32)(i32) X(load16_u, u16, u32) \
    X(load8_s64, signed char, u64)(i64) X(load16_s64, short, u64)(i64) X(load32_s64, i32, u64)(i64)
#define STORE(X) X(store8, u8) X(store16, u16) X(store32, u32) X(store64, u64)
#define OTHER(X) X(end) X(copy) X(copies) X(constant) X(jump) X(table_jump) X(select) X(ret) X(rets) X(call) X(call_indirect) X(get_global) X(set_global) X(trap) \
    X(memory_size) X(memory_grow) X(memory_fill) X(memory_copy) X(memory_init) X(data_drop) X(table_get) X(table_set) X(table_size) X(table_grow) X(table_fill) X(table_copy) X(table_init) X(elem_drop) X(ref_func)

#undef LOAD /* (written out: the sign goes in between) */
#define LOAD(X) X(load32, u32, (u32)) X(load64, u64, (u64)) X(load8_s32, signed char, (u32)(i32)) X(load8_u, u8, (u32)) X(load16_s32, short, (u32)(i32)) X(load16_u, u16, (u32)) \
    X(load8_s64, signed char, (u64)(i64)) X(load16_s64, short, (u64)(i64)) X(load32_s64, i32, (u64)(i64))

enum {
#define X(n, e) O_##n, O_##n##_k,         /* _k: the second operand is a constant */
    INT_BINARY(X, i32, i32, 32) INT_BINARY(X, i64, i64, 64)
#undef X
#define X(n, e) O_##n, O_##n##_k, O_if_##n, O_if_##n##_k, /* if_: jump if it is so */
    INT_COMPARE(X, i32, i32) INT_COMPARE(X, i64, i64)
#undef X
#define X(n, e) O_##n,
    FLOAT_COMPARE(X, f32) FLOAT_COMPARE(X, f64) FLOAT_BINARY(X, f32) FLOAT_BINARY(X, f64)
#undef X
#define X(n) O_##n,
    DIVIDE(X) OTHER(X)
#undef X
#define X(n, f, t, e) O_##n,
    UNARY(X) TO_INT(X)
#undef X
#define X(n, t, s) O_##n,
    LOAD(X)
#undef X
#define X(n, t) O_##n,
    STORE(X)
#undef X
    O_COUNT
};
#define FIRST_COMPARE O_i32_eq
#define LAST_COMPARE O_if_i64_le_u_k

/* WebAssembly's instructions from 0x45 to 0xC4: operands, result, ours.
   (F: an f32 that is read as an f64) */
#define I WASM_I32
#define L WASM_I64
#define F WASM_F32
#define D WASM_F64
static const struct { u8 one, two, result; u16 op; u8 widen; } SIMPLE[] = {
    {I, 0, I, O_i32_eq_k, 0}, /* eqz: "== 0" */
#define C(n) {I, I, I, O_i32_##n, 0},
    C(eq) C(ne) C(lt_s) C(lt_u) C(gt_s) C(gt_u) C(le_s) C(le_u) C(ge_s) C(ge_u)
#undef C
    {L, 0, I, O_i64_eqz, 0},
#define C(n) {L, L, I, O_i64_##n, 0},
    C(eq) C(ne) C(lt_s) C(lt_u) C(gt_s) C(gt_u) C(le_s) C(le_u) C(ge_s) C(ge_u)
#undef C
#define C(n) {F, F, I, O_f32_##n, 0},
    C(eq) C(ne) C(lt) C(gt) C(le) C(ge)
#undef C
#define C(n) {D, D, I, O_f64_##n, 0},
    C(eq) C(ne) C(lt) C(gt) C(le) C(ge)
#undef C
#define C(n) {I, 0, I, O_i32_##n, 0},
    C(clz) C(ctz) C(popcnt)
#undef C
#define C(n) {I, I, I, O_i32_##n, 0},
    C(add) C(sub) C(mul) C(div_s) C(div_u) C(rem_s) C(rem_u) C(and) C(or) C(xor) C(shl) C(shr_s) C(shr_u) C(rotl) C(rotr)
#undef C
#define C(n) {L, 0, L, O_i64_##n, 0},
    C(clz) C(ctz) C(popcnt)
#undef C
#define C(n) {L, L, L, O_i64_##n, 0},
    C(add) C(sub) C(mul) C(div_s) C(div_u) C(rem_s) C(rem_u) C(and) C(or) C(xor) C(shl) C(shr_s) C(shr_u) C(rotl) C(rotr)
#undef C
#define C(n) {F, 0, F, O_f32_##n, 0},
    C(abs) C(neg) C(ceil) C(floor) C(trunc) C(nearest) C(sqrt)
#undef C
#define C(n) {F, F, F, O_f32_##n, 0},
    C(add) C(sub) C(mul) C(div) C(min) C(max) C(copysign)
#undef C
#define C(n) {D, 0, D, O_f64_##n, 0},
    C(abs) C(neg) C(ceil) C(floor) C(trunc) C(nearest) C(sqrt)
#undef C
#define C(n) {D, D, D, O_f64_##n, 0},
    C(add) C(sub) C(mul) C(div) C(min) C(max) C(copysign)
#undef C
    {L, 0, I, O_i32_wrap, 0}, {F, 0, I, O_i32_trunc_s, 1}, {F, 0, I, O_i32_trunc_u, 1}, {D, 0, I, O_i32_trunc_s, 0}, {D, 0, I, O_i32_trunc_u, 0},
    {I, 0, L, O_i64_extend_s, 0}, {I, 0, L, O_i64_extend_u, 0}, {F, 0, L, O_i64_trunc_s, 1}, {F, 0, L, O_i64_trunc_u, 1}, {D, 0, L, O_i64_trunc_s, 0}, {D, 0, L, O_i64_trunc_u, 0},
    {I, 0, F, O_f32_from_i32_s, 0}, {I, 0, F, O_f32_from_i32_u, 0}, {L, 0, F, O_f32_from_i64_s, 0}, {L, 0, F, O_f32_from_i64_u, 0}, {D, 0, F, O_f32_demote, 0},
    {I, 0, D, O_f64_from_i32_s, 0}, {I, 0, D, O_f64_from_i32_u, 0}, {L, 0, D, O_f64_from_i64_s, 0}, {L, 0, D, O_f64_from_i64_u, 0}, {F, 0, D, O_f64_promote, 0},
    {F, 0, I, O_copy, 0}, {D, 0, L, O_copy, 0}, {I, 0, F, O_copy, 0}, {L, 0, D, O_copy, 0}, /* (the same bits) */
    {I, 0, I, O_i32_extend8, 0}, {I, 0, I, O_i32_extend16, 0}, {L, 0, L, O_i64_extend8, 0}, {L, 0, L, O_i64_extend16, 0}, {L, 0, L, O_i64_extend32, 0},
};
/* 0x28 to 0x3E: type, ours, the largest alignment */
static const struct { u8 type; u16 op; u8 align; } MEMORY[] = {
    {I, O_load32, 2}, {L, O_load64, 3}, {F, O_load32, 2}, {D, O_load64, 3}, {I, O_load8_s32, 0}, {I, O_load8_u, 0}, {I, O_load16_s32, 1}, {I, O_load16_u, 1},
    {L, O_load8_s64, 0}, {L, O_load8_u, 0}, {L, O_load16_s64, 1}, {L, O_load16_u, 1}, {L, O_load32_s64, 2}, {L, O_load32, 2},
    {I, O_store32, 2}, {L, O_store64, 3}, {F, O_store32, 2}, {D, O_store64, 3}, {I, O_store8, 0}, {I, O_store16, 1}, {L, O_store8, 0}, {L, O_store16, 1}, {L, O_store32, 2}};
#undef I
#undef L
#undef F
#undef D

/* ---------------------------------------------------------------- checking and translating */

enum { V_HOME, V_LOCAL, V_CONST }; /* where an entry of the stack is: in its own cell, still in a local, nowhere (a constant) */
typedef struct { u8 type, where; int local; u64 value; } Entry;
#define ANY_TYPE 0 /* (after an unconditional jump: whatever is wanted) */

enum { K_FUNC, K_BLOCK, K_LOOP, K_IF, K_ELSE };
typedef struct {
    int kind, height, unreachable, was_dead;
    const u8 *in, *out;      /* types */
    int nin, nout;
    int start;               /* a loop's first instruction */
    int jumps;               /* those to its end, one after the other (-1: none) */
    int other;               /* an if's jump to its else */
} Control;

typedef struct {
    Reader *r;
    const WasmModule *m;
    int make;                /* make code, too */
    int dead;                /* this place is never reached: no code */
    u8 *locals;
    int nlocals;
    Entry *stack;
    int n, room, most;
    Control *control;
    int depth, control_room;
    Ins *ins;
    int ni, ins_room;
    int made;                /* the last instruction, if what it makes is on top of the stack (-1: no) */
    u8 one_type[1];
} Maker;

static Ins *put(Maker *k, int op, int a, int b, int c) {
    static Ins nowhere;
    k->made = -1;
    if (!k->make || k->dead) return &nowhere;
    if (k->ni == k->ins_room) {
        int room = k->ins_room ? k->ins_room * 2 : 64;
        Ins *more = realloc(k->ins, sizeof(Ins) * (size_t)room);
        if (!more) return fail(k->r, "out of memory"), &nowhere;
        k->ins = more;
        k->ins_room = room;
    }
    Ins *i = &k->ins[k->ni++];
    *i = (Ins){(u16)op, (u16)a, (u16)b, (u16)c, {0}};
    return i;
}

static void push_entry(Maker *k, Entry e) {
    if (k->n == k->room) {
        int room = k->room ? k->room * 2 : 64;
        Entry *more = room > 1 << 17 ? NULL : realloc(k->stack, sizeof(Entry) * (size_t)room);
        if (!more) return fail(k->r, "a function needs too much stack");
        k->stack = more;
        k->room = room;
    }
    k->stack[k->n++] = e;
    if (k->n > k->most) k->most = k->n;
}
static void push(Maker *k, int type) { push_entry(k, (Entry){(u8)type, V_HOME, 0, 0}); }
/* The result of the instruction put last: a cell of its own. */
static void push_made(Maker *k, int type) {
    push(k, type);
    if (k->make && !k->dead) k->made = k->ni - 1;
}
static int home(const Maker *k, int i) { return k->nlocals + i; }

static Entry pop(Maker *k, int type) {
    Control *c = &k->control[k->depth - 1];
    Entry none = {ANY_TYPE, V_HOME, 0, 0};
    if (k->n == c->height) {
        if (!c->unreachable) fail(k->r, "not enough arguments on the stack");
        return none;
    }
    Entry e = k->stack[--k->n];
    if (type && e.type && e.type != type) fail(k->r, "type mismatch");
    return e;
}
/* The cell entry i can be read from now. */
static int cell_of(Maker *k, const Entry *e, int i) {
    if (e->where == V_LOCAL) return e->local;
    if (e->where == V_CONST) put(k, O_constant, home(k, i), 0, 0)->u = e->value;
    return home(k, i);
}
/* Pops it and says where it is. */
static int pop_cell(Maker *k, int type) {
    Entry e = pop(k, type);
    return cell_of(k, &e, k->n);
}
static void settle(Maker *k, int from) { /* entries from there on into their own cells */
    for (int i = from < 0 ? 0 : from; i < k->n; i++) {
        Entry *e = &k->stack[i];
        if (e->where == V_LOCAL) put(k, O_copy, home(k, i), e->local, 0);
        else if (e->where == V_CONST) put(k, O_constant, home(k, i), 0, 0)->u = e->value;
        e->where = V_HOME;
    }
}
static void local_changes(Maker *k, int x) { /* who still reads it must do so now */
    for (int i = 0; i < k->n; i++) {
        Entry *e = &k->stack[i];
        if (e->where != V_LOCAL || e->local != x) continue;
        put(k, O_copy, home(k, i), x, 0);
        e->where = V_HOME;
    }
}

static void push_types(Maker *k, const u8 *t, int n) { for (int i = 0; i < n; i++) push(k, t[i]); }
/* They must be there; they stay. */
static void need_types_(Maker *k, const u8 *t, int n, int fix) {
    Control *c = &k->control[k->depth - 1];
    int have = k->n - c->height;
    for (int i = n - 1, at = k->n - 1; i >= 0; i--, at--) {
        if (at < c->height) {
            if (!c->unreachable) fail(k->r, "not enough arguments on the stack");
            if (k->r->bad) return;
            break;
        }
        if (k->stack[at].type && k->stack[at].type != t[i]) return fail(k->r, "type mismatch");
        if (!k->stack[at].type && fix) k->stack[at].type = t[i];
    }
    if (have < n && !k->r->bad) { /* (unreachable: made up) */
        k->n = c->height;
        push_types(k, t, n);
    }
}

static void need_types(Maker *k, const u8 *t, int n) { need_types_(k, t, n, 1); }

static void enter(Maker *k, int kind, const u8 *in, int nin, const u8 *out, int nout) {
    if (k->depth == k->control_room) {
        int room = k->control_room ? k->control_room * 2 : 32;
        Control *more = room > 1 << 20 ? NULL : realloc(k->control, sizeof(Control) * (size_t)room);
        if (!more) return fail(k->r, "out of memory");
        k->control = more;
        k->control_room = room;
    }
    k->control[k->depth++] = (Control){kind, k->n - nin, 0, k->dead, in, out, nin, nout, k->ni, -1, -1};
}
static void stop_here(Maker *k) { /* what follows is not reached */
    Control *c = &k->control[k->depth - 1];
    k->n = c->height;
    c->unreachable = 1;
    k->dead = 1;
    k->made = -1;
}
static void land(Maker *k, int jump) { /* jumps in this chain lead here */
    while (k->make && jump >= 0) {
        int next = (int)k->ins[jump].to;
        k->ins[jump].to = k->ni - jump;
        jump = next;
    }
    k->made = -1;
}

static void put_return(Maker *k) {
    int n = k->control[0].nout, from = k->n - n;
    if (n == 1) put(k, O_ret, 0, cell_of(k, &k->stack[from], from), 0);
    else {
        settle(k, from);
        put(k, n ? O_rets : O_end, 0, home(k, from), n);
    }
}

static void aim(Maker *k, int at, Control *c) { /* instruction `at` jumps to c's label */
    if (!k->make || k->dead) return;
    if (c->kind == K_LOOP) k->ins[at].to = c->start - at;
    else k->ins[at].to = c->jumps, c->jumps = at;
}
static int label_values(const Control *c) { return c->kind == K_LOOP ? c->nin : c->nout; }
static const u8 *label_types(const Control *c) { return c->kind == K_LOOP ? c->in : c->out; }
static int in_place(const Maker *k, const Control *c) { /* are its values where the label wants them? */
    int n = label_values(c);
    if (c->kind == K_FUNC) return 0;
    for (int i = 0; i < n; i++) if (k->stack[k->n - n + i].where != V_HOME) return 0;
    return !n || k->n - n == c->height;
}
static void put_jump(Maker *k, Control *c) {
    int n = label_values(c), from = k->n - n;
    if (c->kind == K_FUNC) {
        put_return(k);
        return;
    }
    if (n == 1) {
        Entry *e = &k->stack[from];
        int to = home(k, c->height);
        if (e->where == V_CONST) put(k, O_constant, to, 0, 0)->u = e->value;
        else if (e->where == V_LOCAL) put(k, O_copy, to, e->local, 0);
        else if (to != home(k, from)) put(k, O_copy, to, home(k, from), 0);
    } else if (n && !in_place(k, c)) {
        settle(k, from);
        if (from != c->height) put(k, O_copies, home(k, c->height), home(k, from), n);
    }
    put(k, O_jump, 0, 0, 0);
    aim(k, k->ni - 1, c);
}

/* A jump if the i32 on top of the stack is (not) 0: taken off the stack, and
   put later (put_condition), once other values are where they belong. */
static Ins take_condition(Maker *k, int not) {
    int made = k->made;
    Entry e = pop(k, WASM_I32);
    Ins i;
    memset(&i, 0, sizeof(i));
    if (!k->make || k->dead) return i;
    if (e.where == V_HOME && made >= 0 && made == k->ni - 1 && k->ins[made].op >= FIRST_COMPARE && k->ins[made].op <= LAST_COMPARE && k->ins[made].a == home(k, k->n)) {
        i = k->ins[made];
        int base = i.op - FIRST_COMPARE, which = base / 4, constant = base % 4 == 1;
        if (!constant || (i.op < O_i64_eq ? 1 : i.i == (i32)i.i)) {
            k->ni--;
            if (constant) i.x = (u32)i.u;
            i.op = (u16)(FIRST_COMPARE + (which ^ not) * 4 + 2 + constant);
            i.to = 0;
            return i;
        }
    }
    memset(&i, 0, sizeof(i));
    i.b = (u16)cell_of(k, &e, k->n);
    i.op = not ? O_if_i32_eq_k : O_if_i32_ne_k; /* (x: 0) */
    return i;
}
static int put_condition(Maker *k, Ins i) {
    Ins *to = put(k, i.op, 0, i.b, i.c);
    to->x = i.x;
    return k->make && !k->dead ? k->ni - 1 : -1;
}

static int block_type(Maker *k, const u8 **in, int *nin, const u8 **out, int *nout) {
    Reader *r = k->r;
    static const u8 TYPES[] = {WASM_I32, WASM_I64, WASM_F32, WASM_F64, WASM_FUNCREF, WASM_EXTERNREF};
    *in = *out = NULL;
    *nin = *nout = 0;
    if (r->p < r->end && *r->p == 0x40) return r->p++, 1;
    if (r->p < r->end && *r->p & 0x40 && !(*r->p & 0x80)) {
        int t = get_type(r);
        for (int i = 0; i < 6; i++) if (TYPES[i] == t) *out = &TYPES[i], *nout = 1;
        return !r->bad;
    }
    i64 x = (i64)leb(r, 33, 1);
    if (r->bad) return 0;
    if (x < 0 || x >= k->m->types_n) return fail(r, "no such type"), 0;
    const WasmType *t = k->m->types[x];
    *in = t->types, *nin = t->params, *out = t->types + t->params, *nout = t->results;
    return 1;
}

static void check_memory(Maker *k) { if (!k->m->memories_n) fail(k->r, "memory index 0 exceeds number of declared memories (0)"); }
static int get_table(Maker *k) {
    u32 t = get_u32(k->r);
    if (!k->r->bad && t >= (u32)k->m->tables_n) return fail(k->r, "no such table"), 0;
    return k->r->bad ? 0 : (int)t;
}
/* Three operands in cells one after the other; the first of them. */
static int three(Maker *k, int one, int two, int three_) {
    settle(k, k->n - 3 > k->control[k->depth - 1].height ? k->n - 3 : k->control[k->depth - 1].height);
    pop(k, three_), pop(k, two), pop(k, one);
    return home(k, k->n);
}

static void branch_if(Maker *k, u32 depth) {
    Control *c = &k->control[k->depth - 1 - (int)depth];
    Ins i;
    /* What it needs, first with one more on the stack. */
    int made = k->made;
    Entry cond = pop(k, WASM_I32);
    need_types(k, label_types(c), label_values(c));
    if (k->r->bad) return;
    int plain = c->kind != K_FUNC && (!label_values(c) || in_place(k, c));
    push_entry(k, cond);
    k->made = made;
    i = take_condition(k, !plain);
    int at = put_condition(k, i);
    if (at < 0) return;
    if (plain) {
        aim(k, at, c);
        return;
    }
    /* the other way round, over what moves the values */
    Entry keep[8];
    int n = label_values(c), few = n <= 8;
    if (few) memcpy(keep, &k->stack[k->n - n], sizeof(Entry) * (size_t)n);
    else {
        k->ni--; /* (many values: into their cells before the choice) */
        settle(k, k->n - n);
        at = put_condition(k, i);
    }
    put_jump(k, c);
    if (few) memcpy(&k->stack[k->n - n], keep, sizeof(Entry) * (size_t)n);
    k->ins[at].to = k->ni - at;
    k->made = -1;
}

static void instruction(Maker *k, int op) {
    Reader *r = k->r;
    const WasmModule *m = k->m;
    Control *c = &k->control[k->depth - 1];
    if (op >= 0x45 && op <= 0xC4) {
        int one = SIMPLE[op - 0x45].one, two = SIMPLE[op - 0x45].two, o = SIMPLE[op - 0x45].op;
        if (two) {
            Entry y = pop(k, two), x = pop(k, one);
            int at = k->n;
            int can = (o >= O_i32_add && o <= O_i64_rotr_k) || (o >= FIRST_COMPARE && o <= LAST_COMPARE);
            if (can && x.where == V_CONST && y.where != V_CONST && (o == O_i32_add || o == O_i32_mul || o == O_i32_and || o == O_i32_or || o == O_i32_xor || o == O_i64_add || o == O_i64_mul ||
                                                                   o == O_i64_and || o == O_i64_or || o == O_i64_xor || o == O_i32_eq || o == O_i32_ne || o == O_i64_eq || o == O_i64_ne)) {
                /* the constant second; the other is read from where it is */
                int from = y.where == V_LOCAL ? y.local : home(k, at + 1);
                put(k, o + 1, home(k, at), from, 0)->u = x.value;
            } else {
                int b = cell_of(k, &x, at);
                if (can && y.where == V_CONST) put(k, o + 1, home(k, at), b, 0)->u = y.value;
                else {
                    int cy = cell_of(k, &y, at + 1);
                    put(k, o, home(k, at), b, cy);
                }
            }
        } else {
            Entry x = pop(k, one);
            if (o == O_copy) { /* (only its type is another) */
                x.type = SIMPLE[op - 0x45].result;
                int made = k->made;
                push_entry(k, x);
                k->made = made;
                return;
            }
            int b = cell_of(k, &x, k->n);
            if (SIMPLE[op - 0x45].widen) put(k, O_f64_promote, home(k, k->n), b, 0), b = home(k, k->n);
            put(k, o, home(k, k->n), b, 0);
        }
        push_made(k, SIMPLE[op - 0x45].result);
        return;
    }
    if (op >= 0x28 && op <= 0x3E) {
        int type = MEMORY[op - 0x28].type, o = MEMORY[op - 0x28].op;
        u32 align = get_u32(r), offset = get_u32(r);
        check_memory(k);
        if (r->bad) return;
        if (align > MEMORY[op - 0x28].align) return fail(r, "the alignment is larger than what is read or written");
        if (op < 0x36) {
            int b = pop_cell(k, WASM_I32);
            put(k, o, home(k, k->n), b, 0)->u = offset;
            push_made(k, type);
        } else {
            Entry v = pop(k, type);
            Entry a = pop(k, WASM_I32);
            int b = cell_of(k, &a, k->n), from = cell_of(k, &v, k->n + 1);
            put(k, o, 0, b, from)->u = offset;
        }
        return;
    }
    switch (op) {
    case 0x00: put(k, O_trap, 0, 0, 0), stop_here(k); return;
    case 0x01: return;
    case 0x02: case 0x03: case 0x04: {
        const u8 *in, *out;
        int nin, nout;
        if (!block_type(k, &in, &nin, &out, &nout)) return;
        Ins cond = {0};
        if (op == 4) cond = take_condition(k, 1);
        need_types(k, in, nin);
        if (r->bad) return;
        settle(k, 0);
        k->made = -1;
        enter(k, op == 2 ? K_BLOCK : op == 3 ? K_LOOP : K_IF, in, nin, out, nout);
        if (op == 4 && !r->bad) k->control[k->depth - 1].other = put_condition(k, cond);
        k->made = -1;
        return;
    }
    case 0x05:
        if (c->kind != K_IF) return fail(r, "else does not match an if");
        need_types(k, c->out, c->nout);
        if (r->bad) return;
        if (k->n - c->height != c->nout) return fail(r, "too many values at the end of a block");
        settle(k, c->height);
        put(k, O_jump, 0, 0, 0);
        aim(k, k->ni - 1, c);
        k->n = c->height;
        k->dead = c->was_dead;
        if (c->other >= 0) k->ins[c->other].to = k->ni - c->other;
        c->other = -1;
        c->kind = K_ELSE;
        c->unreachable = 0;
        push_types(k, c->in, c->nin);
        k->made = -1;
        return;
    case 0x0B: {
        need_types(k, c->out, c->nout);
        if (r->bad) return;
        if (k->n - c->height != c->nout) return fail(r, "too many values at the end of a block");
        if (c->kind == K_IF && (c->nin != c->nout || memcmp(c->in ? c->in : (const u8 *)"", c->out ? c->out : (const u8 *)"", (size_t)c->nin))) return fail(r, "an if without else must leave what it took");
        Control ended = *c;
        if (ended.kind == K_FUNC) {
            put_return(k);
            k->depth--;
            return;
        }
        settle(k, ended.height);
        k->dead = ended.was_dead;
        if (ended.other >= 0) k->ins[ended.other].to = k->ni - ended.other;
        land(k, ended.jumps);
        k->n = ended.height;
        k->depth--;
        push_types(k, ended.out, ended.nout);
        k->made = -1;
        return;
    }
    case 0x0C: {
        u32 d = get_u32(r);
        if (r->bad) return;
        if (d >= (u32)k->depth) return fail(r, "invalid branch depth");
        Control *to = &k->control[k->depth - 1 - (int)d];
        need_types(k, label_types(to), label_values(to));
        if (r->bad) return;
        if (!k->dead) put_jump(k, to);
        stop_here(k);
        return;
    }
    case 0x0D: {
        u32 d = get_u32(r);
        if (r->bad) return;
        if (d >= (u32)k->depth) return fail(r, "invalid branch depth");
        branch_if(k, d);
        return;
    }
    case 0x0E: {
        int n = get_count(r, 1 << 20), arity = -1;
        const u8 *list = r->p;
        Entry idx = pop(k, WASM_I32);
        int b = cell_of(k, &idx, k->n), first = k->ni + 1;
        for (int i = 0; i <= n && !r->bad; i++) {
            u32 d = get_u32(r);
            if (r->bad) return;
            if (d >= (u32)k->depth) return fail(r, "invalid branch depth");
            Control *to = &k->control[k->depth - 1 - (int)d];
            if (arity >= 0 && arity != label_values(to)) return fail(r, "the targets of br_table take different values");
            arity = label_values(to);
            int height = k->n, unreachable = c->unreachable;
            need_types_(k, label_types(to), arity, 0);
            if (unreachable) k->n = height; /* (each may want other types) */
        }
        if (r->bad) return;
        if (k->make && !k->dead) {
            settle(k, k->n - arity);
            first = k->ni + 1;
            put(k, O_table_jump, 0, b, 0)->u = (u64)n;
            for (int i = 0; i <= n; i++) put(k, O_jump, 0, 0, 0);
            const u8 *after = r->p;
            r->p = list;
            for (int i = 0; i <= n && !r->bad; i++) {
                Control *to = &k->control[k->depth - 1 - (int)get_u32(r)];
                if (in_place(k, to)) aim(k, first + i, to);
                else {
                    k->ins[first + i].to = k->ni - (first + i);
                    put_jump(k, to);
                }
            }
            r->p = after;
        }
        stop_here(k);
        return;
    }
    case 0x0F:
        need_types(k, k->control[0].out, k->control[0].nout);
        if (r->bad) return;
        if (!k->dead) put_return(k);
        stop_here(k);
        return;
    case 0x10: case 0x11: {
        u32 f = get_u32(r);
        const WasmType *t;
        int table = 0, idx = 0;
        if (r->bad) return;
        if (op == 0x10) {
            if (f >= (u32)m->funcs_n) return fail(r, "no such function");
            t = m->funcs[f];
        } else {
            if (f >= (u32)m->types_n) return fail(r, "no such type");
            t = m->types[f];
            table = get_table(k);
            if (r->bad) return;
            if (m->table_types[table] != WASM_FUNCREF) return fail(r, "call_indirect needs a table of functions");
            Entry e = pop(k, WASM_I32);
            /* (its cell must not be one of the arguments' or results') */
            if (e.where == V_LOCAL) idx = e.local;
            else idx = cell_of(k, &e, k->n);
        }
        need_types(k, t->types, t->params);
        if (r->bad) return;
        settle(k, k->n - t->params);
        k->n -= t->params;
        Ins *i = put(k, op == 0x10 ? O_call : O_call_indirect, home(k, k->n), idx, table);
        i->u = f;
        push_types(k, t->types + t->params, t->results);
        k->made = -1;
        return;
    }
    case 0x1A: pop(k, 0); k->made = -1; return;
    case 0x1B: case 0x1C: {
        int type = 0;
        if (op == 0x1C) {
            if (get_u32(r) != 1) return fail(r, "select takes one type");
            type = get_type(r);
        }
        Entry cond = pop(k, WASM_I32), y = pop(k, type), x = pop(k, type);
        if (r->bad) return;
        if (op == 0x1B) {
            if (is_ref(x.type) || is_ref(y.type)) return fail(r, "select without a type is for numbers");
            if (x.type && y.type && x.type != y.type) return fail(r, "type mismatch");
            type = x.type ? x.type : y.type;
        }
        int cb = cell_of(k, &x, k->n), cc = cell_of(k, &y, k->n + 1), ci = cell_of(k, &cond, k->n + 2);
        put(k, O_select, home(k, k->n), cb, cc)->u = (u64)ci;
        push_made(k, type);
        return;
    }
    case 0x20: case 0x21: case 0x22: {
        u32 x = get_u32(r);
        if (r->bad) return;
        if (x >= (u32)k->nlocals) return fail(r, "no such local");
        if (op == 0x20) {
            push_entry(k, (Entry){k->locals[x], V_LOCAL, (int)x, 0});
            k->made = -1;
            return;
        }
        int made = k->made;
        Entry e = pop(k, k->locals[x]);
        if (r->bad) return;
        if (e.where != V_LOCAL || e.local != (int)x) {
            int before = k->ni;
            local_changes(k, (int)x);
            if (k->ni != before) made = -1;
            if (e.where == V_CONST) put(k, O_constant, (int)x, 0, 0)->u = e.value;
            else if (e.where == V_LOCAL) put(k, O_copy, (int)x, e.local, 0);
            else if (made >= 0 && !k->dead && made == k->ni - 1 && k->ins[made].a == home(k, k->n)) k->ins[made].a = (u16)x; /* (right into it) */
            else put(k, O_copy, (int)x, home(k, k->n), 0);
        }
        k->made = -1;
        if (op == 0x22) push_entry(k, (Entry){k->locals[x], V_LOCAL, (int)x, 0});
        return;
    }
    case 0x23: case 0x24: {
        u32 x = get_u32(r);
        if (r->bad) return;
        if (x >= (u32)m->globals_n) return fail(r, "no such global");
        if (op == 0x23) {
            put(k, O_get_global, home(k, k->n), 0, 0)->u = x;
            push_made(k, m->globals[x].type);
        } else {
            if (!m->globals[x].mutable) return fail(r, "an immutable global cannot be set");
            int b = pop_cell(k, m->globals[x].type);
            put(k, O_set_global, 0, b, 0)->u = x;
        }
        return;
    }
    case 0x25: case 0x26: {
        int t = get_table(k);
        if (r->bad) return;
        if (op == 0x25) {
            int b = pop_cell(k, WASM_I32);
            put(k, O_table_get, home(k, k->n), b, t);
            push_made(k, m->table_types[t]);
        } else {
            Entry v = pop(k, m->table_types[t]), i = pop(k, WASM_I32);
            int b = cell_of(k, &i, k->n), cv = cell_of(k, &v, k->n + 1);
            put(k, O_table_set, t, b, cv);
        }
        return;
    }
    case 0x3F: case 0x40:
        if (get8(r)) return fail(r, "only one memory is supported");
        check_memory(k);
        if (r->bad) return;
        if (op == 0x3F) put(k, O_memory_size, home(k, k->n), 0, 0);
        else {
            int b = pop_cell(k, WASM_I32);
            put(k, O_memory_grow, home(k, k->n), b, 0);
        }
        push_made(k, WASM_I32);
        return;
    case 0x41: push_entry(k, (Entry){WASM_I32, V_CONST, 0, (u32)get_i32(r)}); k->made = -1; return;
    case 0x42: push_entry(k, (Entry){WASM_I64, V_CONST, 0, (u64)get_i64(r)}); k->made = -1; return;
    case 0x43: case 0x44: {
        u64 v = 0;
        int n = op == 0x43 ? 4 : 8;
        const u8 *b = get_bytes(r, (size_t)n);
        if (!r->bad) memcpy(&v, b, (size_t)n);
        push_entry(k, (Entry){n == 4 ? WASM_F32 : WASM_F64, V_CONST, 0, v});
        k->made = -1;
        return;
    }
    case 0xD0: push_entry(k, (Entry){(u8)get_ref(r), V_CONST, 0, 0}); k->made = -1; return;
    case 0xD1: {
        Entry e = pop(k, 0);
        if (e.type && !is_ref(e.type)) return fail(r, "ref.is_null needs a reference");
        int b = cell_of(k, &e, k->n);
        put(k, O_i64_eqz, home(k, k->n), b, 0);
        push_made(k, WASM_I32);
        return;
    }
    case 0xD2: {
        u32 f = get_u32(r);
        if (r->bad) return;
        if (f >= (u32)m->funcs_n) return fail(r, "no such function");
        if (!m->declared[f]) return fail(r, "undeclared reference to a function");
        put(k, O_ref_func, home(k, k->n), 0, 0)->u = f;
        push_made(k, WASM_FUNCREF);
        return;
    }
    case 0xFC: break;
    default:
        return fail(r, op == 0xFD ? "vectors (SIMD) are not supported" : op == 0xFE ? "threads are not supported" : "invalid opcode");
    }
    u32 sub = get_u32(r);
    if (r->bad) return;
    if (sub < 8) { /* to integers, without a trap */
        static const u16 OPS[4] = {O_i32_sat_s, O_i32_sat_u, O_i64_sat_s, O_i64_sat_u};
        int from32 = !(sub & 2), b = pop_cell(k, from32 ? WASM_F32 : WASM_F64);
        if (from32) put(k, O_f64_promote, home(k, k->n), b, 0), b = home(k, k->n);
        put(k, OPS[(sub >> 2) * 2 + (sub & 1)], home(k, k->n), b, 0);
        push_made(k, sub < 4 ? WASM_I32 : WASM_I64);
        return;
    }
    u32 x = 0;
    int t = 0, at;
    Ins *i;
    switch (sub) {
    case 8: case 9:
        x = get_u32(r);
        if (sub == 8 && get8(r)) return fail(r, "only one memory is supported");
        if (r->bad) return;
        if (sub == 8) check_memory(k);
        if (m->data_count < 0) return fail(r, "data count section required");
        if (x >= (u32)m->data_count) return fail(r, "no such data segment");
        if (sub == 9) put(k, O_data_drop, 0, 0, 0)->u = x;
        else at = three(k, WASM_I32, WASM_I32, WASM_I32), put(k, O_memory_init, 0, at, 0)->u = x;
        break;
    case 10: case 11:
        if (get8(r) || (sub == 10 && get8(r))) return fail(r, "only one memory is supported");
        check_memory(k);
        at = three(k, WASM_I32, WASM_I32, WASM_I32);
        put(k, sub == 10 ? O_memory_copy : O_memory_fill, 0, at, 0);
        break;
    case 12: case 13:
        x = get_u32(r);
        if (sub == 12) t = get_table(k);
        if (r->bad) return;
        if (x >= (u32)m->elems_n) return fail(r, "no such element segment");
        if (sub == 13) put(k, O_elem_drop, 0, 0, 0)->u = x;
        else {
            if (m->elems[x].type != m->table_types[t]) return fail(r, "type mismatch");
            at = three(k, WASM_I32, WASM_I32, WASM_I32);
            put(k, O_table_init, 0, at, t)->u = x;
        }
        break;
    case 14: {
        t = get_table(k);
        int from = get_table(k);
        if (r->bad) return;
        if (m->table_types[t] != m->table_types[from]) return fail(r, "type mismatch");
        at = three(k, WASM_I32, WASM_I32, WASM_I32);
        put(k, O_table_copy, 0, at, t)->u = (u64)from;
        break;
    }
    case 15: {
        t = get_table(k);
        if (r->bad) return;
        Entry n = pop(k, WASM_I32), v = pop(k, m->table_types[t]);
        int cv = cell_of(k, &v, k->n), cn = cell_of(k, &n, k->n + 1);
        i = put(k, O_table_grow, home(k, k->n), cv, cn);
        i->u = (u64)t;
        push_made(k, WASM_I32);
        break;
    }
    case 16:
        t = get_table(k);
        if (r->bad) return;
        put(k, O_table_size, home(k, k->n), 0, t);
        push_made(k, WASM_I32);
        break;
    case 17:
        t = get_table(k);
        if (r->bad) return;
        at = three(k, WASM_I32, m->table_types[t], WASM_I32);
        put(k, O_table_fill, 0, at, t);
        break;
    default: fail(r, "invalid opcode");
    }
}

/* Check a function; with `out`, make its code, too. 0: fine. */
static int function(const WasmModule *m, FuncDef *f, Code *out, char *error) {
    Reader r = {f->at, f->end, m->bytes, error, 0};
    Maker k;
    memset(&k, 0, sizeof(k));
    k.r = &r, k.m = m, k.make = out != NULL, k.made = -1;
    int groups = get_count(&r, 1 << 20);
    u64 total = (u64)f->type->params;
    const u8 *list = r.p;
    for (int i = 0; i < groups && !r.bad; i++) {
        total += get_u32(&r);
        get_type(&r);
        if (total > 50000) fail(&r, "too many locals");
    }
    k.nlocals = (int)total;
    k.locals = malloc((size_t)total + 1);
    if (!k.locals) fail(&r, "out of memory");
    if (!r.bad) {
        memcpy(k.locals, f->type->types, (size_t)f->type->params);
        const u8 *body = r.p;
        r.p = list;
        for (int i = 0, at = f->type->params; i < groups; i++) {
            u32 n = get_u32(&r);
            memset(k.locals + at, get_type(&r), n);
            at += (int)n;
        }
        r.p = body;
        enter(&k, K_FUNC, NULL, 0, f->type->types + f->type->params, f->type->results);
        while (!r.bad && k.depth) {
            if (r.p >= r.end) {
                fail(&r, "function body must end with \"end\" opcode");
                break;
            }
            instruction(&k, *r.p++);
        }
        if (!r.bad && r.p != r.end) fail(&r, "operators remaining after end of function");
        if (!r.bad && k.nlocals + k.most > 65000) fail(&r, "a function needs too much stack");
    }
    if (!r.bad && out) {
        int results = f->type->results;
        *out = (Code){k.ins, k.ni, k.nlocals + k.most + 1 > results ? k.nlocals + k.most + 1 : results, k.nlocals, f->type->params, results};
        k.ins = NULL;
    }
    free(k.ins), free(k.stack), free(k.control), free(k.locals);
    return r.bad ? -1 : 0;
}

/* ---------------------------------------------------------------- modules */

/* An expression that gives a constant: checked (in NULL), or worked out. */
static u64 constant(Reader *r, const WasmModule *m, int type, int globals_n, WasmInstance *in) {
    u64 v[16];
    u8 t[16];
    int n = 0;
    for (;;) {
        int op = get8(r), made = 0;
        u64 x = 0;
        if (r->bad) return 0;
        if (op == 0x0B) break;
        switch (op) {
        case 0x41: x = (u32)get_i32(r), made = WASM_I32; break;
        case 0x42: x = (u64)get_i64(r), made = WASM_I64; break;
        case 0x43: case 0x44: {
            const u8 *b = get_bytes(r, op == 0x43 ? 4 : 8);
            if (!r->bad) memcpy(&x, b, op == 0x43 ? 4 : 8);
            made = op == 0x43 ? WASM_F32 : WASM_F64;
            break;
        }
        case 0x23: {
            u32 g = get_u32(r);
            if (r->bad) return 0;
            if (g >= (u32)globals_n) return fail(r, "no such global"), 0;
            if (m->globals[g].mutable) return fail(r, "a constant cannot come from a mutable global"), 0;
            made = m->globals[g].type;
            if (in) x = in->globals[g]->v;
            break;
        }
        case 0xD0: made = get_ref(r); break;
        case 0xD2: {
            u32 f = get_u32(r);
            if (r->bad) return 0;
            if (f >= (u32)m->funcs_n) return fail(r, "no such function"), 0;
            m->declared[f] = 1;
            made = WASM_FUNCREF;
            if (in) x = (u64)in->funcs[f];
            break;
        }
        case 0x6A: case 0x6B: case 0x6C: case 0x7C: case 0x7D: case 0x7E: {
            int k = op < 0x70 ? WASM_I32 : WASM_I64, what = op - (op < 0x70 ? 0x6A : 0x7C);
            if (n < 2 || t[n - 1] != k || t[n - 2] != k) return fail(r, "type mismatch"), 0;
            u64 b = v[--n], a = v[--n];
            x = what == 0 ? a + b : what == 1 ? a - b : a * b;
            if (k == WASM_I32) x = (u32)x;
            made = k;
            break;
        }
        default: return fail(r, "not a constant expression"), 0;
        }
        if (r->bad) return 0;
        if (n == 16) return fail(r, "too long a constant expression"), 0;
        v[n] = x, t[n++] = (u8)made;
    }
    if (n != 1 || t[0] != type) return fail(r, "type mismatch in a constant expression"), 0;
    return v[0];
}

static void get_table_type(Reader *r, WasmModule *m, int at) {
    m->table_types[at] = get_ref(r);
    m->table_limits[at] = get_limits(r, 0xFFFFFFFF);
}

static void get_imports(Reader *r, WasmModule *m) {
    int n = get_count(r, 1000000);
    if (!NEW(r, m->imports, n)) return;
    for (int i = 0; i < n && !r->bad; i++) {
        WasmImport *p = &m->imports[i];
        p->module = get_name(r, m), p->name = get_name(r, m);
        p->kind = get8(r);
        m->imports_n = i + 1;
        switch (p->kind) {
        case WASM_FUNC: {
            u32 t = get_u32(r);
            if (r->bad) return;
            if (t >= (u32)m->types_n) return fail(r, "no such type");
            p->func = m->types[t];
            m->import_funcs++;
            break;
        }
        case WASM_TABLE: p->type = get_ref(r), p->limits = get_limits(r, 0xFFFFFFFF), m->import_tables++; break;
        case WASM_MEMORY:
            p->limits = get_limits(r, 65536);
            if (m->import_memories++) return fail(r, "only one memory is supported");
            m->memory = p->limits;
            break;
        case WASM_GLOBAL:
            p->type = get_type(r), p->mutable = get8(r);
            if (!r->bad && p->mutable > 1) return fail(r, "wrong mutability of a global");
            m->import_globals++;
            break;
        default: return fail(r, "an unknown kind of import");
        }
    }
}

static int by_name(const void *a, const void *b) { return strcmp((*(const WasmExport *const *)a)->name, (*(const WasmExport *const *)b)->name); }
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));

static void get_exports(Reader *r, WasmModule *m) {
    int n = get_count(r, 1000000);
    if (!NEW(r, m->exports, n)) return;
    for (int i = 0; i < n && !r->bad; i++) {
        WasmExport *p = &m->exports[i];
        p->name = get_name(r, m), p->kind = get8(r);
        u32 x = get_u32(r);
        if (r->bad) return;
        int most[] = {m->funcs_n, m->tables_n, m->memories_n, m->globals_n};
        if (p->kind > 3) return fail(r, "an unknown kind of export");
        if (x >= (u32)most[p->kind]) return fail(r, "an export of something that is not there");
        p->index = (int)x;
        if (p->kind == WASM_FUNC) m->declared[x] = 1;
        m->exports_n = i + 1;
    }
    const WasmExport **sorted = malloc(sizeof(void *) * ((size_t)n + 1));
    if (!sorted || r->bad) return free(sorted);
    for (int i = 0; i < n; i++) sorted[i] = &m->exports[i];
    qsort(sorted, (size_t)n, sizeof(void *), by_name);
    for (int i = 1; i < n; i++) if (!strcmp(sorted[i - 1]->name, sorted[i]->name)) fail(r, "Duplicate export name");
    free(sorted);
}

static void get_elems(Reader *r, WasmModule *m) {
    int n = get_count(r, 10000000);
    if (!NEW(r, m->elems, n)) return;
    for (int i = 0; i < n && !r->bad; i++) {
        Elem *e = &m->elems[i];
        u32 flags = get_u32(r);
        if (flags > 7) return fail(r, "wrong flags of an element segment");
        e->mode = flags & 1 ? flags & 2 ? 2 : 1 : 0;
        e->type = WASM_FUNCREF;
        m->elems_n = i + 1;
        if (!e->mode) {
            u32 t = flags & 2 ? get_u32(r) : 0;
            if (!r->bad && t >= (u32)m->tables_n) return fail(r, "no such table");
            e->table = (int)t;
            e->offset = r->p;
            constant(r, m, WASM_I32, m->globals_n, NULL);
            e->offset_end = r->p;
        }
        if (flags & 3) {
            if (flags & 4) e->type = get_ref(r);
            else if (get8(r)) return fail(r, "an unknown kind of elements");
        }
        int k = get_count(r, 10000000);
        if (r->bad) return;
        if (flags & 4 ? !NEW(r, e->init, k) : !NEW(r, e->funcs, k)) return;
        e->n = k;
        for (int j = 0; j < k && !r->bad; j++) {
            if (flags & 4) {
                e->init[j] = r->p;
                constant(r, m, e->type, m->globals_n, NULL);
            } else {
                u32 f = get_u32(r);
                if (r->bad) return;
                if (f >= (u32)m->funcs_n) return fail(r, "no such function");
                m->declared[f] = 1;
                e->funcs[j] = (int)f;
            }
        }
        if (!r->bad && !e->mode && e->type != m->table_types[e->table]) return fail(r, "type mismatch");
    }
}

static void get_section(Reader *r, WasmModule *m, int id) {
    int n;
    switch (id) {
    case 1:
        n = get_count(r, 1000000);
        if (!NEW(r, m->types, n)) return;
        for (int i = 0; i < n && !r->bad; i++) {
            if (get8(r) != 0x60) return fail(r, "only types of functions are supported");
            u8 t[2][1000];
            int k[2];
            for (int s = 0; s < 2; s++) {
                k[s] = get_count(r, 1000);
                for (int j = 0; j < k[s] && !r->bad; j++) t[s][j] = (u8)get_type(r);
            }
            if (r->bad) return;
            if (!(m->types[i] = wasm_type(t[0], k[0], t[1], k[1]))) return fail(r, "out of memory");
            m->types_n = i + 1;
        }
        return;
    case 2: get_imports(r, m); return;
    case 3:
        n = get_count(r, 1000000);
        if (!NEW(r, m->defs, n)) return;
        {
            const WasmType **all;
            if (!NEW(r, all, m->import_funcs + n)) return;
            int at = 0;
            for (int i = 0; i < m->imports_n; i++) if (m->imports[i].kind == WASM_FUNC) all[at++] = m->imports[i].func;
            free(m->funcs);
            m->funcs = all;
            for (int i = 0; i < n && !r->bad; i++) {
                u32 t = get_u32(r);
                if (r->bad) return;
                if (t >= (u32)m->types_n) return fail(r, "no such type");
                m->defs[i].type = all[at++] = m->types[t];
            }
            m->funcs_n = m->import_funcs + n;
            free(m->declared);
            NEW(r, m->declared, m->funcs_n);
        }
        return;
    case 4: {
        n = get_count(r, 100000);
        int all = m->import_tables + n;
        m->table_types = realloc(m->table_types, sizeof(int) * ((size_t)all + 1));
        m->table_limits = realloc(m->table_limits, sizeof(WasmLimits) * ((size_t)all + 1));
        if (!m->table_types || !m->table_limits) return m->tables_n = 0, fail(r, "out of memory");
        for (int i = m->import_tables; i < all && !r->bad; i++) get_table_type(r, m, i);
        m->tables_n = all;
        return;
    }
    case 5:
        n = get_count(r, 1000);
        if (n + m->import_memories > 1) return fail(r, "only one memory is supported");
        if (n) m->memory = get_limits(r, 65536);
        m->memories_n = n + m->import_memories;
        return;
    case 6: {
        n = get_count(r, 1000000);
        GlobalDef *more = realloc(m->globals, sizeof(GlobalDef) * (size_t)(m->import_globals + n + 1));
        if (!more) return fail(r, "out of memory");
        m->globals = more;
        for (int i = 0; i < n && !r->bad; i++) {
            GlobalDef *g = &m->globals[m->globals_n];
            g->type = get_type(r), g->mutable = get8(r);
            if (!r->bad && g->mutable > 1) return fail(r, "wrong mutability of a global");
            g->init = r->p;
            constant(r, m, g->type, m->globals_n, NULL);
            g->init_end = r->p;
            m->globals_n++;
        }
        return;
    }
    case 7: get_exports(r, m); return;
    case 8: {
        u32 f = get_u32(r);
        if (r->bad) return;
        if (f >= (u32)m->funcs_n) return fail(r, "no such function to start with");
        if (m->funcs[f]->params || m->funcs[f]->results) return fail(r, "the start function takes or returns something");
        m->start = (int)f;
        return;
    }
    case 9: get_elems(r, m); return;
    case 12: m->data_count = (int)(get_u32(r) & 0x7FFFFFFF); return;
    case 10:
        n = get_count(r, 1000000);
        if (!r->bad && n != m->funcs_n - m->import_funcs) return fail(r, "function and code section have inconsistent lengths");
        for (int i = 0; i < n && !r->bad; i++) {
            u32 size = get_u32(r);
            m->defs[i].at = get_bytes(r, size);
            m->defs[i].end = r->p;
        }
        for (int i = 0; i < n && !r->bad; i++)
            if (function(m, &m->defs[i], NULL, r->error)) r->bad = 1;
        return;
    case 11:
        n = get_count(r, 100000);
        if (!r->bad && m->data_count >= 0 && n != m->data_count) return fail(r, "the number of data segments is not what it should be");
        if (!NEW(r, m->datas, n)) return;
        for (int i = 0; i < n && !r->bad; i++) {
            Data *d = &m->datas[i];
            u32 flags = get_u32(r);
            if (flags > 2) return fail(r, "wrong flags of a data segment");
            d->mode = flags == 1;
            if (flags == 2 && get_u32(r)) return fail(r, "only one memory is supported");
            if (!d->mode) {
                if (!r->bad && !m->memories_n) return fail(r, "data for a memory that is not there");
                d->offset = r->p;
                constant(r, m, WASM_I32, m->globals_n, NULL);
                d->offset_end = r->p;
            }
            d->len = get_u32(r);
            d->bytes = get_bytes(r, d->len);
            m->datas_n = i + 1;
        }
        return;
    }
}

static void imports_known(Reader *r, WasmModule *m) { /* what follows counts on from the imported ones */
    m->funcs_n = m->import_funcs, m->tables_n = m->import_tables, m->memories_n = m->import_memories, m->globals_n = m->import_globals;
    if (!NEW(r, m->funcs, m->funcs_n) || !NEW(r, m->declared, m->funcs_n) || !NEW(r, m->table_types, m->tables_n) || !NEW(r, m->table_limits, m->tables_n) || !NEW(r, m->globals, m->globals_n)) return;
    int f = 0, t = 0, g = 0;
    for (int i = 0; i < m->imports_n; i++) {
        const WasmImport *p = &m->imports[i];
        if (p->kind == WASM_FUNC) m->funcs[f++] = p->func;
        else if (p->kind == WASM_TABLE) m->table_types[t] = p->type, m->table_limits[t++] = p->limits;
        else if (p->kind == WASM_GLOBAL) m->globals[g++] = (GlobalDef){p->type, p->mutable, NULL, NULL};
    }
}

WasmModule *wasm_module(const u8 *bytes, size_t len, char *error) {
    static const u8 ORDER[13] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 10}; /* (12, how much data, comes before 10, the code) */
    WasmModule *m = calloc(1, sizeof(WasmModule));
    error[0] = 0;
    if (!m || !(m->bytes = malloc(len + 1))) return free(m), snprintf(error, 160, "out of memory"), NULL;
    memcpy(m->bytes, bytes, len);
    m->len = len, m->start = -1, m->data_count = -1;
    Reader r = {m->bytes, m->bytes + len, m->bytes, error, 0};
    static const u8 HEAD[8] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    if (len < 8 || memcmp(m->bytes, HEAD, 8)) {
        if (!len) snprintf(error, 160, "BufferSource argument is empty");
        else if (len < 4 || memcmp(m->bytes, HEAD, 4)) snprintf(error, 160, "expected magic word 00 61 73 6d, found %02x %02x %02x %02x @+0", m->bytes[0], len > 1 ? m->bytes[1] : 0, len > 2 ? m->bytes[2] : 0, len > 3 ? m->bytes[3] : 0);
        else snprintf(error, 160, "expected version 01 00 00 00 @+4");
        return wasm_module_free(m), NULL;
    }
    r.p += 8;
    int last = 0, known = 0, code = 0;
    while (r.p < r.end) {
        int id = get8(&r);
        u32 size = get_u32(&r);
        const u8 *at = get_bytes(&r, size);
        if (r.bad) break;
        Reader s = {at, r.p, m->bytes, error, 0};
        if (!id) {
            Custom *more = realloc(m->customs, sizeof(Custom) * (size_t)(m->customs_n + 1));
            if (more) {
                m->customs = more;
                const char *name = get_name(&s, m);
                more[m->customs_n++] = (Custom){name, s.p, (size_t)(s.end - s.p)};
            }
        } else {
            if (id > 12) fail(&s, "unknown section code");
            else if (ORDER[id] <= last) fail(&s, "unexpected section");
            else last = ORDER[id];
            if (!s.bad && id > 2 && !known) imports_known(&s, m), known = 1;
            if (!s.bad) get_section(&s, m, id);
            if (!s.bad && s.p != s.end) fail(&s, "a section is longer than what is in it");
            if (id == 10) code = 1;
        }
        if (s.bad) {
            r.bad = 1;
            break;
        }
    }
    if (!r.bad && !known) imports_known(&r, m);
    if (!r.bad && !code && m->funcs_n > m->import_funcs) fail(&r, "function count is not 0, but the code section is absent");
    if (!r.bad && m->data_count > 0 && !m->datas_n) fail(&r, "data segments are missing");
    if (r.bad) return wasm_module_free(m), NULL;
    return m;
}

void wasm_module_free(WasmModule *m) {
    if (!m) return;
    for (int i = 0; m->defs && i < m->funcs_n - m->import_funcs; i++) {
        if (m->defs[i].code) free(m->defs[i].code->ins);
        free(m->defs[i].code);
    }
    for (int i = 0; i < m->elems_n; i++) free(m->elems[i].init), free(m->elems[i].funcs);
    for (int i = 0; i < m->names_n; i++) free(m->names[i]);
    free(m->bytes), free(m->types), free(m->imports), free(m->exports), free(m->funcs), free(m->defs), free(m->table_limits), free(m->table_types), free(m->globals), free(m->elems), free(m->datas);
    free(m->customs), free(m->declared), free(m->names), free(m);
}

int wasm_imports(const WasmModule *m, const WasmImport **list) { return *list = m->imports, m->imports_n; }
int wasm_exports(const WasmModule *m, const WasmExport **list) { return *list = m->exports, m->exports_n; }
const WasmType *wasm_func_type(const WasmModule *m, int index) { return m->funcs[index]; }
void wasm_about(const WasmModule *m, int kind, int index, int *type, int *mutable, WasmLimits *limits) {
    *type = kind == WASM_TABLE ? m->table_types[index] : kind == WASM_GLOBAL ? m->globals[index].type : 0;
    *mutable = kind == WASM_GLOBAL && m->globals[index].mutable;
    *limits = kind == WASM_TABLE ? m->table_limits[index] : m->memory;
}
int wasm_custom(const WasmModule *m, const char *name, int nth, const u8 **data, size_t *len) {
    for (int i = 0; i < m->customs_n; i++) {
        if (strcmp(m->customs[i].name, name) || nth--) continue;
        *data = m->customs[i].data, *len = m->customs[i].len;
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- memories and tables */

WasmMemory *wasm_memory_new(WasmLimits l) {
    WasmMemory *m = l.min <= WASM_MOST_PAGES ? calloc(1, sizeof(WasmMemory)) : NULL;
    if (!m) return NULL;
    m->limits = l;
    m->len = m->room = (u64)l.min * WASM_PAGE;
    if (!(m->base = calloc(1, (size_t)m->len + 8))) return free(m), NULL;
    return m;
}
long long wasm_memory_grow(WasmMemory *m, unsigned pages) {
    u64 have = m->len / WASM_PAGE, most = m->limits.has_max && m->limits.max < WASM_MOST_PAGES ? m->limits.max : WASM_MOST_PAGES;
    if (pages > most || have + pages > most) return -1;
    if (!pages) return (long long)have;
    u64 len = (have + pages) * WASM_PAGE;
    if (len > m->room) {
        u64 room = len + len / 2 > most * WASM_PAGE ? most * WASM_PAGE : len + len / 2; /* (what is not touched costs nothing) */
        u8 *more = realloc(m->base, (size_t)room + 8);
        if (!more && (room = len, !(more = realloc(m->base, (size_t)room + 8)))) return -1;
        m->base = more;
        m->room = room;
    }
    memset(m->base + m->len, 0, (size_t)(len - m->len));
    m->len = len;
    if (wasm_memory_moved) wasm_memory_moved(m);
    return (long long)have;
}
void wasm_memory_free(WasmMemory *m) {
    if (m) free(m->base), free(m);
}

#define MOST_ELEMENTS 10000000
WasmTable *wasm_table_new(int type, WasmLimits l, u64 fill) {
    WasmTable *t = l.min <= MOST_ELEMENTS ? calloc(1, sizeof(WasmTable)) : NULL;
    if (!t) return NULL;
    t->type = type, t->limits = l, t->len = l.min;
    if (!(t->cells = malloc(8 * ((size_t)l.min + 1)))) return free(t), NULL;
    for (u32 i = 0; i < t->len; i++) t->cells[i] = fill;
    return t;
}
long long wasm_table_grow(WasmTable *t, unsigned more, u64 fill) {
    u64 len = (u64)t->len + more, have = t->len;
    if (len > MOST_ELEMENTS || (t->limits.has_max && len > t->limits.max)) return -1;
    u64 *cells = realloc(t->cells, 8 * ((size_t)len + 1));
    if (!cells) return -1;
    t->cells = cells;
    for (; t->len < len; t->len++) cells[t->len] = fill;
    return (long long)have;
}
void wasm_table_free(WasmTable *t) {
    if (t) free(t->cells), free(t);
}

/* ---------------------------------------------------------------- instances */

static int fits(WasmLimits want, WasmLimits have, u64 len) { return len >= want.min && (!want.has_max || (have.has_max && have.max <= want.max)); }

int wasm_instance(WasmModule *m, void *const *imports, WasmInstance **out, char *error) {
    *out = NULL;
    for (int i = 0; i < m->imports_n; i++) {
        const WasmImport *p = &m->imports[i];
        const char *why = NULL;
        if (p->kind == WASM_FUNC && ((WasmFunc *)imports[i])->type != p->func) why = "imported function does not match the expected type";
        if (p->kind == WASM_TABLE) {
            WasmTable *t = imports[i];
            if (t->type != p->type) why = "imported table does not match the expected type";
            else if (!fits(p->limits, t->limits, t->len)) why = "the table's size does not fit";
        }
        if (p->kind == WASM_MEMORY && !fits(p->limits, ((WasmMemory *)imports[i])->limits, ((WasmMemory *)imports[i])->len / WASM_PAGE)) why = "the memory's size does not fit";
        if (p->kind == WASM_GLOBAL) {
            WasmGlobal *g = imports[i];
            if (g->mutable != p->mutable) why = "imported global does not match the expected mutability";
            else if (g->type != p->type) why = "imported global does not match the expected type";
        }
        if (why) return snprintf(error, 160, "Import #%d \"%.40s\" \"%.40s\": %s", i, p->module, p->name, why), WASM_LINK;
    }
    WasmInstance *in = calloc(1, sizeof(WasmInstance));
    int own = m->funcs_n - m->import_funcs;
    if (in) in->own_n = own;
    snprintf(error, 160, "Out of memory: Cannot allocate Wasm memory for new instance");
    if (!in) return WASM_TRAP;
    in->module = m;
    in->funcs = calloc((size_t)m->funcs_n + 1, sizeof(void *)), in->tables = calloc((size_t)m->tables_n + 1, sizeof(void *)), in->globals = calloc((size_t)m->globals_n + 1, sizeof(void *));
    in->own = calloc((size_t)own + 1, sizeof(WasmFunc)), in->gone = calloc((size_t)(m->elems_n + m->datas_n) + 1, 1);
    if (!in->funcs || !in->tables || !in->globals || !in->own || !in->gone) return wasm_instance_free(in), WASM_TRAP;
    for (int i = 0; i < m->imports_n; i++) {
        int kind = m->imports[i].kind;
        if (kind == WASM_FUNC) in->funcs[in->funcs_n++] = imports[i];
        else if (kind == WASM_TABLE) in->tables[in->tables_n++] = imports[i];
        else if (kind == WASM_MEMORY) in->memory = imports[i];
        else in->globals[in->globals_n++] = imports[i];
    }
    for (int i = 0; i < own; i++) {
        in->own[i] = (WasmFunc){m->defs[i].type, in, i, NULL, NULL, NULL};
        in->funcs[in->funcs_n++] = &in->own[i];
    }
    for (int i = m->import_tables; i < m->tables_n; i++) {
        if (!(in->tables[i] = wasm_table_new(m->table_types[i], m->table_limits[i], 0))) return wasm_instance_free(in), WASM_TRAP;
        in->tables_n++;
    }
    if (m->memories_n && !in->memory && !(in->memory = wasm_memory_new(m->memory))) return wasm_instance_free(in), WASM_TRAP;
    for (int i = m->import_globals; i < m->globals_n; i++) {
        const GlobalDef *g = &m->globals[i];
        Reader r = {g->init, g->init_end, m->bytes, error, 0};
        if (!(in->globals[i] = calloc(1, sizeof(WasmGlobal)))) return wasm_instance_free(in), WASM_TRAP;
        *in->globals[i] = (WasmGlobal){constant(&r, m, g->type, i, in), g->type, g->mutable, NULL};
        in->globals_n++;
    }
    error[0] = 0;
    *out = in;
    return WASM_OK;
}

void wasm_instance_free(WasmInstance *in) {
    if (!in) return;
    const WasmModule *m = in->module;
    if (in->hosted) goto rest;
    for (int i = m->import_tables; in->tables && i < in->tables_n; i++) if (in->tables[i]) wasm_table_free(in->tables[i]);
    for (int i = m->import_globals; in->globals && i < in->globals_n; i++) if (in->globals[i]) free(in->globals[i]);
    if (in->memory && !m->import_memories) wasm_memory_free(in->memory);
rest:
    free(in->funcs), free(in->tables), free(in->globals), free(in->own), free(in->gone), free(in);
}

/* What the bulk instructions do: NULL, or why they trap. */
static const char *table_init(WasmInstance *in, int table, int seg, u32 to, u32 from, u32 n) {
    WasmTable *t = in->tables[table];
    const Elem *e = &in->module->elems[seg];
    u32 have = in->gone[seg] ? 0 : (u32)e->n;
    if ((u64)from + n > have || (u64)to + n > t->len) return "table index is out of bounds";
    for (u32 i = 0; i < n; i++) {
        if (e->funcs) t->cells[to + i] = (u64)in->funcs[e->funcs[from + i]];
        else {
            char error[160];
            Reader r = {e->init[from + i], in->module->bytes + in->module->len, in->module->bytes, error, 0};
            t->cells[to + i] = constant(&r, in->module, e->type, in->module->globals_n, in);
        }
    }
    return NULL;
}
static const char *memory_init(WasmInstance *in, int seg, u32 to, u32 from, u32 n) {
    const Data *d = &in->module->datas[seg];
    u32 have = in->gone[in->module->elems_n + seg] ? 0 : d->len;
    if ((u64)from + n > have || (u64)to + n > in->memory->len) return "memory access out of bounds";
    if (n) memcpy(in->memory->base + to, d->bytes + from, n);
    return NULL;
}
static const char *table_copy(WasmTable *to, WasmTable *from, u32 a, u32 b, u32 n) {
    if ((u64)a + n > to->len || (u64)b + n > from->len) return "table index is out of bounds";
    memmove(to->cells + a, from->cells + b, (size_t)n * 8);
    return NULL;
}

int wasm_start(WasmInstance *in, char *error) {
    const WasmModule *m = in->module;
    const char *why = NULL;
    for (int i = 0; i < m->elems_n && !why; i++) {
        const Elem *e = &m->elems[i];
        if (e->mode == 0) {
            Reader r = {e->offset, e->offset_end, m->bytes, error, 0};
            why = table_init(in, e->table, i, (u32)constant(&r, m, WASM_I32, m->globals_n, in), 0, (u32)e->n);
        }
        if (e->mode != 1) in->gone[i] = 1;
    }
    for (int i = 0; i < m->datas_n && !why; i++) {
        const Data *d = &m->datas[i];
        if (d->mode) continue;
        Reader r = {d->offset, d->offset_end, m->bytes, error, 0};
        if ((why = memory_init(in, i, (u32)constant(&r, m, WASM_I32, m->globals_n, in), 0, d->len))) {
            snprintf(error, 160, "data segment %d is out of bounds", i);
            return WASM_TRAP;
        }
        in->gone[m->elems_n + i] = 1;
    }
    if (why) return snprintf(error, 160, "%s", why), WASM_TRAP;
    return m->start >= 0 ? wasm_call(in->funcs[m->start], (u64[1]){0}, error) : WASM_OK;
}

/* ---------------------------------------------------------------- running */

typedef struct { const Ins *pc; u64 *fp; WasmInstance *in; } Frame;
#define CELLS (1 << 19)
#define FRAMES 24000
static u64 *stack_cells, *stack_top;
static Frame *frames;
static int frames_n;

void wasm_stack(u64 **from, u64 **to) { *from = stack_cells, *to = stack_top; }

static double root_f64(double x) {
    __asm__("sqrtsd %0, %0" : "+x"(x));
    return x;
}
static float root_f32(float x) {
    __asm__("sqrtss %0, %0" : "+x"(x));
    return x;
}
static double like(double v, double sign) { return v == 0 ? __builtin_copysign(0.0, sign) : v; }
static int whole(double x) { return !(x > -4503599627370496.0 && x < 4503599627370496.0); } /* (or no number) */
static double cut(double x) { return whole(x) ? (x == x ? x : x + x) : like((double)(i64)x, x); }
static double down(double x) {
    if (whole(x)) return x == x ? x : x + x;
    double t = (double)(i64)x;
    return like(t > x ? t - 1 : t, x);
}
static double up(double x) {
    if (whole(x)) return x == x ? x : x + x;
    double t = (double)(i64)x;
    return like(t < x ? t + 1 : t, x);
}
static double near_even(double x) {
    if (whole(x)) return x == x ? x : x + x;
    volatile double t = x < 0 ? x - 4503599627370496.0 : x + 4503599627370496.0;
    return like(x < 0 ? t + 4503599627370496.0 : t - 4503599627370496.0, x);
}
#define MINMAX(T, F) \
    static F min_##T(F x, F y) { return x != x || y != y ? x + y : x == y ? (__builtin_signbit(x) ? x : y) : x < y ? x : y; } \
    static F max_##T(F x, F y) { return x != x || y != y ? x + y : x == y ? (__builtin_signbit(x) ? y : x) : x > y ? x : y; }
MINMAX(f32, float)
MINMAX(f64, double)
static float sign_f32(float x, float y) {
    u32 a, b;
    __builtin_memcpy(&a, &x, 4), __builtin_memcpy(&b, &y, 4);
    a = (a & 0x7FFFFFFF) | (b & 0x80000000u);
    __builtin_memcpy(&x, &a, 4);
    return x;
}
static double sign_f64(double x, double y) {
    u64 a, b;
    __builtin_memcpy(&a, &x, 8), __builtin_memcpy(&b, &y, 8);
    a = (a & ~(1ull << 63)) | (b & 1ull << 63);
    __builtin_memcpy(&x, &a, 8);
    return x;
}
static inline float as_f32(u64 v) {
    float f;
    u32 u = (u32)v;
    __builtin_memcpy(&f, &u, 4);
    return f;
}
static inline double as_f64(u64 v) {
    double f;
    __builtin_memcpy(&f, &v, 8);
    return f;
}
static inline u64 of_f32(float f) {
    u32 u;
    __builtin_memcpy(&u, &f, 4);
    return u;
}
static inline u64 of_f64(double f) {
    u64 u;
    __builtin_memcpy(&u, &f, 8);
    return u;
}

static Code *code_of(WasmFunc *f) {
    FuncDef *d = &f->in->module->defs[f->index];
    if (!d->code) {
        char error[160];
        Code *c = calloc(1, sizeof(Code));
        if (!c || function(f->in->module, d, c, error)) return free(c), NULL;
        d->code = c;
    }
    return f->code = d->code;
}

static int run(WasmFunc *f, u64 *fp, char *error) {
    static const void *const LABELS[O_COUNT] = {
#define X(n, e) &&L_##n, &&L_##n##_k,
        INT_BINARY(X, i32, i32, 32) INT_BINARY(X, i64, i64, 64)
#undef X
#define X(n, e) &&L_##n, &&L_##n##_k, &&L_if_##n, &&L_if_##n##_k,
        INT_COMPARE(X, i32, i32) INT_COMPARE(X, i64, i64)
#undef X
#define X(n, e) &&L_##n,
        FLOAT_COMPARE(X, f32) FLOAT_COMPARE(X, f64) FLOAT_BINARY(X, f32) FLOAT_BINARY(X, f64)
#undef X
#define X(n) &&L_##n,
        DIVIDE(X) OTHER(X)
#undef X
#define X(n, f, t, e) &&L_##n,
        UNARY(X) TO_INT(X)
#undef X
#define X(n, t, s) &&L_##n,
        LOAD(X)
#undef X
#define X(n, t) &&L_##n,
        STORE(X)
#undef X
    };
    const int base = frames_n;
    const Ins *pc = NULL;
    WasmInstance *in = f->in;
    u8 *mem;
    u64 mem_len;
    int budget = 50000, status = WASM_TRAP;
    const char *why = NULL;
    u64 *const stack_end = stack_cells + CELLS;

#define DISPATCH goto *LABELS[pc->op]
#define NEXT do { pc++; DISPATCH; } while (0)
#define MEMORY_AGAIN (mem = in->memory ? in->memory->base : NULL, mem_len = in->memory ? in->memory->len : 0)
#define TRAP(text) do { why = text; goto trapped; } while (0)
#define JUMP(cond) do { if (cond) { int by_ = pc->to; pc += by_; if (by_ < 0 && --budget < 0) goto pause; DISPATCH; } NEXT; } while (0)
#define ENTER(g) do { \
        Code *code_ = (g)->code ? (g)->code : code_of(g); \
        if (!code_) TRAP("out of memory"); \
        if (fp + code_->frame > stack_end || frames_n == FRAMES) { status = WASM_STACK; goto trapped; } \
        for (int i_ = code_->params; i_ < code_->locals; i_++) fp[i_] = 0; \
        in = (g)->in; \
        pc = code_->ins; \
    } while (0)

    ENTER(f);
    MEMORY_AGAIN;
    DISPATCH;

pause: /* now and then: may it go on? */
    budget = 50000;
    if (wasm_stop && wasm_stop()) {
        status = WASM_STOPPED;
        goto trapped;
    }
    DISPATCH;

#define A fp[pc->a]
#define B fp[pc->b]
#define C fp[pc->c]
#define X(n, e) \
    L_##n: { u32 x = (u32)B, y = (u32)C; A = (u32)(e); NEXT; } \
    L_##n##_k: { u32 x = (u32)B, y = (u32)pc->u; A = (u32)(e); NEXT; }
    INT_BINARY(X, i32, i32, 32)
#undef X
#define X(n, e) \
    L_##n: { u64 x = B, y = C; A = (e); NEXT; } \
    L_##n##_k: { u64 x = B, y = pc->u; A = (e); NEXT; }
    INT_BINARY(X, i64, i64, 64)
#undef X
#define X(n, e) \
    L_##n: { u32 x = (u32)B, y = (u32)C; A = (e); NEXT; } \
    L_##n##_k: { u32 x = (u32)B, y = (u32)pc->u; A = (e); NEXT; } \
    L_if_##n: { u32 x = (u32)B, y = (u32)C; JUMP(e); } \
    L_if_##n##_k: { u32 x = (u32)B, y = pc->x; JUMP(e); }
    INT_COMPARE(X, i32, i32)
#undef X
#define X(n, e) \
    L_##n: { u64 x = B, y = C; A = (e); NEXT; } \
    L_##n##_k: { u64 x = B, y = pc->u; A = (e); NEXT; } \
    L_if_##n: { u64 x = B, y = C; JUMP(e); } \
    L_if_##n##_k: { u64 x = B, y = (u64)(i64)(i32)pc->x; JUMP(e); }
    INT_COMPARE(X, i64, i64)
#undef X
#define X(n, e) L_##n: { float x = as_f32(B), y = as_f32(C); A = (e); NEXT; }
    FLOAT_COMPARE(X, f32)
#undef X
#define X(n, e) L_##n: { double x = as_f64(B), y = as_f64(C); A = (e); NEXT; }
    FLOAT_COMPARE(X, f64)
#undef X
#define X(n, e) L_##n: { float x = as_f32(B), y = as_f32(C); A = of_f32(e); NEXT; }
    FLOAT_BINARY(X, f32)
#undef X
#define X(n, e) L_##n: { double x = as_f64(B), y = as_f64(C); A = of_f64(e); NEXT; }
    FLOAT_BINARY(X, f64)
#undef X
#define READ_U32(v) (u32)(v)
#define READ_U64(v) (v)
#define READ_F32(v) as_f32(v)
#define READ_F64(v) as_f64(v)
#define KEEP_U32(v) (u32)(v)
#define KEEP_U64(v) (u64)(v)
#define KEEP_F32(v) of_f32(v)
#define KEEP_F64(v) of_f64(v)
#define TYPE_U32 u32
#define TYPE_U64 u64
#define TYPE_F32 float
#define TYPE_F64 double
#define X(n, f, t, e) L_##n: { TYPE_##f x = READ_##f(B); A = KEEP_##t(e); NEXT; }
    UNARY(X)
#undef X
#define X(n, t, e, ok) L_##n: { double x = as_f64(B); if (!(ok)) TRAP("float unrepresentable in integer range"); A = KEEP_##t(e); NEXT; }
    TO_INT(X)
#undef X
#define X(n, t, s) L_##n: { \
        u64 at = (u64)(u32)B + pc->u; \
        if (__builtin_expect(at + sizeof(t) > mem_len, 0)) TRAP("memory access out of bounds"); \
        t v; \
        __builtin_memcpy(&v, mem + at, sizeof(t)); \
        A = s v; \
        NEXT; \
    }
    LOAD(X)
#undef X
#define X(n, t) L_##n: { \
        u64 at = (u64)(u32)B + pc->u; \
        if (__builtin_expect(at + sizeof(t) > mem_len, 0)) TRAP("memory access out of bounds"); \
        t v = (t)C; \
        __builtin_memcpy(mem + at, &v, sizeof(t)); \
        NEXT; \
    }
    STORE(X)
#undef X
    L_i32_div_s: {
        i32 x = (i32)B, y = (i32)C;
        if (!y) TRAP("divide by zero");
        if (y == -1 && x == -2147483647 - 1) TRAP("divide result unrepresentable");
        A = (u32)(x / y);
        NEXT;
    }
    L_i32_div_u: { u32 y = (u32)C; if (!y) TRAP("divide by zero"); A = (u32)B / y; NEXT; }
    L_i32_rem_s: { i32 y = (i32)C; if (!y) TRAP("remainder by zero"); A = y == -1 ? 0 : (u32)((i32)B % y); NEXT; }
    L_i32_rem_u: { u32 y = (u32)C; if (!y) TRAP("remainder by zero"); A = (u32)B % y; NEXT; }
    L_i64_div_s: {
        i64 x = (i64)B, y = (i64)C;
        if (!y) TRAP("divide by zero");
        if (y == -1 && x == (i64)(1ull << 63)) TRAP("divide result unrepresentable");
        A = (u64)(x / y);
        NEXT;
    }
    L_i64_div_u: { u64 y = C; if (!y) TRAP("divide by zero"); A = B / y; NEXT; }
    L_i64_rem_s: { i64 y = (i64)C; if (!y) TRAP("remainder by zero"); A = y == -1 ? 0 : (u64)((i64)B % y); NEXT; }
    L_i64_rem_u: { u64 y = C; if (!y) TRAP("remainder by zero"); A = B % y; NEXT; }

    L_copy: A = B; NEXT;
    L_copies: { u64 *to = &A; const u64 *from = &B; for (u64 i = 0; i < pc->c; i++) to[i] = from[i]; NEXT; } /* (downwards) */
    L_constant: A = pc->u; NEXT;
    L_jump: JUMP(1);
    L_table_jump: { u32 i = (u32)B, n = (u32)pc->u; pc += 1 + (i < n ? i : n); DISPATCH; }
    L_select: { u64 x = B, y = C; A = (u32)fp[pc->u] ? x : y; NEXT; }
    L_rets: { const u64 *from = &B; for (int i = 0; i < pc->c; i++) fp[i] = from[i]; goto leave; }
    L_ret: fp[0] = B;
    L_end:
leave:
    if (frames_n == base) return WASM_OK;
    {
        const Frame *fr = &frames[--frames_n];
        pc = fr->pc, fp = fr->fp, in = fr->in;
    }
    MEMORY_AGAIN;
    NEXT;
    {
        WasmFunc *g;
    L_call:
        g = in->funcs[pc->u];
        goto call;
    L_call_indirect: {
        const WasmTable *t = in->tables[pc->c];
        u32 i = (u32)B;
        if (i >= t->len) TRAP("table index is out of bounds");
        g = (WasmFunc *)t->cells[i];
        if (!g || g->type != in->module->types[pc->u]) TRAP("null function or function signature mismatch");
    }
    call:
        if (!g->in) {
            u64 *cells = &A;
            stack_top = cells + (g->type->params > g->type->results ? g->type->params : g->type->results);
            if (stack_top + 64 > stack_end) {
                status = WASM_STACK;
                goto trapped;
            }
            int s = g->host(g, cells);
            if (s) {
                status = s;
                goto trapped;
            }
            MEMORY_AGAIN;
            NEXT;
        }
        frames[frames_n++] = (Frame){pc, fp, in};
        fp += pc->a;
        WasmInstance *was = in;
        ENTER(g);
        if (in != was) MEMORY_AGAIN;
        if (--budget < 0) goto pause;
        DISPATCH;
    }
    L_get_global: A = in->globals[pc->u]->v; NEXT;
    L_set_global: in->globals[pc->u]->v = B; NEXT;
    L_trap: TRAP("unreachable");
    L_memory_size: A = mem_len / WASM_PAGE; NEXT;
    L_memory_grow: A = (u32)wasm_memory_grow(in->memory, (u32)B); MEMORY_AGAIN; NEXT;
    L_memory_fill: {
        u32 to = (u32)(&B)[0], n = (u32)(&B)[2];
        if ((u64)to + n > mem_len) TRAP("memory access out of bounds");
        memset(mem + to, (int)((&B)[1] & 255), n);
        NEXT;
    }
    L_memory_copy: {
        u32 to = (u32)(&B)[0], from = (u32)(&B)[1], n = (u32)(&B)[2];
        if ((u64)to + n > mem_len || (u64)from + n > mem_len) TRAP("memory access out of bounds");
        memmove(mem + to, mem + from, n);
        NEXT;
    }
    L_memory_init: if ((why = memory_init(in, (int)pc->u, (u32)(&B)[0], (u32)(&B)[1], (u32)(&B)[2]))) goto trapped; NEXT;
    L_data_drop: in->gone[in->module->elems_n + (int)pc->u] = 1; NEXT;
    L_table_get: { const WasmTable *t = in->tables[pc->c]; u32 i = (u32)B; if (i >= t->len) TRAP("table index is out of bounds"); A = t->cells[i]; NEXT; }
    L_table_set: { WasmTable *t = in->tables[pc->a]; u32 i = (u32)B; if (i >= t->len) TRAP("table index is out of bounds"); t->cells[i] = C; NEXT; }
    L_table_size: A = in->tables[pc->c]->len; NEXT;
    L_table_grow: A = (u32)wasm_table_grow(in->tables[pc->u], (u32)C, B); NEXT;
    L_table_fill: {
        WasmTable *t = in->tables[pc->c];
        u32 to = (u32)(&B)[0], n = (u32)(&B)[2];
        if ((u64)to + n > t->len) TRAP("table index is out of bounds");
        for (u32 i = 0; i < n; i++) t->cells[to + i] = (&B)[1];
        NEXT;
    }
    L_table_copy: if ((why = table_copy(in->tables[pc->c], in->tables[pc->u], (u32)(&B)[0], (u32)(&B)[1], (u32)(&B)[2]))) goto trapped; NEXT;
    L_table_init: if ((why = table_init(in, pc->c, (int)pc->u, (u32)(&B)[0], (u32)(&B)[1], (u32)(&B)[2]))) goto trapped; NEXT;
    L_elem_drop: in->gone[pc->u] = 1; NEXT;
    L_ref_func: A = (u64)in->funcs[pc->u]; NEXT;

trapped:
    frames_n = base;
    if (status == WASM_STACK) why = "Maximum call stack size exceeded";
    if (why) snprintf(error, 160, "%s", why);
    return status;
}

int wasm_call(WasmFunc *f, u64 *cells, char *error) {
    if (!f->in) return f->host(f, cells);
    if (!stack_cells) {
        stack_cells = malloc(sizeof(u64) * CELLS);
        frames = malloc(sizeof(Frame) * FRAMES);
        if (!stack_cells || !frames) return free(stack_cells), free(frames), stack_cells = NULL, snprintf(error, 160, "out of memory"), WASM_TRAP;
        stack_top = stack_cells;
    }
    u64 *was = stack_top;
    int params = f->type->params, results = f->type->results;
    if (was + params + 8 > stack_cells + CELLS) return snprintf(error, 160, "Maximum call stack size exceeded"), WASM_STACK;
    for (int i = 0; i < params; i++) was[i] = cells[i];
    int status = run(f, was, error);
    stack_top = was;
    if (!status) for (int i = 0; i < results; i++) cells[i] = was[i];
    return status;
}
