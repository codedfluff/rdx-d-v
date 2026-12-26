/* web/js_string.c - JavaScript's String and RegExp: their constructors and
   methods (the matching itself is in js_regex.c). Part of the browser. */

/* ---------------------------------------------------------------- helpers */

static int to_length(Value v, double *out) {
    double d;
    TRY(to_number(v, &d));
    d = is_nan(d) ? 0 : js_trunc(d);
    *out = d <= 0 ? 0 : d > 9007199254740991.0 ? 9007199254740991.0 : d;
    return C_NORMAL;
}

static int to_integer(Value v, double *out) {
    double d;
    TRY(to_number(v, &d));
    *out = is_nan(d) ? 0 : js_trunc(d) + 0.0;
    return C_NORMAL;
}

static double clamp(double d, double lo, double hi) { return d < lo ? lo : d > hi ? hi : d; }

/* Units [from, to) of s, onto a buffer. */
static void buf_units(Buf *b, JsStr *s, int from, int to) {
    if (to <= from) return;
    if (str_is_ascii(s)) {
        buf_add(b, s->s + from, to - from);
        return;
    }
    const unsigned short *w = str_wide(s);
    for (int i = from; i < to; i++) {
        unsigned c = w[i];
        if (c < 128) {
            buf_ch(b, (char)c);
            continue;
        }
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < to && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (w[++i] - 0xDC00u);
        put_utf8(b, c);
    }
}

/* Where t is in s, at or after `from`; -1 if nowhere. */
static int find_text(JsStr *s, JsStr *t, int from) {
    int n = str_units(s), m = str_units(t);
    if (from < 0) from = 0;
    if (from + m > n) return -1;
    if (!m) return from;
    if (str_is_ascii(s)) {
        if (!str_is_ascii(t)) return -1;
        const char *p = s->s + from, *last = s->s + n - m;
        while (p <= last) {
            p = memchr(p, t->s[0], (size_t)(last - p + 1));
            if (!p) return -1;
            if (!memcmp(p, t->s, (size_t)m)) return (int)(p - s->s);
            p++;
        }
        return -1;
    }
    const unsigned short *w = str_wide(s);
    unsigned first = str_unit(t, 0);
    for (int i = from; i + m <= n; i++) {
        if (w[i] != first) continue;
        int k = 1;
        while (k < m && w[i + k] == str_unit(t, k)) k++;
        if (k == m) return i;
    }
    return -1;
}

static int text_at(JsStr *s, JsStr *t, int at) {
    int m = str_units(t);
    if (at < 0 || at + m > str_units(s)) return 0;
    if (str_is_ascii(s) && str_is_ascii(t)) return !memcmp(s->s + at, t->s, (size_t)m);
    for (int k = 0; k < m; k++)
        if (str_unit(s, at + k) != str_unit(t, k)) return 0;
    return 1;
}

static int this_string(Value this_v, JsStr **out) {
    if (this_v.t == V_STR) {
        *out = this_v.u.s;
        return C_NORMAL;
    }
    if (is_nullish(this_v)) return throw_type("String method called on null or undefined", NULL, NULL);
    return to_string(this_v, out);
}

static JsStr *well_known(const char *name) { return intern_c(name); }

/* Does the value count as a regular expression? (Symbol.match says, else its kind) */
static int is_regexp(Value v, int *yes) {
    *yes = 0;
    if (v.t != V_OBJ) return C_NORMAL;
    static JsStr *key;
    if (!key) key = well_known("@@match");
    Value m;
    TRY(get_value(v, key, &m));
    *yes = m.t != V_UNDEF ? to_boolean(m) : v.u.o->cls == CL_REGEXP;
    return C_NORMAL;
}

/* v[key] if it is a function; undefined if there is none. */
static int get_method(Value v, JsStr *key, Value *out) {
    TRY(get_value(v, key, out));
    if (is_nullish(*out)) *out = v_undef();
    else if (!is_callable(*out)) return throw_type("property is not a function", NULL, NULL);
    return C_NORMAL;
}

/* ================================================================ String */

NATIVE(string_ctor) {
    UNUSED;
    JsStr *s = S_empty;
    if (argc && args[0].t == V_SYM && !native_new_target) { /* String(symbol) is allowed: "Symbol(description)" */
        int has;
        JsStr *d = symbol_description(args[0].u.s, &has);
        Buf b = {0};
        buf_c(&b, "Symbol(");
        if (has) buf_add(&b, d->s, d->len);
        buf_ch(&b, ')');
        *ret = v_str(buf_done(&b));
        return C_NORMAL;
    }
    if (argc) TRY(to_string(args[0], &s));
    if (native_new_target) {
        JsObj *o = obj_new_raw(CL_STRING, StringProto);
        o->this_val = v_str(s);
        *ret = v_obj(o);
    } else {
        *ret = v_str(s);
    }
    return C_NORMAL;
}

/* magic: 0 fromCharCode, 1 fromCodePoint */
NATIVE(string_from_char_code) {
    UNUSED;
    Buf b = {0};
    for (int i = 0; i < argc; i++) {
        double d;
        int r = to_number(args[i], &d);
        if (r != C_NORMAL) {
            free(b.p);
            return r;
        }
        unsigned code;
        if ((self->magic & 0xFFFF) == 0) {
            code = (unsigned)to_uint32(d) & 0xFFFF;
        } else if (is_nan(d) || d < 0 || d > UNI_LAST || d != js_trunc(d)) {
            free(b.p);
            return throw_error(RangeErrorProto, "Invalid code point");
        } else {
            code = (unsigned)d;
        }
        put_utf8(&b, code);
    }
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(string_to_string) {
    UNUSED;
    if (this_v.t == V_STR) *ret = this_v;
    else if (this_v.t == V_OBJ && this_v.u.o->cls == CL_STRING && this_v.u.o->this_val.t == V_STR) *ret = this_v.u.o->this_val;
    else return throw_type("String.prototype.toString requires that 'this' be a String", NULL, NULL);
    return C_NORMAL;
}

/* magic: 0 charAt, 1 charCodeAt, 2 at, 3 codePointAt */
NATIVE(string_char_at) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    double i;
    TRY(arg_int(args, argc, 0, 0, &i));
    int mode = self->magic & 0xFFFF, n = str_units(s);
    if (mode == 2 && i < 0) i += n;
    if (i < 0 || i >= n) {
        *ret = mode == 0 ? v_str(S_empty) : mode == 1 ? v_num(js_nan()) : v_undef();
        return C_NORMAL;
    }
    int at = (int)i;
    if (mode == 0 || mode == 2) {
        *ret = v_str(str_sub(s, at, at + 1));
        return C_NORMAL;
    }
    unsigned c = str_unit(s, at);
    if (mode == 3 && str_pair_at(s, at) == 2) c = 0x10000 + ((c - 0xD800) << 10) + (str_unit(s, at + 1) - 0xDC00);
    *ret = v_num(c);
    return C_NORMAL;
}

/* magic: 0 indexOf, 1 lastIndexOf, 2 includes, 3 startsWith, 4 endsWith */
NATIVE(string_index_of) {
    UNUSED;
    JsStr *s, *t;
    TRY(this_string(this_v, &s));
    int mode = self->magic & 0xFFFF;
    if (mode >= 2) {
        int re;
        TRY(is_regexp(ARG(0), &re));
        if (re) return throw_type("First argument must not be a regular expression", NULL, NULL);
    }
    TRY(to_string(ARG(0), &t));
    int n = str_units(s), m = str_units(t);
    double pos;
    if (mode == 1) {
        TRY(to_number(ARG(1), &pos));
        pos = is_nan(pos) ? js_inf() : js_trunc(pos);
        if (n < m) {
            *ret = v_num(-1);
            return C_NORMAL;
        }
        int i = (int)clamp(pos, 0, n - m);
        while (i >= 0 && !text_at(s, t, i)) i--;
        *ret = v_num(i);
        return C_NORMAL;
    }
    TRY(arg_int(args, argc, 1, mode == 4 ? n : 0, &pos));
    int at = (int)clamp(pos, 0, n);
    if (mode == 0) *ret = v_num(find_text(s, t, at));
    else if (mode == 2) *ret = v_bool(find_text(s, t, at) >= 0);
    else *ret = v_bool(text_at(s, t, mode == 3 ? at : at - m));
    return C_NORMAL;
}

/* magic: 0 slice, 1 substring, 2 substr */
NATIVE(string_slice) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    double a, b;
    int mode = self->magic & 0xFFFF, n = str_units(s), from, to;
    TRY(arg_int(args, argc, 0, 0, &a));
    TRY(arg_int(args, argc, 1, n, &b));
    if (mode == 1) {
        from = (int)clamp(a, 0, n);
        to = (int)clamp(b, 0, n);
        if (from > to) {
            int t = from;
            from = to;
            to = t;
        }
    } else {
        from = rel_index(a, n);
        to = mode == 0 ? rel_index(b, n) : from + (int)clamp(b, 0, n - from);
    }
    *ret = v_str(str_sub(s, from, to));
    return C_NORMAL;
}

static int uni_is(const char *property, int len, unsigned c) {
    CSet s = {0};
    uni_property(&s, property, len, NULL, 0);
    int r = cset_has(&s, c);
    free(s.r);
    return r;
}

/* Is the capital sigma at unit i the last letter of a word? */
static int final_sigma(JsStr *s, int i) {
    int before = 0;
    for (int side = 0; side < 2; side++) {
        int k = side ? i + 1 : i - 1, n = str_units(s);
        while (k >= 0 && k < n && uni_is("Case_Ignorable", 14, str_unit(s, k))) k += side ? 1 : -1;
        int cased = k >= 0 && k < n && uni_is("Cased", 5, str_unit(s, k));
        if (side) return before && !cased;
        before = cased;
    }
    return 0;
}

static JsStr *str_case(JsStr *s, int lower) {
    int i = 0;
    if (str_is_ascii(s)) {
        char a = lower ? 'A' : 'a', z = lower ? 'Z' : 'z';
        while (i < s->len && !(s->s[i] >= a && s->s[i] <= z)) i++;
        if (i == s->len) return s; /* (nothing to change) */
        JsStr *r = str_new(s->s, s->len);
        if (r->len != s->len) return r;
        r->units = r->len + 1;
        for (; i < r->len; i++)
            if (r->s[i] >= a && r->s[i] <= z) r->s[i] ^= 32;
        return r;
    }
    Buf b = {0};
    int unit = 0;
    while (i < s->len) {
        unsigned c;
        i += js_utf8_next(s->s + i, s->len - i, &c);
        const UniText *more = lower || c < 128 ? NULL : uni_text(UNI_SPECIAL, COUNT_OF(UNI_SPECIAL), c);
        if (more) buf_c(&b, more->to);
        else if (lower && c == 0x130) buf_c(&b, "i\xCC\x87");
        else if (lower && c == 0x3A3) put_utf8(&b, final_sigma(s, unit) ? 0x3C2 : 0x3C3);
        else put_utf8(&b, lower ? uni_lower(c) : uni_upper(c));
        unit += c > 0xFFFF ? 2 : 1;
    }
    return buf_done(&b);
}

/* magic: 0 upper, 1 lower */
NATIVE(string_case) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    *ret = v_str(str_case(s, self->magic & 0xFFFF));
    return C_NORMAL;
}

/* magic: 0 trim, 1 trimStart, 2 trimEnd */
NATIVE(string_trim) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    int a = 0, b = str_units(s), mode = self->magic & 0xFFFF;
    if (mode != 2)
        while (a < b && is_js_space(str_unit(s, a))) a++;
    if (mode != 1)
        while (b > a && is_js_space(str_unit(s, b - 1))) b--;
    *ret = v_str(str_sub(s, a, b));
    return C_NORMAL;
}

/* magic: 0 padStart, 1 padEnd */
NATIVE(string_pad) {
    UNUSED;
    JsStr *s, *fill = NULL;
    TRY(this_string(this_v, &s));
    double target;
    TRY(to_length(ARG(0), &target));
    int n = str_units(s);
    if (target > n && ARG(1).t != V_UNDEF) TRY(to_string(ARG(1), &fill));
    if (target <= n || (fill && !fill->len)) {
        *ret = v_str(s);
        return C_NORMAL;
    }
    if (target > 100000000) return throw_error(RangeErrorProto, "Invalid string length");
    if (!fill) fill = intern_c(" ");
    Buf b = {0};
    int need = (int)target - n, m = str_units(fill);
    if ((self->magic & 0xFFFF) == 1) buf_add(&b, s->s, s->len);
    for (; need >= m; need -= m) buf_add(&b, fill->s, fill->len);
    buf_units(&b, fill, 0, need);
    if ((self->magic & 0xFFFF) == 0) buf_add(&b, s->s, s->len);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(string_repeat) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    double n;
    TRY(to_integer(ARG(0), &n));
    if (n < 0 || n == js_inf()) return throw_error(RangeErrorProto, "Invalid count value");
    if (!s->len || n == 0) {
        *ret = v_str(S_empty);
        return C_NORMAL;
    }
    if ((double)s->len * n > 300000000) return throw_error(RangeErrorProto, "Invalid string length");
    if (s->len == 1) {
        JsStr *r = str_new(NULL, (int)n);
        memset(r->s, s->s[0], (size_t)r->len);
        *ret = v_str(r);
        return C_NORMAL;
    }
    Buf b = {0};
    for (int i = 0; i < (int)n; i++) buf_add(&b, s->s, s->len);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(string_concat) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    for (int i = 0; i < argc; i++) {
        JsStr *t;
        TRY(to_string(args[i], &t));
        s = str_concat(s, t);
    }
    *ret = v_str(s);
    return C_NORMAL;
}

/* magic: 0 isWellFormed, 1 toWellFormed (no half of a surrogate pair on its own) */
NATIVE(string_well_formed) {
    UNUSED;
    JsStr *s;
    TRY(this_string(this_v, &s));
    Buf b = {0};
    int ok = 1;
    for (int i = 0; i < s->len && !str_is_ascii(s);) {
        unsigned c;
        i += js_utf8_next(s->s + i, s->len - i, &c);
        if (c >= 0xD800 && c < 0xE000) ok = 0, c = 0xFFFD;
        put_utf8(&b, c);
    }
    if (ok) free(b.p);
    *ret = (self->magic & 0xFFFF) == 0 ? v_bool(ok) : v_str(ok ? s : buf_done(&b));
    return C_NORMAL;
}

/* ---- normalize() and localeCompare() */

static int uni_rank(unsigned c) { /* a combining mark's place in order; 0: not one */
    if (c < 0x300) return 0;
    int lo = 0, hi = COUNT_OF(UNI_MARKS) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (c < UNI_MARKS[mid].start) hi = mid - 1;
        else if (c >= UNI_MARKS[mid].start + UNI_MARKS[mid].count) lo = mid + 1;
        else return (int)UNI_MARKS[mid].rank;
    }
    return 0;
}

static unsigned uni_compose(unsigned a, unsigned b) { /* 0: they do not go together */
    if (a >= 0x1100 && a < 0x1113 && b >= 0x1161 && b < 0x1176) return 0xAC00 + ((a - 0x1100) * 21 + (b - 0x1161)) * 28;
    if (a >= 0xAC00 && a < 0xD7A4 && (a - 0xAC00) % 28 == 0 && b > 0x11A7 && b < 0x11C3) return a + (b - 0x11A7);
    int lo = 0, hi = COUNT_OF(UNI_PAIRS) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const UniPair *p = &UNI_PAIRS[mid];
        if (p->a == a && p->b == b) return p->to;
        if (p->a < a || (p->a == a && p->b < b)) lo = mid + 1;
        else hi = mid - 1;
    }
    return 0;
}

/* A string's characters, taken apart (compat: the look-alikes too) and put
   in order, then put together again if compose. *out is malloc'd. */
static int uni_normalize(JsStr *s, int compose, int compat, unsigned **out) {
    int cap = s->len + 32, n = 0;
    unsigned *a = malloc(sizeof(unsigned) * (size_t)cap);
    *out = a;
    if (!a) return 0;
    for (int i = 0; i < s->len;) {
        unsigned c;
        i += js_utf8_next(s->s + i, s->len - i, &c);
        if (n + 32 > cap) {
            unsigned *more = realloc(a, sizeof(unsigned) * (size_t)(cap * 2));
            if (!more) break;
            a = *out = more;
            cap *= 2;
        }
        const UniText *t = c < 0xA0 ? NULL : compat ? uni_text(UNI_NFKD, COUNT_OF(UNI_NFKD), c) : NULL;
        if (!t && c >= 0xA0) t = uni_text(UNI_NFD, COUNT_OF(UNI_NFD), c);
        if (c >= 0xAC00 && c < 0xD7A4) {
            unsigned k = c - 0xAC00;
            a[n++] = 0x1100 + k / 588;
            a[n++] = 0x1161 + k % 588 / 28;
            if (k % 28) a[n++] = 0x11A7 + k % 28;
        } else if (t) {
            int len = (int)strlen(t->to);
            for (int k = 0; k < len;) k += js_utf8_next(t->to + k, len - k, &a[n++]);
        } else {
            a[n++] = c;
        }
    }
    for (int i = 1; i < n; i++) {
        int r = uni_rank(a[i]), k = i;
        unsigned c = a[i];
        if (!r) continue;
        while (k > 0 && uni_rank(a[k - 1]) > r) a[k] = a[k - 1], k--;
        a[k] = c;
    }
    if (!compose) return n;
    int at = -1, last = 0, k = 0; /* the character marks join, the rank of the mark before */
    for (int i = 0; i < n; i++) {
        int r = uni_rank(a[i]);
        unsigned c = at >= 0 && (last < r || last == 0) && (last != 0 || k == at + 1) ? uni_compose(a[at], a[i]) : 0;
        if (c) {
            a[at] = c;
            continue;
        }
        if (!r) at = k, last = 0;
        else last = r;
        a[k++] = a[i];
    }
    return k;
}

NATIVE(string_normalize) {
    UNUSED;
    JsStr *s, *form = NULL;
    TRY(this_string(this_v, &s));
    if (ARG(0).t != V_UNDEF) TRY(to_string(ARG(0), &form));
    int compose = 1, compat = 0;
    if (form) {
        if (!strcmp(form->s, "NFC")) compose = 1;
        else if (!strcmp(form->s, "NFD")) compose = 0;
        else if (!strcmp(form->s, "NFKC")) compat = 1;
        else if (!strcmp(form->s, "NFKD")) compose = 0, compat = 1;
        else return throw_error(RangeErrorProto, "The normalization form should be one of NFC, NFD, NFKC, NFKD.");
    }
    *ret = v_str(s);
    if (str_is_ascii(s)) return C_NORMAL;
    unsigned *a;
    int n = uni_normalize(s, compose, compat, &a);
    Buf b = {0};
    for (int i = 0; i < n; i++) put_utf8(&b, a[i]);
    free(a);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* Where a character sorts: spaces, punctuation, symbols, digits, letters. 0: not looked at */
static unsigned sort_weight(unsigned c) {
    static const char order[] = "\t\n\v\f\r _-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$0123456789";
    if (c < 128) {
        if (c >= 'a' && c <= 'z') return c + 256;
        if (c >= 'A' && c <= 'Z') return c + 32 + 256;
        const char *p = c ? strchr(order, (int)c) : NULL;
        return p ? (unsigned)(p - order) + 1 : 0;
    }
    if (uni_rank(c)) return 0;
    if (c < 0xC0) return 100 + (c - 0x80);
    return uni_lower(c) + 256;
}

static int locale_compare(JsStr *s, JsStr *t) {
    if (str_eq(s, t)) return 0;
    unsigned *a, *b;
    int n = uni_normalize(s, 0, 0, &a), m = uni_normalize(t, 0, 0, &b), r = 0;
    for (int pass = 0; pass < 3 && !r && a && b; pass++) { /* the letters, then their accents, then their case */
        int i = 0, j = 0;
        for (;;) {
            unsigned x = 0, y = 0;
            if (pass == 1) {
                while (i < n && !uni_rank(a[i]) && sort_weight(a[i])) i++;
                while (j < m && !uni_rank(b[j]) && sort_weight(b[j])) j++;
                /* (an accent comes after the same letter without, wherever in the word) */
                int li = i, lj = j;
                x = i < n ? (unsigned)(0x200000 - li) : 0;
                y = j < m ? (unsigned)(0x200000 - lj) : 0;
                if (x == y && i < n) x = a[i], y = b[j];
            } else {
                while (i < n && !sort_weight(a[i])) i++;
                while (j < m && !sort_weight(b[j])) j++;
                if (i < n) x = pass == 0 ? sort_weight(a[i]) : uni_lower(a[i]) != a[i] ? 2 : 1;
                if (j < m) y = pass == 0 ? sort_weight(b[j]) : uni_lower(b[j]) != b[j] ? 2 : 1;
            }
            if (x != y) {
                r = x < y ? -1 : 1;
                break;
            }
            if (i >= n || j >= m) break;
            i++;
            j++;
        }
    }
    free(a);
    free(b);
    return r;
}

NATIVE(string_locale_compare) {
    UNUSED;
    JsStr *s, *t;
    TRY(this_string(this_v, &s));
    TRY(to_string(ARG(0), &t));
    *ret = v_num(locale_compare(s, t));
    return C_NORMAL;
}

/* ================================================================ RegExp objects */

/* this_val: the pattern; extra: the compiled Regex; lastIndex is always the first property */
static JsObj *regexp_new(JsStr *pattern, JsStr *flags, char *error) {
    const char *why = NULL;
    Regex *re = regex_compile(pattern, flags, &why);
    if (!re) {
        if (why && !strcmp(why, "Invalid flags")) {
            strcpy(error, "Invalid flags supplied to RegExp constructor '");
            strncat_safe(error, flags->s, 30);
            strncat_safe(error, "'", 2);
            return NULL;
        }
        strcpy(error, "Invalid regular expression: /");
        strncat_safe(error, pattern->s, 60);
        strncat_safe(error, "/", 2);
        strncat_safe(error, flags->s, 10);
        strncat_safe(error, ": ", 3);
        strncat_safe(error, why ? why : "error", 50);
        return NULL;
    }
    JsObj *o = obj_new_raw(CL_REGEXP, RegExpProto);
    o->extra = re;
    o->this_val = v_str(pattern);
    prop_set_raw(o, S_lastIndex, v_num(0), P_HIDDEN | P_LOCKED);
    return o;
}

static JsObj *RegExpCtor, *regexp_exec_fn; /* as they were made */
static Prop regexp_flags_prop;

/* Nothing about this RegExp has been changed by the page, so the methods
   may take the short way instead of asking for everything by name. */
static int regexp_plain(JsObj *o) {
    if (o->cls != CL_REGEXP || o->proto != RegExpProto || o->nprops != 1) return 0;
    static JsStr *exec, *flags;
    if (!exec) {
        exec = intern_c("exec");
        flags = intern_c("flags");
    }
    Prop *p = own_prop(RegExpProto, exec), *f = own_prop(RegExpProto, flags);
    return p && p->v.t == V_OBJ && p->v.u.o == regexp_exec_fn && f && f->get == regexp_flags_prop.get;
}

/* new RegExp(pattern, flags), by its name: for what the string methods make */
static int regexp_create(Value pattern, Value flags, Value *out) {
    JsStr *p = S_empty, *f = S_empty;
    if (pattern.t != V_UNDEF) TRY(to_string(pattern, &p));
    if (flags.t != V_UNDEF) TRY(to_string(flags, &f));
    char error[200];
    JsObj *re = regexp_new(p, f, error);
    if (!re) return throw_error(SyntaxErrorProto, error);
    *out = v_obj(re);
    return C_NORMAL;
}

static JsStr *regex_flags_text(const Regex *re) {
    char t[10];
    int n = 0;
    if (re->indices) t[n++] = 'd';
    if (re->global) t[n++] = 'g';
    if (re->icase) t[n++] = 'i';
    if (re->multiline) t[n++] = 'm';
    if (re->dotall) t[n++] = 's';
    if (re->unicode && !re->sets_mode) t[n++] = 'u';
    if (re->sets_mode) t[n++] = 'v';
    if (re->sticky) t[n++] = 'y';
    t[n] = 0;
    return intern_c(t);
}

NATIVE(regexp_ctor) {
    UNUSED;
    Value p = ARG(0), fl = ARG(1);
    int like;
    TRY(is_regexp(p, &like));
    if (!native_new_target && like && fl.t == V_UNDEF) {
        Value c;
        TRY(get_value(p, S_constructor, &c));
        if (c.t == V_OBJ && c.u.o == self) {
            *ret = p;
            return C_NORMAL;
        }
    }
    if (p.t == V_OBJ && p.u.o->cls == CL_REGEXP) {
        if (fl.t == V_UNDEF) fl = v_str(regex_flags_text(p.u.o->extra));
        p = p.u.o->this_val;
    } else if (like) {
        Value src = v_undef();
        TRY(get_value(p, intern_c("source"), &src));
        if (fl.t == V_UNDEF) TRY(get_value(p, intern_c("flags"), &fl));
        p = src;
    }
    return regexp_create(p, fl, ret);
}

static int this_regexp(Value this_v, const char *what, JsObj **out) {
    if (this_v.t != V_OBJ || this_v.u.o->cls != CL_REGEXP) return throw_type("RegExp.prototype.", what, " requires that 'this' be a RegExp object");
    *out = this_v.u.o;
    return C_NORMAL;
}

NATIVE(regexp_compile) {
    UNUSED;
    JsObj *o;
    TRY(this_regexp(this_v, "compile", &o));
    Value p = ARG(0), fl = ARG(1), made;
    if (p.t == V_OBJ && p.u.o->cls == CL_REGEXP) {
        if (fl.t != V_UNDEF) return throw_type("Invalid flags", NULL, NULL);
        fl = v_str(regex_flags_text(p.u.o->extra));
        p = p.u.o->this_val;
    }
    TRY(regexp_create(p, fl, &made));
    Regex *old = o->extra;
    o->extra = made.u.o->extra;
    made.u.o->extra = old;
    o->this_val = made.u.o->this_val;
    *ret = this_v;
    return put_strict(this_v, S_lastIndex, v_num(0));
}

/* The getters: 0 source, 1 flags, or the letter of a flag */
NATIVE(regexp_info) {
    UNUSED;
    int which = self->magic & 0xFFFF;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype getter called on a non-object", NULL, NULL);
    JsObj *o = this_v.u.o;
    if (which == 1) {
        if (regexp_plain(o)) {
            *ret = v_str(regex_flags_text(o->extra));
            return C_NORMAL;
        }
        static const char *names[] = {"hasIndices", "global", "ignoreCase", "multiline", "dotAll", "unicode", "unicodeSets", "sticky"};
        char t[10];
        int n = 0;
        for (int i = 0; i < 8; i++) {
            Value v;
            TRY(get_value(this_v, intern_c(names[i]), &v));
            if (to_boolean(v)) t[n++] = "dgimsuvy"[i];
        }
        t[n] = 0;
        *ret = v_str(str_c(t));
        return C_NORMAL;
    }
    if (o->cls != CL_REGEXP) {
        if (o != RegExpProto) return throw_type("RegExp.prototype getter called on an object that is not a RegExp", NULL, NULL);
        *ret = which ? v_undef() : v_str(intern_c("(?:)"));
        return C_NORMAL;
    }
    const Regex *re = o->extra;
    switch (which) {
    case 'd': *ret = v_bool(re->indices); return C_NORMAL;
    case 'g': *ret = v_bool(re->global); return C_NORMAL;
    case 'i': *ret = v_bool(re->icase); return C_NORMAL;
    case 'm': *ret = v_bool(re->multiline); return C_NORMAL;
    case 's': *ret = v_bool(re->dotall); return C_NORMAL;
    case 'u': *ret = v_bool(re->unicode && !re->sets_mode); return C_NORMAL;
    case 'v': *ret = v_bool(re->sets_mode); return C_NORMAL;
    case 'y': *ret = v_bool(re->sticky); return C_NORMAL;
    }
    JsStr *s = o->this_val.u.s; /* the source, as it could be written between slashes */
    if (!s->len) {
        *ret = v_str(intern_c("(?:)"));
        return C_NORMAL;
    }
    int plain = 1;
    for (int i = 0; i < s->len && plain; i++) plain = s->s[i] != '/' && s->s[i] != '\n' && s->s[i] != '\r' && (unsigned char)s->s[i] != 0xE2;
    *ret = v_str(s);
    if (plain) return C_NORMAL;
    Buf b = {0};
    int in_class = 0;
    for (int i = 0; i < s->len; i++) {
        char c = s->s[i];
        if (c == '\\' && i + 1 < s->len) {
            char next = s->s[i + 1];
            if (next != '\n' && next != '\r') {
                buf_add(&b, s->s + i, 2);
                i++;
                continue;
            }
            i++; /* (an escaped line end is just written as one) */
            c = next;
        }
        if (c == '[') in_class = 1;
        else if (c == ']') in_class = 0;
        if (c == '/' && !in_class) buf_c(&b, "\\/");
        else if (c == '\n') buf_c(&b, "\\n");
        else if (c == '\r') buf_c(&b, "\\r");
        else if ((unsigned char)c == 0xE2 && i + 2 < s->len && (unsigned char)s->s[i + 1] == 0x80 && ((unsigned char)s->s[i + 2] & 0xFE) == 0xA8) {
            buf_c(&b, (unsigned char)s->s[i + 2] == 0xA8 ? "\\u2028" : "\\u2029");
            i += 2;
        } else buf_ch(&b, c);
    }
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* RegExp.$1-$9 (magic 1-9), lastMatch (0), leftContext (10), rightContext (11), input (12), lastParen (13) */
NATIVE(regexp_legacy) {
    UNUSED;
    int which = self->magic & 0xFFFF;
    *ret = v_str(S_empty);
    if (!legacy_text) return C_NORMAL;
    int from = 0, to = 0, len = str_units(legacy_text);
    if (which <= 9) {
        if (which > legacy_groups) return C_NORMAL;
        from = legacy_caps[2 * which];
        to = legacy_caps[2 * which + 1];
    } else if (which == 10) {
        to = legacy_caps[0];
    } else if (which == 11) {
        from = legacy_caps[1];
        to = len;
    } else if (which == 12) {
        to = len;
    } else if (legacy_groups > 0) {
        from = legacy_caps[2 * legacy_groups];
        to = legacy_caps[2 * legacy_groups + 1];
    }
    if (from < 0 || to < from || to > len) return C_NORMAL;
    *ret = v_str(str_sub(legacy_text, from, to));
    return C_NORMAL;
}

/* Room for a match's groups. */
typedef struct {
    int small[40], *at;
} Caps;

static int caps_make(Caps *c, const Regex *re) {
    c->at = re->groups < 20 ? c->small : malloc(sizeof(int) * (size_t)(2 * re->groups + 2));
    return c->at ? C_NORMAL : throw_error(RangeErrorProto, "out of memory");
}
static void caps_free(Caps *c) {
    if (c->at != c->small) free(c->at);
}

static Value cap_value(JsStr *s, const int *caps, int g) { return caps[2 * g] < 0 ? v_undef() : v_str(str_sub(s, caps[2 * g], caps[2 * g + 1])); }

/* The named groups' values as an object: values of `items` by group number. */
static JsObj *named_groups(const Regex *re, JsObj *items) {
    JsObj *groups = obj_new_raw(CL_OBJECT, NULL);
    for (int g = 1; g <= re->groups; g++) {
        if (!re->names[g]) continue;
        JsStr *key = intern_c(re->names[g]);
        Prop *p = own_prop(groups, key);
        if (!p || items->arr[g].t != V_UNDEF) prop_set_raw(groups, key, items->arr[g], 0);
    }
    return groups;
}

static JsObj *match_array(const Regex *re, JsStr *s, const int *caps) {
    JsObj *m = new_array(re->groups + 1);
    for (int g = 0; g <= re->groups; g++) arr_push(m, cap_value(s, caps, g));
    prop_set_raw(m, S_index, v_num(caps[0]), 0);
    prop_set_raw(m, S_input, v_str(s), 0);
    prop_set_raw(m, intern_c("groups"), re->named ? v_obj(named_groups(re, m)) : v_undef(), 0);
    if (re->indices) {
        JsObj *ind = new_array(re->groups + 1);
        prop_set_raw(m, intern_c("indices"), v_obj(ind), 0);
        for (int g = 0; g <= re->groups; g++) {
            if (caps[2 * g] < 0) {
                arr_push(ind, v_undef());
                continue;
            }
            JsObj *pair = new_array(2);
            arr_push(pair, v_num(caps[2 * g]));
            arr_push(pair, v_num(caps[2 * g + 1]));
            arr_push(ind, v_obj(pair));
        }
        prop_set_raw(ind, intern_c("groups"), re->named ? v_obj(named_groups(re, ind)) : v_undef(), 0);
    }
    return m;
}

/* What exec() does: *found, and the groups in caps (made here, to be freed). */
static int regexp_step(JsObj *ro, JsStr *s, Caps *caps, int *found) {
    const Regex *re = ro->extra;
    int use_last = re->global || re->sticky;
    double last;
    Value li = ro->props[0].v;
    if (li.t == V_NUM) last = is_nan(li.u.n) || li.u.n < 0 ? 0 : js_trunc(li.u.n);
    else TRY(to_length(li, &last));
    re = ro->extra; /* (asking for lastIndex may have run anything) */
    if (!use_last) last = 0;
    *found = 0;
    TRY(caps_make(caps, re));
    if (last <= str_units(s)) *found = regex_exec(re, s, (int)last, re->sticky, caps->at);
    if (use_last) {
        double next = *found ? caps->at[1] : 0;
        if (ro->props[0].flags & P_READONLY) {
            caps_free(caps);
            return throw_type("Cannot assign to read only property 'lastIndex' of object", NULL, NULL);
        }
        ro->props[0].v = v_num(next);
    }
    return C_NORMAL;
}

static int regexp_run(JsObj *ro, JsStr *s, Value *out) {
    Caps caps;
    int found;
    TRY(regexp_step(ro, s, &caps, &found));
    *out = found ? v_obj(match_array(ro->extra, s, caps.at)) : v_null();
    caps_free(&caps);
    return C_NORMAL;
}

/* R.exec(s), whatever R's exec is. */
static int regexp_exec_any(Value r, JsStr *s, Value *out) {
    static JsStr *exec;
    if (!exec) exec = intern_c("exec");
    Value f;
    TRY(get_value(r, exec, &f));
    if (is_callable(f) && !(f.u.o == regexp_exec_fn && r.u.o->cls == CL_REGEXP)) {
        Value a = v_str(s);
        TRY(call_function(f.u.o, r, &a, 1, out));
        if (out->t != V_OBJ && out->t != V_NULL) return throw_type("object null or function expected", NULL, NULL);
        return C_NORMAL;
    }
    JsObj *ro;
    TRY(this_regexp(r, "exec", &ro));
    return regexp_run(ro, s, out);
}

/* magic: 0 exec, 1 test */
NATIVE(regexp_exec) {
    UNUSED;
    JsStr *s;
    JsObj *ro;
    if (self->magic & 0xFFFF) {
        if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.test called on a non-object", NULL, NULL);
        TRY(to_string(ARG(0), &s));
        if (regexp_plain(this_v.u.o)) {
            Caps caps;
            int found;
            TRY(regexp_step(this_v.u.o, s, &caps, &found));
            caps_free(&caps);
            *ret = v_bool(found);
            return C_NORMAL;
        }
        TRY(regexp_exec_any(this_v, s, ret));
        *ret = v_bool(ret->t != V_NULL);
        return C_NORMAL;
    }
    TRY(this_regexp(this_v, "exec", &ro));
    TRY(to_string(ARG(0), &s));
    return regexp_run(ro, s, ret);
}

NATIVE(regexp_to_string) {
    UNUSED;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.toString called on a non-object", NULL, NULL);
    Value src, flags;
    JsStr *a, *b;
    TRY(get_value(this_v, intern_c("source"), &src));
    TRY(to_string(src, &a));
    TRY(get_value(this_v, intern_c("flags"), &flags));
    TRY(to_string(flags, &b));
    JsStr *slash = intern_c("/");
    *ret = v_str(str_concat(str_concat(slash, a), str_concat(slash, b)));
    return C_NORMAL;
}

/* The index after i: past a whole pair with the u flag. */
static double advance_index(JsStr *s, double i, int unicode) {
    return i + (unicode && i < str_units(s) ? str_pair_at(s, (int)i) : 1);
}

/* A replacement's text with $1, $&, $<name> ... filled in. caps[0] is the
   match, then the groups (undefined: not matched). */
static int expand_replacement(Buf *b, JsStr *rep, JsStr *s, int at, Value *caps, int ncaps, Value named) {
    int len = rep->len;
    const char *p = rep->s;
    JsStr *matched = caps[0].u.s;
    for (int i = 0; i < len; i++) {
        const char *dollar = memchr(p + i, '$', (size_t)(len - i));
        int upto = dollar ? (int)(dollar - p) : len;
        buf_add(b, p + i, upto - i);
        i = upto;
        if (i >= len) break;
        char d = i + 1 < len ? p[i + 1] : 0;
        if (d == '$') {
            buf_ch(b, '$');
            i++;
        } else if (d == '&') {
            buf_add(b, matched->s, matched->len);
            i++;
        } else if (d == '`') {
            buf_units(b, s, 0, at);
            i++;
        } else if (d == '\'') {
            int from = at + str_units(matched);
            buf_units(b, s, from, str_units(s));
            i++;
        } else if (d >= '0' && d <= '9') {
            int g = d - '0', used = 1;
            if (i + 2 < len && p[i + 2] >= '0' && p[i + 2] <= '9' && g * 10 + (p[i + 2] - '0') < ncaps && g * 10 + (p[i + 2] - '0') > 0) {
                g = g * 10 + (p[i + 2] - '0');
                used = 2;
            }
            if (g >= 1 && g < ncaps) {
                if (caps[g].t == V_STR) buf_add(b, caps[g].u.s->s, caps[g].u.s->len);
                i += used;
            } else {
                buf_ch(b, '$');
            }
        } else if (d == '<' && named.t != V_UNDEF) {
            const char *end = memchr(p + i, '>', (size_t)(len - i));
            if (!end) {
                buf_ch(b, '$');
                continue;
            }
            Value v;
            JsStr *t;
            TRY(get_value(named, intern(p + i + 2, (int)(end - p) - i - 2), &v));
            if (v.t != V_UNDEF) {
                TRY(to_string(v, &t));
                buf_add(b, t->s, t->len);
            }
            i = (int)(end - p);
        } else {
            buf_ch(b, '$');
        }
    }
    return C_NORMAL;
}

/* One match's replacement, onto b. caps: the match and its groups. */
static int replace_one(Buf *b, JsStr *s, int at, Value *caps, int ncaps, Value named, Value fn, JsStr *text) {
    if (text) return expand_replacement(b, text, s, at, caps, ncaps, named);
    Value small[16], *a = ncaps + 3 <= 16 ? small : malloc(sizeof(Value) * (size_t)(ncaps + 3)), r;
    if (!a) return throw_error(RangeErrorProto, "out of memory");
    int n = 0;
    while (n < ncaps) a[n] = caps[n], n++;
    a[n++] = v_num(at);
    a[n++] = v_str(s);
    if (named.t != V_UNDEF) a[n++] = named;
    if (a != small) gc_extra_add(a, sizeof(Value) * (size_t)n);
    int code = call_function(fn.u.o, v_undef(), a, n, &r);
    free_args(a, small);
    JsStr *t;
    if (code == C_NORMAL) code = to_string(r, &t);
    if (code == C_NORMAL) buf_add(b, t->s, t->len);
    return code;
}

static int set_last_index(Value r, double i) { return put_strict(r, S_lastIndex, v_num(i)); }

/* RegExp.prototype[Symbol.replace](string, replacement) */
NATIVE(regexp_replace) {
    UNUSED;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.@@replace called on a non-object", NULL, NULL);
    JsStr *s, *text = NULL;
    Value rep = ARG(1);
    TRY(to_string(ARG(0), &s));
    if (!is_callable(rep)) TRY(to_string(rep, &text));
    Buf b = {0};
    int code = C_NORMAL, copied = 0, len = str_units(s);
    if (regexp_plain(this_v.u.o)) {
        JsObj *ro = this_v.u.o;
        Regex *re = ro->extra;
        double start = 0;
        if (re->global) TRY(set_last_index(this_v, 0));
        else if (re->sticky) TRY(to_length(ro->props[0].v, &start));
        Caps caps;
        TRY(caps_make(&caps, re));
        re->refs++; /* (compile() from a callback must not take it away) */
        int pos = start > len ? len + 1 : (int)start, last = 0;
        while (pos <= len && regex_exec(re, s, pos, re->sticky, caps.at)) {
            int at = caps.at[0], end = caps.at[1];
            last = end;
            buf_units(&b, s, copied, at);
            if (text && !memchr(text->s, '$', (size_t)text->len)) {
                buf_add(&b, text->s, text->len);
            } else {
                JsObj *m = new_array(re->groups + 1);
                for (int g = 0; g <= re->groups; g++) arr_push(m, cap_value(s, caps.at, g));
                code = replace_one(&b, s, at, m->arr, m->alen, re->named ? v_obj(named_groups(re, m)) : v_undef(), rep, text);
                if (code != C_NORMAL) break;
            }
            copied = end;
            pos = end > at ? end : (int)advance_index(s, end, re->unicode);
            if (!re->global) break;
        }
        int sticky = re->sticky && !re->global;
        caps_free(&caps);
        regex_free(re);
        if (code == C_NORMAL && sticky) code = set_last_index(this_v, last);
    } else {
        Value fl;
        JsStr *flags;
        TRY(get_value(this_v, intern_c("flags"), &fl));
        TRY(to_string(fl, &flags));
        int global = strchr(flags->s, 'g') != NULL, unicode = strchr(flags->s, 'u') || strchr(flags->s, 'v');
        if (global) TRY(set_last_index(this_v, 0));
        JsObj *results = new_array(0);
        for (;;) {
            Value m, v;
            JsStr *t;
            TRY(regexp_exec_any(this_v, s, &m));
            if (m.t == V_NULL) break;
            arr_push(results, m);
            if (!global) break;
            TRY(get_index(m, v_num(0), &v));
            TRY(to_string(v, &t));
            if (!t->len) {
                double li;
                TRY(get_value(this_v, S_lastIndex, &v));
                TRY(to_length(v, &li));
                TRY(set_last_index(this_v, advance_index(s, li, unicode)));
            }
        }
        for (int i = 0; i < results->alen && code == C_NORMAL; i++) {
            Value m = results->arr[i], v, named = v_undef();
            double n = 0, at = 0;
            JsStr *t;
            JsObj *caps = new_array(0);
            code = get_value(m, S_length, &v);
            if (code == C_NORMAL) code = to_length(v, &n);
            if (code == C_NORMAL) code = get_index(m, v_num(0), &v);
            if (code == C_NORMAL) code = to_string(v, &t);
            if (code != C_NORMAL) break;
            arr_push(caps, v_str(t));
            code = get_value(m, S_index, &v);
            if (code == C_NORMAL) code = to_integer(v, &at);
            if (code != C_NORMAL) break;
            at = clamp(at, 0, len);
            for (int k = 1; k < n && code == C_NORMAL; k++) {
                code = get_index(m, v_num(k), &v);
                if (code == C_NORMAL && v.t != V_UNDEF) {
                    code = to_string(v, &t);
                    v = v_str(t);
                }
                if (code == C_NORMAL) arr_push(caps, v);
            }
            if (code == C_NORMAL) code = get_value(m, intern_c("groups"), &named);
            if (code == C_NORMAL && text && named.t != V_UNDEF) code = to_object(named, &named);
            if (code != C_NORMAL) break;
            Buf one = {0};
            code = replace_one(&one, s, (int)at, caps->arr, caps->alen, named, rep, text);
            if (code == C_NORMAL && at >= copied) {
                buf_units(&b, s, copied, (int)at);
                buf_add(&b, one.p, one.len);
                double end = at + str_units(caps->arr[0].u.s);
                copied = end > len ? len : (int)end;
            }
            free(one.p);
        }
    }
    if (code != C_NORMAL) {
        free(b.p);
        return code;
    }
    if (!copied && !b.len) {
        *ret = v_str(s);
        return C_NORMAL;
    }
    buf_units(&b, s, copied, len);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

/* RegExp.prototype[Symbol.match](string) */
NATIVE(regexp_match) {
    UNUSED;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.@@match called on a non-object", NULL, NULL);
    JsStr *s, *flags;
    TRY(to_string(ARG(0), &s));
    if (regexp_plain(this_v.u.o)) {
        JsObj *ro = this_v.u.o;
        const Regex *re = ro->extra;
        if (!re->global) return regexp_run(ro, s, ret);
        TRY(set_last_index(this_v, 0));
        Caps caps;
        TRY(caps_make(&caps, re));
        JsObj *out = new_array(0);
        int pos = 0, len = str_units(s);
        while (pos <= len && regex_exec(re, s, pos, re->sticky, caps.at)) {
            arr_push(out, cap_value(s, caps.at, 0));
            pos = caps.at[1] > caps.at[0] ? caps.at[1] : (int)advance_index(s, caps.at[1], re->unicode);
        }
        caps_free(&caps);
        *ret = out->alen ? v_obj(out) : v_null();
        return C_NORMAL;
    }
    Value fl;
    TRY(get_value(this_v, intern_c("flags"), &fl));
    TRY(to_string(fl, &flags));
    if (!strchr(flags->s, 'g')) return regexp_exec_any(this_v, s, ret);
    int unicode = strchr(flags->s, 'u') || strchr(flags->s, 'v');
    TRY(set_last_index(this_v, 0));
    JsObj *out = new_array(0);
    for (;;) {
        Value m, v;
        JsStr *t;
        TRY(regexp_exec_any(this_v, s, &m));
        if (m.t == V_NULL) break;
        TRY(get_index(m, v_num(0), &v));
        TRY(to_string(v, &t));
        arr_push(out, v_str(t));
        if (!t->len) {
            double li;
            TRY(get_value(this_v, S_lastIndex, &v));
            TRY(to_length(v, &li));
            TRY(set_last_index(this_v, advance_index(s, li, unicode)));
        }
    }
    *ret = out->alen ? v_obj(out) : v_null();
    return C_NORMAL;
}

/* RegExp.prototype[Symbol.search](string) */
NATIVE(regexp_search) {
    UNUSED;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.@@search called on a non-object", NULL, NULL);
    JsStr *s;
    Value before, after, m;
    TRY(to_string(ARG(0), &s));
    TRY(get_value(this_v, S_lastIndex, &before));
    if (!same_value(before, v_num(0))) TRY(set_last_index(this_v, 0));
    TRY(regexp_exec_any(this_v, s, &m));
    TRY(get_value(this_v, S_lastIndex, &after));
    if (!same_value(before, after)) TRY(put_strict(this_v, S_lastIndex, before));
    if (m.t == V_NULL) *ret = v_num(-1);
    else TRY(get_value(m, S_index, ret));
    return C_NORMAL;
}

/* The constructor to make more objects of o's kind with (Symbol.species);
   *out is fallback when there is no other. */
static int species_of(Value o, JsObj *fallback, Value *out) {
    Value c, s;
    static JsStr *key;
    if (!key) key = well_known("@@species");
    *out = v_obj(fallback);
    TRY(get_value(o, S_constructor, &c));
    if (c.t == V_UNDEF) return C_NORMAL;
    if (c.t != V_OBJ) return throw_type("object.constructor is not an object", NULL, NULL);
    TRY(get_value(c, key, &s));
    if (is_nullish(s)) return C_NORMAL;
    if (!is_constructor(s)) return throw_type("object.constructor[Symbol.species] is not a constructor", NULL, NULL);
    *out = s;
    return C_NORMAL;
}

/* RegExp.prototype[Symbol.split](string, limit) */
NATIVE(regexp_split) {
    UNUSED;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.@@split called on a non-object", NULL, NULL);
    JsStr *s, *flags;
    Value lim = ARG(1), fl, ctor, made[2], splitter;
    TRY(to_string(ARG(0), &s));
    JsObj *out = new_array(0);
    double limit = 4294967295.0;
    int len = str_units(s), start = 0, pos = 0;
    if (regexp_plain(this_v.u.o) && (lim.t == V_UNDEF || lim.t == V_NUM)) {
        TRY(species_of(this_v, RegExpCtor, &ctor));
        if (ctor.t == V_OBJ && ctor.u.o == RegExpCtor) {
            Regex *re = this_v.u.o->extra;
            if (lim.t == V_NUM) limit = to_uint32(lim.u.n);
            Caps caps;
            TRY(caps_make(&caps, re));
            if (limit == 0) {
            } else if (!len) {
                if (!regex_exec(re, s, 0, 1, caps.at)) arr_push(out, v_str(s));
            } else {
                while (pos < len && regex_exec(re, s, pos, 0, caps.at)) {
                    int at = caps.at[0], end = caps.at[1];
                    if (at >= len) break;
                    if (end == start) { /* nothing, right where the last piece ended */
                        pos = (int)advance_index(s, at, re->unicode);
                        continue;
                    }
                    arr_push(out, v_str(str_sub(s, start, at)));
                    for (int g = 1; g <= re->groups && out->alen < limit; g++) arr_push(out, cap_value(s, caps.at, g));
                    start = end;
                    if (out->alen >= limit) break;
                    pos = end > at ? end : (int)advance_index(s, end, re->unicode);
                }
                if (out->alen < limit) arr_push(out, v_str(str_sub(s, start, len)));
            }
            caps_free(&caps);
            *ret = v_obj(out);
            return C_NORMAL;
        }
    }
    TRY(species_of(this_v, RegExpCtor, &ctor));
    TRY(get_value(this_v, intern_c("flags"), &fl));
    TRY(to_string(fl, &flags));
    int unicode = strchr(flags->s, 'u') || strchr(flags->s, 'v');
    made[0] = this_v;
    made[1] = v_str(strchr(flags->s, 'y') ? flags : str_concat(flags, intern_c("y")));
    TRY(construct(ctor.u.o, made, 2, ctor.u.o, &splitter));
    if (lim.t != V_UNDEF) {
        TRY(to_number(lim, &limit));
        limit = to_uint32(limit);
    }
    *ret = v_obj(out);
    if (limit == 0) return C_NORMAL;
    Value m;
    if (!len) {
        TRY(regexp_exec_any(splitter, s, &m));
        if (m.t == V_NULL) arr_push(out, v_str(s));
        return C_NORMAL;
    }
    while (pos < len) {
        TRY(set_last_index(splitter, pos));
        TRY(regexp_exec_any(splitter, s, &m));
        double end;
        Value v;
        if (m.t != V_NULL) {
            TRY(get_value(splitter, S_lastIndex, &v));
            TRY(to_length(v, &end));
            if (end > len) end = len;
        }
        if (m.t == V_NULL || end == start) {
            pos = (int)advance_index(s, pos, unicode);
            continue;
        }
        arr_push(out, v_str(str_sub(s, start, pos)));
        if (out->alen == limit) return C_NORMAL;
        start = pos = (int)end;
        double n;
        TRY(get_value(m, S_length, &v));
        TRY(to_length(v, &n));
        for (int k = 1; k < n; k++) {
            TRY(get_index(m, v_num(k), &v));
            arr_push(out, v);
            if (out->alen == limit) return C_NORMAL;
        }
    }
    arr_push(out, v_str(str_sub(s, start, len)));
    return C_NORMAL;
}

static JsObj *RegExpStringIteratorProto;

/* RegExp.prototype[Symbol.matchAll](string): an iterator (target: the
   RegExp, this_val: the string; fn_kind: 1 global, 2 unicode, 4 finished) */
NATIVE(regexp_match_all) {
    UNUSED;
    if (this_v.t != V_OBJ) return throw_type("RegExp.prototype.@@matchAll called on a non-object", NULL, NULL);
    JsStr *s, *flags;
    Value ctor, fl, made[2], matcher, li;
    double last;
    TRY(to_string(ARG(0), &s));
    TRY(species_of(this_v, RegExpCtor, &ctor));
    TRY(get_value(this_v, intern_c("flags"), &fl));
    TRY(to_string(fl, &flags));
    made[0] = this_v;
    made[1] = v_str(flags);
    TRY(construct(ctor.u.o, made, 2, ctor.u.o, &matcher));
    TRY(get_value(this_v, S_lastIndex, &li));
    TRY(to_length(li, &last));
    TRY(set_last_index(matcher, last));
    JsObj *it = obj_new_raw(CL_OBJECT, RegExpStringIteratorProto);
    it->target = matcher.u.o;
    it->this_val = v_str(s);
    it->magic = (strchr(flags->s, 'g') ? 1 : 0) | (strchr(flags->s, 'u') || strchr(flags->s, 'v') ? 2 : 0);
    *ret = v_obj(it);
    return C_NORMAL;
}

NATIVE(regexp_iterator_next) {
    UNUSED;
    if (this_v.t != V_OBJ || !this_v.u.o->target || this_v.u.o->this_val.t != V_STR || this_v.u.o->cls != CL_OBJECT)
        return throw_type("next method called on an object that is not a RegExp String Iterator", NULL, NULL);
    JsObj *it = this_v.u.o, *r = new_object();
    Value m = v_null();
    if (!(it->magic & 4)) {
        Value re = v_obj(it->target), v;
        JsStr *s = it->this_val.u.s, *t;
        TRY(regexp_exec_any(re, s, &m));
        if (m.t == V_NULL || !(it->magic & 1)) it->magic |= 4;
        if (m.t != V_NULL && (it->magic & 1)) {
            TRY(get_index(m, v_num(0), &v));
            TRY(to_string(v, &t));
            if (!t->len) {
                double li;
                TRY(get_value(re, S_lastIndex, &v));
                TRY(to_length(v, &li));
                TRY(set_last_index(re, advance_index(s, li, it->magic & 2)));
            }
        }
    }
    prop_set_raw(r, S_value, m.t == V_NULL ? v_undef() : m, 0);
    prop_set_raw(r, S_done, v_bool(m.t == V_NULL), 0);
    *ret = v_obj(r);
    return C_NORMAL;
}

/* ---------------------------------------------------------------- the string methods that take one */

/* If the argument is an object with the method (a RegExp, mostly), call
   it: *done is 1 and the result in *ret. */
static int through_symbol(Value what, const char *name, Value this_v, Value *more, int nmore, Value *ret, int *done) {
    *done = 0;
    if (is_nullish(this_v)) return throw_type("String method called on null or undefined", NULL, NULL);
    if (what.t != V_OBJ) return C_NORMAL;
    Value f, a[2] = {this_v, nmore ? more[0] : v_undef()};
    TRY(get_method(what, well_known(name), &f));
    if (f.t == V_UNDEF) return C_NORMAL;
    *done = 1;
    return call_function(f.u.o, what, a, 1 + nmore, ret);
}

/* magic: 0 replace, 1 replaceAll */
NATIVE(string_replace) {
    UNUSED;
    Value pat = ARG(0), rep = ARG(1);
    int all = (self->magic & 0xFFFF) == 1, done;
    if (all && pat.t == V_OBJ && !is_nullish(this_v)) {
        int re;
        TRY(is_regexp(pat, &re));
        if (re) {
            Value fl;
            JsStr *flags;
            TRY(get_value(pat, intern_c("flags"), &fl));
            if (is_nullish(fl)) return throw_type("flags of a RegExp must not be null or undefined", NULL, NULL);
            TRY(to_string(fl, &flags));
            if (!strchr(flags->s, 'g')) return throw_type("replaceAll must be called with a global RegExp", NULL, NULL);
        }
    }
    TRY(through_symbol(pat, "@@replace", this_v, &rep, 1, ret, &done));
    if (done) return C_NORMAL;
    JsStr *s, *needle, *text = NULL;
    TRY(this_string(this_v, &s));
    TRY(to_string(pat, &needle));
    if (!is_callable(rep)) TRY(to_string(rep, &text));
    Buf b = {0};
    int pos = 0, copied = 0, len = str_units(s), m = str_units(needle), any = 0;
    while (pos <= len) {
        int at = find_text(s, needle, pos);
        if (at < 0) break;
        any = 1;
        buf_units(&b, s, copied, at);
        Value match = v_str(needle);
        int code = replace_one(&b, s, at, &match, 1, v_undef(), rep, text);
        if (code != C_NORMAL) {
            free(b.p);
            return code;
        }
        copied = at + m;
        pos = m ? copied : copied + 1;
        if (!all) break;
    }
    if (!any) {
        *ret = v_str(s);
        return C_NORMAL;
    }
    buf_units(&b, s, copied, len);
    *ret = v_str(buf_done(&b));
    return C_NORMAL;
}

NATIVE(string_split) {
    UNUSED;
    Value sep = ARG(0), lim = ARG(1);
    int done;
    TRY(through_symbol(sep, "@@split", this_v, &lim, 1, ret, &done));
    if (done) return C_NORMAL;
    JsStr *s, *t;
    TRY(this_string(this_v, &s));
    double limit = 4294967295.0;
    if (lim.t != V_UNDEF) {
        TRY(to_number(lim, &limit));
        limit = to_uint32(limit);
    }
    TRY(to_string(sep, &t));
    JsObj *out = new_array(0);
    *ret = v_obj(out);
    if (limit == 0) return C_NORMAL;
    if (sep.t == V_UNDEF) {
        arr_push(out, v_str(s));
        return C_NORMAL;
    }
    int n = str_units(s), m = str_units(t);
    if (!m) {
        for (int i = 0; i < n && i < limit; i++) arr_push(out, v_str(str_sub(s, i, i + 1)));
        return C_NORMAL;
    }
    for (int start = 0; out->alen < limit;) {
        int at = find_text(s, t, start);
        arr_push(out, v_str(str_sub(s, start, at < 0 ? n : at)));
        if (at < 0) break;
        start = at + m;
    }
    return C_NORMAL;
}

/* magic: 0 match, 1 matchAll, 2 search */
NATIVE(string_match) {
    UNUSED;
    static const char *names[] = {"@@match", "@@matchAll", "@@search"};
    int mode = self->magic & 0xFFFF, done;
    Value pat = ARG(0), re, f, a;
    if (mode == 1 && pat.t == V_OBJ && !is_nullish(this_v)) {
        int like;
        TRY(is_regexp(pat, &like));
        if (like) {
            Value fl;
            JsStr *flags;
            TRY(get_value(pat, intern_c("flags"), &fl));
            if (is_nullish(fl)) return throw_type("flags of a RegExp must not be null or undefined", NULL, NULL);
            TRY(to_string(fl, &flags));
            if (!strchr(flags->s, 'g')) return throw_type("String.prototype.matchAll called with a non-global RegExp argument", NULL, NULL);
        }
    }
    TRY(through_symbol(pat, names[mode], this_v, NULL, 0, ret, &done));
    if (done) return C_NORMAL;
    JsStr *s;
    TRY(this_string(this_v, &s));
    TRY(regexp_create(pat, mode == 1 ? v_str(intern_c("g")) : v_undef(), &re));
    TRY(get_value(re, well_known(names[mode]), &f));
    if (!is_callable(f)) return throw_type("RegExp.prototype's method is not a function", NULL, NULL);
    a = v_str(s);
    return call_function(f.u.o, re, &a, 1, ret);
}

/* ---------------------------------------------------------------- putting them in place */

static void init_strings(void) {
    JsObj *S = make_ctor("String", string_ctor, 1, 0, StringProto);
    define_method(S, "fromCharCode", string_from_char_code, 1, 0);
    define_method(S, "fromCodePoint", string_from_char_code, 1, 1);
    static const struct { const char *name; Native fn; signed char args, magic; } methods[] = {
        {"toString", string_to_string, 0, 0}, {"valueOf", string_to_string, 0, 0}, {"normalize", string_normalize, 0, 0},
        {"charAt", string_char_at, 1, 0}, {"charCodeAt", string_char_at, 1, 1}, {"at", string_char_at, 1, 2}, {"codePointAt", string_char_at, 1, 3},
        {"indexOf", string_index_of, 1, 0}, {"lastIndexOf", string_index_of, 1, 1}, {"includes", string_index_of, 1, 2},
        {"startsWith", string_index_of, 1, 3}, {"endsWith", string_index_of, 1, 4},
        {"slice", string_slice, 2, 0}, {"substring", string_slice, 2, 1}, {"substr", string_slice, 2, 2},
        {"toUpperCase", string_case, 0, 0}, {"toLocaleUpperCase", string_case, 0, 0}, {"toLowerCase", string_case, 0, 1}, {"toLocaleLowerCase", string_case, 0, 1},
        {"trim", string_trim, 0, 0}, {"trimStart", string_trim, 0, 1}, {"trimEnd", string_trim, 0, 2},
        {"padStart", string_pad, 1, 0}, {"padEnd", string_pad, 1, 1}, {"repeat", string_repeat, 1, 0}, {"concat", string_concat, 1, 0},
        {"localeCompare", string_locale_compare, 1, 0}, {"isWellFormed", string_well_formed, 0, 0}, {"toWellFormed", string_well_formed, 0, 1},
        {"replace", string_replace, 2, 0}, {"replaceAll", string_replace, 2, 1}, {"split", string_split, 2, 0},
        {"match", string_match, 1, 0}, {"matchAll", string_match, 1, 1}, {"search", string_match, 1, 2},
    };
    for (int i = 0; i < COUNT_OF(methods); i++) define_method(StringProto, methods[i].name, methods[i].fn, methods[i].args, methods[i].magic);
    define_hidden(StringProto, "trimLeft", own_prop(StringProto, intern_c("trimStart"))->v); /* (the same functions by their old names) */
    define_hidden(StringProto, "trimRight", own_prop(StringProto, intern_c("trimEnd"))->v);

    RegExpCtor = make_ctor("RegExp", regexp_ctor, 2, 0, RegExpProto);
    /* the old static properties: the last match */
    static const char *legacy[] = {"lastMatch", "$1", "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9", "leftContext", "rightContext", "input", "lastParen"};
    static const char *legacy_short[] = {"$&", 0, 0, 0, 0, 0, 0, 0, 0, 0, "$`", "$'", "$_", "$+"};
    for (int i = 0; i < 14; i++) {
        define_getter(RegExpCtor, legacy[i], regexp_legacy, NULL, i);
        if (legacy_short[i]) define_getter(RegExpCtor, legacy_short[i], regexp_legacy, NULL, i);
    }
    regexp_exec_fn = define_method(RegExpProto, "exec", regexp_exec, 1, 0);
    define_method(RegExpProto, "test", regexp_exec, 1, 1);
    define_method(RegExpProto, "toString", regexp_to_string, 0, 0);
    define_method(RegExpProto, "compile", regexp_compile, 2, 0);
    static const struct { const char *name; int which; } info[] = {
        {"source", 0}, {"flags", 1}, {"hasIndices", 'd'}, {"global", 'g'}, {"ignoreCase", 'i'}, {"multiline", 'm'}, {"dotAll", 's'},
        {"unicode", 'u'}, {"unicodeSets", 'v'}, {"sticky", 'y'},
    };
    for (int i = 0; i < COUNT_OF(info); i++) define_getter(RegExpProto, info[i].name, regexp_info, NULL, info[i].which);
    regexp_flags_prop = *own_prop(RegExpProto, intern_c("flags"));
    define_symbol_method(RegExpProto, "match", regexp_match, 1);
    define_symbol_method(RegExpProto, "matchAll", regexp_match_all, 1);
    define_symbol_method(RegExpProto, "replace", regexp_replace, 2);
    define_symbol_method(RegExpProto, "search", regexp_search, 1);
    define_symbol_method(RegExpProto, "split", regexp_split, 2);
}
