/* people.c - contacts as vCards. */
#include "people.h"

person *people_add(people *p, const person *one) {
    if (p->count == p->room) {
        int room = p->room * 2 + 16;
        person *more = realloc(p->list, sizeof(person) * (size_t)room);
        if (!more) return NULL;
        p->list = more;
        p->room = room;
    }
    person *it = &p->list[p->count++];
    *it = *one;
    if (!it->uid[0]) {
        char uid[48];
        new_uid(uid);
        strcpy(it->uid, uid);
    }
    return it;
}

void people_remove(people *p, int i) {
    free(p->list[i].other);
    memmove(&p->list[i], &p->list[i + 1], sizeof(person) * (size_t)(p->count - i - 1));
    p->count--;
}

void people_free(people *p) {
    for (int i = 0; i < p->count; i++) free(p->list[i].other);
    free(p->list);
    memset(p, 0, sizeof(*p));
}

static int by_name(const char *a, const char *b) {
    while (*a && *b) {
        unsigned x, y;
        a += utf8_get(a, -1, &x);
        b += utf8_get(b, -1, &y);
        x = utf8_lower(utf8_base(x));
        y = utf8_lower(utf8_base(y));
        if (x != y) return x < y ? -1 : 1;
    }
    return *a ? 1 : *b ? -1 : 0;
}

void people_sort(people *p) {
    for (int gap = p->count / 2; gap > 0; gap /= 2)
        for (int i = gap; i < p->count; i++) {
            person it = p->list[i];
            int k = i;
            for (; k >= gap && by_name(p->list[k - gap].name, it.name) > 0; k -= gap) p->list[k] = p->list[k - gap];
            p->list[k] = it;
        }
}

/* The parts of "a;b;c" that are not empty, with `between` between them. */
static void join_parts(const char *value, const char *between, char *out, int max) {
    int n = 0;
    out[0] = 0;
    while (1) {
        char part[200];
        int k = 0;
        while (*value && *value != ';') {
            if (*value == '\\' && value[1] && k < (int)sizeof(part) - 2) part[k++] = *value++;
            if (k < (int)sizeof(part) - 1) part[k++] = *value;
            value++;
        }
        part[k] = 0;
        char clear[200];
        vline_text(part, clear, sizeof(clear));
        if (clear[0]) n += snprintf(out + n, (size_t)(max - n), "%s%s", n ? between : "", clear);
        if (n >= max) n = max - 1;
        if (!*value) return;
        value++;
    }
}

/* "Kim Marie Lee": N has the family name first. */
static void name_in_parts(const char *name, char *out, int max) {
    const char *last = strrchr(name, ' ');
    char clean[100];
    snprintf(clean, sizeof(clean), "%s", name);
    for (char *q = clean; *q; q++)
        if (*q == ';' || *q == ',' || *q == '\\') *q = ' ';
    if (last) snprintf(out, (size_t)max, "%s;%.*s;;;", clean + (last - name) + 1, (int)(last - name), clean);
    else snprintf(out, (size_t)max, ";%s;;;", clean);
}

static void kind_of(const vline *line, char out[12]) {
    char types[60];
    out[0] = 0;
    char all[80];
    if (vline_parameter(line, "TYPE", types, sizeof(types))) snprintf(all, sizeof(all), "%s", types);
    else snprintf(all, sizeof(all), "%s", line->parameters); /* (vCard 2.1: TEL;HOME:) */
    for (char *q = all; *q; q++) *q = (char)tolower((unsigned char)*q);
    static const char *const KINDS[] = {"cell", "work", "home", "fax", "other"};
    for (int i = 0; i < 5; i++)
        if (strstr(all, KINDS[i])) {
            strcpy(out, KINDS[i]);
            return;
        }
}

int people_read(people *p, const char *path) { return people_take(p, vlines_read(path)); }

int people_take(people *p, char *text) {
    if (!text) return -1;
    int raw_room = (int)strlen(text) + 1;
    char *raw = malloc((size_t)raw_room), *at = text;
    int inside = 0, read = 0;
    person one;
    vline line;
    memset(&one, 0, sizeof(one));
    while (raw && vline_next(&at, &line, raw, raw_room)) {
        if (!strcmp(line.name, "BEGIN")) {
            memset(&one, 0, sizeof(one));
            inside = 1;
            continue;
        }
        if (!inside) continue;
        const char *n = line.name;
        if (!strcmp(n, "END")) {
            inside = 0;
            if (!one.name[0] && one.name_parts[0]) { /* (no FN: "Lee;Kim;;;" the other way round) */
                char family[80], rest[120];
                const char *semi = strchr(one.name_parts, ';');
                snprintf(family, sizeof(family), "%.*s", semi ? (int)(semi - one.name_parts) : 79, one.name_parts);
                join_parts(semi ? semi + 1 : "", " ", rest, sizeof(rest));
                snprintf(one.name, sizeof(one.name), "%s%s%s", rest, rest[0] && family[0] ? " " : "", family);
            }
            if (!one.name[0]) snprintf(one.name, sizeof(one.name), "%s", one.firm[0] ? one.firm : one.mail[0][0] ? one.mail[0] : one.phone[0]);
            strcpy(one.name_was, one.name);
            strcpy(one.address_was, one.address);
            if (!one.name[0]) {
                free(one.other);
                continue;
            }
            for (int i = 0; one.uid[0] && i < p->count; i++)
                if (!strcmp(p->list[i].uid, one.uid)) {
                    people_remove(p, i);
                    break;
                }
            if (people_add(p, &one)) read++;
        } else if (!strcmp(n, "VERSION") || !strcmp(n, "PRODID") || !strcmp(n, "REV")) {
        } else if (!strcmp(n, "FN")) vline_text(line.value, one.name, sizeof(one.name));
        else if (!strcmp(n, "N")) snprintf(one.name_parts, sizeof(one.name_parts), "%s", line.value);
        else if (!strcmp(n, "UID")) snprintf(one.uid, sizeof(one.uid), "%s", line.value);
        else if (!strcmp(n, "ORG") && !one.firm[0]) join_parts(line.value, ", ", one.firm, sizeof(one.firm));
        else if (!strcmp(n, "NOTE") && !one.notes[0]) vline_text(line.value, one.notes, sizeof(one.notes));
        else if (!strcmp(n, "URL") && !one.site[0]) vline_text(line.value, one.site, sizeof(one.site));
        else if (!strcmp(n, "ADR") && !one.address[0]) {
            snprintf(one.address_parts, sizeof(one.address_parts), "%s", line.value);
            join_parts(line.value, ", ", one.address, sizeof(one.address));
        } else if (!strcmp(n, "BDAY") && !one.born_month) {
            const char *v = line.value;
            char digits[9];
            int k = 0, known = strncmp(v, "--", 2) != 0;
            for (; *v && *v != 'T' && k < 8; v++)
                if (*v >= '0' && *v <= '9') digits[k++] = *v;
            digits[k] = 0;
            if (known && k == 8) {
                one.born_date = atoi(digits + 6), digits[6] = 0;
                one.born_month = atoi(digits + 4), digits[4] = 0;
                one.born_year = atoi(digits);
            } else if (!known && k == 4) {
                one.born_date = atoi(digits + 2), digits[2] = 0;
                one.born_month = atoi(digits);
            } else one.other = more_text(one.other, raw);
            if (one.born_month < 1 || one.born_month > 12 || one.born_date < 1 || one.born_date > 31) one.born_month = 0;
        } else {
            int phone = !strcmp(n, "TEL"), mail = !strcmp(n, "EMAIL"), i = 0;
            if (phone) {
                while (i < PEOPLE_WAYS && one.phone[i][0]) i++;
                if (i < PEOPLE_WAYS) {
                    vline_text(strncmp(line.value, "tel:", 4) ? line.value : line.value + 4, one.phone[i], sizeof(one.phone[i]));
                    kind_of(&line, one.phone_kind[i]);
                    continue;
                }
            } else if (mail) {
                while (i < PEOPLE_WAYS && one.mail[i][0]) i++;
                if (i < PEOPLE_WAYS) {
                    vline_text(line.value, one.mail[i], sizeof(one.mail[i]));
                    kind_of(&line, one.mail_kind[i]);
                    continue;
                }
            }
            one.other = more_text(one.other, raw);
        }
    }
    if (inside) free(one.other);
    free(raw);
    free(text);
    people_sort(p);
    return read;
}

static vout written(const people *p) {
    vout o = {0};
    for (int i = 0; i < p->count; i++) {
        const person *one = &p->list[i];
        char text[340];
        vout_line(&o, "BEGIN", "VCARD");
        vout_line(&o, "VERSION", "3.0");
        vout_line(&o, "UID", one->uid);
        vout_words(&o, "FN", one->name);
        if (one->name_parts[0] && !strcmp(one->name, one->name_was)) vout_line(&o, "N", one->name_parts);
        else {
            name_in_parts(one->name, text, sizeof(text));
            vout_line(&o, "N", text);
        }
        vout_words(&o, "ORG", one->firm);
        for (int k = 0; k < PEOPLE_WAYS; k++) {
            snprintf(text, sizeof(text), "TEL%s%s", one->phone_kind[k][0] ? ";TYPE=" : "", one->phone_kind[k]);
            vout_words(&o, text, one->phone[k]);
        }
        for (int k = 0; k < PEOPLE_WAYS; k++) {
            snprintf(text, sizeof(text), "EMAIL%s%s", one->mail_kind[k][0] ? ";TYPE=" : "", one->mail_kind[k]);
            vout_words(&o, text, one->mail[k]);
        }
        if (one->address[0]) {
            if (one->address_parts[0] && !strcmp(one->address, one->address_was)) vout_line(&o, "ADR", one->address_parts);
            else {
                int n = snprintf(text, sizeof(text), ";;");
                for (const char *q = one->address; *q && n < (int)sizeof(text) - 8; q++) {
                    if (*q == '\n') text[n++] = '\\', text[n++] = 'n';
                    else {
                        if (strchr("\\;,", *q)) text[n++] = '\\';
                        text[n++] = *q;
                    }
                }
                strcpy(text + n, ";;;;");
                vout_line(&o, "ADR", text);
            }
        }
        if (one->born_month) {
            if (one->born_year) snprintf(text, sizeof(text), "%04d-%02d-%02d", one->born_year, one->born_month, one->born_date);
            else snprintf(text, sizeof(text), "--%02d%02d", one->born_month, one->born_date);
            vout_line(&o, "BDAY", text);
        }
        vout_words(&o, "URL", one->site);
        vout_words(&o, "NOTE", one->notes);
        vout_raw(&o, one->other);
        vout_line(&o, "END", "VCARD");
    }
    return o;
}

char *people_text(const people *p) {
    vout o = written(p);
    return vout_text(&o);
}

int people_save(const people *p, const char *path) {
    vout o = written(p);
    if (!o.text && !o.failed) return file_write(path, "", 0) < 0 ? -1 : 0;
    return vout_save(&o, path);
}
