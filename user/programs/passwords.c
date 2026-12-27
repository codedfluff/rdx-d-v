/* passwords - keeps your passwords, encrypted, behind one master password.
   Usage: passwords                      the window
          passwords --list               which there are (asks for the master password)
          passwords --get SITE [USER]    prints one
          passwords --add SITE USER      asks for it
          passwords --make [LENGTH]      a new one that nobody can guess
          passwords --lock               locks them now

   They are in ~/.vault. The browser offers to save what you log in with, and
   fills it in the next time. Unlocked they stay until the screen is locked,
   you log out, or a quarter of an hour has passed without use.
   A copied password leaves the clipboard after half a minute, and the
   clipboard's history does not get it. There is no way back into the file
   without the master password.
   "Import" reads the .csv file that Chrome, Edge or Firefox can export. */
#include "ask.h"
#include "fileops.h"
#include "form.h"
#include "gui.h"
#include "sheets.h"
#include "ui.h"
#include "vault.h"

#define BAR 48
#define LIST 250
#define ROW 40
enum { F_SEARCH, F_SITE, F_USER, F_PASSWORD, F_NOTE, F_MASTER, F_AGAIN };

static gui_window *win;
static canvas *cv;
static vault V;
static form fields;
static int open_now, making, picked = -1, scroll, seen_plain, mx, my, clicked, length = 20;
static int how = MAKE_SIGNS | MAKE_DIGITS | MAKE_CAPITALS | MAKE_CLEAR;
static char status[160];
static secret shown_now; /* as it is in the file (an empty site: a new one) */
static unsigned copied_serial;
static u64 copied_until;

static void text_of(int f, char *out, size_t max) { snprintf(out, max, "%s", fields.line[f].text); }
static void show(int i) {
    picked = i, seen_plain = 0;
    memset(&shown_now, 0, sizeof(shown_now));
    if (i >= 0) shown_now = V.list[i];
    oneline_set(&fields.line[F_SITE], shown_now.site), oneline_set(&fields.line[F_USER], shown_now.user);
    oneline_set(&fields.line[F_PASSWORD], shown_now.password), oneline_set(&fields.line[F_NOTE], shown_now.note);
}
static int changed(void) {
    return strcmp(fields.line[F_SITE].text, shown_now.site) || strcmp(fields.line[F_USER].text, shown_now.user) || strcmp(fields.line[F_PASSWORD].text, shown_now.password) || strcmp(fields.line[F_NOTE].text, shown_now.note);
}
static int find(const char *site, const char *user) {
    for (int i = 0; i < V.count; i++) if (!strcmp(V.list[i].site, site) && (!user || !strcmp(V.list[i].user, user))) return i;
    return -1;
}
static int fits(const secret *s) {
    const char *want = fields.line[F_SEARCH].text;
    size_t n = strlen(want);
    if (!n) return 1;
    for (const char *t = s->site; *t; t++) if (!strncasecmp(t, want, n)) return 1;
    for (const char *t = s->user; *t; t++) if (!strncasecmp(t, want, n)) return 1;
    return 0;
}
static void clean_clipboard(int now) {
    if (!copied_until || (!now && uptime_ms() < copied_until)) return;
    if (gui_clipboard_serial() == copied_serial) gui_clipboard_set("", 0);
    copied_until = 0;
}
static void lock_now(void) {
    vault_lock(), vault_close(&V);
    show(-1), wipe_out(&fields, sizeof(fields)), wipe_out(&shown_now, sizeof(shown_now));
    open_now = making = 0, fields.at = F_MASTER, scroll = 0;
}
static void opened(void) {
    open_now = 1, making = 0;
    wipe_out(&fields.line[F_MASTER], sizeof(oneline)), wipe_out(&fields.line[F_AGAIN], sizeof(oneline));
    fields.at = F_SEARCH;
    show(V.count ? 0 : -1);
}

static void draw(void);
static void unlock(void) {
    char *master = fields.line[F_MASTER].text;
    if (making) {
        if (strcmp(master, fields.line[F_AGAIN].text)) { strcpy(status, "The two are not the same"); return; }
        if (password_bits(master) < 35) { strcpy(status, "Too easy to guess: take a longer one, such as four or five words"); return; }
    }
    if (!master[0]) return;
    strcpy(status, "One moment...");
    draw();
    int r = making ? vault_make(&V, master) : vault_unlock(&V, master);
    if (r == VAULT_OK) vault_to_keeper(&V), opened(), status[0] = 0;
    else if (r == VAULT_WRONG) strcpy(status, "That is not the password (or the file was changed)"), oneline_set(&fields.line[F_MASTER], "");
    else snprintf(status, sizeof(status), "It did not work: %s", last_error());
}
static int went(int r) {
    if (r != VAULT_OK) snprintf(status, sizeof(status), r == VAULT_WRONG ? "The master password was changed: lock and unlock" : "Not saved: %s", last_error());
    return r == VAULT_OK;
}
static int save(void) {
    secret s = {0};
    text_of(F_SITE, s.site, sizeof(s.site)), text_of(F_USER, s.user, sizeof(s.user)), text_of(F_PASSWORD, s.password, sizeof(s.password)), text_of(F_NOTE, s.note, sizeof(s.note));
    utf8_trim(s.site), utf8_trim(s.user), utf8_trim(s.password), utf8_trim(s.note);
    if (!s.site[0]) { strcpy(status, "It needs a site or another name"); return 0; }
    int ok = went(vault_put(&V, &s, shown_now.site[0] ? shown_now.site : NULL, shown_now.user));
    if (ok) show(find(s.site, s.user)), strcpy(status, "Saved");
    wipe_out(&s, sizeof(s));
    return ok;
}
static int may_leave(void) {
    if (!open_now || !changed()) return 1;
    static const char *const A[] = {"Save", "Do not save", "Cancel"};
    draw();
    int k = gui_sheet(win, draw, "Save the changes to this password?", A, 3, NULL);
    return k == 1 || (k == 0 && save());
}

/* ---- a .csv file of another browser: a heading that says what is where ---- */

static const char *csv_part(const char *p, char *out, size_t max) {
    size_t n = 0;
    int quoted = *p == '"';
    if (quoted) p++;
    for (; *p; p++) {
        if (quoted && *p == '"') {
            if (p[1] != '"') { quoted = 0; continue; }
            p++;
        } else if (!quoted && (*p == ',' || *p == '\n' || *p == '\r')) break;
        if (n + 1 < max) out[n++] = *p;
    }
    out[n] = 0;
    return p;
}
static void import(void) {
    char from[PATH_ROOM], part[300];
    snprintf(from, sizeof(from), "%s/", home_path("Downloads"));
    if (!gui_choose_file(win, draw, 0, " .csv", from, sizeof(from))) return;
    size_t len;
    char *text = read_all(from, &len);
    if (!text) { snprintf(status, sizeof(status), "%s", last_error()); return; }
    int url = -1, user = -1, word = -1, note = -1, n = 0, came = 0;
    const char *p = text;
    if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
    for (;; n++, p++) {
        p = csv_part(p, part, sizeof(part));
        if (!strncasecmp(part, "url", 20)) url = n;
        if (!strncasecmp(part, "username", 20)) user = n;
        if (!strncasecmp(part, "password", 20)) word = n;
        if (!strncasecmp(part, "note", 20)) note = n;
        if (*p != ',') break;
    }
    if (url < 0 || word < 0) strcpy(status, "Its first line has to name the columns: url, username, password");
    while (url >= 0 && word >= 0 && *p) {
        while (*p == '\n' || *p == '\r') p++;
        if (!*p) break;
        secret s = {0};
        for (int i = 0;; i++, p++) {
            p = csv_part(p, part, sizeof(part));
            if (i == url) {
                char *host = strstr(part, "://");
                host = host ? host + 3 : part;
                host[strcspn(host, "/:")] = 0;
                snprintf(s.site, sizeof(s.site), "%s", !strncmp(host, "www.", 4) ? host + 4 : host);
            }
            if (i == user) snprintf(s.user, sizeof(s.user), "%s", part);
            if (i == word) snprintf(s.password, sizeof(s.password), "%s", part);
            if (i == note) snprintf(s.note, sizeof(s.note), "%s", part);
            if (*p != ',') break;
        }
        if (s.site[0] && s.password[0]) {
            if (!went(vault_put(&V, &s, NULL, NULL))) break;
            came++;
        }
        wipe_out(&s, sizeof(s));
    }
    wipe_out(text, len), wipe_out(part, sizeof(part)), free(text);
    if (came) snprintf(status, sizeof(status), "%d are here now. Delete the .csv file: everybody can read it", came), show(0);
}
static void new_master(void) {
    static const char *const A[] = {"Go on", "Cancel"};
    oneline a, b;
    oneline_set(&a, ""), oneline_set(&b, "");
    if (gui_sheet_hidden(win, draw, "A new master password", A, 2, &a) == 0) {
        if (password_bits(a.text) < 35) strcpy(status, "Too easy to guess: take a longer one, such as four or five words");
        else if (gui_sheet_hidden(win, draw, "The new master password once more", A, 2, &b) == 0) {
            if (strcmp(a.text, b.text)) strcpy(status, "The two were not the same: nothing is changed");
            else if (went(vault_new_master(&V, a.text))) vault_to_keeper(&V), strcpy(status, "The master password is changed");
        }
    }
    wipe_out(&a, sizeof(a)), wipe_out(&b, sizeof(b));
}

/* ---- the window ---- */

static int press_on(int x, int y, int w, int h, const char *label, int state) { /* draws it; was it clicked? */
    int in = mx >= x && my >= y && mx < x + w && my < y + h;
    ui_button(cv, x, y, w, h, label, state | (in ? UI_LIT : 0));
    if (!in || !clicked || (state & UI_OFF)) return 0;
    clicked = 0;
    return 1;
}
static void hidden_field(int f, int x, int y, int w, const char *hint, int plain) {
    oneline real = fields.line[f];
    if (!plain) { /* a star for each byte: so clicks find their place, too */
        size_t n = strlen(real.text);
        memset(fields.line[f].text, '*', n);
    }
    form_field(&fields, cv, f, x, y, w, hint);
    fields.line[f] = real;
    wipe_out(&real, sizeof(real));
}
static void strength(int x, int y, int w, const char *password) {
    int bits = password_bits(password), part = bits > 100 ? 100 : bits;
    unsigned c = bits < 35 ? 0xD8483E : bits < 60 ? 0xE0A030 : 0x3FA45B;
    ui_box(cv, x, y + 5, w, 6, 3, ui_theme(0xD5DDE7), ui_theme(0xD5DDE7));
    if (password[0]) ui_box(cv, x, y + 5, part * w / 100 < 6 ? 6 : part * w / 100, 6, 3, c, c), ui_text(cv, x + w + 10, y, bits < 35 ? "Easy to guess" : bits < 60 ? "Fair" : "Strong", 12, 0, UI_FAINT);
}
static void draw_locked(int W, int H) {
    int x = W / 2 - 170, y = H / 2 - 130;
    ui_icon(cv, W / 2 - 32, y - 54, 64, ICON_LOCK);
    ui_text(cv, W / 2 - ui_text_width(making ? "One password for all the others" : "Your passwords are locked", 17, 1) / 2, y + 22, making ? "One password for all the others" : "Your passwords are locked", 17, 1, UI_INK);
    int at = y + 56;
    if (making) at = ui_paragraph(cv, x, at, 340, "Choose a master password that nobody can guess, such as four or five words. It is written down nowhere: if you forget it, the passwords kept here are lost.", UI_SIZE, UI_FAINT) + 8;
    hidden_field(F_MASTER, x, at, 340, "Master password", 0);
    if (making) hidden_field(F_AGAIN, x, at += 34, 340, "Once more", 0), strength(x, at += 34, 200, fields.line[F_MASTER].text);
    at += making ? 28 : 40;
    ui_text_fit(cv, x, at + 6, 220, status, UI_SIZE, 0, UI_FAINT);
    if (press_on(x + 240, at, 100, 28, making ? "Begin" : "Unlock", UI_ON)) unlock();
}
static void draw_open(int W, int H) {
    char t[300];
    int y = BAR + 44, room = (H - y) / ROW, n = 0;
    ui_box(cv, 0, BAR, LIST, H - BAR, 0, UI_PAPER, UI_PAPER), ui_box(cv, LIST, BAR, 1, H - BAR, 0, UI_RULE, UI_RULE);
    form_field(&fields, cv, F_SEARCH, 10, BAR + 9, LIST - 20, "Search");
    for (int i = 0; i < V.count; i++) n += fits(&V.list[i]);
    if (scroll > n - room) scroll = n - room;
    if (scroll < 0) scroll = 0;
    int skip = scroll, to = -2;
    for (int i = 0; i < V.count && y + ROW <= H; i++) {
        const secret *s = &V.list[i];
        if (!fits(s) || skip-- > 0) continue;
        int in = mx < LIST - 14 && my >= y && my < y + ROW;
        if (i == picked || in) ui_pick(cv, 4, y, LIST - 18, ROW - 2, i == picked);
        ui_text_fit(cv, 14, y + 3, LIST - 40, s->site, UI_SIZE, 1, UI_INK), ui_text_fit(cv, 14, y + 19, LIST - 40, s->user, 12, 0, UI_FAINT);
        if (in && clicked) to = i, clicked = 0;
        y += ROW;
    }
    if (!V.count) ui_paragraph(cv, 14, y + 6, LIST - 28, "None yet. Log in somewhere with the browser, and it offers to keep the password here.", UI_SIZE, UI_FAINT);
    ui_scrollbar(cv, LIST - 13, BAR + 44, 12, room * ROW, scroll, room, n);

    int x = LIST + 24, w = W - x - 24;
    y = BAR + 18;
    static const char *const L[] = {"Site or name", "User name", "Password", "Note"};
    for (int i = 0; i < 4; i++) ui_text(cv, x, y + i * 40 + 5, L[i], UI_SIZE, 0, UI_FAINT);
    form_field(&fields, cv, F_SITE, x + 96, y, w - 96, "example.com");
    form_field(&fields, cv, F_USER, x + 96, y + 40, w - 96 - 70, "");
    hidden_field(F_PASSWORD, x + 96, y + 80, w - 96 - 140, "", seen_plain);
    form_field(&fields, cv, F_NOTE, x + 96, y + 120, w - 96, "");
    if (press_on(x + w - 64, y + 40, 64, 26, "Copy", 0)) gui_clipboard_set(fields.line[F_USER].text, (int)strlen(fields.line[F_USER].text)), strcpy(status, "The user name is on the clipboard");
    if (press_on(x + w - 134, y + 80, 64, 26, seen_plain ? "Hide" : "Show", 0)) seen_plain = !seen_plain;
    if (press_on(x + w - 64, y + 80, 64, 26, "Copy", 0)) {
        gui_clipboard_set_secret(fields.line[F_PASSWORD].text, (int)strlen(fields.line[F_PASSWORD].text));
        copied_serial = gui_clipboard_serial(), copied_until = uptime_ms() + 30000;
        strcpy(status, "The password is on the clipboard for 30 seconds");
    }
    strength(x + 96, y + 156, 200, fields.line[F_PASSWORD].text);
    y += 190;
    ui_box(cv, x, y, w, 1, 0, UI_RULE, UI_RULE);
    ui_text(cv, x, y + 14, "A new password that nobody can guess", UI_SIZE, 1, UI_INK);
    static const struct { const char *name; int bit; } T[] = {{"Signs", MAKE_SIGNS}, {"Digits", MAKE_DIGITS}, {"Capitals", MAKE_CAPITALS}, {"None that look alike", MAKE_CLEAR}};
    int tx = x;
    for (int i = 0; i < 4; i++) {
        int tw = ui_tick(cv, tx, y + 42, T[i].name, how & T[i].bit, 0, 0);
        if (clicked && my >= y + 40 && my < y + 62 && mx >= tx && mx < tx + tw) how ^= T[i].bit, clicked = 0;
        tx += tw + 16;
    }
    snprintf(t, sizeof(t), "%d letters", length);
    ui_text(cv, x, y + 74, t, UI_SIZE, 0, UI_INK);
    if (press_on(x + 80, y + 70, 28, 26, "-", length <= 8 ? UI_OFF : 0)) length--;
    if (press_on(x + 112, y + 70, 28, 26, "+", length >= 64 ? UI_OFF : 0)) length++;
    if (press_on(x + 156, y + 70, 110, 26, "Make one", 0)) {
        char made[65];
        password_make(made, length, how);
        oneline_set(&fields.line[F_PASSWORD], made), wipe_out(made, sizeof(made)), seen_plain = 1;
        strcpy(status, "Save it, and change it at the site, too");
    }
    if (shown_now.changed) {
        format_time(shown_now.changed + (u64)((i64)time_zone_minutes() * 60), t);
        t[10] = 0;
        char u[60];
        snprintf(u, sizeof(u), "Changed on %s", t), ui_text(cv, x, H - 66, u, 12, 0, UI_FAINT);
    }
    ui_text_fit(cv, x, H - 35, w - 200, status, UI_SIZE, 0, UI_FAINT);
    int bx = W - 24;
    int do_save = press_on(bx - 90, H - 42, 90, 28, "Save", changed() ? UI_ON : UI_OFF), do_delete = shown_now.site[0] && press_on(bx - 188, H - 42, 90, 28, "Delete", UI_DANGER);
    if (do_save) save();
    if (do_delete) {
        static const char *const A[] = {"Delete", "Cancel"};
        snprintf(t, sizeof(t), "Delete the password for %s?\nIt cannot be had back.", shown_now.site);
        if (gui_sheet(win, draw, t, A, 2, NULL) == 0 && went(vault_remove(&V, shown_now.site, shown_now.user))) show(-1), strcpy(status, "Deleted");
    }
    if (to >= 0) {
        char site[128], user[128];
        strcpy(site, V.list[to].site), strcpy(user, V.list[to].user);
        if (may_leave()) show(find(site, user)), fields.at = F_SEARCH, status[0] = 0;
    }
}
static int in_draw;
static void draw(void) {
    if (in_draw) { /* (from a question that was asked while drawing: only the picture) */
        int was = clicked;
        clicked = 0, in_draw = 0, draw(), in_draw = 1, clicked = was;
        return;
    }
    in_draw = 1;
    int W = win->width, H = win->height;
    cv = &win->pixels;
    ui_box(cv, 0, 0, W, H, 0, UI_PANEL, UI_PANEL);
    form_begin(&fields);
    int press = clicked;
    if (!open_now) draw_locked(W, H);
    else {
        ui_toolbar(cv, 0, 0, W, BAR);
        int fresh = press_on(10, 10, 60, 28, "New", 0), out = press_on(76, 10, 60, 28, "Lock", 0), master = press_on(142, 10, 130, 28, "Master password", 0), in = press_on(278, 10, 80, 28, "Import", 0);
        draw_open(W, H);
        if (fresh && may_leave()) show(-1), fields.at = F_SITE, status[0] = 0;
        if (out && may_leave()) lock_now(), strcpy(status, "Locked");
        if (master) new_master();
        if (in && may_leave()) import();
    }
    in_draw = 0;
    if (press && !clicked) { draw(); return; } /* (what was pressed has changed something) */
    if (clicked) form_press(&fields, mx, my), clicked = 0, draw();
    else gui_update(win, 0, 0, W, H);
}

static int on_terminal(int argc, char **argv) {
    char master[200], word[128];
    const char *what = argv[1];
    if (!strcmp(what, "--lock")) { vault_lock(); return 0; }
    if (!strcmp(what, "--make")) {
        int n = argc > 2 ? atoi(argv[2]) : 20;
        if (n < 4 || n > 127) { eprintf("passwords: 4 to 127 letters\n"); return 1; }
        password_make(word, n, how);
        printf("%s\n", word);
        return 0;
    }
    int add = !strcmp(what, "--add") && argc == 4, get = !strcmp(what, "--get") && (argc == 3 || argc == 4), list = !strcmp(what, "--list") && argc == 2;
    if (!add && !get && !list) { eprintf("usage: passwords [--list | --get SITE [USER] | --add SITE USER | --make [LENGTH] | --lock]\n"); return 1; }
    int r = vault_from_keeper(&V);
    if (r != VAULT_OK) {
        if (ask_line(r == VAULT_NONE ? "A new master password: " : "Master password: ", master, sizeof(master), 1) != 0) return 1;
        if (r == VAULT_NONE && password_bits(master) < 35) { eprintf("passwords: too easy to guess; take a longer one\n"); return 1; }
        r = r == VAULT_NONE ? vault_make(&V, master) : vault_unlock(&V, master);
        ask_forget(master, sizeof(master));
        if (r == VAULT_OK) vault_to_keeper(&V);
    }
    if (r != VAULT_OK) { eprintf("passwords: %s\n", r == VAULT_WRONG ? "that is not the password (or the file was changed)" : last_error()); return 1; }
    int result = 0;
    if (list) for (int i = 0; i < V.count; i++) printf("%-32s %s\n", V.list[i].site, V.list[i].user);
    if (get) {
        int i = find(argv[2], argc > 3 ? argv[3] : NULL);
        if (i >= 0) printf("%s\n", V.list[i].password);
        else eprintf("passwords: there is none for %s\n", argv[2]), result = 1;
    }
    if (add) {
        secret s = {0};
        snprintf(s.site, sizeof(s.site), "%s", argv[2]), snprintf(s.user, sizeof(s.user), "%s", argv[3]);
        if (ask_line("The password: ", s.password, sizeof(s.password), 1) != 0 || vault_put(&V, &s, NULL, NULL) != VAULT_OK) eprintf("passwords: not saved\n"), result = 1;
        wipe_out(&s, sizeof(s));
    }
    vault_close(&V);
    return result;
}

int main(int argc, char **argv) {
    if (argc > 1) return on_terminal(argc, argv);
    GUI_PROGRAM();
    win = gui_window_new_resizable(760, 480, "Passwords");
    if (!win) return 1;
    gui_want_hover(win);
    fields.at = F_MASTER;
    int r = vault_from_keeper(&V), buttons = 0;
    making = r == VAULT_NONE;
    if (r == VAULT_OK) opened();
    u64 used = uptime_ms(), looked = used;
    for (;;) {
        draw();
        gui_message m;
        int got = gui_next(&m, open_now ? 1000 : -1);
        if (got < 0) break;
        clean_clipboard(0);
        u64 now = uptime_ms();
        if (open_now && now - looked > 3000) { /* is it still unlocked? (the screen may have been locked) */
            looked = now;
            if (!vault_unlocked(now - used < 5000)) lock_now(), strcpy(status, "Locked");
        }
        if (got == 0) continue;
        if (m.type == MSG_CLOSE) { if (may_leave()) break; gui_stay(win); }
        if (m.type == MSG_RESIZED) gui_resized(win, &m);
        if (m.type == MSG_WHEEL) scroll += m.c;
        if (m.type == MSG_KEY) {
            used = now;
            if (m.a == CTRL('Q')) { if (may_leave()) break; }
            else if (!open_now && (m.a == '\n' || m.a == '\r')) { if (making && fields.at == F_MASTER) form_key(&fields, '\t', 0); else unlock(); }
            else if (open_now && m.a == CTRL('S')) save();
            else if (open_now && (m.a == '\n' || m.a == '\r') && changed()) save();
            else if (open_now && m.a == KEY_ESCAPE) show(picked);
            else form_key(&fields, m.a, m.d);
        }
        if (m.type == MSG_MOUSE) {
            clicked = m.c & ~buttons & MOUSE_LEFT;
            if (clicked) used = now;
            buttons = m.c, mx = m.a, my = m.b;
        }
    }
    clean_clipboard(1);
    vault_close(&V);
    return 0;
}
