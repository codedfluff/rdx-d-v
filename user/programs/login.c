/* login - who is there? The kernel starts this instead of the shell where
   there are accounts (/etc/accounts), and again whenever it ends.
   Usage: login --lock     lock the screen until the password is typed
   It always runs as the system (see TRUSTED in src/exec.rs). */
#include "ask.h"

enum { NOBODY = -1, NOT_NOW = -2 };
static account *all;
static int count;

/* Is it the password? Another program looks: that takes much memory for a
   moment, and this one stays. */
static int right_password(const char *name, const char *typed) {
    int ends[2];
    char *args[] = {"/login.exe", "--fits", (char *)name, NULL};
    if (pipe(ends) != 0) return 0;
    int pid = spawn_args(args, ends[0], 1, 2);
    close(ends[0]);
    fd_write(ends[1], typed, strlen(typed));
    close(ends[1]);
    return pid >= 0 && wait(pid) == 0;
}

static int fits(const char *name) {
    char typed[64];
    size_t n = 0;
    for (i64 got; n < sizeof(typed) - 1 && (got = read(0, typed + n, sizeof(typed) - 1 - n)) > 0;) n += (size_t)got;
    typed[n] = 0;
    int right = account_check(name, typed);
    ask_forget(typed, sizeof(typed));
    if (!right) { /* (a name nobody has may be a password typed in the wrong place) */
        account a;
        security_note(account_find(name, &a) == 0 ? name : "-", "wrong password at the login");
    }
    return !right;
}

/* ---------------------------------------------------------------- the pictures */

static const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

static void centered(canvas *c, int x, int y, const char *text, int size, int bold, unsigned color) {
    int w = ui_text_width(text, size, bold);
    ui_text(c, x - w / 2 + 1, y + 1, text, size, bold, 0x90000000);
    ui_text(c, x - w / 2, y, text, size, bold, color);
}

static void background(canvas *c) {
    ui_box(c, 0, 0, c->width, c->height, 0, 0x17518F, 0x0A2347);
    for (int i = 0; i < 3; i++) { /* soft light from above */
        int w = c->width * (3 + i) / 6, h = c->height * (3 + i) / 8;
        ui_box(c, (c->width - w) / 2, -h / 2, w, h, h / 2, 0xF0A0D0FF, 0xFDFFFFFF);
    }
    fill_rect(c, 0, c->height - 74, c->width, 1, 0x3D6FA8);
    ui_box(c, 0, c->height - 73, c->width, 73, 0, 0x0D2C55, 0x081C3A);
    ui_icon(c, 22, c->height - 60, 46, ICON_RDX);
    ui_text(c, 80, c->height - 47, "RDX", 20, 1, 0xE8F1FB);
}

static void clock_at(canvas *c) {
    char now[20], text[60];
    format_time((u64)((i64)time_now() + 60 * time_zone_minutes()), now);
    now[16] = 0;
    int month = atoi(now + 5);
    snprintf(text, sizeof(text), "%s     %d %s %d", now + 11, atoi(now + 8), month >= 1 && month <= 12 ? MONTHS[month - 1] : "", atoi(now));
    int w = ui_text_width(text, 15, 0);
    ui_text(c, c->width - w - 160, c->height - 45, text, 15, 0, 0xD6E4F5);
}

static void password_box(canvas *c, int middle, int y, const char *typed, int wrong, int lit) {
    int x = middle - 130, n = (int)text_length(typed, -1);
    ui_box(c, x, y, 220, 30, 4, 0xFFFFFF, 0xF1F5FA);
    ui_frame(c, x, y, 220, 30, 4, wrong ? 0xE05050 : 0x3C7FB1);
    for (int i = 0; i < n && i < 16; i++) ui_box(c, x + 12 + i * 12, y + 11, 8, 8, 4, 0x1B2A3D, 0x1B2A3D);
    if (!n) ui_text(c, x + 12, y + 7, "Password", 13, 0, 0x8394A9);
    ui_box(c, x + 230, y, 30, 30, 15, lit ? 0x7CC0F8 : 0x5A9BDC, lit ? 0x2A72C0 : 0x235FA3);
    ui_frame(c, x + 230, y, 30, 30, 15, 0xA9CCEE);
    for (int i = 0; i < 7; i++) fill_rect(c, x + 249 - i, y + 15 - i, 1, 2 * i + 1, 0xFFFFFF);
    fill_rect(c, x + 238, y + 13, 7, 5, 0xFFFFFF);
}

/* A password typed for `who`, on the stage: 1 it is right, 0 back. */
static int password_on(stage *s, const account *who, int locked) {
    char typed[64] = "";
    int wrong = 0, lit = 0, result = -1, asks = account_has_password(who->name);
    canvas *c = &s->frame;
    while (result < 0) {
        int mx = c->width / 2, my = c->height / 2, minute = (int)(time_now() / 60);
        background(c);
        clock_at(c);
        ui_shadow(c, mx - 64, my - 170, 128, 128, 14, 150);
        account_picture(c, mx - 64, my - 170, 128, who->picture);
        centered(c, mx, my - 26, who->full, 24, 0, 0xFFFFFF);
        if (locked) centered(c, mx, my + 8, "Locked", 14, 0, 0xC5D8EE);
        int y = my + 36;
        if (asks) password_box(c, mx, y, typed, wrong, lit == 1);
        else ui_button(c, mx - 60, y, 120, 30, "Unlock", lit == 1 ? UI_LIT : 0);
        if (asks) stage_layout(s, c->width - 128, c->height - 50);
        centered(c, mx, y + 44, wrong ? "That is not the password." : "", 14, 0, 0xFFC9C9);
        if (!locked) {
            ui_box(c, mx - 60, y + 80, 120, 28, 4, lit == 2 ? 0xA0FFFFFF : 0xD0FFFFFF, 0xE0FFFFFF);
            centered(c, mx, y + 86, "Somebody else", 13, 0, 0xFFFFFF);
        }
        stage_show(s);
        for (;;) {
            int key = stage_wait(s, 5000);
            int on = asks ? (s->y >= y && s->y < y + 30 && s->x >= mx + 100 && s->x < mx + 130) : (s->y >= y && s->y < y + 30 && s->x >= mx - 60 && s->x < mx + 60);
            if (!on && !locked && s->y >= y + 80 && s->y < y + 108 && s->x >= mx - 60 && s->x < mx + 60) on = 2;
            int n = (int)strlen(typed);
            if (key == STAGE_GONE) result = 0;
            else if (key == STAGE_NOTHING) {
                if ((int)(time_now() / 60) == minute) continue;
            } else if (key == STAGE_MOVED) {
                if (on == lit) continue;
                lit = on;
            } else if (key == KEY_ESCAPE && !locked) result = 0;
            else if (key == STAGE_CLICK && on == 2) result = 0;
            else if (key == '\n' || key == '\r' || (key == STAGE_CLICK && on == 1)) {
                if (right_password(who->name, typed)) result = 1;
                else {
                    ask_forget(typed, sizeof(typed));
                    sleep_ms(1200); /* (so that trying many takes long) */
                    wrong = 1;
                }
            } else if (key == STAGE_CLICK) continue;
            else if (key == '\b' || key == 127) {
                text_edit(typed, sizeof(typed), &n, key);
            } else if (key_types(key)) {
                text_edit(typed, sizeof(typed), &n, key);
                wrong = 0;
            }
            break;
        }
    }
    ask_forget(typed, sizeof(typed));
    return result;
}

#define TILE_W 170

/* Who? One of the accounts, or NOT_NOW if there is no screen. */
static int choose_on_screen(void) {
    stage s;
    if (stage_open(&s, 0) != 0) return NOT_NOW;
    canvas *c = &s.frame;
    int chosen = 0, result = NOBODY, sure = 0;
    while (result == NOBODY) {
        int across = c->width / TILE_W < count ? c->width / TILE_W : count, rows = (count + across - 1) / across;
        int x0 = (c->width - across * TILE_W) / 2, y0 = (c->height - 74 - rows * 180) / 2 + 20, minute = (int)(time_now() / 60);
        background(c);
        clock_at(c);
        centered(c, c->width / 2, y0 - 70, "Welcome", 34, 0, 0xFFFFFF);
        for (int i = 0; i < count; i++) {
            int x = x0 + i % across * TILE_W, y = y0 + i / across * 180;
            if (i == chosen) {
                ui_box(c, x + 8, y - 12, TILE_W - 16, 164, 8, 0xC0FFFFFF, 0xE0FFFFFF);
                ui_frame(c, x + 8, y - 12, TILE_W - 16, 164, 8, 0x70FFFFFF);
            }
            ui_shadow(c, x + 37, y, 96, 96, 9, 130);
            account_picture(c, x + 37, y, 96, all[i].picture);
            char name[48];
            snprintf(name, sizeof(name), "%.*s", ui_text_break(all[i].full, TILE_W - 24, 15, 0), all[i].full);
            centered(c, x + TILE_W / 2, y + 106, name, 15, 0, 0xFFFFFF);
            if (all[i].kind == ADMINISTRATOR) centered(c, x + TILE_W / 2, y + 126, "Administrator", 12, 0, 0xB9D0EA);
        }
        int px = c->width - 128, py = c->height - 53;
        int over = s.x >= px && s.x < px + 106 && s.y >= py && s.y < py + 32;
        ui_box(c, px, py, 106, 32, 5, over ? 0xE8705A : 0xC04A36, over ? 0xC0402C : 0x8E2C1C);
        centered(c, px + 53, py + 8, sure ? "Really?" : "Shut down", 13, 1, 0xFFFFFF);
        stage_show(&s);
        for (;;) {
            int key = stage_wait(&s, 5000), on = NOBODY;
            for (int i = 0; i < count; i++) {
                int x = x0 + i % across * TILE_W, y = y0 + i / across * 180;
                if (s.x >= x + 8 && s.x < x + TILE_W - 8 && s.y >= y - 12 && s.y < y + 152) on = i;
            }
            int go = NOBODY, now_over = s.x >= px && s.x < px + 106 && s.y >= py && s.y < py + 32;
            if (key == STAGE_GONE) result = NOT_NOW;
            else if (key == STAGE_NOTHING) {
                if ((int)(time_now() / 60) == minute) continue;
            } else if (key == STAGE_MOVED) {
                if ((on == NOBODY || on == chosen) && now_over == over) continue;
                if (on != NOBODY) chosen = on;
            } else if (key == STAGE_CLICK) {
                if (now_over && sure) shutdown();
                sure = now_over;
                go = on;
            } else if (key == KEY_LEFT) chosen = (chosen + count - 1) % count;
            else if (key == KEY_RIGHT || key == '\t') chosen = (chosen + 1) % count;
            else if (key == KEY_UP && chosen >= across) chosen -= across;
            else if (key == KEY_DOWN && chosen + across < count) chosen += across;
            else if (key == '\n' || key == '\r') go = chosen;
            else continue;
            if (go != NOBODY) {
                chosen = go;
                if (!account_has_password(all[go].name) || password_on(&s, &all[go], 0)) result = go;
            }
            break;
        }
    }
    stage_close(&s);
    return result;
}

/* The same on the text console. */
static int choose_in_text(void) {
    char name[64], typed[64];
    printf("\nRDX - who is there?\n");
    for (int i = 0; i < count; i++) printf("  %-20s %s\n", all[i].name, strcmp(all[i].name, all[i].full) ? all[i].full : "");
    if (ask_line("Name: ", name, sizeof(name), 0) < 0) return NOBODY;
    if (!name[0]) return NOBODY;
    int who = NOBODY;
    for (int i = 0; i < count; i++)
        if (!strcmp(all[i].name, name)) who = i;
    if (who != NOBODY && !account_has_password(name)) return who;
    if (ask_line("Password: ", typed, sizeof(typed), 1) < 0) return NOBODY;
    int right = who != NOBODY && right_password(name, typed);
    ask_forget(typed, sizeof(typed));
    if (right) return who;
    sleep_ms(1200);
    printf("That is not right.\n");
    return NOBODY;
}

/* ---------------------------------------------------------------- sessions */

/* Become that person for good, and start what they work with. */
static int session(const char *name, int text) {
    account a;
    char home[64];
    if (user_origin() != 0 || user_id() != 0 || account_find(name, &a) != 0) return 1;
    account_home(&a, home);
    if (user_become(a.user, a.group) != 0) return 1;
    setenv("HOME", home);
    setenv("USER", a.name);
    char path[128];
    snprintf(path, sizeof(path), "/:/Apps/bin:%s/Apps/bin", home);
    setenv("PATH", path);
    setenv("SHELL", "sh.exe");
    if (chdir(home) != 0) {
        eprintf("login: %s: %s\n", home, last_error());
        chdir("/");
    }
    if (text) setenv("DESKTOP", "off");
    int pid = spawn(text ? "/sh.exe" : "/desktop.exe --boot", 0, 1);
    if (pid < 0) return 1;
    if (text) set_foreground(&pid, 1);
    return wait(pid);
}

static int wants_text(void) {
    char text[64];
    i64 n = file_read("/proc/boot", text, sizeof(text) - 1);
    text[n > 0 ? n : 0] = 0;
    if (strstr(text, "text")) return 1;
    char *rc = read_all("/startup.rc", NULL);
    int off = 0;
    for (char *line = rc; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        while (*line == ' ') line++;
        if (!strncmp(line, "set DESKTOP=", 12)) off = !strncmp(line + 12, "off", 3);
        line = end ? end + 1 : NULL;
    }
    free(rc);
    return off;
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--session")) return session(argv[2], argc > 3);
    if (argc > 2 && !strcmp(argv[1], "--fits") && user_origin() == 0) return fits(argv[2]);
    if (argc > 1 && !strcmp(argv[1], "--lock")) {
        account me;
        stage s;
        if (account_of(user_origin(), &me) != 0) return eprintf("login: only an account can lock the screen\n"), 1;
        if (stage_open(&s, 1) != 0) return eprintf("login: %s\n", last_error()), 1;
        while (!password_on(&s, &me, 1)) {}
        stage_close(&s);
        return 0;
    }
    if (argc > 1 || user_origin() != 0) return eprintf("usage: login --lock\n"), 2;
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    static int told;
    int text = wants_text();
    if (file_stat("/startup.rc", NULL, NULL) == 0) {
        int pid = spawn("/sh.exe /startup.rc", 0, 1);
        if (pid >= 0) wait(pid);
    }
    for (;;) {
        free(all);
        count = accounts_read(&all);
        if (!count) return 0; /* (the last one is gone: back to how it was without) */
        for (int i = 0; i < count; i++) user_end_programs(all[i].user); /* (left over from the last time) */
        int who = text ? NOT_NOW : choose_on_screen();
        if (who == NOT_NOW) {
            text = 1;
            who = choose_in_text();
        }
        if (who < 0) {
            if (!isatty(0)) sleep_ms(1000);
            continue;
        }
        security_note(all[who].name, "logged in");
        char *args[] = {"/login.exe", "--session", all[who].name, text ? "text" : NULL, NULL};
        flush();
        int pid = spawn_args(args, 0, 1, 2);
        if (pid < 0) {
            if (!told++) eprintf("login: %s\n", last_error());
            sleep_ms(1000);
            continue;
        }
        wait(pid);
        security_note(all[who].name, "logged out");
        user_end_programs(all[who].user);
        if (all[who].kind == GUEST) account_empty_home(&all[who]);
        set_foreground(NULL, 0);
    }
}
