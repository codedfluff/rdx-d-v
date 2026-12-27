/* accounts.c - the accounts of this machine (see accounts.h).

   /etc/accounts has a line for each: name:user:group:kind:picture:Full Name */
#include "accounts.h"
#include "argon2.h"
#include "fileops.h"
#include "tools.h"
#include "ui.h"

static char *part(char **line) { /* up to the next : */
    char *start = *line, *end = strchr(start, ':');
    if (end) *end = 0, *line = end + 1;
    else *line = start + strlen(start);
    return start;
}

int accounts_read(account **out) {
    char *text = read_all(ACCOUNTS_FILE, NULL);
    int count = 0, room = 0;
    account *all = NULL;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n'), *next = end ? end + 1 : line + strlen(line);
        if (end) *end = 0;
        if (count == room && !(all = realloc(all, (size_t)(room = 2 * room + 8) * sizeof(account)))) break;
        account a = {0};
        snprintf(a.name, sizeof(a.name), "%s", part(&line));
        a.user = atoi(part(&line));
        a.group = atoi(part(&line));
        a.kind = atoi(part(&line));
        a.picture = atoi(part(&line));
        snprintf(a.full, sizeof(a.full), "%s", line);
        if (!a.full[0]) snprintf(a.full, sizeof(a.full), "%s", a.name);
        if (a.name[0] && a.user > 0) all[count++] = a;
        line = next;
    }
    free(text);
    *out = all;
    return count;
}

static int pick(const char *name, int user, account *out) {
    account *all;
    int count = accounts_read(&all), found = -1;
    for (int i = 0; i < count && found < 0; i++)
        if (name ? !strcmp(all[i].name, name) : all[i].user == user) *out = all[i], found = 0;
    free(all);
    return found;
}

int account_find(const char *name, account *out) { return pick(name, 0, out); }
int account_of(int user, account *out) { return pick(NULL, user, out); }

int accounts_write(const account *all, int count) {
    if (!count) return file_delete(ACCOUNTS_FILE), file_delete(PASSWORDS_FILE), sync(), 0;
    char *text = malloc((size_t)count * 128 + 1);
    size_t n = 0;
    if (!text) return -1;
    for (int i = 0; i < count; i++) {
        const account *a = &all[i];
        n += (size_t)snprintf(text + n, 128, "%s:%d:%d:%d:%d:%s\n", a->name, a->user, a->group, a->kind, a->picture, a->full);
    }
    mkdir("/etc");
    int ok = file_write(ACCOUNTS_FILE ".new", text, n) >= 0 && file_replace(ACCOUNTS_FILE ".new", ACCOUNTS_FILE) == 0;
    free(text);
    if (ok) sync(); /* (who may get in should not depend on when the power goes) */
    return ok ? 0 : -1;
}

static int plain_number(const char *s) {
    if (!*s) return -1;
    for (const char *p = s; *p; p++)
        if (*p < '0' || *p > '9' || p - s > 8) return -1;
    return atoi(s);
}

int account_number(const char *name) {
    account a;
    if (!strcmp(name, "system")) return 0;
    return account_find(name, &a) == 0 ? a.user : plain_number(name);
}

int group_number(const char *name) {
    return !strcmp(name, "system") ? 0 : !strcmp(name, "users") ? GROUP_USERS : !strcmp(name, "guests") ? GROUP_GUESTS : plain_number(name);
}

const char *account_name(int user, char room[32]) {
    static account *all; /* (read once: lists of files ask for each) */
    static int count = -1;
    if (!user) return "system";
    if (count < 0) count = accounts_read(&all);
    snprintf(room, 32, "%d", user);
    for (int i = 0; i < count; i++)
        if (all[i].user == user) snprintf(room, 32, "%s", all[i].name);
    return room;
}

const char *group_name(int group, char room[32]) {
    if (!group) return "system";
    if (group == GROUP_USERS) return "users";
    if (group == GROUP_GUESTS) return "guests";
    snprintf(room, 32, "%d", group);
    return room;
}

void account_home(const account *a, char out[64]) { snprintf(out, 64, "/home/%s", a->name); }

/* ---- passwords: lines of "name hash" ---- */

/* The kept hash; "" if there is none. -1 if the file cannot be read. */
static int kept_password(const char *name, char out[PASSWORD_ROOM]) {
    size_t n = strlen(name);
    out[0] = 0;
    char *text = read_all(PASSWORDS_FILE, NULL);
    if (!text) return file_stat(PASSWORDS_FILE, NULL, NULL) < 0 ? 0 : -1;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (!strncmp(line, name, n) && line[n] == ' ') snprintf(out, PASSWORD_ROOM, "%s", line + n + 1);
        line = end ? end + 1 : NULL;
    }
    memset(text, 0, strlen(text));
    free(text);
    return 0;
}

int account_has_password(const char *name) {
    char kept[PASSWORD_ROOM];
    return kept_password(name, kept) < 0 || kept[0];
}

int account_check(const char *name, const char *password) {
    char kept[PASSWORD_ROOM];
    if (kept_password(name, kept) < 0) return 0;
    return !kept[0] || password_fits(password, kept);
}

void security_note(const char *who, const char *what) {
    char now[24], line[700];
    i64 size;
    if (user_id() != 0) return;
    if (file_stat(SECURITY_LOG, &size, NULL) == 0 && size > 256 * 1024) file_rename(SECURITY_LOG, SECURITY_LOG ".old");
    format_time(time_now(), now);
    size_t n = (size_t)snprintf(line, sizeof(line) - 1, "%s %s %s", now, who, what);
    if (n > sizeof(line) - 2) n = sizeof(line) - 2;
    for (size_t i = 0; i < n; i++) if ((unsigned char)line[i] < 32) line[i] = '?';
    line[n++] = '\n';
    int fd = open(SECURITY_LOG, OPEN_APPEND);
    if (fd < 0) return;
    file_set_mode(SECURITY_LOG, 0600); /* (before there is anything in it) */
    fd_write(fd, line, n);
    close(fd);
}

int account_set_password(const char *name, const char *password) {
    char hash[PASSWORD_ROOM] = "";
    size_t n = strlen(name), at = 0;
    if (password && *password && password_hash(password, hash) != 0) return -1;
    char *old = read_all(PASSWORDS_FILE, NULL);
    if (!old && file_stat(PASSWORDS_FILE, NULL, NULL) == 0) return -1; /* (never lose the others') */
    char *text = malloc((old ? strlen(old) : 0) + n + 2 * PASSWORD_ROOM + 64);
    if (!text) return free(old), -1;
    for (char *line = old; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (*line && (strncmp(line, name, n) || line[n] != ' ')) at += (size_t)snprintf(text + at, PASSWORD_ROOM + 64, "%s\n", line);
        line = end ? end + 1 : NULL;
    }
    if (hash[0]) at += (size_t)snprintf(text + at, PASSWORD_ROOM + 64, "%s %s\n", name, hash);
    /* Nobody else may read it, from its first byte on. */
    mkdir("/etc");
    file_delete(PASSWORDS_FILE ".new");
    int ok = file_write(PASSWORDS_FILE ".new", "", 0) >= 0 && file_set_mode(PASSWORDS_FILE ".new", 0600) == 0
             && file_write(PASSWORDS_FILE ".new", text, at) >= 0 && file_replace(PASSWORDS_FILE ".new", PASSWORDS_FILE) == 0;
    free(old);
    free(text);
    if (ok) sync();
    return ok ? 0 : -1;
}

/* ---- pictures ---- */

static void ball(canvas *c, int x, int y, int s, int cx, int cy, int r, unsigned top, unsigned bottom) { /* (in hundredths of the picture) */
    int d = 2 * r * s / 100;
    ui_box(c, x + (cx - r) * s / 100, y + (cy - r) * s / 100, d, d, d / 2, top, bottom);
}

static void hill(canvas *c, int x, int y, int s, int cx, int top, int base, int half, unsigned color) { /* a triangle */
    int y0 = top * s / 100, y1 = base * s / 100;
    for (int k = y0; k < y1; k++) {
        int w = half * s / 100 * (k - y0) / (y1 - y0);
        int from = cx * s / 100 - w, to = cx * s / 100 + w;
        if (from < 0) from = 0;
        if (to > s) to = s;
        if (to > from) fill_rect(c, x + from, y + k, to - from, 1, color);
    }
}

void account_picture(canvas *c, int x, int y, int s, int picture) {
    static const unsigned BACK[ACCOUNT_PICTURES][2] = {{0x8CC7F5, 0x2D6DB5}, {0xBDE8A0, 0x4C9A3C}, {0xFFD98A, 0xE58A2B}, {0x9BD8F7, 0xE9F5FC},
                                                       {0xF7B6CC, 0xC04A7C}, {0x2B3767, 0x0D1330}, {0xBCE9F2, 0x5FB6CF}, {0xD6C3F2, 0x7A56B5}};
    picture = (unsigned)picture % ACCOUNT_PICTURES;
    ui_box(c, x, y, s, s, s / 16 + 1, BACK[picture][0], BACK[picture][1]);
    switch (picture) {
    case 0: /* a person */
        ball(c, x, y, s, 50, 37, 18, 0xFFFFFF, 0xDCE9F7);
        ui_box(c, x + 20 * s / 100, y + 60 * s / 100, 60 * s / 100, 34 * s / 100, 17 * s / 100, 0xFFFFFF, 0xDCE9F7);
        break;
    case 1: /* a flower */
        fill_rect(c, x + 48 * s / 100, y + 55 * s / 100, s / 20 + 1, 38 * s / 100, 0x2F6B25);
        ball(c, x, y, s, 50, 24, 12, 0xFFFFFF, 0xF3E6EE), ball(c, x, y, s, 32, 38, 12, 0xFFFFFF, 0xF3E6EE), ball(c, x, y, s, 68, 38, 12, 0xFFFFFF, 0xF3E6EE);
        ball(c, x, y, s, 39, 58, 12, 0xFFFFFF, 0xF3E6EE), ball(c, x, y, s, 61, 58, 12, 0xFFFFFF, 0xF3E6EE), ball(c, x, y, s, 50, 43, 11, 0xFFD75A, 0xF0A81E);
        break;
    case 2: /* a football */
        ball(c, x, y, s, 50, 50, 34, 0xFFFFFF, 0xD5DAE0);
        ball(c, x, y, s, 50, 50, 9, 0x2A2F38, 0x15181D), ball(c, x, y, s, 50, 23, 6, 0x2A2F38, 0x15181D), ball(c, x, y, s, 25, 43, 6, 0x2A2F38, 0x15181D);
        ball(c, x, y, s, 75, 43, 6, 0x2A2F38, 0x15181D), ball(c, x, y, s, 35, 72, 6, 0x2A2F38, 0x15181D), ball(c, x, y, s, 65, 72, 6, 0x2A2F38, 0x15181D);
        break;
    case 3: /* mountains */
        ball(c, x, y, s, 76, 24, 9, 0xFFE680, 0xFFC93C);
        hill(c, x, y, s, 34, 26, 86, 38, 0x5C7FA3), hill(c, x, y, s, 34, 26, 44, 11, 0xFFFFFF), hill(c, x, y, s, 68, 42, 86, 30, 0x43678C);
        fill_rect(c, x, y + 86 * s / 100, s, s - 86 * s / 100, 0x5DA04E);
        break;
    case 4: /* a heart */
        ball(c, x, y, s, 36, 39, 17, 0xFFFFFF, 0xFFF0F5), ball(c, x, y, s, 64, 39, 17, 0xFFFFFF, 0xFFF0F5);
        for (int k = 44 * s / 100; k < 82 * s / 100; k++) {
            int w = 31 * s / 100 * (82 * s / 100 - k) / (38 * s / 100 + 1);
            fill_rect(c, x + s / 2 - w, y + k, 2 * w, 1, 0xFFF6FA);
        }
        break;
    case 5: /* a night */
        ball(c, x, y, s, 48, 48, 26, 0xFFF3C4, 0xEFD98A), ball(c, x, y, s, 60, 41, 23, 0x222C58, 0x18204A);
        ball(c, x, y, s, 20, 22, 2, 0xFFFFFF, 0xFFFFFF), ball(c, x, y, s, 82, 20, 2, 0xFFFFFF, 0xFFFFFF), ball(c, x, y, s, 78, 74, 3, 0xFFFFFF, 0xFFFFFF), ball(c, x, y, s, 24, 82, 2, 0xFFFFFF, 0xFFFFFF);
        break;
    case 6: /* a fish */
        hill(c, x, y, s, 82, 34, 66, 14, 0xE8702A);
        ui_box(c, x + 16 * s / 100, y + 32 * s / 100, 60 * s / 100, 36 * s / 100, 18 * s / 100, 0xFFB45E, 0xF07A2C);
        ball(c, x, y, s, 32, 46, 5, 0xFFFFFF, 0xFFFFFF), ball(c, x, y, s, 31, 46, 2, 0x202020, 0x202020);
        break;
    default: /* a cat */
        hill(c, x, y, s, 30, 16, 48, 15, 0x3A3342), hill(c, x, y, s, 70, 16, 48, 15, 0x3A3342);
        ball(c, x, y, s, 50, 55, 30, 0x4A4254, 0x2E2836);
        ball(c, x, y, s, 38, 52, 6, 0xC8F07A, 0x8FC83C), ball(c, x, y, s, 62, 52, 6, 0xC8F07A, 0x8FC83C), ball(c, x, y, s, 38, 52, 2, 0x101010, 0x101010);
        ball(c, x, y, s, 62, 52, 2, 0x101010, 0x101010), ball(c, x, y, s, 50, 65, 3, 0xF29BB0, 0xE07A94);
    }
    ui_frame(c, x, y, s, s, s / 16 + 1, 0x60FFFFFF);
}

/* ---- homes ---- */

void tree_give(const char *path, int user, int group) {
    file_info f;
    if (file_look(path, &f, 0) != 0 || f.kind == KIND_LINK) return; /* (never what a link leads to) */
    if (f.kind == KIND_FOLDER) {
        int count;
        char **names = folder_names(path, &count);
        for (int i = 0; names && i < count; i++) {
            size_t n = strlen(names[i]);
            if (n && names[i][n - 1] == '/') names[i][n - 1] = 0;
            char *more = path_join(path, names[i]);
            if (more) tree_give(more, user, group);
            free(more), free(names[i]);
        }
        free(names);
    }
    file_set_owner(path, user, group);
}

int account_make_home(const account *a) {
    static const char *const FOLDERS[] = {"", "/Documents", "/Pictures", "/Music", "/Downloads"};
    char home[64], path[96];
    account_home(a, home);
    mkdir("/home");
    for (int i = 0; i < 5; i++) {
        snprintf(path, sizeof(path), "%s%s", home, FOLDERS[i]);
        if (file_stat(path, NULL, NULL) >= 0) continue;
        if (mkdir(path) != 0) return -1;
        if (!i && file_set_mode(path, 0700) != 0) return -1; /* (nobody else looks in) */
        if (file_set_owner(path, a->user, a->group) != 0) return -1;
    }
    /* Places for everybody, where each can take away only their own. */
    mkdir("/tmp"), file_set_mode("/tmp", 01777);
    mkdir("/crashes"), file_set_mode("/crashes", 01777);
    return 0;
}

void account_empty_home(const account *a) {
    char home[64];
    account_home(a, home);
    tree_delete(home);
    account_make_home(a);
}
