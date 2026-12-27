/* numbers.c - see numbers.h.

   Reading: the digits times a power of ten in 128 bits are nearly always
   enough to tell which double is nearest. If what is left over is too close
   to a half, the digits are held against that half exactly, with whole
   numbers of any size. Writing goes through the same two ways. The powers of
   ten and 2/pi below were worked out with whole numbers in Python. */
#include "numbers.h"
#include "libc/math.h"

/* ---------------------------------------------------------------- whole numbers of any size */

#define LIMBS 200
typedef struct { int n; unsigned d[LIMBS]; } Whole; /* the lowest first; n = 0: nothing */

static void whole_times(Whole *w, unsigned by, unsigned add) {
    u64 carry = add;
    for (int i = 0; i < w->n; i++) {
        carry += (u64)w->d[i] * by;
        w->d[i] = (unsigned)carry;
        carry >>= 32;
    }
    if (carry && w->n < LIMBS) w->d[w->n++] = (unsigned)carry;
}
static void whole_tens(Whole *w, int n) {
    for (; n >= 9; n -= 9) whole_times(w, 1000000000, 0);
    unsigned p = 1;
    while (n-- > 0) p *= 10;
    if (p > 1) whole_times(w, p, 0);
}
static void whole_left(Whole *w, int by) { /* times 2^by */
    int limbs = by / 32, bits = by % 32;
    if (!w->n || by <= 0) return;
    if (bits) whole_times(w, 1u << bits, 0);
    if (!limbs || w->n + limbs > LIMBS) return;
    memmove(w->d + limbs, w->d, sizeof(unsigned) * (size_t)w->n);
    memset(w->d, 0, sizeof(unsigned) * (size_t)limbs);
    w->n += limbs;
}
static void whole_set(Whole *w, u64 v) {
    w->n = v >> 32 ? 2 : v != 0;
    w->d[0] = (unsigned)v, w->d[1] = (unsigned)(v >> 32);
}
static int whole_compare(const Whole *a, const Whole *b) {
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (int i = a->n; i-- > 0;) if (a->d[i] != b->d[i]) return a->d[i] < b->d[i] ? -1 : 1;
    return 0;
}
static unsigned whole_divide(Whole *w, unsigned by) { /* returns the rest */
    u64 rest = 0;
    for (int i = w->n; i-- > 0;) {
        rest = rest << 32 | w->d[i];
        w->d[i] = (unsigned)(rest / by);
        rest %= by;
    }
    while (w->n && !w->d[w->n - 1]) w->n--;
    return (unsigned)rest;
}

/* ---------------------------------------------------------------- powers of ten */

typedef struct { u64 hi, lo; int exp; } Power; /* (hi:lo) x 2^exp, the top bit set, cut off */
#define POWER_STEP 27
#define POWER_FIRST (-14)
static const Power POWERS[] = {
    {0x9ecffc31d586abc0ull, 0x9ac0936257d9c76cull, -1383}, /* 10^-378 */
    {0x8049a4ac0c5811aeull, 0x205b896d777d6278ull, -1293}, /* 10^-351 */
    {0xcf42894a5dce35eaull, 0x52064cac828675b9ull, -1204}, /* 10^-324 */
    {0xa76c582338ed2621ull, 0xaf2af2b80af6f24eull, -1114}, /* 10^-297 */
    {0x873e4f75e2224e68ull, 0x5a7744a6e804a291ull, -1024}, /* 10^-270 */
    {0xda7f5bf590966848ull, 0xaf39a475506a899eull, -935}, /* 10^-243 */
    {0xb080392cc4349decull, 0xbd8d794d96aacfb3ull, -845}, /* 10^-216 */
    {0x8e938662882af53eull, 0x547eb47b7282ee9cull, -755}, /* 10^-189 */
    {0xe65829b3046b0afaull, 0x0cb4a5a3112a5112ull, -666}, /* 10^-162 */
    {0xba121a4650e4ddebull, 0x92f34d62616ce413ull, -576}, /* 10^-135 */
    {0x964e858c91ba2655ull, 0x3a6a07f8d510f86full, -486}, /* 10^-108 */
    {0xf2d56790ab41c2a2ull, 0xfae27299423fb9c3ull, -397}, /* 10^-81 */
    {0xc428d05aa4751e4cull, 0xaa97e14c3c26b886ull, -307}, /* 10^-54 */
    {0x9e74d1b791e07e48ull, 0x775ea264cf55347dull, -217}, /* 10^-27 */
    {0x8000000000000000ull, 0x0000000000000000ull, -127}, /* 10^0 */
    {0xcecb8f27f4200f3aull, 0x0000000000000000ull, -38}, /* 10^27 */
    {0xa70c3c40a64e6c51ull, 0x999090b65f67d924ull, 52}, /* 10^54 */
    {0x86f0ac99b4e8dafdull, 0x69a028bb3ded71a3ull, 142}, /* 10^81 */
    {0xda01ee641a708de9ull, 0xe80e6f4820cc9495ull, 231}, /* 10^108 */
    {0xb01ae745b101e9e4ull, 0x5ec05dcff72e7f8full, 321}, /* 10^135 */
    {0x8e41ade9fbebc27dull, 0x14588f13be847307ull, 411}, /* 10^162 */
    {0xe5d3ef282a242e81ull, 0x8f1668c8a86da5faull, 500}, /* 10^189 */
    {0xb9a74a0637ce2ee1ull, 0x6d953e2bd7173692ull, 590}, /* 10^216 */
    {0x95f83d0a1fb69cd9ull, 0x4abdaf101564f98eull, 680}, /* 10^243 */
    {0xf24a01a73cf2dccfull, 0xbc633b39673c8cecull, 769}, /* 10^270 */
    {0xc3b8358109e84f07ull, 0x0a862f80ec4700c8ull, 859}, /* 10^297 */
    {0x9e19db92b4e31ba9ull, 0x6c07a2c26a8346d1ull, 949}, /* 10^324 */
};
static const u64 FIVES[POWER_STEP] = {
    1ull, 5ull, 25ull, 125ull, 625ull, 3125ull, 15625ull, 78125ull, 390625ull, 1953125ull, 9765625ull, 48828125ull, 244140625ull, 1220703125ull,
    6103515625ull, 30517578125ull, 152587890625ull, 762939453125ull, 3814697265625ull, 19073486328125ull, 95367431640625ull, 476837158203125ull,
    2384185791015625ull, 11920928955078125ull, 59604644775390625ull, 298023223876953125ull, 1490116119384765625ull};

typedef unsigned __int128 u128;

/* v x 10^exp as (top bit set) x 2^*two; a little too small by at most a few
   units of the last place. exp from -378 to 350. */
static u128 times_ten_to(u64 v, int exp, int *two) {
    int step = (exp - POWER_FIRST * POWER_STEP) / POWER_STEP, left = exp - (step + POWER_FIRST) * POWER_STEP;
    const Power *p = &POWERS[step];
    int a = __builtin_clzll(v), b = __builtin_clzll(FIVES[left]);
    u128 w = (u128)(v << a) * (FIVES[left] << b); /* exact */
    int more = left - a - b + p->exp;
    if (!(w >> 127)) w <<= 1, more--;
    /* w x (hi:lo): the top half */
    u64 wh = (u64)(w >> 64), wl = (u64)w;
    u128 hh = (u128)wh * p->hi, hl = (u128)wh * p->lo, lh = (u128)wl * p->hi;
    u128 mid = (u128)(u64)hl + (u64)lh + (u64)((u128)wl * p->lo >> 64);
    u128 r = hh + (u64)(hl >> 64) + (u64)(lh >> 64) + (u64)(mid >> 64);
    more += 128;
    if (!(r >> 127)) r = r << 1 | ((u64)mid >> 63), more--;
    *two = more;
    return r;
}

/* ---------------------------------------------------------------- reading */

static double put_together(u64 m, int two) { /* m x 2^two, m < 2^54; both fit as they are */
    union { u64 bits; double d; } u;
    if (m >> 53) m >>= 1, two++;
    if (!(m >> 52)) u.bits = m; /* (very small ones: two is -1074) */
    else if (two > 971) u.bits = 0x7FFull << 52;
    else u.bits = (u64)(two + 1075) << 52 | (m & 0xFFFFFFFFFFFFFull);
    return u.d;
}

double number_from_digits(const char *digits, int n, int exp) {
    while (n && *digits == '0') digits++, n--;
    while (n && digits[n - 1] == '0') n--, exp++;
    if (!n) return 0;
    if (exp + n > 310) return __builtin_inf();
    if (exp + n < -325) return 0;
    u64 v = 0;
    int first = n < 19 ? n : 19;
    for (int i = 0; i < first; i++) v = v * 10 + (u64)(digits[i] - '0');
    static const double TENS[23] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    if (n <= 19 && v < 1ull << 53 && exp >= -22 && exp <= 22) return exp < 0 ? (double)v / TENS[-exp] : (double)v * TENS[exp]; /* (one rounding only) */
    int two;
    u128 w = times_ten_to(v, exp + n - first, &two);
    /* Its first 53 bits, fewer for very small ones. */
    int bits = two + 127 < -1022 ? 53 - (-1022 - (two + 127)) : 53;
    if (bits < 0) return 0;
    u64 m = bits ? (u64)(w >> (128 - bits)) : 0;
    u128 rest = bits ? w << bits : w; /* what is left over: 1/2 is the top bit */
    u128 half = (u128)1 << 127, doubt = ((u128)1 << (n > first ? 69 : 6)) << bits;
    int lowest = two + 128 - bits;
    int up;
    if (rest > half ? rest - half > doubt : half - rest > doubt) up = rest > half;
    else { /* exactly, then: digits x 10^exp against (2 m + 1) x 2^(lowest - 1) */
        Whole a, b;
        a.n = 0;
        int all = n < 800 ? n : 800; /* (a half has fewer than 800 digits: beyond them only "a bit more" counts) */
        for (int i = 0; i < all; i++) {
            if (!a.n && digits[i] != '0') a.n = 1, a.d[0] = (unsigned)(digits[i] - '0');
            else whole_times(&a, 10, (unsigned)(digits[i] - '0'));
        }
        int ten = exp + n - all, by = lowest - 1;
        whole_set(&b, 2 * m + 1);
        if (ten > 0) whole_tens(&a, ten);
        else whole_tens(&b, -ten);
        if (by > 0) whole_left(&b, by);
        else whole_left(&a, -by);
        int c = whole_compare(&a, &b);
        up = c > 0 || (c == 0 && (n > all || (m & 1)));
    }
    return put_together(m + (u64)up, lowest);
}

double number_from_text(const char *s, int len, int *used) {
    char few[64];
    int i = 0, neg = 0, n = 0, exp = 0, any = 0, point = 0;
    if (i < len && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
    int from = i, figures = 0;
    for (; i < len; i++) {
        if (s[i] == '.' && !point) point = 1;
        else if (s[i] >= '0' && s[i] <= '9') {
            any = 1;
            exp -= point;
            figures += figures || s[i] != '0';
        } else break;
    }
    int to = i;
    *used = any ? i : 0;
    if (!any) return 0;
    if (i < len && (s[i] | 32) == 'e') {
        int j = i + 1, down = 0, e = 0;
        if (j < len && (s[j] == '+' || s[j] == '-')) down = s[j++] == '-';
        if (j < len && s[j] >= '0' && s[j] <= '9') {
            for (; j < len && s[j] >= '0' && s[j] <= '9'; j++) if (e < 100000000) e = e * 10 + s[j] - '0';
            exp += down ? -e : e;
            *used = j;
        }
    }
    char *all = figures < (int)sizeof(few) ? few : malloc((size_t)figures + 1);
    if (!all) return 0;
    for (int k = from; k < to; k++) if (s[k] != '.' && (n || s[k] != '0')) all[n++] = s[k];
    double v = number_from_digits(all, n, exp);
    if (all != few) free(all);
    return neg ? -v : v;
}

/* ---------------------------------------------------------------- writing */

static void take_apart(double x, u64 *m, int *two) {
    union { double d; u64 bits; } u = {x};
    int e = (int)(u.bits >> 52 & 0x7FF);
    *m = u.bits & 0xFFFFFFFFFFFFFull;
    if (e) *m |= 1ull << 52;
    *two = (e ? e : 1) - 1075;
}

int number_scaled(double x, int scale, int half_up, char *digits, int room) {
    Whole w;
    u64 m;
    int two, more = 0, half; /* more: something was cut off below what is left; half: the last bit or figure cut off */
    take_apart(x, &m, &two);
    whole_set(&w, m);
    if (scale > 0) whole_tens(&w, scale);
    if (two > 0) whole_left(&w, two);
    int compare = -1; /* what is cut off against a half: -1, 0, 1 */
    if (two < 0) { /* down by -two bits */
        int by = -two, limb = (by - 1) / 32, bit = (by - 1) % 32;
        half = limb < w.n ? (int)(w.d[limb] >> bit & 1) : 0;
        for (int i = 0; i < limb && i < w.n; i++) more |= w.d[i] != 0;
        if (limb < w.n) more |= (w.d[limb] & ((1u << bit) - 1)) != 0;
        compare = half ? more : -1;
        more |= half;
        int limbs = by / 32, bits = by % 32;
        for (int i = 0; i + limbs < w.n; i++) w.d[i] = w.d[i + limbs] >> bits | (bits && i + limbs + 1 < w.n ? w.d[i + limbs + 1] << (32 - bits) : 0);
        w.n = w.n > limbs ? w.n - limbs : 0;
        while (w.n && !w.d[w.n - 1]) w.n--;
    }
    for (int k = scale; k < 0; k++) {
        unsigned figure = whole_divide(&w, 10);
        compare = figure > 5 ? 1 : figure < 5 ? -1 : more;
        more |= figure != 0;
        if (!w.n && !figure && !more) break;
    }
    if (compare > 0 || (compare == 0 && (half_up || (w.n && (w.d[0] & 1))))) {
        if (!w.n) whole_set(&w, 1);
        else {
            u64 carry = 1;
            for (int i = 0; i < w.n && carry; i++) carry += w.d[i], w.d[i] = (unsigned)carry, carry >>= 32;
            if (carry && w.n < LIMBS) w.d[w.n++] = 1;
        }
    }
    int n = 0;
    do {
        unsigned part = whole_divide(&w, 1000000000);
        for (int i = 0; i < 9 && (w.n || part || !n); i++, part /= 10) {
            if (n >= room - 1) return -1;
            digits[n++] = (char)('0' + part % 10);
        }
    } while (w.n);
    for (int i = 0; i < n / 2; i++) {
        char c = digits[i];
        digits[i] = digits[n - 1 - i];
        digits[n - 1 - i] = c;
    }
    digits[n] = 0;
    return n;
}

static int decimal_size(double x) { /* e with 10^(e-1) <= x < 10^e, or one too few */
    u64 m;
    int two;
    take_apart(x, &m, &two);
    int top = two + 63 - __builtin_clzll(m); /* x >= 2^top */
    return (int)((((i64)top * 1292913986) >> 32) + 1); /* log10(2) x 2^32, cut off */
}

int number_rounded(double x, int count, int half_up, char *digits) {
    int size = decimal_size(x);
    int n = number_scaled(x, count - size, half_up, digits, count + 3);
    if (n > count) { /* one figure too many: size was too small, or it was rounded up to 1000 */
        size++;
        n = number_scaled(x, count - size, half_up, digits, count + 3);
        if (n < count) /* (999.6 to three figures) */
            for (digits[0] = '1', n = 1; n < count; n++) digits[n] = '0';
    }
    if (n > count) n = count, size++; /* (99.96: 1000 again) */
    digits[n] = 0;
    return size;
}

int number_shortest(double x, char *digits, int *count) {
    u64 m, v;
    int two, ten, size = decimal_size(x);
    take_apart(x, &m, &two);
    /* x as 17 to 19 figures and something */
    u128 w = times_ten_to(m, 18 - size, &ten);
    ten += two;
    int down = -ten; /* (between 65 and 72) */
    if (down <= 64 || down >= 128) down = 64;
    v = (u64)(w >> down);
    int lower = -(18 - size); /* v x 10^lower */
    static const u64 UNIT[19] = {1ull, 10ull, 100ull, 1000ull, 10000ull, 100000ull, 1000000ull, 10000000ull, 100000000ull, 1000000000ull, 10000000000ull, 100000000000ull, 1000000000000ull,
                                 10000000000000ull, 100000000000000ull, 1000000000000000ull, 10000000000000000ull, 100000000000000000ull, 1000000000000000000ull};
    int figures = v >= UNIT[18] ? 19 : v >= UNIT[17] ? 18 : 17;
    int low = 1, high = 17;
    u64 best = 0;
    int best_ten = 0;
    char text[24];
    while (low <= high) { /* if n figures are enough, so are n + 1 */
        int n = low == 1 && high == 17 ? 16 : (low + high) / 2, cut = figures - n, fits = 0;
        u64 unit = UNIT[cut < 0 ? 0 : cut], d = v / unit, rest = v % unit;
        if (rest * 2 > unit || (rest * 2 == unit && ((u128)(w << (128 - down)) || (d & 1)))) d++;
        else if (cut <= 0 && (u64)(w >> (down - 1)) & 1) d++;
        for (int other = 0; other < 2 && !fits; other++) {
            u64 t = d + (u64)other;
            int k = 24;
            for (u64 q = t; q; q /= 10) text[--k] = (char)('0' + q % 10);
            if (number_from_digits(text + k, 24 - k, lower + (cut < 0 ? 0 : cut)) == x) {
                fits = 1;
                best = t;
                best_ten = lower + (cut < 0 ? 0 : cut);
            }
            if (m != 1ull << 52) break; /* (below a power of two doubles are closer to each other than above) */
        }
        if (fits) high = n - 1;
        else low = n + 1;
    }
    if (!best) best = v, best_ten = lower; /* (does not happen) */
    while (best % 10 == 0) best /= 10, best_ten++;
    int n = 0, k = 24;
    for (; best; best /= 10) text[--k] = (char)('0' + best % 10);
    while (k < 24) digits[n++] = text[k++];
    digits[n] = 0;
    *count = n;
    return n + best_ten;
}

/* ---------------------------------------------------------------- angles

   The processor's fsin and fcos are right for small angles, but take a pi of
   66 bits for others. So the angle is brought to between -pi/4 and pi/4
   first, with as much of 2/pi as it needs. */

static const u64 TWO_OVER_PI[21] = {
    0xa2f9836e4e441529ull, 0xfc2757d1f534ddc0ull, 0xdb6295993c439041ull, 0xfe5163abdebbc561ull,
    0xb7246e3a424dd2e0ull, 0x06492eea09d1921cull, 0xfe1deb1cb129a73eull, 0xe88235f52ebb4484ull,
    0xe99c7026b45f7e41ull, 0x3991d639835339f4ull, 0x9c845f8bbdf9283bull, 0x1ff897ffde05980full,
    0xef2f118b5a0a6d1full, 0x6d367ecf27cb09b7ull, 0x4f463f669e5fea2dull, 0x7527bac7ebe5f17bull,
    0x3d0739f78a5292eaull, 0x6bfb5fb11f8d5d08ull, 0x56033046fc7b6babull, 0xf0cfbc209af4361dull,
    0xa9e391615ee61b08ull};

/* x = quarter turns x pi/2 + part x 2^-shift x pi/2, |rest| <= 1/2 */
static int quarter_turns(double x, i64 *part, int *shift) {
    union { double d; u64 bits; } u = {x};
    u64 m;
    int e, start;
    take_apart(__builtin_fabs(x), &m, &e);
    start = e > 2 ? e - 2 : 0;
    u64 window[3], sum[4] = {0, 0, 0, 0}; /* the highest first */
    for (int i = 0; i < 3; i++) {
        int at = start + 64 * i, limb = at / 64, bit = at % 64;
        window[i] = TWO_OVER_PI[limb] << bit | (bit ? TWO_OVER_PI[limb + 1] >> (64 - bit) : 0);
    }
    u64 carry = 0;
    for (int i = 2; i >= 0; i--) {
        u128 p = (u128)window[i] * m + carry;
        sum[i + 1] = (u64)p;
        carry = (u64)(p >> 64);
    }
    sum[0] = carry;
    int point = 192 + start - e; /* so many bits are after the point (190 to 246) */
    int up = 254 - point; /* put the two bits before the point at the very top */
    if (up < 0) up = 0;
    int limbs = up / 64, bits = up % 64;
    u64 t[4];
    for (int i = 0; i < 4; i++) {
        u64 a = i + limbs < 4 ? sum[i + limbs] : 0, b = i + limbs + 1 < 4 ? sum[i + limbs + 1] : 0;
        t[i] = a << bits | (bits ? b >> (64 - bits) : 0);
    }
    int turns = (int)(t[0] >> 62), negative = 0;
    for (int i = 0; i < 4; i++) t[i] = t[i] << 2 | (i < 3 ? t[i + 1] >> 62 : 0);
    if (t[0] >> 63) { /* nearer to the next one: 1 - it */
        turns++;
        negative = 1;
        u64 c = 1;
        for (int i = 3; i >= 0; i--) t[i] = ~t[i] + c, c = c && !t[i];
    }
    int zeros = 0;
    while (zeros < 192 && !t[0]) t[0] = t[1], t[1] = t[2], t[2] = t[3], t[3] = 0, zeros += 64;
    if (t[0]) {
        int z = __builtin_clzll(t[0]);
        if (z) t[0] = t[0] << z | t[1] >> (64 - z);
        zeros += z;
    }
    *part = (i64)(t[0] >> 1);
    *shift = 63 + zeros;
    if (negative != (int)(u.bits >> 63)) *part = -*part;
    return u.bits >> 63 ? -turns & 3 : turns & 3;
}

/* what: 0 sin, 1 cos, 2 tan */
static double of_angle(double x, int what) {
    i64 part = 0;
    int shift = 0, turns = 0, turned = 0;
    double r = x;
    if (x != x || __builtin_isinf(x)) return __builtin_nan("");
    if (x == 0) return what == 1 ? 1 : x;
    if (!(x > -0.785 && x < 0.785)) turns = quarter_turns(x, &part, &shift), turned = 1;
    int minus = -shift;
#define ANGLE(code) \
    if (turned) __asm__ volatile("fildl %2\nfildq %1\nfldpi\nfmulp\nfscale\nfstp %%st(1)\n" code "fstpl %0\n" : "=m"(r) : "m"(part), "m"(minus) : "st", "st(1)", "st(2)", "st(3)", "ax", "cc"); \
    else __asm__ volatile("fldl %0\n" code "fstpl %0\n" : "+m"(r) : : "st", "st(1)", "st(2)", "st(3)", "ax", "cc");
    minus--; /* (fldpi is twice pi/2) */
    if (what == 2) {
        if (turns & 1) { ANGLE("fptan\nfdivp\nfchs\n") }
        else { ANGLE("fptan\nfstp %%st(0)\n") }
        return r;
    }
    if ((turns + what) & 1) { ANGLE("fcos\n") }
    else { ANGLE("fsin\n") }
    return (turns + what) & 2 ? -r : r;
}
double sin(double x) { return of_angle(x, 0); }
double cos(double x) { return of_angle(x, 1); }
double tan(double x) { return of_angle(x, 2); }

/* ---------------------------------------------------------------- the others */

double expm1(double x) {
    if (x != x || x == 0) return x;
    if (x > 710) return __builtin_inf();
    if (x < -50) return -1;
    if (x > 0.5 || x < -0.5) return exp(x) - 1;
    __asm__ volatile("fldl2e\nfmull %0\nf2xm1\nfstpl %0\n" : "+m"(x) : : "st", "st(1)");
    return x;
}
double log1p(double x) {
    if (x != x || x == 0) return x;
    if (x < -1) return __builtin_nan("");
    if (x == -1) return -__builtin_inf();
    if (x > 0.29 || x < -0.29) return x > 1e15 ? log(x) : ({ double r; __asm__ volatile("fldln2\nfldl %1\nfld1\nfaddp\nfyl2x\nfstpl %0\n" : "=m"(r) : "m"(x) : "st", "st(1)", "st(2)"); r; });
    __asm__ volatile("fldln2\nfldl %0\nfyl2xp1\nfstpl %0\n" : "+m"(x) : : "st", "st(1)");
    return x;
}
double sinh(double x) {
    double a = __builtin_fabs(x), t = expm1(a), r;
    if (x != x || x == 0) return x;
    if (a > 709) r = exp(a / 2) / 2 * exp(a / 2);
    else r = a < 1 ? (2 * t - t * t / (t + 1)) / 2 : (t + t / (t + 1)) / 2;
    return x < 0 ? -r : r;
}
double cosh(double x) {
    double a = __builtin_fabs(x), t = exp(a);
    return a > 709 ? exp(a / 2) / 2 * exp(a / 2) : (t + 1 / t) / 2;
}
double tanh(double x) {
    double a = __builtin_fabs(x), t = expm1(2 * a), r = a > 22 ? 1 : t / (t + 2);
    return x != x || x == 0 ? x : x < 0 ? -r : r;
}
double asinh(double x) {
    double a = __builtin_fabs(x), r;
    if (x != x || x == 0 || __builtin_isinf(x)) return x;
    r = a > 1e9 ? log(a) + 0.6931471805599453 : log1p(a + a * a / (1 + sqrt(a * a + 1)));
    return x < 0 ? -r : r;
}
double acosh(double x) {
    if (!(x >= 1)) return __builtin_nan("");
    double t = x - 1;
    return x > 1e9 ? log(x) + 0.6931471805599453 : log1p(t + sqrt(2 * t + t * t));
}
double atanh(double x) {
    double a = __builtin_fabs(x);
    if (x != x || x == 0) return x;
    if (a > 1) return __builtin_nan("");
    a = log1p(2 * a / (1 - a)) / 2;
    return x < 0 ? -a : a;
}
double cbrt(double x) {
    if (x != x || x == 0 || __builtin_isinf(x)) return x;
    double a = __builtin_fabs(x), r = pow(a, 1.0 / 3);
    r -= (r - a / (r * r)) / 3;
    return x < 0 ? -r : r;
}
double hypot(double x, double y) {
    x = __builtin_fabs(x), y = __builtin_fabs(y);
    if (__builtin_isinf(x) || __builtin_isinf(y)) return __builtin_inf();
    __asm__ volatile("fldl %0\nfmull %0\nfldl %1\nfmull %1\nfaddp\nfsqrt\nfstpl %0\n" : "+m"(x) : "m"(y) : "st", "st(1)");
    return x;
}
double trunc(double x) { return x < 0 ? -floor(-x) : floor(x); }
