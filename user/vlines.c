/* vlines.c - reading and writing the lines of .ics and .vcf files. */
#include "vlines.h"

char *vlines_read(const char *path) {
    i64 size;
    if (file_stat(path, &size, NULL) != 0 || size > 16 * 1024 * 1024) return NULL;
    char *data = malloc((size_t)size + 1);
    if (!data) return NULL;
    i64 n = file_read(path, data, (size_t)size);
    char *text = n < 0 ? NULL : vlines_of(data, (size_t)(n < size ? n : size));
    free(data);
    return text;
}

char *vlines_of(const char *data, size_t n) {
    char *text = malloc(n + 2);
    if (!text) return NULL;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (data[i] == '\r' || !data[i]) continue;
        if (k && text[k - 1] == '\n' && (data[i] == ' ' || data[i] == '\t')) k--; /* (goes on) */
        else text[k++] = data[i];
    }
    if (k && text[k - 1] != '\n') text[k++] = '\n';
    text[k] = 0;
    return text;
}

int vline_next(char **at, vline *line, char *raw, int raw_room) {
    char *p = *at;
    while (*p == '\n') p++;
    if (!*p) return 0;
    char *end = strchr(p, '\n');
    if (end) *end = 0;
    *at = end ? end + 1 : p + strlen(p);
    if (raw) snprintf(raw, (size_t)raw_room, "%s", p);
    line->name = p;
    line->parameters = line->value = p + strlen(p);
    int quoted = 0;
    for (char *q = p; *q; q++) {
        if (*q == '"') quoted = !quoted;
        else if (*q == ';' && !quoted && line->parameters == line->value) {
            *q = 0;
            line->parameters = q + 1;
        } else if (*q == ':' && !quoted) {
            *q = 0;
            if (line->parameters == line->value) line->parameters = q;
            line->value = q + 1;
            break;
        }
    }
    char *dot = strchr(p, '.'); /* ("item1.TEL": a group, of no interest) */
    if (dot && dot < line->value) line->name = dot + 1;
    for (char *q = line->name; *q; q++) *q = (char)toupper((unsigned char)*q);
    return 1;
}

int vline_parameter(const vline *line, const char *name, char *out, int max) {
    size_t n = strlen(name);
    for (const char *p = line->parameters; *p;) {
        size_t k = 0;
        while (k < n && toupper((unsigned char)p[k]) == name[k]) k++;
        int same = k == n && p[k] == '=';
        if (same) p += n + 1;
        int at = 0, quoted = 0;
        for (; *p && (quoted || *p != ';'); p++) {
            if (*p == '"') quoted = !quoted;
            else if (same && at < max - 1) out[at++] = *p;
        }
        if (same) {
            out[at] = 0;
            return 1;
        }
        if (*p) p++;
    }
    return 0;
}

void vline_text(const char *value, char *out, int max) {
    int n = 0;
    const char *p = value;
    for (; *p && n < max - 1; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            out[n++] = *p == 'n' || *p == 'N' ? '\n' : *p;
        } else out[n++] = *p;
    }
    out[n] = 0;
    if (*p) utf8_trim(out); /* (it was too long) */
}

/* ---- writing ---- */

static void add(vout *o, const char *s, size_t n) {
    if (o->failed) return;
    if (o->len + n + 1 > o->room) {
        size_t room = (o->len + n) * 2 + 1024;
        char *more = realloc(o->text, room);
        if (!more) {
            o->failed = 1;
            return;
        }
        o->text = more;
        o->room = room;
    }
    memcpy(o->text + o->len, s, n);
    o->len += n;
    o->text[o->len] = 0;
}

/* One line, folded so that none is longer than 75 bytes. */
static void fold(vout *o, const char *line, size_t len) {
    size_t room = 75;
    while (len > room) {
        size_t n = room;
        while (n > 1 && ((unsigned char)line[n] & 0xC0) == 0x80) n--; /* (not inside of a letter) */
        add(o, line, n);
        add(o, "\r\n ", 3);
        line += n;
        len -= n;
        room = 74;
    }
    add(o, line, len);
    add(o, "\r\n", 2);
}

void vout_line(vout *o, const char *name, const char *value) {
    size_t n = strlen(name) + strlen(value) + 2;
    char *line = malloc(n);
    if (!line) {
        o->failed = 1;
        return;
    }
    snprintf(line, n, "%s:%s", name, value);
    fold(o, line, n - 1);
    free(line);
}

void vout_words(vout *o, const char *name, const char *value) {
    if (!value[0]) return;
    char *text = malloc(strlen(value) * 2 + 1);
    if (!text) {
        o->failed = 1;
        return;
    }
    size_t n = 0;
    for (const char *p = value; *p; p++) {
        if (*p == '\n') text[n++] = '\\', text[n++] = 'n';
        else {
            if (strchr("\\;,", *p)) text[n++] = '\\';
            text[n++] = *p;
        }
    }
    text[n] = 0;
    vout_line(o, name, text);
    free(text);
}

void vout_raw(vout *o, const char *lines) {
    while (lines && *lines) {
        const char *end = strchr(lines, '\n');
        size_t n = end ? (size_t)(end - lines) : strlen(lines);
        if (n) fold(o, lines, n);
        lines += n + (end != NULL);
    }
}

char *vout_text(vout *o) {
    char *text = o->text;
    if (o->failed) {
        free(text);
        text = NULL;
    }
    memset(o, 0, sizeof(*o));
    return text;
}

int vout_save(vout *o, const char *path) {
    char part[270];
    snprintf(part, sizeof(part), "%s~", path);
    int result = o->failed || !o->text || file_write(part, o->text, o->len) < 0 ? -1 : file_replace(part, path);
    if (result != 0) file_delete(part);
    free(o->text);
    memset(o, 0, sizeof(*o));
    return result;
}

/* ---- the rest ---- */

void date_of_day(i64 day, int *year, int *month, int *date) {
    i64 z = day + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    int of_era = (int)(z - era * 146097), y = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365;
    int of_year = of_era - (365 * y + y / 4 - y / 100), m = (5 * of_year + 2) / 153;
    *date = of_year - (153 * m + 2) / 5 + 1;
    *month = m < 10 ? m + 3 : m - 9;
    *year = (int)(y + era * 400) + (*month <= 2);
}

void new_uid(char out[48]) {
    static unsigned count;
    unsigned char r[8];
    char text[20];
    getrandom(r, sizeof(r));
    for (int i = 0; i < 8; i++) snprintf(text + 2 * i, 3, "%02x", r[i]);
    snprintf(out, 48, "%llu-%u-%s@rdx", time_now(), ++count, text);
}

char *more_text(char *text, const char *line) {
    size_t had = text ? strlen(text) : 0, n = strlen(line);
    char *more = realloc(text, had + n + 2);
    if (!more) return text;
    memcpy(more + had, line, n);
    memcpy(more + had + n, "\n", 2);
    return more;
}
