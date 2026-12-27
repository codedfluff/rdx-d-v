/* keys.c - see keys.h. */
#include "keys.h"
#include "fileops.h"
#include "tools.h"

const KeyAction KEY_ACTIONS[] = {
    {"files", "Files", "Super+E"}, {"terminal", "Terminal", "Super+T"}, {"browser", "Web browser", "Super+B"}, {"control", "Control panel", "Super+I"},
    {"run", "Run something by its name", "Super+R"}, {"help", "Help", "Super+F1"}, {"list", "The list of shortcuts", "Super+/"},
    {"tools", "Tools for looking after the computer", "Super+X"}, {"overview", "All windows and desktops", "Super+Tab"}, {"desktop", "Show the desktop, and back", "Super+D"},
    {"only", "Put all other windows away", "Super+Home"}, {"layouts", "Share the screen between windows", "Super+Z"}, {"tiles", "Windows share this desktop by themselves", "Super+Y"}, {"float", "One window floats above those", "Super+G"}, {"quick", "Quick settings", "Super+A"},
    {"notices", "Calendar and notifications", "Super+N"}, {"clipboard", "What was copied lately", "Super+V"}, {"emoji", "Emoji and other characters", "Super+."},
    {"snip", "Picture or video of a part of the screen", "Super+Shift+S"}, {"lock", "Lock the screen", "Super+L"}, {"display", "Display settings", "Super+P"},
    {"seeing", "Larger text, pointer and magnifier", "Super+U"},
};
const int KEY_ACTION_COUNT = (int)(sizeof(KEY_ACTIONS) / sizeof(KEY_ACTIONS[0]));

static const struct { const char *name; int key; } NAMES[] = {
    {"Left", KEY_LEFT}, {"Right", KEY_RIGHT}, {"Up", KEY_UP}, {"Down", KEY_DOWN}, {"Home", KEY_HOME}, {"End", KEY_END}, {"PageUp", KEY_PAGE_UP}, {"PageDown", KEY_PAGE_DOWN},
    {"Delete", KEY_DELETE}, {"Insert", KEY_INSERT}, {"Print", KEY_PRINT}, {"Tab", '\t'}, {"Enter", '\n'}, {"Backspace", '\b'}, {"Escape", KEY_ESCAPE}, {"Space", ' '}, {"Plus", '+'},
};
#define NAME_COUNT (int)(sizeof(NAMES) / sizeof(NAMES[0]))

void keys_plain(int *key, int *mods) {
    int k = *key;
    if (k == '\r') k = '\n';
    if (k == 127) k = '\b';
    if ((*mods & MOD_CTRL) && k > 0 && k < 27) k += 'a' - 1; /* (Ctrl+I and Tab cannot be told apart: it is the letter) */
    if (k >= 'A' && k <= 'Z') k += 32, *mods |= MOD_SHIFT;
    else if (k > ' ' && k < 0x110000 && !(k >= 'a' && k <= 'z')) *mods &= ~MOD_SHIFT; /* (the character says it) */
    *key = k;
}

const char *keys_name(int key, int mods, char out[60]) {
    char one[8] = "";
    const char *name = NULL;
    out[0] = 0;
    if (!key) return out;
    for (int i = 0; i < NAME_COUNT; i++) if (NAMES[i].key == key) name = NAMES[i].name;
    if (key >= KEY_F1 && key < KEY_F1 + 12) snprintf(one, sizeof(one), "F%d", key - KEY_F1 + 1), name = one;
    if (!name) { if (key >= 'a' && key <= 'z') one[0] = (char)(key - 32); else utf8_put(one, (unsigned)key); name = one; }
    snprintf(out, 60, "%s%s%s%s%s", mods & MOD_CTRL ? "Ctrl+" : "", mods & MOD_ALT ? "Alt+" : "", mods & MOD_SUPER ? "Super+" : "", mods & MOD_SHIFT ? "Shift+" : "", name);
    return out;
}

int keys_read(const char *s, int *key, int *mods) {
    static const struct { const char *name; int mod; } MODS[] = {{"Super+", MOD_SUPER}, {"Ctrl+", MOD_CTRL}, {"Alt+", MOD_ALT}, {"Shift+", MOD_SHIFT}};
    *key = *mods = 0;
    if (!strcmp(s, "none")) return 0;
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < 4; i++) { size_t n = strlen(MODS[i].name); if (!strncasecmp(s, MODS[i].name, n) && s[n]) *mods |= MODS[i].mod, s += n, again = 1; }
    }
    for (int i = 0; i < NAME_COUNT; i++) if (strlen(s) == strlen(NAMES[i].name) && !strncasecmp(s, NAMES[i].name, strlen(s))) { *key = NAMES[i].key; return 0; }
    if ((s[0] == 'F' || s[0] == 'f') && s[1] >= '1' && s[1] <= '9') {
        int n = atoi(s + 1);
        if (n < 1 || n > 12 || s[n > 9 ? 3 : 2]) return -1;
        *key = KEY_F1 + n - 1;
        return 0;
    }
    unsigned code;
    i64 len = (i64)strlen(s);
    if (len < 1 || utf8_get(s, len, &code) != len || code <= ' ' || code == 0xFFFD) return -1;
    *key = code >= 'A' && code <= 'Z' ? (int)code + 32 : (int)code;
    return 0;
}

const char *keys_refused(int key, int mods) {
    int function = key >= KEY_F1 && key < KEY_F1 + 12, super = mods & MOD_SUPER;
    if (!key) return "These are no keys";
    if (!super && (mods & (MOD_CTRL | MOD_ALT)) != (MOD_CTRL | MOD_ALT) && !(function && (mods & (MOD_CTRL | MOD_ALT)))) return "Hold Super, or Ctrl and Alt together: other keys belong to the programs";
    if (key == KEY_ESCAPE) return "Escape stays what it is";
    if (key == ' ' && super) return "Super+Space changes the keyboard layout";
    if (super && key >= '0' && key <= '9') return "Super and the numbers are for the taskbar, the desktops and the magnifier";
    if (super && (key == '+' || key == '-' || key == '=' || key == '_')) return "This is the magnifier";
    if (super && (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN)) return "Super and the arrows move windows";
    if (key == KEY_DELETE && !super) return "Ctrl+Alt+Delete stays what it is";
    if (key == KEY_F1 + 3 && mods == MOD_ALT) return "Alt+F4 closes windows";
    if (key == '\t' && (mods & MOD_ALT)) return "Alt+Tab goes from window to window";
    return NULL;
}

int keys_load(KeyChoice *out) {
    char *text = read_all(KEYS_FILE, NULL);
    int n, count = 0;
    if (!text) return 0;
    char **lines = split_lines(text, &n);
    for (int i = 0; lines && i < n && count < KEY_CHOICES; i++) {
        char *tab = strchr(lines[i], '\t');
        KeyChoice *c = &out[count];
        if (lines[i][0] == '#' || !tab) continue;
        *tab++ = 0;
        size_t len = strlen(tab);
        while (len && (unsigned char)tab[len - 1] <= ' ') tab[--len] = 0;
        if (!len || len >= sizeof(c->does) || keys_read(lines[i], &c->key, &c->mods) != 0 || (c->key && keys_refused(c->key, c->mods)) || (!c->key && tab[0] != '@')) continue;
        strcpy(c->does, tab), count++;
    }
    free(lines), free(text);
    return count;
}
int keys_save(const KeyChoice *all, int count) {
    char *text = malloc((size_t)count * 270 + 1), name[60];
    size_t at = 0;
    if (!text) return -1;
    text[0] = 0;
    for (int i = 0; i < count; i++) at += (size_t)snprintf(text + at, 270, "%s\t%s\n", all[i].key ? keys_name(all[i].key, all[i].mods, name) : "none", all[i].does);
    int bad = count ? file_put(KEYS_FILE, text, at) : file_stat(KEYS_FILE, NULL, NULL) < 0 ? 0 : file_delete(KEYS_FILE);
    free(text);
    return bad < 0 ? -1 : 0;
}

static const KeyChoice *changed(const KeyChoice *all, int count, const char *id) {
    for (int i = 0; i < count; i++) if (all[i].does[0] == '@' && !strcmp(all[i].does + 1, id)) return &all[i];
    return NULL;
}
const char *keys_do(const KeyChoice *all, int count, int key, int mods) {
    static char does[40]; /* (the desktop asks, one key after the other) */
    int k, m;
    keys_plain(&key, &mods);
    for (int i = 0; i < count; i++) if (all[i].key && all[i].key == key && all[i].mods == mods) return all[i].does;
    for (int i = 0; i < KEY_ACTION_COUNT; i++) {
        if (keys_read(KEY_ACTIONS[i].keys, &k, &m) != 0 || k != key || m != mods) continue;
        if (changed(all, count, KEY_ACTIONS[i].id)) return "";
        snprintf(does, sizeof(does), "@%s", KEY_ACTIONS[i].id);
        return does;
    }
    return NULL;
}
const char *keys_for(const KeyChoice *all, int count, const char *id, char out[60]) {
    const KeyChoice *c = changed(all, count, id);
    out[0] = 0;
    if (c) return keys_name(c->key, c->mods, out);
    for (int i = 0; i < KEY_ACTION_COUNT; i++) {
        int k, m;
        if (strcmp(KEY_ACTIONS[i].id, id) || keys_read(KEY_ACTIONS[i].keys, &k, &m) != 0) continue;
        for (int n = 0; n < count; n++) if (all[n].key == k && all[n].mods == m) return out; /* (something else has them now) */
        return keys_name(k, m, out);
    }
    return out;
}
