/* pdf/crypt.c - files that are locked, with a password or (often) with none
   but still enciphered. RC4 and AES as the format wants them; none of this
   protects anything else in RDX. Included from pdffile.c. */

static void md5(const unsigned char *d, size_t len, unsigned char out[16]) {
    static const unsigned char S[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    static unsigned K[64];
    if (!K[63]) for (int i = 0; i < 64; i++) K[i] = (unsigned)(long long)floor(fabs(sin(i + 1.0)) * 4294967296.0);
    unsigned h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    size_t all = (len + 8) / 64 * 64 + 64;
    for (size_t at = 0; at < all; at += 64) {
        unsigned char b[64];
        for (size_t i = 0; i < 64; i++) b[i] = at + i < len ? d[at + i] : at + i == len ? 0x80 : 0;
        if (at + 64 == all) for (int i = 0; i < 8; i++) b[56 + i] = (unsigned char)((unsigned long long)len * 8 >> 8 * i);
        unsigned w[16], v[4] = {h[0], h[1], h[2], h[3]};
        for (int i = 0; i < 16; i++) w[i] = b[i * 4] | (unsigned)b[i * 4 + 1] << 8 | (unsigned)b[i * 4 + 2] << 16 | (unsigned)b[i * 4 + 3] << 24;
        for (int i = 0; i < 64; i++) {
            unsigned f;
            int g;
            if (i < 16) f = (v[1] & v[2]) | (~v[1] & v[3]), g = i;
            else if (i < 32) f = (v[3] & v[1]) | (~v[3] & v[2]), g = (5 * i + 1) % 16;
            else if (i < 48) f = v[1] ^ v[2] ^ v[3], g = (3 * i + 5) % 16;
            else f = v[2] ^ (v[1] | ~v[3]), g = 7 * i % 16;
            f += v[0] + K[i] + w[g];
            v[0] = v[3], v[3] = v[2], v[2] = v[1];
            int s = S[i / 16 * 4 + i % 4];
            v[1] += f << s | f >> (32 - s);
        }
        for (int i = 0; i < 4; i++) h[i] += v[i];
    }
    for (int i = 0; i < 16; i++) out[i] = (unsigned char)(h[i / 4] >> i % 4 * 8);
}

static void rc4(const unsigned char *key, int key_len, const unsigned char *in, size_t n, unsigned char *out) {
    unsigned char s[256], t;
    int i, j = 0;
    for (i = 0; i < 256; i++) s[i] = (unsigned char)i;
    for (i = 0; i < 256; i++) {
        j = (j + s[i] + key[i % key_len]) & 255;
        t = s[i], s[i] = s[j], s[j] = t;
    }
    i = j = 0;
    for (size_t k = 0; k < n; k++) {
        i = (i + 1) & 255;
        j = (j + s[i]) & 255;
        t = s[i], s[i] = s[j], s[j] = t;
        out[k] = in[k] ^ s[(s[i] + s[j]) & 255];
    }
}

/* AES both ways, with keys of 16 or 32 bytes. */
static unsigned char aes_box[256], aes_back[256];
typedef struct { unsigned char k[240]; int rounds; } Aes;

static unsigned char aes_twice(unsigned char x) { return (unsigned char)(x << 1 ^ (x >> 7) * 0x1b); }
static unsigned char aes_times(unsigned char a, unsigned char b) {
    unsigned char r = 0;
    for (; b; b >>= 1, a = aes_twice(a))
        if (b & 1) r ^= a;
    return r;
}

static void aes_key(Aes *a, const unsigned char *key, int len) {
    if (!aes_box[0]) {
        unsigned char p = 1, q = 1;
        do { /* (p goes through all numbers, q is always 1 / p) */
            p = (unsigned char)(p ^ aes_twice(p));
            q ^= (unsigned char)(q << 1), q ^= (unsigned char)(q << 2), q ^= (unsigned char)(q << 4);
            if (q & 0x80) q ^= 0x09;
            unsigned x = q | (unsigned)q << 8;
            unsigned char v = (unsigned char)(q ^ (x >> 7) ^ (x >> 6) ^ (x >> 5) ^ (x >> 4) ^ 0x63);
            aes_box[p] = v;
            aes_back[v] = p;
        } while (p != 1);
        aes_back[0x63] = 0;
        aes_box[0] = 0x63;
    }
    int words = len / 4;
    unsigned char rcon = 1;
    a->rounds = words + 6;
    memcpy(a->k, key, (size_t)len);
    for (int i = words; i < (a->rounds + 1) * 4; i++) {
        unsigned char t[4];
        memcpy(t, a->k + (i - 1) * 4, 4);
        if (i % words == 0) {
            unsigned char f = t[0];
            t[0] = aes_box[t[1]] ^ rcon, t[1] = aes_box[t[2]], t[2] = aes_box[t[3]], t[3] = aes_box[f];
            rcon = aes_twice(rcon);
        } else if (words > 6 && i % words == 4) for (int k = 0; k < 4; k++) t[k] = aes_box[t[k]];
        for (int k = 0; k < 4; k++) a->k[i * 4 + k] = a->k[(i - words) * 4 + k] ^ t[k];
    }
}

static void aes_lock(const Aes *a, const unsigned char in[16], unsigned char out[16]) {
    unsigned char s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ a->k[i];
    for (int r = 1; r <= a->rounds; r++) {
        for (int i = 0; i < 16; i++) t[i] = aes_box[s[(i + i % 4 * 4) % 16]];
        if (r < a->rounds) for (int c = 0; c < 16; c += 4) {
            unsigned char all = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3], first = t[c];
            for (int i = 0; i < 4; i++) t[c + i] ^= all ^ aes_twice(t[c + i] ^ (i < 3 ? t[c + i + 1] : first));
        }
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ a->k[r * 16 + i];
    }
    memcpy(out, s, 16);
}

static void aes_open(const Aes *a, const unsigned char in[16], unsigned char out[16]) {
    static unsigned char by[4][256]; /* 9, 11, 13 and 14 times */
    if (!by[0][1]) for (int i = 255; i >= 0; i--) {
        by[3][i] = aes_times((unsigned char)i, 14), by[1][i] = aes_times((unsigned char)i, 11), by[2][i] = aes_times((unsigned char)i, 13);
        by[0][i] = aes_times((unsigned char)i, 9);
    }
    unsigned char s[16], t[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ a->k[a->rounds * 16 + i];
    for (int r = a->rounds - 1; r >= 0; r--) {
        for (int i = 0; i < 16; i++) t[(i + i % 4 * 4) % 16] = aes_back[s[i]];
        for (int i = 0; i < 16; i++) t[i] ^= a->k[r * 16 + i];
        if (r) for (int c = 0; c < 16; c += 4) {
            const unsigned char *q = t + c;
            for (int i = 0; i < 4; i++) s[c + i] = by[3][q[i]] ^ by[1][q[(i + 1) % 4]] ^ by[2][q[(i + 2) % 4]] ^ by[0][q[(i + 3) % 4]];
        } else memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}

/* Chained blocks. */
static void aes_chain_open(const Aes *a, unsigned char iv[16], const unsigned char *in, size_t n, unsigned char *out) {
    for (size_t at = 0; at + 16 <= n; at += 16) {
        unsigned char keep[16], b[16];
        memcpy(keep, in + at, 16);
        aes_open(a, keep, b);
        for (int i = 0; i < 16; i++) out[at + (size_t)i] = b[i] ^ iv[i];
        memcpy(iv, keep, 16);
    }
}

/* What belongs to an object. (`out` may be `in`.) */
static void decipher(Pdf *p, int id, int gen, int cipher, const unsigned char *in, size_t n, unsigned char *out, size_t *out_n) {
    unsigned char key[32], text[41], iv[16];
    int len = p->key_len;
    if (cipher == 3) memcpy(key, p->key, 32), len = 32;
    else {
        memcpy(text, p->key, (size_t)len);
        text[len] = (unsigned char)id, text[len + 1] = (unsigned char)(id >> 8), text[len + 2] = (unsigned char)(id >> 16);
        text[len + 3] = (unsigned char)gen, text[len + 4] = (unsigned char)(gen >> 8);
        if (cipher == 2) memcpy(text + len + 5, "sAlT", 4);
        unsigned char sum[16];
        md5(text, (size_t)len + (cipher == 2 ? 9 : 5), sum);
        len = len + 5 > 16 ? 16 : len + 5;
        memcpy(key, sum, (size_t)len);
    }
    if (cipher == 1) {
        rc4(key, len, in, n, out);
        *out_n = n;
        return;
    }
    if (n < 32) {
        *out_n = 0;
        return;
    }
    Aes a;
    aes_key(&a, key, cipher == 3 ? 32 : 16);
    memcpy(iv, in, 16);
    n = (n - 16) & ~(size_t)15;
    aes_chain_open(&a, iv, in + 16, n, out);
    unsigned pad = out[n - 1];
    *out_n = pad >= 1 && pad <= 16 ? n - pad : n;
}

/* The long sum of the newest files (revision 6), or the plain one (5). */
static void long_sum(const unsigned char *word, size_t word_len, const unsigned char *salt, const unsigned char *more, size_t more_len, int revision, unsigned char out[32]) {
    unsigned char first[127 + 8 + 48], k[64];
    memcpy(first, word, word_len);
    memcpy(first + word_len, salt, 8);
    if (more_len) memcpy(first + word_len + 8, more, more_len);
    sha256(first, word_len + 8 + more_len, k);
    if (revision >= 6) {
        static unsigned char block[64 * (127 + 64 + 48)];
        size_t k_len = 32;
        for (int round = 0;; round++) {
            size_t one = word_len + k_len + more_len;
            for (int i = 0; i < 64; i++) {
                memcpy(block + (size_t)i * one, word, word_len);
                memcpy(block + (size_t)i * one + word_len, k, k_len);
                if (more_len) memcpy(block + (size_t)i * one + word_len + k_len, more, more_len);
            }
            Aes a;
            unsigned char iv[16];
            aes_key(&a, k, 16);
            memcpy(iv, k + 16, 16);
            for (size_t at = 0; at < one * 64; at += 16) {
                for (int i = 0; i < 16; i++) iv[i] ^= block[at + (size_t)i];
                aes_lock(&a, iv, iv);
                memcpy(block + at, iv, 16);
            }
            int rest = 0;
            for (int i = 0; i < 16; i++) rest += block[i];
            rest %= 3;
            if (rest == 0) sha256(block, one * 64, k), k_len = 32;
            else if (rest == 1) sha384(block, one * 64, k), k_len = 48;
            else sha512(block, one * 64, k), k_len = 64;
            if (round >= 63 && block[one * 64 - 1] <= round - 31) break;
        }
    }
    memcpy(out, k, 32);
}

static const unsigned char PADDING[33] = "\x28\xBF\x4E\x5E\x4E\x75\x8A\x41\x64\x00\x4E\x56\xFF\xFA\x01\x08\x2E\x2E\x00\xB6\xD0\x68\x3E\x80\x2F\x0C\xA9\xFE\x64\x53\x69\x7A";

typedef struct {
    int revision, bits, plain_metadata;
    const Obj *o, *u, *oe, *ue, *id;
    unsigned rights;
} Lock;

/* The key with this as the reader's password, if it fits. */
static int try_reader(Pdf *p, const Lock *k, const unsigned char *word, size_t word_len) {
    unsigned char text[32 + 32 + 4 + 4 + 256], sum[16];
    size_t n = 32, id_len = k->id->type == O_STR ? (size_t)k->id->len : 0;
    int len = k->bits / 8;
    for (size_t i = 0; i < 32; i++) text[i] = i < word_len ? word[i] : PADDING[i - word_len];
    memcpy(text + n, k->o->s, 32), n += 32;
    for (int i = 0; i < 4; i++) text[n++] = (unsigned char)(k->rights >> 8 * i);
    if (id_len > 256) id_len = 256;
    if (id_len) memcpy(text + n, k->id->s, id_len), n += id_len;
    if (k->revision >= 4 && k->plain_metadata) memset(text + n, 255, 4), n += 4;
    md5(text, n, sum);
    if (k->revision >= 3) for (int i = 0; i < 50; i++) md5(sum, (size_t)len, sum);
    memcpy(p->key, sum, (size_t)len);
    p->key_len = len;
    if (k->revision == 2) {
        rc4(p->key, len, PADDING, 32, text);
        return !memcmp(text, k->u->s, 32);
    }
    memcpy(text, PADDING, 32);
    if (id_len) memcpy(text + 32, k->id->s, id_len);
    md5(text, 32 + id_len, sum);
    for (int r = 0; r < 20; r++) {
        unsigned char key[16];
        for (int i = 0; i < len; i++) key[i] = p->key[i] ^ (unsigned char)r;
        rc4(key, len, sum, 16, sum);
    }
    return !memcmp(sum, k->u->s, 16);
}

/* The owner's password gives the reader's. */
static int try_owner(Pdf *p, const Lock *k, const unsigned char *word, size_t word_len) {
    unsigned char text[32], sum[16];
    int len = k->bits / 8;
    for (size_t i = 0; i < 32; i++) text[i] = i < word_len ? word[i] : PADDING[i - word_len];
    md5(text, 32, sum);
    if (k->revision >= 3) for (int i = 0; i < 50; i++) md5(sum, 16, sum);
    memcpy(text, k->o->s, 32);
    if (k->revision == 2) rc4(sum, len, text, 32, text);
    else for (int r = 19; r >= 0; r--) {
        unsigned char key[16];
        for (int i = 0; i < len; i++) key[i] = sum[i] ^ (unsigned char)r;
        rc4(key, len, text, 32, text);
    }
    return try_reader(p, k, text, 32);
}

static int try_new(Pdf *p, const Lock *k, const unsigned char *word, size_t word_len) { /* (revisions 5 and 6) */
    unsigned char sum[32], iv[16] = {0};
    const unsigned char *u = (const unsigned char *)k->u->s, *o = (const unsigned char *)k->o->s;
    if (word_len > 127) word_len = 127;
    const Obj *box = NULL;
    long_sum(word, word_len, u + 32, NULL, 0, k->revision, sum);
    if (!memcmp(sum, u, 32)) long_sum(word, word_len, u + 40, NULL, 0, k->revision, sum), box = k->ue;
    else {
        long_sum(word, word_len, o + 32, u, 48, k->revision, sum);
        if (!memcmp(sum, o, 32)) long_sum(word, word_len, o + 40, u, 48, k->revision, sum), box = k->oe;
    }
    if (!box || box->type != O_STR || box->len < 32) return 0;
    Aes a;
    aes_key(&a, sum, 32);
    aes_chain_open(&a, iv, (const unsigned char *)box->s, 32, p->key);
    p->key_len = 32;
    return 1;
}

static int cipher_named(Pdf *p, Obj *lock, const char *use) {
    Obj *name = get(p, lock, use), *all = get(p, lock, "CF");
    if (name->type != O_NAME || !strcmp(name->s, "Identity")) return 0;
    Obj *how = get(p, get(p, all, name->s), "CFM");
    return is_name(how, "V2") ? 1 : is_name(how, "AESV2") ? 2 : is_name(how, "AESV3") ? 3 : 0;
}

/* 0: opened (or not locked); 1: it wants another password; -1: a kind that is not known. */
static int unlock(Pdf *p, const char *password) {
    Obj *raw = p->trailer ? raw_get(p->trailer, "Encrypt") : &NOTHING;
    if (!raw->type) return 0;
    p->cipher_strings = p->cipher_streams = 0; /* (it is not locked itself) */
    Obj *lock = follow(p, raw);
    if (lock->type != O_DICT) return 0;
    int version = int_of(p, lock, "V", 0);
    Lock k = {0};
    k.revision = int_of(p, lock, "R", 0);
    k.o = get(p, lock, "O"), k.u = get(p, lock, "U"), k.oe = get(p, lock, "OE"), k.ue = get(p, lock, "UE");
    k.id = item(p, get(p, p->trailer, "ID"), 0);
    k.rights = (unsigned)(long long)num_of(p, lock, "P", 0);
    Obj *meta = get(p, lock, "EncryptMetadata");
    k.plain_metadata = meta->type == O_BOOL && !is_true(meta);
    k.bits = version == 1 ? 40 : int_of(p, lock, "Length", version >= 4 ? 128 : 40);
    if (k.bits < 40) k.bits *= 8; /* (some give bytes) */
    if (version == 4) k.bits = 128;
    if (!is_name(get(p, lock, "Filter"), "Standard") || version < 1 || version > 5 || version == 3 || k.revision < 2 || k.revision > 6) return -1;
    if (k.o->type != O_STR || k.u->type != O_STR || k.o->len < (version == 5 ? 48 : 32) || k.u->len < (version == 5 ? 48 : 32)) return -1;
    if (version < 5 && (k.bits < 40 || k.bits > 128 || k.bits % 8)) return -1;
    p->locked = 1;
    p->plain_metadata = k.plain_metadata;
    const unsigned char *word = (const unsigned char *)(password ? password : "");
    size_t len = strlen((const char *)word);
    unsigned char latin[128];
    if (version < 5) { /* (old files take letters as one byte each) */
        size_t n = 0;
        for (size_t i = 0; i < len && n < 127;) {
            unsigned c = word[i++];
            if (c >= 0xC2 && c <= 0xC3 && i < len) c = (c & 3) << 6 | (word[i++] & 63);
            latin[n++] = (unsigned char)c;
        }
        word = latin;
        len = n > 32 ? 32 : n;
    }
    int fits = version == 5 ? try_new(p, &k, word, len) : try_reader(p, &k, word, len) || try_owner(p, &k, word, len);
    if (!fits) return 1;
    int strings = version < 4 ? 1 : cipher_named(p, lock, "StrF"), streams = version < 4 ? 1 : cipher_named(p, lock, "StmF");
    /* What was read before the key was known was read wrongly. */
    for (int i = 0; i < p->count; i++)
        if (p->table[i].obj && p->table[i].obj != lock) p->table[i].obj = NULL;
    p->cipher_strings = strings;
    p->cipher_streams = streams;
    return 0;
}
