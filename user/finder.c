/* finder.c - an index of words (see finder.h).

   Every word is kept once, in small letters without accents, with the
   numbers of the files it is in. A question goes through all the words (a
   few milliseconds for half a million) and so finds parts of words, too.
   A file that changed gets a new number; the old one is let go of later. */
#include "finder.h"

#define WORD_MOST 32            /* longer ones are cut */
#define ENTRIES_MOST 16000000u  /* 64 MB of numbers */
#define WORDS_MOST 2000000u
#define DOCS_MOST 300000u
#define QUERY_WORDS 8

/* ---- small things ---- */

static unsigned hash_of(const char *s, size_t n) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h ^ h >> 15;
}

/* Room for one more of `size` bytes; 0 if there is no memory. */
static int room_for(void **list, unsigned *room, unsigned count, size_t size) {
    if (count < *room) return 1;
    unsigned more = *room ? *room + *room / 2 + 8 : 64;
    void *bigger = realloc(*list, more * size);
    if (!bigger) return 0;
    *list = bigger;
    *room = more;
    return 1;
}

/* The next word from *at on, as it is kept; its length, 0 at the end. Signs
   of scripts written without spaces are words by themselves. */
static int next_word(const char *text, size_t len, size_t *at, char out[WORD_MOST + 4]) {
    int n = 0;
    while (*at < len) {
        unsigned code = (unsigned char)text[*at];
        int bytes = code < 0x80 ? 1 : utf8_get(text + *at, (i64)(len - *at), &code);
        int own = code >= 0x2E80 && code < 0xAC00;
        if (code >= 'a' && code <= 'z') {
        } else if (code >= 'A' && code <= 'Z') {
            code += 32;
        } else if (code < 0x80 ? code < '0' || code > '9' : code == 0xFFFD || !utf8_letter(code)) {
            *at += (size_t)bytes;
            if (n) return n;
            continue;
        } else if (code >= 0x80) {
            code = utf8_lower(utf8_base(code));
        }
        if (own && n) return n;
        *at += (size_t)bytes;
        if (n < WORD_MOST) n += code < 0x80 ? (out[n] = (char)code, 1) : utf8_put(out + n, code);
        if (own) return n;
    }
    return n;
}

static char *plain_name(const char *path) {
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
    char *out = malloc(strlen(name) * 4 + 4); /* (a wrong byte becomes three) */
    size_t n = 0;
    if (!out) return NULL;
    while (*name) {
        unsigned code;
        name += utf8_get(name, -1, &code);
        if (n < 1000) n += (size_t)utf8_put(out + n, utf8_lower(utf8_base(code)));
    }
    out[n] = 0;
    return out;
}

/* ---- files ---- */

static unsigned path_slot(const finder *f, const char *path) {
    unsigned i = hash_of(path, strlen(path)) & (f->path_slots - 1);
    while (f->paths[i] && strcmp(f->docs[f->paths[i] - 1].path, path)) i = (i + 1) & (f->path_slots - 1);
    return i;
}

static int paths_again(finder *f, unsigned slots) {
    unsigned *table = calloc(slots, sizeof(*table));
    if (!table) return 0;
    free(f->paths);
    f->paths = table;
    f->path_slots = slots;
    for (unsigned d = 0; d < f->doc_count; d++)
        if (!f->docs[d].gone) table[path_slot(f, f->docs[d].path)] = d + 1;
    return 1;
}

long finder_find(const finder *f, const char *path) {
    if (!f->path_slots) return -1;
    unsigned d = f->paths[path_slot(f, path)];
    return d && !f->docs[d - 1].gone ? (long)d - 1 : -1;
}

static void let_go(finder *f, unsigned d) {
    if (f->docs[d].gone) return;
    f->docs[d].gone = 1;
    f->gone++;
}

void finder_remove(finder *f, const char *path) {
    long d = finder_find(f, path);
    size_t n = strlen(path);
    if (d >= 0) let_go(f, (unsigned)d);
    if (d >= 0 && !f->docs[d].folder) return;
    if (n && path[n - 1] == '/') n--;
    for (unsigned i = 0; i < f->doc_count; i++)
        if (!strncmp(f->docs[i].path, path, n) && f->docs[i].path[n] == '/') let_go(f, i);
}

static long doc_new(finder *f, const char *path, int folder, u64 modified, i64 size) {
    if (f->doc_count >= DOCS_MOST || !room_for((void **)&f->docs, &f->doc_room, f->doc_count, sizeof(finder_doc))) return -1;
    if (f->doc_count * 2 >= f->path_slots && !paths_again(f, f->path_slots ? f->path_slots * 2 : 256)) return -1;
    finder_doc doc = {0};
    doc.path = malloc(strlen(path) + 1);
    doc.plain = plain_name(path);
    if (!doc.path || !doc.plain) {
        free(doc.path);
        free(doc.plain);
        return -1;
    }
    strcpy(doc.path, path);
    doc.modified = modified;
    doc.size = size;
    doc.folder = (unsigned char)folder;
    f->docs[f->doc_count] = doc;
    f->paths[path_slot(f, path)] = f->doc_count + 1;
    return (long)f->doc_count++;
}

/* ---- words ---- */

static int words_again(finder *f, unsigned slots) {
    unsigned *table = calloc(slots, sizeof(*table));
    if (!table) return 0;
    free(f->slots);
    f->slots = table;
    f->slot_count = slots;
    for (unsigned w = 0; w < f->word_count; w++) {
        const char *s = f->letters + f->words[w].text;
        unsigned i = hash_of(s, strlen(s)) & (slots - 1);
        while (table[i]) i = (i + 1) & (slots - 1);
        table[i] = w + 1;
    }
    return 1;
}

/* The number of a word, a new one if it was not known; -1: no room. */
static long word_number(finder *f, const char *s, size_t n) {
    if (f->word_count * 2 >= f->slot_count && !words_again(f, f->slot_count ? f->slot_count * 2 : 1024)) return -1;
    unsigned i = hash_of(s, n) & (f->slot_count - 1);
    for (; f->slots[i]; i = (i + 1) & (f->slot_count - 1)) {
        const char *known = f->letters + f->words[f->slots[i] - 1].text;
        if (!memcmp(known, s, n) && !known[n]) return (long)f->slots[i] - 1;
    }
    if (f->word_count >= WORDS_MOST || !room_for((void **)&f->words, &f->word_room, f->word_count, sizeof(finder_word))) return -1;
    if (f->letter_count + WORD_MOST + 8 > f->letter_room) {
        unsigned more = f->letter_room + f->letter_room / 2 + 4096;
        char *bigger = realloc(f->letters, more);
        if (!bigger) return -1;
        memset(bigger + f->letter_room, 0, more - f->letter_room); /* (looking at one never leaves it) */
        f->letters = bigger;
        f->letter_room = more;
    }
    finder_word word = {f->letter_count, 0, 0, 0, NULL};
    memcpy(f->letters + f->letter_count, s, n);
    f->letters[f->letter_count + n] = 0;
    f->letter_count += (unsigned)n + 1;
    f->words[f->word_count] = word;
    f->slots[i] = ++f->word_count;
    return (long)f->word_count - 1;
}

static int word_in(finder *f, unsigned w, unsigned doc) {
    finder_word *word = &f->words[w];
    if (word->count && (word->more ? word->more[word->count - 1] : word->one) == doc) return 1; /* (it had it before) */
    if (f->entries >= ENTRIES_MOST) return 0;
    if (!word->count) {
        word->one = doc;
    } else {
        if (word->count >= word->room) {
            unsigned more = word->count < 4 ? 4 : word->count + word->count / 2;
            unsigned *bigger = realloc(word->more, more * sizeof(unsigned));
            if (!bigger) return 0;
            if (!word->more) bigger[0] = word->one;
            word->more = bigger;
            word->room = more;
        }
        word->more[word->count] = doc;
    }
    word->count++;
    f->entries++;
    return 1;
}

long finder_add(finder *f, const char *path, int folder, u64 modified, i64 size, const char *text, size_t len) {
    long old = finder_find(f, path);
    if (old >= 0) let_go(f, (unsigned)old);
    long d = doc_new(f, path, folder, modified, size);
    if (d < 0 || !text) return d;
    char word[WORD_MOST + 4];
    size_t at = 0;
    for (int n; (n = next_word(text, len, &at, word)) > 0;) {
        if (n == 1) continue;
        long w = word_number(f, word, (size_t)n);
        if (w < 0 || !word_in(f, (unsigned)w, (unsigned)d)) {
            f->full = 1;
            break;
        }
    }
    f->docs[d].inside = 1;
    return d;
}

void finder_free(finder *f) {
    for (unsigned i = 0; i < f->doc_count; i++) {
        free(f->docs[i].path);
        free(f->docs[i].plain);
    }
    for (unsigned i = 0; i < f->word_count; i++) free(f->words[i].more);
    free(f->docs);
    free(f->paths);
    free(f->words);
    free(f->slots);
    free(f->letters);
    memset(f, 0, sizeof(*f));
}

void finder_tidy(finder *f) {
    if (f->gone < 500 || f->gone * 2 < f->doc_count) return;
    unsigned *now = malloc(f->doc_count * sizeof(unsigned) + 1), kept = 0;
    if (!now) return;
    for (unsigned d = 0; d < f->doc_count; d++) {
        now[d] = kept;
        if (f->docs[d].gone) {
            now[d] = ~0u;
            free(f->docs[d].path);
            free(f->docs[d].plain);
        } else {
            f->docs[kept++] = f->docs[d];
        }
    }
    f->doc_count = kept;
    f->gone = 0;
    unsigned words = 0, letters = 0;
    f->entries = 0;
    for (unsigned w = 0; w < f->word_count; w++) {
        finder_word word = f->words[w];
        unsigned n = 0, *list = word.more ? word.more : &word.one;
        for (unsigned i = 0; i < word.count; i++)
            if (now[list[i]] != ~0u) list[n++] = now[list[i]];
        if (!n) {
            free(word.more);
            continue;
        }
        const char *s = f->letters + word.text;
        size_t len = strlen(s) + 1;
        memmove(f->letters + letters, s, len);
        word.text = letters;
        word.count = n;
        letters += (unsigned)len;
        f->entries += n;
        f->words[words++] = word;
    }
    f->word_count = words;
    f->letter_count = letters;
    f->full = 0;
    free(now);
    paths_again(f, f->path_slots);
    words_again(f, f->slot_count);
}

/* ---- asking ---- */

/* The next part of a question: a word, or what is in quotes. */
static int next_part(const char **at, char *out, size_t max) {
    const char *p = *at;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return 0;
    char end = ' ';
    if (*p == '"') end = *p++;
    size_t n = 0;
    while (*p && *p != end) {
        if (n < max - 1) out[n++] = *p;
        p++;
    }
    if (*p) p++;
    out[n] = 0;
    utf8_trim(out);
    *at = p;
    return 1;
}

/* Has this part to be looked for in the text itself (it is not just one word)? */
static int is_exact(const char *part) {
    char word[WORD_MOST + 4];
    size_t at = 0, len = strlen(part);
    int n = next_word(part, len, &at, word);
    return n && (at < len || n >= WORD_MOST || !utf8_letter((unsigned char)part[0] < 0x80 ? (unsigned)part[0] : 'a'));
}

int finder_exact(const char *query) {
    char part[200];
    while (next_part(&query, part, sizeof(part)))
        if (is_exact(part)) return 1;
    return 0;
}

static int better(const finder *f, const finder_match *a, const finder_match *b) {
    if (a->points != b->points) return a->points > b->points;
    return f->docs[a->doc].modified > f->docs[b->doc].modified;
}

int finder_ask(const finder *f, const char *query, const char *under, finder_match *out, int max) {
    char words[QUERY_WORDS][WORD_MOST + 4];
    int lens[QUERY_WORDS], count = 0;
    size_t at = 0, len = strlen(query), top = under ? strlen(under) : 0;
    while (count < QUERY_WORDS && (lens[count] = next_word(query, len, &at, words[count])) > 0) words[count][lens[count]] = 0, count++;
    if (!count || !f->doc_count || max <= 0) return 0;
    if (top && under[top - 1] == '/') top--;
    typedef struct {
        unsigned char inside, named;
        unsigned short points;
    } mark;
    mark *marks = calloc(f->doc_count, sizeof(mark));
    if (!marks) return 0;
    for (int q = 0; q < count; q++) {
        const char *want = words[q];
        int n = lens[q];
        for (unsigned w = 0; w < f->word_count; w++) {
            const char *start = f->letters + f->words[w].text, *s = start;
            while (*s && (*s != *want || strncmp(s, want, (size_t)n))) s++;
            if (!*s) continue;
            int points = s > start ? 2 : s[n] ? 10 : 30; /* in a word, at its start, all of it */
            const finder_word *word = &f->words[w];
            const unsigned *list = word->more ? word->more : &word->one;
            for (unsigned i = 0; i < word->count; i++) {
                mark *m = &marks[list[i]];
                if (!(m->inside >> q & 1) || m->points < points) m->points = (unsigned short)(m->points + points);
                m->inside |= (unsigned char)(1 << q);
            }
        }
    }
    int found = 0, all = (1 << count) - 1;
    for (unsigned d = 0; d < f->doc_count; d++) {
        const finder_doc *doc = &f->docs[d];
        if (doc->gone || (top && (strncmp(doc->path, under, top) || doc->path[top] != '/'))) continue;
        unsigned points = marks[d].points;
        for (int q = 0; q < count; q++) {
            const char *s = strstr(doc->plain, words[q]);
            if (!s) continue;
            marks[d].named |= (unsigned char)(1 << q);
            points += s == doc->plain ? 300 : 200;
        }
        if ((marks[d].inside | marks[d].named) != all) continue;
        finder_match m = {d, points, marks[d].named == all};
        if (found == max && !better(f, &m, &out[max - 1])) continue;
        int i = found < max ? found++ : max - 1;
        for (; i > 0 && better(f, &m, &out[i - 1]); i--) out[i] = out[i - 1];
        out[i] = m;
    }
    free(marks);
    return found;
}

int finder_is_text(const char *data, size_t len) {
    size_t look = len < 4096 ? len : 4096, odd = 0;
    for (size_t i = 0; i < look;) {
        unsigned code = (unsigned char)data[i];
        if (code == 0) return 0;
        if (code < 0x80) {
            if (code < 32 && code != '\n' && code != '\r' && code != '\t' && code != 27 && code != 12) odd++;
            i++;
            continue;
        }
        int n = utf8_get(data + i, (i64)(len - i), &code);
        if (code == 0xFFFD) odd++;
        i += (size_t)n;
    }
    return odd * 20 <= look;
}

size_t finder_strip(char *text, size_t len) {
    size_t n = 0;
    for (size_t i = 0; i < len;) {
        if (text[i] != '<') {
            text[n++] = text[i++];
            continue;
        }
        const char *end = NULL;
        if (len - i > 7 && !strncasecmp(text + i, "<script", 7)) end = "</script";
        else if (len - i > 6 && !strncasecmp(text + i, "<style", 6)) end = "</style";
        else if (len - i > 4 && !strncmp(text + i, "<!--", 4)) end = "-->";
        size_t k = i + 1;
        if (end) {
            size_t e = strlen(end);
            while (k + e <= len && strncasecmp(text + k, end, e)) k++;
        }
        while (k < len && text[k] != '>') k++;
        i = k < len ? k + 1 : len;
        text[n++] = ' ';
    }
    text[n] = 0;
    return n;
}

int finder_says(const char *text, const char *query, char *out, size_t max) {
    char part[200];
    const char *place = NULL;
    out[0] = 0;
    while (next_part(&query, part, sizeof(part))) {
        const char *at = text_find(text, part);
        if (!at && is_exact(part)) return 0;
        if (at && !place) place = at;
    }
    if (!place || max < 24) return 1;
    /* From the start of the line on, if that is near, or a word a little before it. */
    const char *from = place;
    while (from > text && place - from < 48 && from[-1] != '\n') from--;
    if (from > text && from[-1] != '\n') from = place - 24;
    while (from < place && ((unsigned char)*from & 0xC0) == 0x80) from++;
    if (from > text && from[-1] != '\n' && from[-1] != ' ') {
        const char *space = from;
        while (space < place && *space != ' ') space++;
        if (space < place) from = space + 1;
    }
    size_t n = 0;
    for (int gap = 0; *from && n < max - 5; from++) {
        if ((unsigned char)*from <= ' ' || *from == 127) {
            gap = n > 0;
            continue;
        }
        if (gap) out[n++] = ' ';
        gap = 0;
        out[n++] = *from;
    }
    out[n] = 0;
    utf8_trim(out);
    return 1;
}

/* ---- as a file ----

   "RDXFIND1", how many files, words and letters, then the files, the words
   (numbers of files as differences, 7 bits a byte), and a sum over all. */

typedef struct {
    char *data;
    size_t len, room;
    int bad;
} out_buf;

static void out_bytes(out_buf *o, const void *data, size_t n) {
    if (o->bad) return;
    if (o->len + n > o->room) {
        size_t more = (o->len + n) * 3 / 2 + 4096;
        char *bigger = realloc(o->data, more);
        if (!bigger) {
            o->bad = 1;
            return;
        }
        o->data = bigger;
        o->room = more;
    }
    memcpy(o->data + o->len, data, n);
    o->len += n;
}

static void out_number(out_buf *o, u64 n) {
    unsigned char b[10];
    size_t k = 0;
    while (n >= 0x80) b[k++] = (unsigned char)(n | 0x80), n >>= 7;
    b[k++] = (unsigned char)n;
    out_bytes(o, b, k);
}

static u64 sum_of(const char *data, size_t len) {
    u64 h = 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) h = (h ^ (unsigned char)data[i]) * 1099511628211ull;
    return h;
}

char *finder_pack(const finder *f, size_t *len) {
    out_buf o = {0};
    out_bytes(&o, "RDXFIND1", 8);
    out_number(&o, f->doc_count);
    out_number(&o, f->word_count);
    for (unsigned d = 0; d < f->doc_count; d++) {
        const finder_doc *doc = &f->docs[d];
        size_t n = strlen(doc->path);
        out_number(&o, n);
        out_bytes(&o, doc->path, n);
        out_number(&o, doc->modified);
        out_number(&o, (u64)doc->size);
        out_number(&o, (u64)(doc->gone | doc->folder << 1 | doc->inside << 2));
    }
    for (unsigned w = 0; w < f->word_count; w++) {
        const finder_word *word = &f->words[w];
        const char *s = f->letters + word->text;
        size_t n = strlen(s);
        const unsigned *list = word->more ? word->more : &word->one;
        unsigned before = 0;
        out_number(&o, n);
        out_bytes(&o, s, n);
        out_number(&o, word->count);
        for (unsigned i = 0; i < word->count; i++) out_number(&o, list[i] - before), before = list[i];
    }
    u64 sum = o.bad ? 0 : sum_of(o.data, o.len);
    out_bytes(&o, &sum, 8);
    if (o.bad) {
        free(o.data);
        return NULL;
    }
    *len = o.len;
    return o.data;
}

typedef struct {
    const char *data;
    size_t len, at;
    int bad;
} in_buf;

static u64 in_number(in_buf *in) {
    u64 n = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (in->at >= in->len) break;
        unsigned char b = (unsigned char)in->data[in->at++];
        n |= (u64)(b & 0x7F) << shift;
        if (b < 0x80) return n;
    }
    in->bad = 1;
    return 0;
}

static int in_text(in_buf *in, char *out, size_t max) {
    u64 n = in_number(in);
    if (in->bad || n == 0 || n >= max || n > in->len - in->at || memchr(in->data + in->at, 0, (size_t)n)) {
        in->bad = 1;
        return 0;
    }
    memcpy(out, in->data + in->at, (size_t)n);
    out[n] = 0;
    in->at += (size_t)n;
    return (int)n;
}

int finder_unpack(finder *f, const char *data, size_t len) {
    memset(f, 0, sizeof(*f));
    u64 sum;
    if (len < 18 || memcmp(data, "RDXFIND1", 8)) return -1;
    memcpy(&sum, data + len - 8, 8);
    if (sum != sum_of(data, len - 8)) return -1;
    in_buf in = {data, len - 8, 8, 0};
    u64 docs = in_number(&in), words = in_number(&in);
    if (docs > DOCS_MOST || words > WORDS_MOST) in.bad = 1;
    for (u64 d = 0; d < docs && !in.bad; d++) {
        char path[1100];
        if (!in_text(&in, path, sizeof(path))) break;
        u64 modified = in_number(&in), size = in_number(&in), flags = in_number(&in);
        if (in.bad || (!(flags & 1) && finder_find(f, path) >= 0)) {
            in.bad = 1;
            break;
        }
        /* (One that is gone must not take the place of one that is not.) */
        long n = doc_new(f, path, flags >> 1 & 1, modified, (i64)size);
        if (n != (long)d) in.bad = 1;
        else {
            f->docs[n].inside = flags >> 2 & 1;
            if (flags & 1) let_go(f, (unsigned)n);
        }
    }
    for (u64 w = 0; w < words && !in.bad; w++) {
        char word[WORD_MOST + 4];
        int n = in_text(&in, word, sizeof(word));
        u64 count = in_number(&in), at = 0;
        long number = in.bad ? -1 : word_number(f, word, (size_t)n);
        if (number != (long)w || count > docs) in.bad = 1;
        for (u64 i = 0; i < count && !in.bad; i++) {
            u64 more = in_number(&in);
            if (more > docs || (i && !more)) in.bad = 1;
            at += more;
            if (at >= docs) in.bad = 1;
            if (!in.bad && !word_in(f, (unsigned)number, (unsigned)at)) in.bad = 1;
        }
    }
    if (!in.bad && in.at == in.len) return 0;
    finder_free(f);
    return -1;
}

/* ---- asking the program that keeps it ---- */

int find_connect(void) {
    char name[40];
    snprintf(name, sizeof(name), "index-%d", user_id());
    int fd = local_connect(name);
    if (fd >= 0 && local_peer(fd) != user_id()) { /* somebody else took the name */
        close(fd);
        return -1;
    }
    return fd;
}

int find_ask(int fd, const char *words, const char *under, int most) {
    char line[900];
    int n = snprintf(line, sizeof(line), "%d\t%s\t%s", most, under ? under : "", words);
    if (n >= (int)sizeof(line) - 1) return -1;
    for (int i = 0; i < n; i++)
        if (line[i] == '\n') line[i] = ' ';
    line[n++] = '\n';
    return fd_write(fd, line, (size_t)n) < 0 ? -1 : 0;
}

int find_line(char *line, find_hit *hit, int *known, int *left) {
    if (line[0] == '.') {
        char *second = strchr(line, '\t');
        if (known) *known = atoi(line + 1);
        if (left) *left = second ? atoi(second + 1) : 0;
        return 0;
    }
    char *path = strchr(line, '\t'), *says = path ? strchr(path + 1, '\t') : NULL;
    if (!says) return -1;
    *path++ = 0;
    *says++ = 0;
    hit->kind = line[0];
    snprintf(hit->path, sizeof(hit->path), "%s", path);
    snprintf(hit->says, sizeof(hit->says), "%s", says);
    return 1;
}

int find_files(const char *words, const char *under, find_hit *hits, int max, int timeout_ms, int *known, int *left) {
    int fd = find_connect(), count = 0, done = 0;
    if (fd < 0) return -1;
    if (find_ask(fd, words, under, max) < 0) {
        close(fd);
        return -1;
    }
    u64 until = uptime_ms() + (u64)timeout_ms;
    char buf[2048], line[1400];
    size_t n = 0;
    while (!done) {
        u64 now = uptime_ms();
        pollfd p = {fd, POLLIN, 0};
        i64 got = now < until && poll(&p, 1, (int)(until - now)) > 0 ? read(fd, buf, sizeof(buf)) : -1;
        if (got <= 0) break;
        for (i64 i = 0; i < got && !done; i++) {
            if (buf[i] != '\n') {
                if (n < sizeof(line) - 1) line[n++] = buf[i];
                continue;
            }
            line[n] = 0;
            n = 0;
            find_hit hit;
            int what = find_line(line, &hit, known, left);
            if (what == 1 && count < max) hits[count++] = hit;
            done = what == 0;
        }
    }
    close(fd);
    return done ? count : -1;
}
