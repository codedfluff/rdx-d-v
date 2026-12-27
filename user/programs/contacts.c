/* contacts - people, with their numbers, addresses and birthdays (which the
   calendar shows, and the desktop reminds of).
   Usage: contacts [FILE.vcf]
   Type to search; Ctrl+N a new one, Ctrl+S or leaving saves. */
#include "people.h"
#include "fileops.h"
#include "form.h"
#include "textbox.h"
#include "worldtime.h"

#define BAR 44
#define LIST 236
#define ROW 44

static gui_window *win;
static people all;
static char open_uid[80];
static int first, mouse_x = -1, mouse_y = -1, clicked, twice;
static u64 file_time;
static i64 file_size;

enum { F_SEARCH, F_NAME, F_FIRM, F_PHONE, F_MAIL = F_PHONE + PEOPLE_WAYS, F_ADDRESS = F_MAIL + PEOPLE_WAYS, F_BORN, F_SITE };
static form fields;
static char kinds[2][PEOPLE_WAYS][12];
static textbox notes;
static int in_notes, notes_held, notes_x, notes_y;
static int dirty;
static char wrong[80];
static person gone;                 /* the one that was deleted, to have it back */
static int has_gone;
static char offered[256];
static int offered_count, choosing; /* choosing: a file is to be asked for, once the window is drawn */

static int over(int x, int y, int w, int h) { return mouse_x >= x && mouse_x < x + w && mouse_y >= y && mouse_y < y + h; }
static int button(int x, int y, int w, int h, const char *label, int state) {
    int lit = over(x, y, w, h);
    ui_button(&win->pixels, x, y, w, h, label, state | (lit ? UI_LIT : 0));
    return clicked && lit && !(state & UI_OFF);
}

static int find(const char *uid) {
    for (int i = 0; uid[0] && i < all.count; i++)
        if (!strcmp(all.list[i].uid, uid)) return i;
    return -1;
}

static void load(void) {
    people_free(&all);
    if (people_read(&all, PEOPLE_FILE) < 0 && file_stat(PEOPLE_FILE, NULL, NULL) == 0) gui_notify("Contacts\nThe file Contacts.vcf cannot be read.");
    if (file_stat(PEOPLE_FILE, &file_size, &file_time) != 0) file_size = 0, file_time = 0;
}

static int changed_elsewhere(void) {
    i64 size = 0;
    u64 when = 0;
    if (file_stat(PEOPLE_FILE, &size, &when) != 0) size = 0, when = 0;
    return size != file_size || when != file_time;
}

static void store(void) {
    people_sort(&all);
    if (people_save(&all, PEOPLE_FILE) != 0) gui_notify("Contacts\nThey could not be written to the disk.");
    file_stat(PEOPLE_FILE, &file_size, &file_time);
}

/* ---- the card ---- */

static void show_person(int i) {
    static const person NOBODY;
    const person *p = i >= 0 ? &all.list[i] : &NOBODY;
    snprintf(open_uid, sizeof(open_uid), "%s", p->uid);
    oneline_set(&fields.line[F_NAME], p->name);
    oneline_set(&fields.line[F_FIRM], p->firm);
    for (int k = 0; k < PEOPLE_WAYS; k++) {
        oneline_set(&fields.line[F_PHONE + k], p->phone[k]);
        oneline_set(&fields.line[F_MAIL + k], p->mail[k]);
        strcpy(kinds[0][k], p->phone_kind[k]);
        strcpy(kinds[1][k], p->mail_kind[k]);
    }
    char line[260];
    int n = 0;
    for (const char *q = p->address; *q && n < 250; q++) { /* (its lines one after the other) */
        if (*q == '\n') line[n++] = ',', line[n++] = ' ';
        else line[n++] = *q;
    }
    line[n] = 0;
    oneline_set(&fields.line[F_ADDRESS], line);
    char born[20] = "";
    if (p->born_month && p->born_year) snprintf(born, sizeof(born), "%04d-%02d-%02d", p->born_year, p->born_month, p->born_date);
    else if (p->born_month) snprintf(born, sizeof(born), "%02d-%02d", p->born_month, p->born_date);
    oneline_set(&fields.line[F_BORN], born);
    oneline_set(&fields.line[F_SITE], p->site);
    textbox_set(&notes, p->notes);
    dirty = 0;
    wrong[0] = 0;
    in_notes = 0;
}

/* "1990-05-03", "3.5.1990", "05-03" (no year). 1 if it is a day. */
static int read_born(const char *s, person *p) {
    int part[3], n = 0, dots = strchr(s, '.') != NULL;
    p->born_year = p->born_month = p->born_date = 0;
    if (!s[strspn(s, " ")]) return 1;
    for (; *s && n < 3; n++) {
        int v = 0, some = 0;
        while (*s == ' ' || *s == '-' || *s == '.' || *s == '/') s++;
        while (*s >= '0' && *s <= '9' && v < 100000) v = v * 10 + *s++ - '0', some = 1;
        if (!some) break;
        part[n] = v;
    }
    while (*s == ' ' || *s == '.') s++;
    if (*s || n < 2) return 0;
    int y = n == 2 ? 0 : part[0] > 31 ? part[0] : part[2], m, d;
    if (n == 3 && part[0] > 31) m = part[1], d = part[2];
    else if (n == 3 || dots) d = part[0], m = part[1];
    else m = part[0], d = part[1];
    if (m < 1 || m > 12 || d < 1 || d > days_in_month(y ? y : 2000, m) || (y && (y < 1800 || y > 2200))) return 0;
    p->born_year = y, p->born_month = m, p->born_date = d;
    return 1;
}

#define TAKE(to, from) (snprintf(to, sizeof(to), "%s", from), utf8_trim(to))

/* What is in the fields, into the list and the file. 0 if something is wrong. */
static int save(void) {
    if (!dirty) return 1;
    int empty = 1;
    for (int i = F_NAME; i <= F_SITE; i++) empty &= !fields.line[i].text[0];
    if (empty && !notes.len && !open_uid[0]) return dirty = 0, 1;
    person born;
    if (!read_born(fields.line[F_BORN].text, &born)) {
        strcpy(wrong, "The birthday is not a day: 1990-05-03 is, or 05-03.");
        return 0;
    }
    if (changed_elsewhere()) load();
    int i = find(open_uid);
    if (i < 0) {
        static const person NOBODY;
        if (!people_add(&all, &NOBODY)) return 0;
        i = all.count - 1;
        snprintf(open_uid, sizeof(open_uid), "%s", all.list[i].uid);
    }
    person *p = &all.list[i];
    TAKE(p->name, fields.line[F_NAME].text);
    TAKE(p->firm, fields.line[F_FIRM].text);
    TAKE(p->site, fields.line[F_SITE].text);
    TAKE(p->notes, notes.text);
    char was[260];
    int n = 0;
    for (const char *q = p->address; *q && n < 250; q++) {
        if (*q == '\n') was[n++] = ',', was[n++] = ' ';
        else was[n++] = *q;
    }
    was[n] = 0;
    if (strcmp(was, fields.line[F_ADDRESS].text)) TAKE(p->address, fields.line[F_ADDRESS].text);
    int phones = 0, mails = 0; /* (no holes between them) */
    for (int k = 0; k < PEOPLE_WAYS; k++) {
        if (fields.line[F_PHONE + k].text[0]) {
            TAKE(p->phone[phones], fields.line[F_PHONE + k].text);
            strcpy(p->phone_kind[phones++], kinds[0][k]);
        }
        if (fields.line[F_MAIL + k].text[0]) {
            TAKE(p->mail[mails], fields.line[F_MAIL + k].text);
            strcpy(p->mail_kind[mails++], kinds[1][k]);
        }
    }
    while (phones < PEOPLE_WAYS) p->phone[phones][0] = 0, p->phone_kind[phones++][0] = 0;
    while (mails < PEOPLE_WAYS) p->mail[mails][0] = 0, p->mail_kind[mails++][0] = 0;
    p->born_year = born.born_year, p->born_month = born.born_month, p->born_date = born.born_date;
    if (!p->name[0]) TAKE(p->name, p->firm[0] ? p->firm : p->mail[0][0] ? p->mail[0] : p->phone[0][0] ? p->phone[0] : "No name");
    store();
    dirty = 0;
    wrong[0] = 0;
    return 1;
}

static void new_person(void) {
    if (!save()) return;
    show_person(-1);
    oneline_set(&fields.line[F_SEARCH], "");
    fields.at = F_NAME;
}

static void forget_gone(void) {
    if (has_gone) free(gone.other);
    has_gone = 0;
}

static void delete_person(void) {
    int i = find(open_uid);
    if (i >= 0) {
        forget_gone();
        gone = all.list[i];
        has_gone = 1;
        all.list[i].other = NULL;
        people_remove(&all, i);
        store();
        if (i >= all.count) i = all.count - 1;
    }
    show_person(i);
}

/* ---- what is shown ---- */

static int has_words(const char *text, const char *words) {
    if (!words[0]) return 1;
    for (; *text; text++) {
        const char *a = text, *b = words;
        while (*b && *a) {
            unsigned x, y;
            int n = utf8_get(a, -1, &x), m = utf8_get(b, -1, &y);
            if (utf8_lower(utf8_base(x)) != utf8_lower(utf8_base(y))) break;
            a += n;
            b += m;
        }
        if (!*b) return 1;
    }
    return 0;
}

static int matches(const person *p) {
    const char *words = fields.line[F_SEARCH].text;
    int yes = has_words(p->name, words) || has_words(p->firm, words) || has_words(p->address, words) || has_words(p->notes, words);
    for (int k = 0; k < PEOPLE_WAYS && !yes; k++) yes = has_words(p->phone[k], words) || has_words(p->mail[k], words);
    return yes;
}

static int at_row(int row) {
    for (int i = 0; i < all.count; i++)
        if (matches(&all.list[i]) && row-- == 0) return i;
    return -1;
}

static void picture(canvas *c, int x, int y, int size, const char *name) { /* the first letters on a colour that is always the same */
    static const unsigned COLORS[] = {0x2F7CC8, 0x3C9A4E, 0xD9822B, 0xC93C3C, 0x8456B8, 0x2A9BA0, 0xB8568C, 0x6B7888};
    unsigned sum = 0;
    for (const char *p = name; *p; p++) sum = sum * 31 + (unsigned char)*p;
    char text[9] = "";
    unsigned code;
    int n = *name ? utf8_get(name, -1, &code) : 0, k = n ? utf8_put(text, utf8_upper(code)) : 0;
    const char *last = strrchr(name, ' ');
    if (last && last[1]) utf8_get(last + 1, -1, &code), k += utf8_put(text + k, utf8_upper(code));
    text[k] = 0;
    ui_box(c, x, y, size, size, size / 2, COLORS[sum % 8], COLORS[sum % 8]);
    int high = size * 2 / 5;
    ui_text(c, x + (size - ui_text_width(text, high, 1)) / 2, y + (size - high * 16 / 13) / 2, text, high, 1, 0xFFFFFF);
}

static void draw_ways(int x, int *y, int w, int mail) {
    canvas *c = &win->pixels;
    int from = mail ? F_MAIL : F_PHONE, shown = 1;
    for (int k = 0; k < PEOPLE_WAYS; k++)
        if (fields.line[from + k].text[0] && k + 2 > shown) shown = k + 2;
    if (shown > PEOPLE_WAYS) shown = PEOPLE_WAYS;
    for (int k = 0; k < shown; k++) {
        static const char *const KINDS[] = {"", "cell", "home", "work", "other"};
        static const char *const SAYS[] = {"Kind", "Mobile", "Home", "Work", "Other"};
        int kind = 0;
        for (int i = 1; i < 5; i++)
            if (!strcmp(kinds[mail][k], KINDS[i])) kind = i;
        if (!k) ui_text(c, x, *y + 5, mail ? "Mail" : "Phone", UI_SIZE, 0, UI_FAINT);
        form_field(&fields, c, from + k, x + 80, *y, w - 80 - 74, NULL);
        if (button(x + w - 68, *y, 68, 26, !strcmp(kinds[mail][k], "fax") ? "Fax" : SAYS[kind], 0)) {
            kind = (kind + 1) % 5;
            if (mail && kind == 1) kind++; /* (a mail address is not mobile) */
            strcpy(kinds[mail][k], KINDS[kind]);
            dirty = 1;
        }
        *y += 32;
    }
}

static void draw(void) {
    canvas *c = &win->pixels;
    int w = win->width, h = win->height, top = BAR, seen, rows = 0;
    char text[200];
    ui_box(c, 0, 0, w, h, 0, UI_PAPER, UI_PAPER);
    ui_toolbar(c, 0, 0, w, BAR);
    if (button(8, 9, 96, 26, "New contact", 0)) new_person();
    if (button(108, 9, 78, 26, "Take in...", 0)) choosing = 1;
    if (has_gone) {
        snprintf(text, sizeof(text), "Bring back %.40s", gone.name);
        int bw = ui_text_width(text, UI_SIZE, 0) + 24;
        if (button(w - bw - 96, 9, bw, 26, text, 0) && save()) {
            people_add(&all, &gone);
            snprintf(open_uid, sizeof(open_uid), "%s", gone.uid);
            has_gone = 0;
            store();
            show_person(find(open_uid));
        }
    }
    if (button(w - 86, 9, 78, 26, "Delete", open_uid[0] ? UI_DANGER : UI_OFF)) delete_person();
    if (offered[0]) {
        ui_surface(c, 0, top, w, 38, 0, 0xFFF6D8, 0xFFEFC0);
        snprintf(text, sizeof(text), "%d contact%s in %s.", offered_count, offered_count == 1 ? "" : "s", path_name(offered));
        ui_text_fit(c, 14, top + 11, w - 240, text, UI_SIZE, 0, UI_INK);
        if (button(w - 212, top + 6, 120, 26, "Take them in", 0) && save()) {
            if (changed_elsewhere()) load();
            people_read(&all, offered);
            store();
            offered[0] = 0;
            if (!open_uid[0] && all.count) show_person(0);
        }
        if (button(w - 86, top + 6, 76, 26, "No", 0)) offered[0] = 0;
        top += 38;
    }
    form_begin(&fields);
    /* the list */
    ui_surface(c, 0, top, LIST, h - top, 0, 0xF1F5FA, 0xF1F5FA);
    ui_box(c, LIST, top, 1, h - top, 0, UI_RULE, UI_RULE);
    form_field(&fields, c, F_SEARCH, 8, top + 8, LIST - 16, "Search");
    int list = top + 42;
    seen = (h - list) / ROW;
    while (at_row(rows) >= 0) rows++;
    if (first > rows - seen) first = rows - seen;
    if (first < 0) first = 0;
    int press_on = -1;
    for (int r = 0; r <= seen; r++) {
        int i = at_row(first + r), y = list + r * ROW;
        if (i < 0) break;
        const person *p = &all.list[i];
        int is_open = !strcmp(p->uid, open_uid);
        if (is_open || over(0, y, LIST - 12, ROW)) ui_pick(c, 3, y + 1, LIST - 16, ROW - 2, is_open);
        picture(c, 10, y + 6, 32, p->name);
        const char *second = p->phone[0][0] ? p->phone[0] : p->mail[0][0] ? p->mail[0] : p->firm;
        ui_text_fit(c, 50, y + (second[0] ? 5 : 13), LIST - 72, p->name, UI_SIZE, 1, UI_INK);
        ui_text_fit(c, 50, y + 23, LIST - 72, second, 12, 0, UI_FAINT);
        if (clicked && over(0, y, LIST - 12, ROW)) press_on = i;
    }
    if (rows > seen) ui_scrollbar(c, LIST - 11, list, 10, h - list, first, seen, rows);
    if (!rows) ui_paragraph(c, 16, list + 10, LIST - 32, all.count ? "Nobody like that is here." : "There is nobody yet. New contact, or Take in for a .vcf file from a phone.", UI_SIZE, UI_FAINT);
    /* the person */
    int x = LIST + 24, y = top + 18, fw = w - LIST - 48;
    if (fw > 560) fw = 560;
    picture(c, x, y, 58, fields.line[F_NAME].text);
    form_field(&fields, c, F_NAME, x + 80, y, fw - 80, "Name");
    form_field(&fields, c, F_FIRM, x + 80, y + 32, fw - 80, "Company");
    y += 76;
    draw_ways(x, &y, fw, 0);
    draw_ways(x, &y, fw, 1);
    ui_text(c, x, y + 5, "Address", UI_SIZE, 0, UI_FAINT);
    form_field(&fields, c, F_ADDRESS, x + 80, y, fw - 80, NULL);
    ui_text(c, x, y + 37, "Birthday", UI_SIZE, 0, UI_FAINT);
    form_field(&fields, c, F_BORN, x + 80, y + 32, 110, "1990-05-03");
    ui_text(c, x + 204, y + 37, "Site", UI_SIZE, 0, UI_FAINT);
    form_field(&fields, c, F_SITE, x + 236, y + 32, fw - 236, NULL);
    y += 68;
    int room = h - y - 16;
    if (wrong[0]) {
        ui_text(c, x + 80, y, wrong, UI_SIZE, 0, 0xC23B2A);
        y += 22;
        room -= 22;
    }
    if (room > 30) {
        ui_surface(c, x, y, fw, room, 3, 0xFFFFFF, 0xFFFFFF);
        ui_edge(c, x, y, fw, room, 3, in_notes ? 0x3C7FB1 : 0x9FB2C8);
        notes_x = x + 8;
        notes_y = y + 6;
        textbox_draw(&notes, c, notes_x, notes_y, fw - 20, room - 12, in_notes);
        if (!notes.len && !in_notes) ui_text(c, x + 8, y + 7, "Notes", UI_SIZE, 0, UI_FAINT);
        if (clicked && over(x, y, fw, room)) {
            in_notes = notes_held = 1;
            fields.at = -1;
            textbox_mouse(&notes, mouse_x - notes_x, mouse_y - notes_y, twice ? 2 : 1, 0);
        }
    }
    if (clicked && form_press(&fields, mouse_x, mouse_y)) in_notes = 0;
    else if (press_on >= 0) {
        char uid[80];
        strcpy(uid, all.list[press_on].uid);
        if (strcmp(uid, open_uid) && save()) show_person(find(uid));
    }
}

static void redraw(void) {
    clicked = twice = 0;
    draw();
    gui_update(win, 0, 0, win->width, win->height);
}

static void take_in(const char *path) {
    people other = {0};
    offered_count = people_read(&other, path);
    people_free(&other);
    if (offered_count > 0) snprintf(offered, sizeof(offered), "%s", path);
    else gui_notify("Contacts\nThere are no contacts in this file.");
}

static void show(void) {
    if (clicked) draw();
    redraw();
    if (choosing) {
        char path[256] = "";
        choosing = 0;
        if (gui_choose_file(win, redraw, 0, " .vcf", path, sizeof(path))) take_in(path);
        redraw();
    }
}

static void key(int k, int mods) {
    if (k == CTRL('N')) new_person();
    else if (k == CTRL('S')) save();
    else if (k == CTRL('F')) fields.at = F_SEARCH, in_notes = 0;
    else if (in_notes) {
        if (k == '\t') in_notes = 0, fields.at = F_NAME;
        else if (textbox_key(&notes, k, mods) == 2) dirty = 1;
    } else if (fields.at == F_SEARCH && (k == '\r' || k == '\n' || k == KEY_DOWN)) {
        int i = at_row(0);
        if (i >= 0) {
            char uid[80];
            strcpy(uid, all.list[i].uid);
            if (save()) show_person(find(uid));
        }
    } else if (k == '\r' || k == '\n') save();
    else if (k == KEY_ESCAPE) oneline_set(&fields.line[F_SEARCH], ""), fields.at = F_SEARCH;
    else if (fields.at >= 0) {
        char before[260];
        int at = fields.at;
        strcpy(before, fields.line[at].text);
        form_key(&fields, k, mods);
        if (at != F_SEARCH && strcmp(before, fields.line[at].text)) dirty = 1;
        if (at == F_SEARCH) first = 0;
    }
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    win = gui_window_new_resizable(780, 560, "Contacts");
    if (!win) {
        eprintf("contacts: the desktop is not running\n");
        return 1;
    }
    gui_want_hover(win);
    load();
    show_person(all.count ? 0 : -1);
    fields.at = all.count ? F_SEARCH : F_NAME;
    if (argc > 1 && strcmp(argv[1], PEOPLE_FILE)) take_in(argv[1]);
    show();
    int buttons = 0, last_x = 0, last_y = 0;
    u64 last = 0;
    gui_message m;
    for (;;) {
        if (gui_next(&m, -1) < 0) break;
        if (m.type == MSG_CLOSE) {
            if (save()) break;
            gui_stay(win);
        } else if (m.type == MSG_RESIZED) gui_resized(win, &m);
        else if (m.type == MSG_KEY) key(m.a, m.d);
        else if (m.type == MSG_FOCUS) {
            if (!m.a) save();
            else if (!dirty && changed_elsewhere()) {
                char uid[80];
                strcpy(uid, open_uid);
                load();
                show_person(find(uid) >= 0 ? find(uid) : all.count ? 0 : -1);
            }
        } else if (m.type == MSG_WHEEL) {
            if (m.a < LIST) first += m.c;
            else if (in_notes) textbox_wheel(&notes, m.c);
        } else if (m.type == MSG_MOUSE) {
            mouse_x = m.a, mouse_y = m.b;
            if (m.c & ~buttons & MOUSE_LEFT) {
                clicked = 1;
                twice = uptime_ms() - last < 400 && m.a - last_x < 4 && last_x - m.a < 4 && m.b - last_y < 4 && last_y - m.b < 4;
                last = uptime_ms(), last_x = m.a, last_y = m.b;
            } else if (notes_held && (m.c & MOUSE_LEFT)) textbox_mouse(&notes, m.a - notes_x, m.b - notes_y, 0, 0);
            if (!(m.c & MOUSE_LEFT)) notes_held = 0;
            buttons = m.c;
        } else if (m.type != MSG_THEME) continue;
        gui_unsaved(win, dirty);
        if (clicked || m.type == MSG_KEY || !gui_waiting()) show(); /* (Tab goes to what was drawn) */
    }
    return 0;
}
