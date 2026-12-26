/* run - the Run box (Super+R): type what to open. A program with what it is
   to work on, a folder, a file, a web address, or a whole line for the
   shell ("ps | sort"), which runs in a terminal. Up and Down go through
   what was run before and what fits. */
#include "oneline.h"
#include "ui.h"
#include "tools.h"

size_t strcspn(const char *s, const char *set); /* (libc.c) */
char *strpbrk(const char *s, const char *set);

#define W 460
#define H 286
#define ROWS 5
#define ROW_H 24
#define HISTORY home_path("run-history.cfg")
#define KEPT 30

static gui_window *win;
static oneline box;
static char before[KEPT][260];
static int before_count;
static char shown[ROWS][260];
static int shown_count, pick = -1, lit = -1;
static char trouble[160];
static char (*programs)[60];
static int program_count;

static void load(void) {
    char *text = read_all(HISTORY, NULL);
    for (char *line = text; line && *line && before_count < KEPT;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (*line) snprintf(before[before_count++], sizeof(before[0]), "%s", line);
        line = end ? end + 1 : NULL;
    }
    free(text);
    int count;
    char **names = folder_names("/", &count);
    programs = calloc((size_t)count + 1, sizeof(programs[0]));
    for (int i = 0; names && programs && i < count; i++) {
        size_t n = strlen(names[i]);
        if (n > 4 && n < sizeof(programs[0]) && !strcmp(names[i] + n - 4, ".exe")) snprintf(programs[program_count++], sizeof(programs[0]), "%.*s", (int)n - 4, names[i]);
    }
}

static void keep(const char *line) {
    char *text = malloc((KEPT + 1) * sizeof(before[0]));
    size_t at = 0;
    if (!text) return;
    at += (size_t)snprintf(text, sizeof(before[0]) + 1, "%s\n", line);
    for (int i = 0, n = 1; i < before_count && n < KEPT; i++)
        if (strcmp(before[i], line)) at += (size_t)snprintf(text + at, sizeof(before[0]) + 1, "%s\n", before[i]), n++;
    file_write(HISTORY, text, at);
    free(text);
}

static int begins(const char *s, const char *with) {
    for (; *with; s++, with++)
        if (tolower((unsigned char)*s) != tolower((unsigned char)*with)) return 0;
    return 1;
}

static void offer(const char *what) {
    for (int i = 0; i < shown_count; i++)
        if (!strcmp(shown[i], what)) return;
    if (shown_count < ROWS) snprintf(shown[shown_count++], sizeof(shown[0]), "%s", what);
}

static void look(void) {
    shown_count = 0;
    pick = -1;
    for (int i = 0; i < before_count; i++)
        if (begins(before[i], box.text)) offer(before[i]);
    if (!box.text[0]) return;
    if (box.text[0] == '/') { /* files and folders */
        char dir[260];
        snprintf(dir, sizeof(dir), "%s", box.text);
        char *last = strrchr(dir, '/') + 1;
        const char *part = box.text + (last - dir);
        *last = 0;
        int count;
        char **names = folder_names(dir, &count);
        for (int i = 0; names && i < count; i++) {
            char full[260];
            if (names[i][0] != '.' && begins(names[i], part)) {
                snprintf(full, sizeof(full), "%s%s", dir, names[i]);
                offer(full);
            }
            free(names[i]);
        }
        free(names);
        return;
    }
    for (int i = 0; i < program_count; i++)
        if (begins(programs[i], box.text)) offer(programs[i]);
}

/* An address, and not a command that is given one ("browser https://..."). */
static int is_web(const char *s) {
    const char *mark = strstr(s, "://"), *space = strchr(s, ' ');
    return (mark && (!space || mark < space)) || !strncmp(s, "www.", 4);
}

static void draw(void) {
    canvas *c = &win->pixels;
    fill_rect(c, 0, 0, W, H, UI_PANEL);
    ui_icon(c, 16, 14, 32, ICON_TERMINAL);
    ui_paragraph(c, 60, 14, W - 76, "Type a program, a folder, a file, a web address or a line for the shell, and RDX opens it.", UI_SIZE, UI_INK);
    ui_text(c, 16, 65, "Open:", UI_SIZE, 0, UI_INK);
    ui_field(c, 60, 58, W - 76, 28, box.text, box.caret, "calc");
    ui_box(c, 60, 92, W - 76, ROWS * ROW_H + 6, 3, UI_PAPER, UI_PAPER);
    ui_edge(c, 60, 92, W - 76, ROWS * ROW_H + 6, 3, 0xD3DCE7);
    for (int i = 0; i < shown_count; i++) {
        int y = 95 + i * ROW_H;
        if (i == pick || i == lit) ui_pick(c, 63, y, W - 82, ROW_H - 1, i == pick);
        int icon = shown[i][0] == '/' ? ui_icon_for_file(shown[i], shown[i][strlen(shown[i]) - 1] == '/' || file_stat(shown[i], NULL, NULL) == 1)
                   : is_web(shown[i]) ? ICON_WEB : ui_icon_for_command(shown[i]);
        ui_icon(c, 68, y + 3, 16, icon);
        ui_text_fit(c, 92, y + 4, W - 116, shown[i], UI_SIZE, 0, UI_INK);
    }
    if (!shown_count) ui_text(c, 72, 102, box.text[0] ? "" : "What you run is listed here the next time.", UI_SIZE, 0, UI_FAINT);
    ui_text_fit(c, 16, 253, W - 300, trouble, UI_SIZE, 0, ui_theme(0xC0392B));
    ui_button(c, W - 276, 246, 80, 28, "Open", box.text[0] ? lit == 100 ? UI_LIT : 0 : UI_OFF);
    ui_button(c, W - 188, 246, 80, 28, "Cancel", lit == 101 ? UI_LIT : 0);
    ui_button(c, W - 100, 246, 84, 28, "Browse...", lit == 102 ? UI_LIT : 0);
    gui_update(win, 0, 0, W, H);
}

/* example.com, www.x.org/page, but not notes.txt */
static int is_address(const char *s) {
    if (is_web(s)) return 1;
    if (strchr(s, ' ') || s[0] == '/' || s[0] == '.') return 0;
    size_t n = strcspn(s, "/");
    const char *dot = NULL;
    for (size_t i = 0; i < n; i++)
        if (s[i] == '.') dot = s + i;
    if (!dot) return 0;
    size_t tail = (size_t)(s + n - dot) - 1;
    static const char *const ENDS[] = {"com", "org", "net", "io", "de", "uk", "eu", "dev", "app", "edu", "gov", "info", "me", "tv", "fr", "nl", "ch", "at", "it", "es", "pl", "us", "ca", "au", "jp"};
    for (int i = 0; i < (int)(sizeof(ENDS) / sizeof(ENDS[0])); i++)
        if (strlen(ENDS[i]) == tail && begins(dot + 1, ENDS[i])) return 1;
    return 0;
}

/* 1 if it was opened. */
static int open_it(void) {
    char line[260];
    const char *s = box.text;
    while (*s == ' ') s++;
    snprintf(line, sizeof(line), "%s", s);
    for (size_t n = strlen(line); n && line[n - 1] == ' ';) line[--n] = 0;
    if (!line[0]) return 0;
    if (line[0] == '~' && (!line[1] || line[1] == '/')) memmove(line, line[1] ? line + 1 : "/", line[1] ? strlen(line) : 2);
    int pid;
    size_t word = strcspn(line, " ");
    char first[64];
    snprintf(first, sizeof(first), "%.*s", (int)word, line);
    if (file_stat(line, NULL, NULL) >= 0) {
        char full[300];
        snprintf(full, sizeof(full), "%s%s", line[0] == '/' ? "" : "/", line);
        pid = gui_open(full);
    } else if (is_address(line)) {
        char *args[] = {"browser", line, NULL};
        pid = spawn_args(args, -1, -1, -1);
    } else if (strpbrk(line, "|&;<>$`*'\"(){}") || (gui_is_graphical(first) < 0 && strchr(line, '='))) {
        char *args[] = {"terminal", "sh", "-c", line, NULL};
        pid = spawn_args(args, -1, -1, -1);
    } else pid = gui_launch(line);
    if (pid < 0) {
        snprintf(trouble, sizeof(trouble), "Nothing is called \"%s\"", first);
        return 0;
    }
    keep(s);
    return 1;
}

static int at(int x, int y) {
    if (x >= 60 && x < W - 16 && y >= 95 && y < 95 + shown_count * ROW_H) return (y - 95) / ROW_H;
    if (y >= 246 && y < 274) return x >= W - 276 && x < W - 196 ? 100 : x >= W - 188 && x < W - 108 ? 101 : x >= W - 100 && x < W - 16 ? 102 : -1;
    return -1;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        eprintf("run: the desktop is not running\n");
        return 1;
    }
    load();
    if (argc > 1) oneline_set(&box, argv[1]);
    win = gui_window_new(W, H, "Run");
    if (!win) return 1;
    gui_want_hover(win);
    look();
    draw();
    gui_message m;
    int held = 0;
    while (gui_next(&m, -1) > 0 && m.type != MSG_CLOSE) {
        if (m.type == MSG_THEME) draw();
        if (m.type == MSG_KEY) {
            trouble[0] = 0;
            if (m.a == KEY_ESCAPE) break;
            if (m.a == '\n' || m.a == '\r') {
                if (open_it()) break;
            } else if (m.a == KEY_DOWN || m.a == KEY_UP) {
                if (shown_count) {
                    pick = m.a == KEY_DOWN ? (pick + 1) % shown_count : pick <= 0 ? shown_count - 1 : pick - 1;
                    oneline_set(&box, shown[pick]);
                }
            } else if (m.a == '\t') { /* the first that fits */
                if (shown_count) {
                    oneline_set(&box, shown[pick < 0 ? 0 : pick]);
                    look();
                }
            } else if (oneline_key(&box, m.a, m.d)) look();
            draw();
        } else if (m.type == MSG_MOUSE) {
            int on = at(m.a, m.b), down = (m.c & MOUSE_LEFT) && !held;
            held = m.c & MOUSE_LEFT;
            if (on != lit) {
                lit = on;
                draw();
            }
            if (!down) continue;
            trouble[0] = 0;
            if (on >= 0 && on < ROWS) {
                oneline_set(&box, shown[on]);
                if (open_it()) break;
            } else if (on == 100) {
                if (open_it()) break;
            } else if (on == 101) break;
            else if (on == 102) {
                char path[260] = "";
                if (gui_choose_file(win, NULL, 0, NULL, path, sizeof(path))) oneline_set(&box, path), look();
            } else if (m.b >= 58 && m.b < 86) oneline_click(&box, m.a - 68);
            draw();
        }
    }
    return 0;
}
