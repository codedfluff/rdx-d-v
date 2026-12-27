/* pdf/filters.c - what is packed, unpacked: deflate, LZW, run lengths, text
   forms, fax pictures, and the differences between rows. Included from
   pdffile.c. */

#define UNPACKED_MAX ((size_t)400 << 20)

typedef struct { unsigned char *d; size_t n, room; int full; } Out;
static void put_byte(Out *o, int c) {
    if (o->n == o->room) {
        size_t more = o->room ? o->room * 2 : 4096;
        unsigned char *d = o->full || more > UNPACKED_MAX ? NULL : realloc(o->d, more + 1);
        if (!d) {
            o->full = 1;
            return;
        }
        o->d = d;
        o->room = more;
    }
    o->d[o->n++] = (unsigned char)c;
}

static void from_hex(const unsigned char *d, size_t n, Out *o) {
    int half = -1;
    for (size_t i = 0; i < n && d[i] != '>'; i++) {
        int h = hex_of(d[i]);
        if (h < 0) continue;
        if (half < 0) half = h;
        else put_byte(o, half << 4 | h), half = -1;
    }
    if (half >= 0) put_byte(o, half << 4);
}

static void from_85(const unsigned char *d, size_t n, Out *o) {
    unsigned long long v = 0;
    int k = 0;
    for (size_t i = 0; i < n && d[i] != '~'; i++) {
        if (d[i] == 'z' && !k) {
            for (int b = 0; b < 4; b++) put_byte(o, 0);
            continue;
        }
        if (d[i] < '!' || d[i] > 'u') continue;
        v = v * 85 + d[i] - '!';
        if (++k == 5) {
            for (int b = 3; b >= 0; b--) put_byte(o, (int)(v >> 8 * b & 255));
            v = 0, k = 0;
        }
    }
    if (k > 1) {
        for (int i = k; i < 5; i++) v = v * 85 + 84;
        for (int b = 0; b < k - 1; b++) put_byte(o, (int)(v >> 8 * (3 - b) & 255));
    }
}

static void from_runs(const unsigned char *d, size_t n, Out *o) {
    for (size_t i = 0; i < n && d[i] != 128 && !o->full;) {
        int k = d[i++];
        if (k < 128) for (k++; k && i < n; k--) put_byte(o, d[i++]);
        else if (i < n) {
            for (k = 257 - k; k; k--) put_byte(o, d[i]);
            i++;
        }
    }
}

static void from_lzw(const unsigned char *d, size_t n, int early, Out *o) {
    static const int CLEAR = 256, END = 257;
    int *before = malloc(sizeof(int) * 4096);
    unsigned char *last = malloc(4096), *turn = malloc(4097);
    int next = 258, bits = 9, old = -1, have = 0, first = 0;
    unsigned buf = 0;
    for (size_t i = 0; before && last && turn && !o->full;) {
        while (have < bits && i < n) buf = buf << 8 | d[i++], have += 8;
        if (have < bits) break;
        int code = (int)(buf >> (have - bits) & ((1u << bits) - 1));
        have -= bits;
        if (code == END) break;
        if (code == CLEAR) {
            next = 258, bits = 9, old = -1;
            continue;
        }
        if (code > next || (code == next && old < 0) || (code >= 258 && old < 0)) break;
        int c = code == next ? old : code, k = 0;
        while (c >= 258 && k < 4096) turn[k++] = last[c], c = before[c];
        first = c;
        put_byte(o, c);
        while (k) put_byte(o, turn[--k]);
        if (code == next) put_byte(o, first);
        if (old >= 0 && next < 4096) {
            before[next] = old;
            last[next++] = (unsigned char)first;
        }
        old = code;
        if (next + early >= 2048) bits = 12;
        else if (next + early >= 1024) bits = 11;
        else if (next + early >= 512) bits = 10;
        else bits = 9;
    }
    free(before), free(last), free(turn);
}

/* Rows that were written as differences to their neighbours. */
static unsigned char *undo_differences(Pdf *p, const Obj *how, unsigned char *d, size_t *len) {
    int kind = int_of(p, how, "Predictor", 1);
    if (kind < 2 || !d) return d;
    int colors = int_of(p, how, "Colors", 1), bits = int_of(p, how, "BitsPerComponent", 8), columns = int_of(p, how, "Columns", 1);
    if (colors < 1 || colors > 32 || bits < 1 || bits > 16 || columns < 1 || columns > 1000000) return d;
    size_t row = ((size_t)colors * (size_t)bits * (size_t)columns + 7) / 8, step = ((size_t)colors * (size_t)bits + 7) / 8, n = *len;
    if (kind == 2) {
        for (size_t at = 0; at + row <= n; at += row) {
            unsigned char *r = d + at;
            if (bits == 8) for (size_t i = step; i < row; i++) r[i] = (unsigned char)(r[i] + r[i - step]);
            else if (bits == 16) for (size_t i = step; i + 1 < row; i += 2) {
                int v = (r[i] << 8 | r[i + 1]) + (r[i - step] << 8 | r[i - step + 1]);
                r[i] = (unsigned char)(v >> 8), r[i + 1] = (unsigned char)v;
            } else {
                int last[32] = {0}, mask = (1 << bits) - 1;
                for (size_t i = 0; i < (size_t)columns * (size_t)colors; i++) {
                    size_t b = i * (size_t)bits;
                    int shift = 8 - bits - (int)(b % 8), c = (int)(i % (size_t)colors);
                    if (shift < 0) break;
                    last[c] = (last[c] + (r[b / 8] >> shift)) & mask;
                    r[b / 8] = (unsigned char)((r[b / 8] & ~(mask << shift)) | last[c] << shift);
                }
            }
        }
        return d;
    }
    size_t out = 0;
    unsigned char *zero = calloc(1, row + 1), *up = zero;
    if (!zero) return d;
    for (size_t at = 0; at < n; at += row + 1) { /* (each row comes with its own kind; it moves to the front) */
        int f = d[at];
        size_t have = n - at - 1 < row ? n - at - 1 : row;
        unsigned char *r = d + out;
        memmove(r, d + at + 1, have);
        for (size_t i = 0; i < have; i++) {
            int a = i >= step ? r[i - step] : 0, b = up[i], c = i >= step ? up[i - step] : 0, add = 0;
            if (f == 1) add = a;
            else if (f == 2) add = b;
            else if (f == 3) add = (a + b) / 2;
            else if (f == 4) {
                int q = a + b - c, pa = q > a ? q - a : a - q, pb = q > b ? q - b : b - q, pc = q > c ? q - c : c - q;
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            r[i] = (unsigned char)(r[i] + add);
        }
        up = r;
        out += have;
        if (have < row) break;
    }
    free(zero);
    *len = out;
    return d;
}

/* ---------------------------------------------------------------- fax pictures (T.4, T.6) */

static const char FAX_WHITE[] =
    "00110101 000111 0111 1000 1011 1100 1110 1111 10011 10100 00111 01000 001000 000011 110100 110101 101010 101011 0100111 0001100 0001000 0010111 0000011 0000100 "
    "0101000 0101011 0010011 0100100 0011000 00000010 00000011 00011010 00011011 00010010 00010011 00010100 00010101 00010110 00010111 00101000 00101001 00101010 "
    "00101011 00101100 00101101 00000100 00000101 00001010 00001011 01010010 01010011 01010100 01010101 00100100 00100101 01011000 01011001 01011010 01011011 01001010 "
    "01001011 00110010 00110011 00110100 "
    "11011 10010 010111 0110111 00110110 00110111 01100100 01100101 01101000 01100111 011001100 011001101 011010010 011010011 011010100 011010101 011010110 011010111 "
    "011011000 011011001 011011010 011011011 010011000 010011001 010011010 011000 010011011 ";
static const char FAX_BLACK[] =
    "0000110111 010 11 10 011 0011 0010 00011 000101 000100 0000100 0000101 0000111 00000100 00000111 000011000 0000010111 0000011000 0000001000 00001100111 00001101000 "
    "00001101100 00000110111 00000101000 00000010111 00000011000 000011001010 000011001011 000011001100 000011001101 000001101000 000001101001 000001101010 000001101011 "
    "000011010010 000011010011 000011010100 000011010101 000011010110 000011010111 000001101100 000001101101 000011011010 000011011011 000001010100 000001010101 "
    "000001010110 000001010111 000001100100 000001100101 000001010010 000001010011 000000100100 000000110111 000000111000 000000100111 000000101000 000001011000 "
    "000001011001 000000101011 000000101100 000001011010 000001100110 000001100111 "
    "0000001111 000011001000 000011001001 000001011011 000000110011 000000110100 000000110101 0000001101100 0000001101101 0000001001010 0000001001011 0000001001100 "
    "0000001001101 0000001110010 0000001110011 0000001110100 0000001110101 0000001110110 0000001110111 0000001010010 0000001010011 0000001010100 0000001010101 "
    "0000001011010 0000001011011 0000001100100 0000001100101 ";
static const char FAX_LONG[] = /* 1792 to 2560, in both colours */
    "00000001000 00000001100 00000001101 000000010010 000000010011 000000010100 000000010101 000000010110 000000010111 000000011100 000000011101 000000011110 000000011111 ";

static short fax_run[2][8192];         /* by the next 13 bits: how long; -1: no code */
static unsigned char fax_bits[2][8192];

static void fax_words(int color, const char *words, int value, int extra) {
    int n = 0;
    for (const char *w = words; *w; n++) {
        int code = 0, len = 0;
        for (; *w != ' '; w++, len++) code = code << 1 | (*w - '0');
        w++;
        int run = extra ? value + n * 64 : n < 64 ? n : (n - 63) * 64;
        for (int k = 0; k < 1 << (13 - len); k++) {
            fax_run[color][code << (13 - len) | k] = (short)run;
            fax_bits[color][code << (13 - len) | k] = (unsigned char)len;
        }
    }
}

typedef struct { const unsigned char *d; size_t n, at; } Bits; /* at: in bits */
static unsigned peek(const Bits *b, int n) {
    unsigned v = 0;
    size_t byte = b->at / 8;
    for (int i = 0; i < 4; i++) v = v << 8 | (byte + (size_t)i < b->n ? b->d[byte + (size_t)i] : 0);
    return v << b->at % 8 >> (32 - n);
}

static int fax_length(Bits *b, int color) {
    int all = 0;
    for (;;) {
        unsigned v = peek(b, 13);
        int run = fax_run[color][v];
        if (run < 0) return -1;
        b->at += fax_bits[color][v];
        all += run;
        if (run < 64) return all;
        if (all > 1000000) return -1;
    }
}

static void from_fax(Pdf *p, const Obj *how, const unsigned char *d, size_t n, Out *out) {
    if (!fax_bits[1][8191]) {
        memset(fax_run, 255, sizeof(fax_run));
        fax_words(0, FAX_WHITE, 0, 0), fax_words(1, FAX_BLACK, 0, 0);
        fax_words(0, FAX_LONG, 1792, 1), fax_words(1, FAX_LONG, 1792, 1);
        fax_bits[1][8191] = fax_bits[1][8191] ? fax_bits[1][8191] : 1;
    }
    int k = int_of(p, how, "K", 0), columns = int_of(p, how, "Columns", 1728), rows = int_of(p, how, "Rows", 0);
    int align = is_true(get(p, how, "EncodedByteAlign")), black1 = is_true(get(p, how, "BlackIs1"));
    if (columns < 1 || columns > 100000) return;
    /* The places where the colour changes, in this row and the one before. */
    int *line = malloc(sizeof(int) * (size_t)(columns + 4) * 2), *ref = line ? line + columns + 4 : NULL;
    if (!line) return;
    int ref_n = 0, bad = 0;
    ref[0] = ref[1] = ref[2] = columns;
    Bits b = {d, n, 0};
    for (int y = 0; (!rows || y < rows) && b.at < n * 8 && !out->full && y < 200000; y++) {
        int two = k < 0;
        if (align) b.at = (b.at + 7) / 8 * 8;
        if (k >= 0) { /* (each row may begin with an end-of-line mark: zeros and a one) */
            size_t from = b.at;
            int zeros = 0;
            while (b.at < n * 8 && !peek(&b, 1)) b.at++, zeros++;
            if (zeros >= 11) {
                b.at++;
                if (k > 0) two = !peek(&b, 1), b.at++;
                if (peek(&b, 12) == 1) break; /* (several marks: the end) */
            } else b.at = from, two = 0;
        } else if (peek(&b, 24) == 0x001001) break;
        int a = 0, color = 0, count = 0, r = 0, first = 1;
        while (a < columns && b.at < n * 8 + 32) {
            if (!two) {
                int run = fax_length(&b, color);
                if (run < 0) { bad = 1; break; }
                a = a + run > columns ? columns : a + run;
                if (count < columns) line[count++] = a;
                color = !color;
                continue;
            }
            /* b1: the next change in the row before, to the other colour. */
            while (r > 0 && ref[r - 1] > a) r--;
            while (r < ref_n && (ref[r] < a || (ref[r] == a && !first) || (r & 1) != color)) r++;
            int b1 = r < ref_n ? ref[r] : columns, b2 = r + 1 < ref_n ? ref[r + 1] : columns, to = -1;
            unsigned v = peek(&b, 7);
            if (v >> 6) to = b1, b.at += 1;
            else if (v >> 4 == 3) to = b1 + 1, b.at += 3;
            else if (v >> 4 == 2) to = b1 - 1, b.at += 3;
            else if (v >> 4 == 1) {
                b.at += 3;
                int one = fax_length(&b, color), other = one < 0 ? -1 : fax_length(&b, !color);
                if (other < 0) { bad = 1; break; }
                a = a + one > columns ? columns : a + one;
                if (count < columns) line[count++] = a;
                a = a + other > columns ? columns : a + other;
                if (count < columns) line[count++] = a;
                first = 0;
                continue;
            } else if (v >> 3 == 1) {
                b.at += 4;
                a = b2, first = 0;
                continue;
            } else if (v >> 1 == 3) to = b1 + 2, b.at += 6;
            else if (v >> 1 == 2) to = b1 - 2, b.at += 6;
            else if (v == 3) to = b1 + 3, b.at += 7;
            else if (v == 2) to = b1 - 3, b.at += 7;
            else { bad = 1; break; }
            if (to < a) to = a;
            if (to > columns) to = columns;
            a = to;
            if (count < columns) line[count++] = a;
            color = !color;
            first = 0;
        }
        if (bad && k < 0) break;
        /* The row itself. */
        int at = 0, c = 0, byte = 0;
        for (int i = 0; i <= count; i++) {
            int end = i < count ? line[i] : columns;
            for (; at < end; at++) {
                byte = byte << 1 | (c == black1);
                if (at % 8 == 7) put_byte(out, byte), byte = 0;
            }
            c = !c;
        }
        if (columns % 8) put_byte(out, byte << (8 - columns % 8));
        if (bad) { /* (on with the next mark) */
            while (b.at < n * 8 && peek(&b, 12) != 1) b.at++;
            bad = 0;
        }
        int *t = line;
        line = ref, ref = t;
        ref_n = count;
    }
    free(line < ref ? line : ref);
}

/* ---------------------------------------------------------------- a stream's bytes */

/* Unpacked, malloc'd, a zero after them. Pictures of their own kinds (JPEG
   and the like) stay as they are: *picture is then the filter's name. */
static unsigned char *stream_data(Pdf *p, const Obj *o, size_t *len, const Obj **picture, const Obj **picture_how) {
    *len = 0;
    if (picture) *picture = NULL;
    if (o == p->inline_o) {
        unsigned char *copy = malloc(p->inline_n + 1);
        if (copy) memcpy(copy, p->inline_d, p->inline_n), copy[p->inline_n] = 0, *len = p->inline_n;
        return copy;
    }
    if (o->type != O_STREAM || o->at > p->len || o->size > p->len - o->at) return NULL;
    size_t n = o->size;
    unsigned char *d = malloc(n + 1);
    if (!d) return NULL;
    memcpy(d, p->d + o->at, n);
    Obj *filter = get2(p, o, "Filter", "F"), *how = get2(p, o, "DecodeParms", "DP"), *type = raw_get(o, "Type");
    int count = filter->type == O_ARR ? filter->len : filter->type == O_NAME;
    if (p->cipher_streams && o->id && !is_name(type, "XRef") && !(p->plain_metadata && is_name(type, "Metadata")) && !(count && is_name(filter->type == O_ARR ? item(p, filter, 0) : filter, "Crypt")))
        decipher(p, o->id, o->gen, p->cipher_streams, d, n, d, &n);
    for (int i = 0; i < count && i < 12; i++) {
        Obj *f = filter->type == O_ARR ? item(p, filter, i) : filter, *h = how->type == O_ARR ? item(p, how, i) : how;
        if (f->type != O_NAME) continue;
        const char *s = f->s;
        Out out = {0};
        int predicted = 0;
        if (!strcmp(s, "FlateDecode") || !strcmp(s, "Fl")) {
            unsigned char *plain = NULL;
            size_t m = 0;
            if (zlib_decompress(d, n, &plain, &m, UNPACKED_MAX) != 0 && zlib_salvage(d, n, &plain, &m, UNPACKED_MAX) != 0) plain = NULL, m = 0;
            out.d = plain, out.n = m;
            predicted = 1;
        } else if (!strcmp(s, "LZWDecode") || !strcmp(s, "LZW")) from_lzw(d, n, int_of(p, h, "EarlyChange", 1) != 0, &out), predicted = 1;
        else if (!strcmp(s, "ASCIIHexDecode") || !strcmp(s, "AHx")) from_hex(d, n, &out);
        else if (!strcmp(s, "ASCII85Decode") || !strcmp(s, "A85")) from_85(d, n, &out);
        else if (!strcmp(s, "RunLengthDecode") || !strcmp(s, "RL")) from_runs(d, n, &out);
        else if (!strcmp(s, "CCITTFaxDecode") || !strcmp(s, "CCF")) from_fax(p, h, d, n, &out);
        else if (!strcmp(s, "Crypt")) continue;
        else {
            if (picture) *picture = f;
            if (picture_how) *picture_how = h;
            break;
        }
        free(d);
        d = out.d ? out.d : malloc(1);
        n = out.d ? out.n : 0;
        if (!d) return NULL;
        if (predicted) d = undo_differences(p, h, d, &n);
    }
    d[n] = 0;
    *len = n;
    return d;
}
