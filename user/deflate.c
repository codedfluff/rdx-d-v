/* deflate.c - compressing data as gzip, zip and PNG do (RFC 1951).

   Text that was there before, up to 32 KiB back, is replaced by "so many
   bytes from so far back"; what remains is written with short codes for
   what is frequent and long ones for what is rare (Huffman). */
#include "deflate.h"
#include "tools.h"

#define WINDOW 32768
#define HASHES 32768
#define BLOCK 32768           /* symbols in a block: each has codes of its own */

typedef struct {
    unsigned char *data;
    size_t n, room;
    unsigned long long bits;
    int bit_count, failed;
} Out;

static void out_byte(Out *o, int c) {
    if (o->n == o->room) {
        unsigned char *more = realloc(o->data, o->room = 2 * o->room + 4096);
        if (!more) {
            o->failed = 1;
            o->n = 0;
            o->room = 0;
            free(o->data);
            o->data = malloc(o->room = 4096);
            if (!o->data) exit(2);
        } else o->data = more;
    }
    o->data[o->n++] = (unsigned char)c;
}
static void out_bits(Out *o, unsigned v, int n) {
    o->bits |= (unsigned long long)v << o->bit_count;
    for (o->bit_count += n; o->bit_count >= 8; o->bit_count -= 8, o->bits >>= 8) out_byte(o, (int)(o->bits & 255));
}
static void out_align(Out *o) {
    if (o->bit_count) out_bits(o, 0, 8 - o->bit_count);
}

/* How long each symbol's code is to be, at most `limit` bits. */
static void code_lengths(const unsigned *counts, int n, int limit, unsigned char *lengths) {
    int order[288], used = 0;
    memset(lengths, 0, (size_t)n);
    for (int i = 0; i < n; i++)
        if (counts[i]) order[used++] = i;
    if (used < 2) { /* (a single one still needs a bit; and decoders want two) */
        int first = used ? order[0] : 0;
        lengths[first] = 1;
        lengths[first ? 0 : 1] = 1;
        return;
    }
    /* Heap sort by how often. */
    for (int start = used / 2 - 1, end = used; end > 1;) {
        int root;
        if (start >= 0) root = start--;
        else {
            int t = order[0];
            order[0] = order[--end];
            order[end] = t;
            root = 0;
        }
        for (int child; (child = 2 * root + 1) < end; root = child) {
            if (child + 1 < end && counts[order[child]] < counts[order[child + 1]]) child++;
            if (counts[order[root]] >= counts[order[child]]) break;
            int t = order[root];
            order[root] = order[child];
            order[child] = t;
        }
    }
    /* Huffman's tree: the two rarest together, again and again. */
    static unsigned long long weight[576];
    static int parent[576];
    int leaf = 0, node = used, made = used;
    for (int i = 0; i < used; i++) weight[i] = counts[order[i]];
    for (; made < 2 * used - 1; made++) {
        int pair[2];
        for (int k = 0; k < 2; k++) pair[k] = leaf < used && (node >= made || weight[leaf] <= weight[node]) ? leaf++ : node++;
        weight[made] = weight[pair[0]] + weight[pair[1]];
        parent[pair[0]] = parent[pair[1]] = made;
    }
    int depth_count[64] = {0};
    static int depth[576];
    depth[made - 1] = 0;
    for (int i = made - 2; i >= 0; i--) {
        depth[i] = depth[parent[i]] + 1;
        if (i < used) depth_count[depth[i] > limit ? limit : depth[i]]++;
    }
    /* Too long ones were cut: make room for them again. */
    int total = 0;
    for (int d = limit; d > 0; d--) total += depth_count[d] << (limit - d);
    while (total > 1 << limit) {
        depth_count[limit]--;
        for (int d = limit - 1; d > 0; d--)
            if (depth_count[d]) {
                depth_count[d]--;
                depth_count[d + 1] += 2;
                break;
            }
        total--;
    }
    int at = 0; /* the rarest get the longest */
    for (int d = limit; d > 0; d--)
        for (int k = 0; k < depth_count[d]; k++) lengths[order[at++]] = (unsigned char)d;
}

static void make_codes(const unsigned char *lengths, int n, unsigned short *codes) {
    unsigned next[17] = {0}, count[17] = {0}, code = 0;
    for (int i = 0; i < n; i++) count[lengths[i]]++;
    count[0] = 0;
    for (int d = 1; d <= 16; d++) next[d] = code = (code + count[d - 1]) << 1;
    for (int i = 0; i < n; i++) {
        unsigned c = lengths[i] ? next[lengths[i]]++ : 0, turned = 0;
        for (int k = 0; k < lengths[i]; k++) turned |= (c >> k & 1) << (lengths[i] - 1 - k);
        codes[i] = (unsigned short)turned;
    }
}

static const unsigned short LENGTH_BASE[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const unsigned char LENGTH_EXTRA[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const unsigned short FAR_BASE[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const unsigned char FAR_EXTRA[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int length_code(int length) {
    int i = 28;
    while (LENGTH_BASE[i] > length) i--;
    return i;
}
static int far_code(int far) {
    int low = 0, high = 29;
    while (low < high) {
        int middle = (low + high + 1) / 2;
        if (FAR_BASE[middle] <= far) low = middle;
        else high = middle - 1;
    }
    return low;
}

typedef struct {
    unsigned short length, far; /* far 0: a byte by itself, in length */
} Symbol;

static void write_block(Out *o, const Symbol *symbols, int count, const unsigned char *plain, size_t plain_len, int last) {
    unsigned counts[288] = {0}, far_counts[30] = {0};
    for (int i = 0; i < count; i++) {
        if (symbols[i].far) counts[257 + length_code(symbols[i].length)]++, far_counts[far_code(symbols[i].far)]++;
        else counts[symbols[i].length]++;
    }
    counts[256] = 1;
    unsigned char lengths[288 + 32];
    unsigned char far_lengths[30];
    code_lengths(counts, 286, 15, lengths);
    code_lengths(far_counts, 30, 15, far_lengths);
    int n = 286, m = 30;
    while (n > 257 && !lengths[n - 1]) n--;
    while (m > 1 && !far_lengths[m - 1]) m--;
    /* The lengths themselves are packed too: 16 the last one again, 17 and 18 zeros. */
    unsigned char all[320], packed[320], extra[320];
    memcpy(all, lengths, (size_t)n);
    memcpy(all + n, far_lengths, (size_t)m);
    int packed_count = 0;
    unsigned pack_counts[19] = {0};
    for (int i = 0; i < n + m;) {
        int same = 1;
        while (i + same < n + m && all[i + same] == all[i]) same++;
        if (!all[i] && same >= 3) {
            if (same > 138) same = 138;
            packed[packed_count] = same > 10 ? 18 : 17;
            extra[packed_count] = (unsigned char)(same - (same > 10 ? 11 : 3));
            i += same;
        } else if (i && all[i] == all[i - 1] && same >= 3) {
            if (same > 6) same = 6;
            packed[packed_count] = 16;
            extra[packed_count] = (unsigned char)(same - 3);
            i += same;
        } else packed[packed_count] = all[i++];
        pack_counts[packed[packed_count++]]++;
    }
    unsigned char pack_lengths[19];
    unsigned short pack_codes[19], codes[288], far_codes[30];
    code_lengths(pack_counts, 19, 7, pack_lengths);
    static const unsigned char ORDER[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    int k = 19;
    while (k > 4 && !pack_lengths[ORDER[k - 1]]) k--;
    /* Would it be shorter as it is? */
    unsigned long long size = 3 + 14 + 3 * (unsigned)k;
    for (int i = 0; i < 19; i++) size += pack_counts[i] * (pack_lengths[i] + (i == 16 ? 2u : i == 17 ? 3u : i == 18 ? 7u : 0u));
    for (int i = 0; i < 286; i++) size += (unsigned long long)counts[i] * (lengths[i] + (i > 256 ? LENGTH_EXTRA[i - 257] : 0u));
    for (int i = 0; i < 30; i++) size += (unsigned long long)far_counts[i] * (far_lengths[i] + (unsigned)FAR_EXTRA[i]);
    if (size / 8 > plain_len + 5 * (plain_len / 65535 + 1)) {
        do {
            size_t part = plain_len > 65535 ? 65535 : plain_len;
            out_bits(o, last && part == plain_len, 1);
            out_bits(o, 0, 2);
            out_align(o);
            out_bits(o, (unsigned)part, 16);
            out_bits(o, (unsigned)part ^ 0xFFFF, 16);
            for (size_t i = 0; i < part; i++) out_byte(o, plain[i]);
            plain += part;
            plain_len -= part;
        } while (plain_len);
        return;
    }
    out_bits(o, (unsigned)last, 1);
    out_bits(o, 2, 2);
    out_bits(o, (unsigned)n - 257, 5);
    out_bits(o, (unsigned)m - 1, 5);
    out_bits(o, (unsigned)k - 4, 4);
    for (int i = 0; i < k; i++) out_bits(o, pack_lengths[ORDER[i]], 3);
    make_codes(pack_lengths, 19, pack_codes);
    for (int i = 0; i < packed_count; i++) {
        out_bits(o, pack_codes[packed[i]], pack_lengths[packed[i]]);
        if (packed[i] >= 16) out_bits(o, extra[i], packed[i] == 16 ? 2 : packed[i] == 17 ? 3 : 7);
    }
    make_codes(lengths, 286, codes);
    make_codes(far_lengths, 30, far_codes);
    for (int i = 0; i < count; i++) {
        Symbol s = symbols[i];
        if (!s.far) {
            out_bits(o, codes[s.length], lengths[s.length]);
            continue;
        }
        int c = length_code(s.length), f = far_code(s.far);
        out_bits(o, codes[257 + c], lengths[257 + c]);
        out_bits(o, (unsigned)s.length - LENGTH_BASE[c], LENGTH_EXTRA[c]);
        out_bits(o, far_codes[f], far_lengths[f]);
        out_bits(o, (unsigned)s.far - FAR_BASE[f], FAR_EXTRA[f]);
    }
    out_bits(o, codes[256], lengths[256]);
}

static unsigned hash_of(const unsigned char *p) { return ((unsigned)p[0] << 10 ^ (unsigned)p[1] << 5 ^ p[2]) * 40503u >> 1 & (HASHES - 1); }

static int same_bytes(const unsigned char *a, const unsigned char *b, int most) {
    int n = 0;
    while (n < most && a[n] == b[n]) n++;
    return n;
}

unsigned char *deflate_raw(const unsigned char *in, size_t len, int level, size_t *out_len) {
    Out o = {0};
    int tries = level <= 1 ? 4 : level < 6 ? 16 : level < 9 ? 64 : 1024;
    /* Where the bytes that begin like these were last (+1), and before that. */
    size_t *last = calloc(HASHES, sizeof(size_t)), *before = calloc(WINDOW, sizeof(size_t));
    Symbol *symbols = malloc(BLOCK * sizeof(Symbol));
    if (!last || !before || !symbols) {
        free(last), free(before), free(symbols);
        return NULL;
    }
    int count = 0, held = 0, held_far = 0; /* the match found one byte earlier: the next may be better */
    size_t block_from = 0, at = 0;
    while (at < len) {
        int length = 0, far = 0;
        if (at + 3 <= len) {
            unsigned h = hash_of(in + at);
            int most = len - at > 258 ? 258 : (int)(len - at);
            size_t there = last[h];
            for (int t = held >= 32 ? tries / 4 : tries; t && there && at - (there - 1) <= WINDOW - 300; t--) {
                const unsigned char *p = in + there - 1;
                if ((!length || p[length] == in[at + (size_t)length]) && p < in + at) {
                    int n = same_bytes(p, in + at, most);
                    if (n > length) {
                        length = n;
                        far = (int)(at - (there - 1));
                        if (n == most) break;
                    }
                }
                size_t next = before[(there - 1) & (WINDOW - 1)];
                if (next >= there) break; /* (overwritten since) */
                there = next;
            }
            before[at & (WINDOW - 1)] = last[h];
            last[h] = at + 1;
            if (length < 3 || (length == 3 && far > 4096)) length = 0;
        }
        if (held && held >= length) { /* the earlier one it is; it began one byte ago */
            symbols[count++] = (Symbol){(unsigned short)held, (unsigned short)held_far};
            size_t end = at - 1 + (size_t)held;
            for (at++; at < end; at++) {
                if (at + 3 > len) continue;
                unsigned h = hash_of(in + at);
                before[at & (WINDOW - 1)] = last[h];
                last[h] = at + 1;
            }
            held = 0;
        } else {
            if (held) symbols[count++] = (Symbol){in[at - 1], 0};
            held = length, held_far = far;
            if (!length) symbols[count++] = (Symbol){in[at], 0};
            at++;
        }
        if (count >= BLOCK - 2 && !held) {
            write_block(&o, symbols, count, in + block_from, at - block_from, at >= len);
            count = 0;
            block_from = at;
        } else if (count >= BLOCK - 1) { /* (one is held: it goes along as a byte) */
            symbols[count++] = (Symbol){in[at - 1], 0};
            held = 0;
            write_block(&o, symbols, count, in + block_from, at - block_from, at >= len);
            count = 0;
            block_from = at;
        }
    }
    if (held) symbols[count++] = (Symbol){in[at - 1], 0}; /* (only at the very end) */
    if (count || !len || block_from < len) write_block(&o, symbols, count, in + block_from, len - block_from, 1);
    out_align(&o);
    free(last), free(before), free(symbols);
    if (o.failed) {
        free(o.data);
        return NULL;
    }
    *out_len = o.n;
    return o.data;
}

unsigned char *gzip_compress(const unsigned char *in, size_t len, int level, size_t *out_len) {
    size_t n;
    unsigned char *raw = deflate_raw(in, len, level, &n);
    if (!raw) return NULL;
    unsigned char *all = malloc(n + 18);
    if (all) {
        static const unsigned char HEAD[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 255};
        memcpy(all, HEAD, 10);
        memcpy(all + 10, raw, n);
        unsigned crc = crc32_of(0, in, len);
        for (int i = 0; i < 4; i++) all[10 + n + (size_t)i] = (unsigned char)(crc >> 8 * i), all[14 + n + (size_t)i] = (unsigned char)(len >> 8 * i);
        *out_len = n + 18;
    }
    free(raw);
    return all;
}
