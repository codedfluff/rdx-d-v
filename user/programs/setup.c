/* setup - the window that installs a program: setup <file.rdxapp>.
   A double click on such a file in Files opens it. It shows what the file
   is, who signed it and what it says it uses; pkg does the work. */
#include "gui.h"
#include "package.h"
#include "ui.h"

#define WIDE 500
#define TALL 400

enum { ASKING, WORKING, INSTALLED, REFUSED };
static gui_window *win;
static const char *file;
static package_open_t pack;
static package before; /* the one it takes the place of */
static int state, has_before, known, trusts, everybody, icon, hot, child = -1, output = -1;
static char problem[400], brief[24];

enum { NOTHING, GO, CANCEL, TRUST, FOR_ME, FOR_ALL };

static int has_accounts(void) { return user_id() != 0; }

/* What of a kind is installed where it would go now. */
static void look(void) {
    has_before = package_installed(pack.about.name, &before) == 0 && (!has_accounts() || before.all == everybody);
    known = key_trusted(pack.about.key);
}

static int ready(void) { return state == INSTALLED ? pack.about.program[0] : state == ASKING && (known || trusts); }

static void place(int what, int *x, int *y, int *w, int *h) {
    *h = 26, *y = TALL - 39;
    *x = *w = 0;
    if (what == CANCEL) *w = 90, *x = WIDE - 16 - *w;
    if (what == GO) *w = 110, *x = WIDE - 16 - 90 - 8 - *w;
    if (what == TRUST) *x = 86, *y = 286, *w = 380, *h = 20;
    if (what == FOR_ME) *x = 86, *y = 314, *w = 110, *h = 20;
    if (what == FOR_ALL) *x = 206, *y = 314, *w = 260, *h = 20;
}

static int at(int px, int py) {
    for (int i = GO; i <= FOR_ALL; i++) {
        int x, y, w, h;
        place(i, &x, &y, &w, &h);
        if (px < x || py < y || px >= x + w || py >= y + h) continue;
        if (i == GO && !ready()) continue;
        if (i == TRUST && (known || state != ASKING)) continue;
        if (i >= FOR_ME && (!has_accounts() || state != ASKING)) continue;
        return i;
    }
    return NOTHING;
}

static void draw(void) {
    canvas *c = &win->pixels;
    const package *p = &pack.about;
    char text[400], size[32];
    int x, y, w, h;
    fill_rect(c, 0, 0, WIDE, TALL, UI_PAPER);
    ui_icon(c, 20, 20, 48, state == REFUSED && !pack.count ? ICON_WARNING : icon);
    if (!pack.count) {
        ui_text_fit(c, 86, 22, WIDE - 106, "This cannot be installed", 16, 1, UI_BLUE);
        ui_paragraph(c, 86, 52, WIDE - 106, problem, UI_SIZE, UI_INK);
    } else {
        ui_text_fit(c, 86, 20, WIDE - 106, p->title, 18, 1, UI_BLUE);
        size_words(p->size, size, sizeof(size));
        snprintf(text, sizeof(text), "Version %s, %s%s%s", p->version, size, has_before && state == ASKING ? ", in place of " : "", has_before && state == ASKING ? before.version : "");
        ui_text_fit(c, 86, 46, WIDE - 106, text, UI_SIZE, 0, UI_FAINT);
        y = 74;
        if (p->about[0]) y = ui_paragraph(c, 86, y, WIDE - 106, p->about, UI_SIZE, UI_INK) + 10;
        if (state == ASKING) {
            if (p->asks[0]) {
                snprintf(text, sizeof(text), "It says it uses: %s.", p->asks);
                y = ui_paragraph(c, 86, y, WIDE - 106, text, UI_SIZE, UI_INK) + 10;
            }
            if (p->needs[0]) {
                snprintf(text, sizeof(text), "It needs, and brings along if they are missing: %s.", p->needs);
                y = ui_paragraph(c, 86, y, WIDE - 106, text, UI_SIZE, UI_INK) + 10;
            }
            snprintf(text, sizeof(text), known ? "Signed by %s, whom you trust (key %s)." : "Signed by \"%s\", of whom nothing was installed before. Anybody can write any name there: what counts is the key, %s.",
                     p->publisher[0] ? p->publisher : "?", brief);
            ui_paragraph(c, 86, y, WIDE - 106, text, UI_SIZE, known ? UI_FAINT : UI_INK);
            place(TRUST, &x, &y, &w, &h);
            if (!known) ui_tick(c, x, y, "I trust whoever has this key", trusts, 0, hot == TRUST ? UI_LIT : 0);
            if (has_accounts()) {
                place(FOR_ME, &x, &y, &w, &h);
                ui_tick(c, x, y, "Only for me", !everybody, 1, hot == FOR_ME ? UI_LIT : 0);
                place(FOR_ALL, &x, &y, &w, &h);
                ui_tick(c, x, y, "For everybody (an administrator is asked)", everybody, 1, hot == FOR_ALL ? UI_LIT : 0);
            }
        } else if (state == WORKING) ui_text(c, 86, y, "Installing...", UI_SIZE, 1, UI_INK);
        else if (state == INSTALLED) {
            snprintf(text, sizeof(text), p->program[0] ? "It is installed. You find it in the start menu; its command is %s. To remove it: Control panel, Programs." : "It is installed. To remove it: Control panel, Programs.", p->name);
            ui_paragraph(c, 86, y, WIDE - 106, text, UI_SIZE, UI_INK);
        } else {
            y = ui_text_fit(c, 86, y, WIDE - 106, "It was not installed.", UI_SIZE, 1, UI_INK), y = 120;
            ui_paragraph(c, 86, y, WIDE - 106, problem, UI_SIZE, UI_INK);
        }
    }
    fill_rect(c, 0, TALL - 52, WIDE, 52, UI_PANEL);
    fill_rect(c, 0, TALL - 52, WIDE, 1, UI_RULE);
    if (state == ASKING || (state == INSTALLED && p->program[0])) {
        place(GO, &x, &y, &w, &h);
        ui_button(c, x, y, w, h, state == INSTALLED ? "Open it" : has_before ? "Replace it" : "Install", (hot == GO ? UI_LIT : 0) | (ready() ? 0 : UI_OFF));
    }
    if (state != WORKING) {
        place(CANCEL, &x, &y, &w, &h);
        ui_button(c, x, y, w, h, state == ASKING ? "Cancel" : "Close", hot == CANCEL ? UI_LIT : 0);
    }
    gui_update(win, 0, 0, WIDE, TALL);
}

static void go(void) {
    char hex[65], *args[] = {"/sudo.exe", "pkg", "install", "-y", "--trust", hex, (char *)file, NULL};
    int ends[2], as_system = has_accounts() && everybody;
    to_hex(pack.about.key, 32, hex);
    if (!as_system) args[1] = "/pkg.exe";
    if (pipe(ends) != 0) return;
    child = spawn_args(args + !as_system, -1, ends[1], ends[1]);
    close(ends[1]);
    output = ends[0];
    problem[0] = 0;
    state = WORKING;
}

/* The work is done, or was refused: why is in what was printed last. */
static void finished(void) {
    char text[4096];
    size_t len = 0;
    i64 n;
    while (len < sizeof(text) - 1 && (n = read(output, text + len, sizeof(text) - 1 - len)) > 0) len += (size_t)n;
    text[len] = 0;
    close(output);
    int code = child > 0 ? wait(child) : -1;
    child = output = -1;
    state = code == 0 ? INSTALLED : REFUSED;
    if (code == 0) return;
    while (len && text[len - 1] == '\n') text[--len] = 0;
    char *last = strrchr(text, '\n');
    last = last ? last + 1 : text;
    if (!strncmp(last, "pkg: ", 5)) last += 5;
    snprintf(problem, sizeof(problem), "%s", last[0] ? last : "It could not be started.");
}

static int press(int what) { /* 1: close the window */
    if (what == CANCEL) return state != WORKING;
    if (what == TRUST) trusts = !trusts;
    if (what == FOR_ME || what == FOR_ALL) everybody = what == FOR_ALL, look();
    if (what == GO && ready()) {
        if (state == INSTALLED) {
            char command[200];
            snprintf(command, sizeof(command), "%s", package_path(pack.about.name, pack.about.program));
            size_t k = strlen(command);
            if (k > 3 && !strcmp(command + k - 3, ".sh")) snprintf(command, sizeof(command), "terminal sh %s", package_path(pack.about.name, pack.about.program));
            gui_launch(command);
            return 1;
        }
        go();
    }
    return 0;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc != 2) return eprintf("usage: setup <file.rdxapp>\n"), 2;
    file = argv[1];
    size_t len = 0;
    unsigned char *data = (unsigned char *)read_all(file, &len);
    icon = ICON_PROGRAM;
    if (!data) snprintf(problem, sizeof(problem), "%.150s: %s", file, last_error()), state = REFUSED;
    else {
        char why[200];
        if (package_open(data, len, &pack, why) != 0) {
            snprintf(problem, sizeof(problem), "%.150s: %s.", strrchr(file, '/') ? strrchr(file, '/') + 1 : file, why);
            state = REFUSED;
        } else {
            const package_file *picture = package_find(&pack, "icon.png");
            int own = picture ? ui_icon_add("", picture->data, picture->len) : 0;
            if (own) icon = own;
            key_brief(pack.about.key, brief);
            look();
        }
        free(data);
    }
    win = gui_window_new(WIDE, TALL, "Install a program");
    if (!win) return eprintf("setup: the desktop does not run (in a terminal: pkg install %s)\n", file), 1;
    gui_want_hover(win);
    draw();
    int down = NOTHING;
    for (;;) {
        gui_message m;
        int got = gui_next(&m, state == WORKING ? 100 : -1);
        if (got < 0) return 1;
        if (state == WORKING) {
            pollfd p = {child, POLLPROC, 0};
            if (child <= 0 || poll(&p, 1, 0) > 0) finished(), draw();
        }
        if (!got) continue;
        if (m.type == MSG_CLOSE && state != WORKING) return 0;
        if (m.type == MSG_THEME) draw();
        if (m.type == MSG_KEY) {
            if (m.a == 27 && press(CANCEL)) return 0;
            if (m.a == '\r' || m.a == '\n') {
                if (press(state == REFUSED ? CANCEL : GO)) return 0;
            }
            if (m.a == ' ' && state == ASKING && !known) press(TRUST);
            draw();
        }
        if (m.type == MSG_MOUSE) {
            int over = m.a < 0 ? NOTHING : at(m.a, m.b), held = m.c & MOUSE_LEFT;
            if (held && !down) down = over ? over : -1;
            if (!held && down) {
                int was = down;
                down = NOTHING;
                if (was > 0 && was == over && press(over)) return 0;
                hot = -1;
            }
            if (over != hot) hot = over, draw();
        }
    }
}
