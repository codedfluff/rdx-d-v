/* control - the Control panel.

   Usage: control [system | network | devices | usb | storage | display | power | input | sound | time | desktop]

   Pages, chosen down the left side; the box above them finds a setting by
   what it is called (just start typing):
     System   - the version, processors, memory and disk, with graphs of
                how busy the processors are and how much memory is used.
     Network  - the adapter, how the address is got (DHCP or a fixed one,
                with Apply), Renew, traffic counts, and Test connection.
     Devices  - every PCI device, with the driver RDX runs it with.
     USB      - what is plugged in, and Eject for the RDX disk on a USB
                drive.
     Storage  - every disk, what is on it (read only), and how full the
                RDX disk is.
     Display  - the screen mode the firmware offers, for the next start.
     Power    - restart, shut down, lock; the screen going black when idle.
     Mouse and keyboard - the layout, key repeat (with a box to try it), pointer
                speed, double-click speed (with a box to try it), wheel.
     Sound    - how loud, mute, the sound card, and a test sound.
     Date and time - time zone, 12/24-hour clock, setting the date and
                time, and the time from the internet (NTP), now or at
                every start-up.
     Desktop  - background, start-up and the lock screen (what Settings
                had).
   The network settings go to the kernel through /proc/settings, which
   keeps them in /system.cfg; the desktop's in /desktop.cfg. Tab moves
   between boxes, Enter applies, Esc (or Ctrl+Q) closes. */
#include "accounts.h"
#include "package.h"
#include "finder.h"
#include "gui.h"
#include "ntp.h"
#include "tools.h"
#include "ui.h"

#define W 820
#define H 580    /* a page */
#define HEAD 56  /* above it: its icon and name */
#define WH (H + HEAD)
#define SIDE 200
#define LEFT (SIDE + 20)
#define ROOM (W - LEFT - 20) /* how wide a page's contents are */

#define C_TEXT UI_INK
#define C_DIM UI_FAINT
#define C_ACCENT UI_BLUE
#define C_GOOD ui_theme(0x2E8B57)
#define C_BAD ui_theme(0xC0392B)

static gui_window *win;
static char note[120];       /* a message at the bottom, until the next click or key */
static unsigned note_color;

enum { PAGE_SYSTEM, PAGE_NETWORK, PAGE_DEVICES, PAGE_USB, PAGE_STORAGE, PAGE_DISPLAY, PAGE_POWER, PAGE_INPUT, PAGE_SOUND, PAGE_TIME, PAGE_DESKTOP, PAGE_THEMES, PAGE_SEEING, PAGE_ACCOUNTS, PAGE_PROGRAMS, PAGE_SERVICES, PAGES };
static const char *PAGE_NAMES[PAGES] = {"System", "Network", "Devices", "USB", "Storage", "Display", "Power", "Mouse and keyboard", "Sound", "Date and time", "Desktop", "Themes", "Easier to see", "Accounts", "Programs", "Services"};
static const char *PAGE_ARGS[PAGES] = {"system", "network", "devices", "usb", "storage", "display", "power", "input", "sound", "time", "desktop", "themes", "seeing", "accounts", "programs", "services"};
static const int PAGE_ICONS[PAGES] = {ICON_COMPUTER, ICON_NETWORK, ICON_CHIP, ICON_USB, ICON_DISK, ICON_SCREEN, ICON_POWER, ICON_MOUSE, ICON_SPEAKER, ICON_CLOCK, ICON_PICTURE, ICON_PAINT, ICON_SEARCH, ICON_USER, ICON_PROGRAM, ICON_LOG};
static const char *PAGE_ABOUT[PAGES] = {
    "The version, processors, memory and disk", "The adapter, its address, and whether the internet can be reached",
    "The hardware in this computer and its drivers", "What is plugged in, and safe removal", "Disks, and how full the RDX disk is",
    "How many pixels the screen shows", "Shut down, restart, and the screen going black", "Layout, key repeat, pointer and wheel",
    "How loud everything is, single programs, and the microphone", "The time zone, the clock, and time from the internet", "Background, start-up, your name and the lock screen",
    "Colours, light or dark, and the glass of the windows",
    "Larger text, icons and pointer, and a magnifier", "Who may use this computer, with a home, a password and a picture each",
    "What was installed, how much room it takes, and removing it", "What works in the background, without a window"};
#define ID_SEEING 5000 /* + 10 * row + choice */
#define ID_SERVICE 6000 /* + 100: start or stop it */
#define ID_PACKAGE 7000
#define ID_PACKAGE_OPEN 8000
#define ID_PACKAGE_REMOVE 8001
#define ID_PACKAGE_KEEP 8002
static int page;

/* What the search box finds: settings, by what people call them. */
static const struct { const char *name, *words; int page; } SETTINGS[] = {
    {"RDX version", "about information kernel", PAGE_SYSTEM}, {"Processors and memory", "cpu ram busy graph speed", PAGE_SYSTEM},
    {"Kernel log", "messages errors boot", PAGE_SYSTEM}, {"Automatic address (DHCP)", "ip internet network renew", PAGE_NETWORK},
    {"Fixed address", "ip static gateway mask dns network", PAGE_NETWORK}, {"Test the connection", "internet network ping online wifi", PAGE_NETWORK},
    {"Network traffic", "sent received bytes internet", PAGE_NETWORK}, {"Hardware and drivers", "pci devices graphics card", PAGE_DEVICES},
    {"USB devices", "flash drive stick plugged", PAGE_USB}, {"Eject the USB drive", "remove unplug safely flash stick", PAGE_USB},
    {"Disk space", "storage full free drive", PAGE_STORAGE}, {"Screen resolution", "display mode pixels size monitor", PAGE_DISPLAY},
    {"Shut down or restart", "power off reboot turn", PAGE_POWER}, {"Screen goes black when idle", "blank sleep timeout power saving", PAGE_POWER},
    {"Keyboard layout", "language german french spanish russian accents dvorak keys switch", PAGE_INPUT}, {"Key repeat", "keyboard hold delay rate", PAGE_INPUT}, {"Keyboard shortcuts", "keys change own hotkey super", PAGE_INPUT},
    {"Pointer speed", "mouse cursor fast slow", PAGE_INPUT}, {"Double-click speed", "mouse", PAGE_INPUT}, {"Wheel speed", "mouse scroll", PAGE_INPUT},
    {"Volume", "sound loud quiet mute speaker", PAGE_SOUND}, {"Test the sound", "speaker sound card beep", PAGE_SOUND}, {"Volume of single programs", "mixer sound loud mute", PAGE_SOUND},
    {"Microphone", "record privacy hear listen", PAGE_SOUND},
    {"Time zone", "clock utc hours", PAGE_TIME}, {"24-hour clock", "12 am pm time", PAGE_TIME}, {"Set the date and time", "clock calendar change", PAGE_TIME},
    {"Internet time", "sync ntp clock", PAGE_TIME}, {"Background", "wallpaper desktop picture colour theme", PAGE_DESKTOP},
    {"Themes", "look appearance style save open", PAGE_THEMES}, {"Dark colours", "night black mode light theme", PAGE_THEMES},
    {"Accent colour", "color blue green theme highlight", PAGE_THEMES}, {"Window animations", "motion fade slide effects", PAGE_THEMES}, {"Glass", "transparent clear windows taskbar colour aero", PAGE_THEMES},
    {"Text size", "larger bigger letters font read small eyes", PAGE_SEEING}, {"Icon size", "larger bigger desktop icons small", PAGE_SEEING},
    {"Pointer size", "larger bigger mouse cursor arrow", PAGE_SEEING}, {"Magnifier", "zoom larger bigger screen", PAGE_SEEING},
    {"Start the desktop at boot", "startup console autostart", PAGE_DESKTOP}, {"Windows open again after a restart", "session restore reopen startup", PAGE_DESKTOP}, {"Lock screen password", "security lock", PAGE_DESKTOP},
    {"Taskbar that hides", "auto hide panel icons only titles", PAGE_DESKTOP}, {"Taskbar at the top", "move edge side panel place", PAGE_DESKTOP}, {"Lock after a while", "timeout security idle", PAGE_DESKTOP}, {"Your name", "user account start menu", PAGE_DESKTOP}, {"Accounts", "users login password people family guest administrator", PAGE_ACCOUNTS},
    {"Change your password", "account login security", PAGE_ACCOUNTS},
    {"Uninstall a program", "remove delete apps installed package size", PAGE_PROGRAMS}, {"Services", "background start boot daemon server", PAGE_SERVICES},
};
#define SETTING_COUNT (int)(sizeof(SETTINGS) / sizeof(SETTINGS[0]))
#define FOUND_ROWS 12
static int found[FOUND_ROWS], found_count, found_pick;

/* ---------------------------------------------------------------- small helpers */

/* Where clicks go: rectangles drawn this time, each with what it does. */
typedef struct {
    int x, y, w, h, id;
} Hit;
#define MAX_HITS 128
static Hit hits[MAX_HITS];
static int hit_count;
static int page_top; /* where the canvas being drawn on starts in the window */
static int hovered;  /* what the pointer is over */

enum {
    ID_NONE,
    ID_DHCP, ID_FIXED, ID_APPLY, ID_RENEW, ID_TEST,
    ID_AUTOSTART, ID_LOCK_SET, ID_LOCK_REMOVE, ID_NAME_SET,
    ID_DELAY_DOWN, ID_DELAY_UP, ID_RATE_DOWN, ID_RATE_UP, ID_SPEED_DOWN, ID_SPEED_UP, ID_DCLICK_TEST,
    ID_ZONE_DOWN, ID_ZONE_UP, ID_CLOCK24, ID_CLOCK12, ID_TIME_SET, ID_SYNC, ID_SYNC_START, ID_EJECT, ID_INDEX,
    ID_RESTART, ID_SHUT_DOWN, ID_LOCK_NOW, ID_MODE_AUTO, ID_KLOG,
    ID_FIELD = 30,       /* + field number */
    ID_BACKGROUND = 40,  /* + background number */
    ID_AFTER = 60,       /* + choice */
    ID_DCLICK = 70,      /* + choice */
    ID_WHEEL = 80,       /* + choice */
    ID_LAYOUT = 800,     /* + layout, of those in use */
    ID_LAYOUT_ALL = 820, /* + layout, of all */
    ID_LAYOUT_LIST = 900,
    ID_SHORTCUTS = 901,
    ID_BLANK = 95,       /* + choice */
    ID_PAGE = 100,       /* + page */
    ID_DEVICE = 200,     /* + row */
    ID_MODE = 300,       /* + screen mode */
    ID_FOUND = 400,      /* + row of what the search found */
    ID_VOLUME = 500, ID_MUTE, ID_SOUND_TEST, ID_OWN_PICTURE, ID_SOUNDS, ID_LIVING_PLACE, ID_SPACE_MAP, ID_MICROPHONE, ID_LOUD, ID_LOUD_MUTE = ID_LOUD + 4, ID_LOUD_END = ID_LOUD_MUTE + 4,
    ID_THEME = 600,      /* + theme */
    ID_ACCENT = 620,     /* + colour */
    ID_GLASS = 640,      /* + colour */
    ID_DARK = 660,       /* + 0 light, 1 dark */
    ID_GLASS_SAME = 670, ID_CLEAR, ID_THEME_SAVE, ID_THEME_OPEN, ID_MOTION, ID_SESSION, ID_BAR_HIDES, ID_BAR_ICONS, ID_BAR_TOP,
    ID_ACCOUNT = 700,    /* + row */
    ID_ACCOUNT_PASSWORD = 720, ID_ACCOUNT_OPEN, ID_ACCOUNT_PICTURE, ID_ACCOUNT_KIND, ID_ACCOUNT_REMOVE, ID_ACCOUNT_ADD, ID_ACCOUNT_ADMIN, ID_ACCOUNT_GUEST, ID_ACCOUNT_TAKE, ID_ACCOUNT_RESTART, ID_ACCOUNT_LAST,
};

static void hit(int x, int y, int w, int h, int id) {
    if (hit_count < MAX_HITS) hits[hit_count++] = (Hit){x, y + page_top, w, h, id};
}

static int hit_at(int x, int y) {
    for (int i = hit_count - 1; i >= 0; i--)
        if (x >= hits[i].x && y >= hits[i].y && x < hits[i].x + hits[i].w && y < hits[i].y + hits[i].h) return hits[i].id;
    return ID_NONE;
}

static void say(unsigned color, const char *text) {
    snprintf(note, sizeof(note), "%s", text);
    note_color = color;
}

/* A whole file as text (NUL-terminated; empty if it cannot be read). */
static char *slurp(const char *path) {
    size_t len = 0;
    char *text = read_all(path, &len);
    if (!text) {
        text = malloc(1);
        if (text) text[0] = 0;
    }
    return text;
}

/* Run a program and wait. Its exit code; with accounts, `sudo` in front of
   it asks an administrator first. */
static int run_program(char **args) {
    int pid = spawn_args(args, -1, -1, -1);
    return pid < 0 ? -1 : wait(pid);
}

/* Lines of name=value for the kernel. 0, or -1. */
static int settings_write(const char *text) {
    if (file_write("/proc/settings", text, strlen(text)) >= 0) return 0;
    if (!user_id() || !strstr(last_error(), "not allowed")) return -1;
    char copy[400], *args[20] = {"/sudo.exe", "setting"};
    int n = 2;
    snprintf(copy, sizeof(copy), "%s", text);
    for (char *line = copy; line && *line && n < 19;) {
        char *end = strchr(line, '\n');
        if (end) *end++ = 0;
        args[n++] = line;
        line = end;
    }
    if (run_program(args) == 0) return 0;
    file_write("/proc/settings", text, strlen(text)); /* (for last_error) */
    return -1;
}

static int startup_write(const char *text, size_t len) {
    if (!user_id()) return file_write("/startup.rc", text, len) < 0 ? -1 : 0;
    char *args[] = {"/sudo.exe", "cp", (char *)home_path(".startup.rc"), "/startup.rc", NULL};
    if (file_write(args[2], text, len) < 0) return -1;
    int bad = run_program(args);
    file_delete(args[2]);
    return bad ? -1 : 0;
}

/* The value of "name=value" in text, copied out (empty if missing). */
static void value_of(const char *text, const char *name, char *out, int max) {
    size_t n = strlen(name);
    out[0] = 0;
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        if (strncmp(line, name, n) == 0 && line[n] == '=') {
            int len = (int)((end ? end : line + strlen(line)) - (line + n + 1));
            if (len > max - 1) len = max - 1;
            memcpy(out, line + n + 1, (size_t)len);
            out[len] = 0;
            return;
        }
        line = end ? end + 1 : NULL;
    }
}

/* UI_LIT if the pointer is over it. */
static int lit(int id) { return hovered == id ? UI_LIT : 0; }

static int put(canvas *c, int x, int y, const char *text, unsigned color) { return ui_text_fit(c, x, y, W - 16 - x, text, UI_SIZE, 0, color); }

/* Something's name in grey, and what it is. */
static void fact(canvas *c, int y, const char *name, const char *value) {
    put(c, LEFT, y, name, C_DIM);
    put(c, LEFT + 110, y, value, C_TEXT);
}

static void rule(canvas *c, int y) { ui_box(c, LEFT, y, ROOM, 1, 0, UI_RULE, UI_RULE); }

static void heading(canvas *c, int y, const char *text) {
    int w = ui_text(c, LEFT, y, text, 15, 0, UI_BLUE);
    ui_box(c, LEFT + w + 10, y + 10, ROOM - w - 10, 1, 0, UI_RULE, UI_RULE);
}

static void button(canvas *c, int x, int y, int w, const char *label, int id, int enabled) {
    ui_button(c, x, y, w, 26, label, enabled ? lit(id) : UI_OFF);
    if (enabled) hit(x, y, w, 26, id);
}

static void tick(canvas *c, int x, int y, const char *label, int on, int round, int id) {
    hit(x - 2, y - 3, ui_tick(c, x, y, label, on, round, lit(id)) + 6, 24, id);
}

static void bar(canvas *c, int x, int y, int w, u64 used, u64 total, unsigned color) { ui_meter(c, x, y, w, 14, used, total, color); }

static void human_bytes(u64 n, char *out, int max) {
    if (n >= 1024ull * 1024 * 1024) snprintf(out, (size_t)max, "%d.%d GiB", (int)(n >> 30), (int)((n >> 20) % 1024 * 10 / 1024));
    else if (n >= 1024 * 1024) snprintf(out, (size_t)max, "%d.%d MiB", (int)(n >> 20), (int)((n >> 10) % 1024 * 10 / 1024));
    else if (n >= 1024) snprintf(out, (size_t)max, "%d KiB", (int)(n >> 10));
    else snprintf(out, (size_t)max, "%d B", (int)n);
}

/* ---------------------------------------------------------------- text boxes */

typedef struct {
    char text[64];
    int len;
    int secret; /* shown as dots */
} Field;

#define NET_FIELDS 4
static Field net_field[NET_FIELDS];
static const char *NET_LABELS[NET_FIELDS] = {"Address", "Mask", "Gateway", "DNS servers"};
static Field password = {"", 0, 1};
static Field date_box, time_box, try_box, name_box, search_box;
static int focus = -1; /* a field number (ID_FIELD + n), or -1 */
#define FOCUS_SEARCH 4
#define FOCUS_DATE 5
#define FOCUS_TIME 6
#define FOCUS_TRY 7
#define FOCUS_NAME 8
#define FOCUS_PASSWORD 9
#define FOCUS_ACCOUNT 6
static Field account_box; /* the name of a new account */

static Field *focused_field(void) {
    if (focus == FOCUS_PASSWORD) return &password;
    if (focus == FOCUS_NAME) return &name_box;
    if (focus == FOCUS_ACCOUNT) return &account_box;
    if (focus == FOCUS_SEARCH) return &search_box;
    if (focus == FOCUS_DATE) return &date_box;
    if (focus == FOCUS_TIME) return &time_box;
    if (focus == FOCUS_TRY) return &try_box;
    if (focus >= 0 && focus < NET_FIELDS) return &net_field[focus];
    return NULL;
}

static void set_field(Field *f, const char *text) {
    snprintf(f->text, sizeof(f->text), "%s", text);
    f->len = (int)strlen(f->text);
}

static void draw_field(canvas *c, int x, int y, int w, Field *f, int which, int enabled) {
    int on = focus == which && enabled;
    if (!enabled) {
        ui_surface(c, x, y, w, 26, 3, 0xF1F4F8, 0xF1F4F8);
        ui_edge(c, x, y, w, 26, 3, 0xC9D1DC);
        ui_text_fit(c, x + 8, y + 5, w - 14, f->text, UI_SIZE, 0, C_DIM);
        return;
    }
    if (f->secret) {
        char dots[3 * sizeof(f->text) + 1];
        for (int i = 0; i < f->len; i++) memcpy(dots + 3 * i, "\xE2\x80\xA2", 3); /* (a round dot for each) */
        dots[3 * f->len] = 0;
        ui_field(c, x, y, w, 26, dots, on ? 3 * f->len : -1, NULL);
    } else {
        ui_field(c, x, y, w, 26, f->text, on ? f->len : -1, NULL);
    }
    hit(x, y, w, 26, ID_FIELD + which);
}

/* ---------------------------------------------------------------- System */

#define HISTORY 60
static int cpu_history[HISTORY], mem_history[HISTORY]; /* percentages, oldest first */
static proc_info before[128];
static int before_count;
static u64 before_ms;

/* Take a sample of how busy the processors were since the last one. */
static void sample(void) {
    static proc_info now[128];
    int count = 0;
    while (count < 128 && proc_list(count, &now[count]) == 0) count++;
    sys_info info;
    if (sysinfo(&info) != 0) return;
    u64 busy = 0;
    for (int i = 0; i < count; i++) {
        if (memcmp(now[i].name, "idle/", 5) == 0) continue;
        u64 was = 0;
        for (int k = 0; k < before_count; k++)
            if (before[k].tid == now[i].tid) was = before[k].cpu_ms;
        busy += now[i].cpu_ms - was;
    }
    u64 elapsed = info.uptime_ms - before_ms, capacity = elapsed * info.cpus;
    int percent = before_ms && capacity ? (int)(busy * 100 / capacity) : 0;
    if (percent > 100) percent = 100;
    memmove(cpu_history, cpu_history + 1, sizeof(int) * (HISTORY - 1));
    cpu_history[HISTORY - 1] = percent;
    memmove(mem_history, mem_history + 1, sizeof(int) * (HISTORY - 1));
    mem_history[HISTORY - 1] = info.mem_total ? (int)(info.mem_used * 100 / info.mem_total) : 0;
    memcpy(before, now, sizeof(proc_info) * (size_t)count);
    before_count = count;
    before_ms = info.uptime_ms;
}

static void graph(canvas *c, int x, int y, int w, int h, const int *history, unsigned color, const char *title) {
    char value[16];
    snprintf(value, sizeof(value), "%d%%", history[HISTORY - 1]);
    ui_graph(c, x, y, w, h, history, HISTORY, color, title, value);
}

/* The first line of a file that starts with `prefix` (or the first line). */
static void line_of(const char *path, const char *prefix, char *out, int max) {
    char *text = slurp(path);
    out[0] = 0;
    if (!text) return;
    char *line = text;
    if (prefix) {
        char *found = strstr(text, prefix);
        if (found) line = found;
    }
    char *end = strchr(line, '\n');
    if (end) *end = 0;
    snprintf(out, (size_t)max, "%s", line);
    free(text);
}

static void draw_system(canvas *c) {
    sys_info info;
    if (sysinfo(&info) != 0) memset(&info, 0, sizeof(info));
    char line[160], a[32], b[32];
    ui_icon(c, LEFT, 18, 64, ICON_RDX);
    ui_text(c, LEFT + 78, 20, "RDX", 26, 1, UI_BLUE);
    snprintf(line, sizeof(line), "Version %s, a from-scratch x86-64 system with its kernel in Rust", info.version);
    put(c, LEFT + 78, 56, line, C_DIM);

    heading(c, 98, "This computer");
    int y = 126;
    line_of("/proc/cpu", "model:", line, sizeof(line));
    char *model = strncmp(line, "model:", 6) == 0 ? line + 6 : "unknown";
    while (*model == ' ') model++;
    char shown[200];
    snprintf(shown, sizeof(shown), "%s (%d core%s)", model, (int)info.cpus, info.cpus == 1 ? "" : "s");
    fact(c, y, "Processor", shown);
    y += 24;
    human_bytes(info.mem_used, a, sizeof(a));
    human_bytes(info.mem_total, b, sizeof(b));
    snprintf(line, sizeof(line), "%s used of %s", a, b);
    fact(c, y, "Memory", line);
    bar(c, LEFT + 330, y + 1, ROOM - 330, info.mem_used, info.mem_total, C_ACCENT);
    y += 24;
    if (info.disk_capacity) {
        human_bytes(info.disk_used, a, sizeof(a));
        human_bytes(info.disk_capacity, b, sizeof(b));
        snprintf(line, sizeof(line), "%s used of %s", a, b);
        bar(c, LEFT + 330, y + 1, ROOM - 330, info.disk_used, info.disk_capacity, C_GOOD);
    } else {
        snprintf(line, sizeof(line), "none (new files are lost when RDX restarts)");
    }
    fact(c, y, "RDX disk", line);
    y += 24;
    human_bytes(info.file_bytes, a, sizeof(a));
    snprintf(line, sizeof(line), "%d, %s", (int)info.file_count, a);
    fact(c, y, "Files", line);
    y += 24;
    line_of("/proc/display", NULL, line, sizeof(line));
    char *screen = strncmp(line, "screen:", 7) == 0 ? line + 7 : line;
    while (*screen == ' ') screen++;
    fact(c, y, "Screen", screen);
    y += 24;
    u64 up = info.uptime_ms / 1000;
    snprintf(line, sizeof(line), "%d h %02d min %02d s", (int)(up / 3600), (int)(up / 60 % 60), (int)(up % 60));
    fact(c, y, "Running for", line);

    heading(c, 286, "The last minute");
    int w = (ROOM - 20) / 2;
    graph(c, LEFT, 316, w, 150, cpu_history, UI_BLUE, "Processors busy");
    graph(c, LEFT + w + 20, 316, w, 150, mem_history, C_GOOD, "Memory used");
    button(c, LEFT, 486, 120, "Kernel log", ID_KLOG, 1);
    put(c, LEFT + 134, 491, "What RDX itself reported, since it started", C_DIM);
}

/* ---------------------------------------------------------------- Network */

static char netinfo[2048];      /* /proc/netinfo, read every second */
static int net_choice = -1;     /* 0 DHCP, 1 fixed: what the radio buttons show */
static char test_result[4][80]; /* the last Test connection */
static unsigned test_color[4];
static u64 last_sent, last_received, last_bytes_ms; /* for the rates */
static int rate_in, rate_out;   /* bytes a second */

static void read_netinfo(void) {
    char *text = slurp("/proc/netinfo");
    snprintf(netinfo, sizeof(netinfo), "%s", text ? text : "");
    free(text);
    char v[32];
    value_of(netinfo, "sent_bytes", v, sizeof(v));
    u64 sent = (u64)atoi(v);
    value_of(netinfo, "received_bytes", v, sizeof(v));
    u64 received = (u64)atoi(v);
    u64 now = uptime_ms();
    if (last_bytes_ms && now > last_bytes_ms) {
        rate_out = (int)((sent - last_sent) * 1000 / (now - last_bytes_ms));
        rate_in = (int)((received - last_received) * 1000 / (now - last_bytes_ms));
    }
    last_sent = sent;
    last_received = received;
    last_bytes_ms = now;
}

/* Put the addresses in use in the boxes. */
static void fill_net_values(void) {
    char v[64];
    const char *names[NET_FIELDS] = {"address", "mask", "gateway", "dns"};
    for (int i = 0; i < NET_FIELDS; i++) {
        value_of(netinfo, names[i], v, sizeof(v));
        set_field(&net_field[i], v);
    }
}

/* ...and which way they are got. */
static void fill_net_fields(void) {
    char v[64];
    value_of(netinfo, "mode", v, sizeof(v));
    net_choice = strcmp(v, "fixed") == 0;
    fill_net_values();
}

static int is_address(const char *s) {
    int dots = 0, digits = 0, value = 0;
    for (; *s; s++) {
        if (*s == '.') {
            if (!digits) return 0;
            dots++;
            digits = value = 0;
        } else if (*s >= '0' && *s <= '9') {
            value = value * 10 + (*s - '0');
            if (++digits > 3 || value > 255) return 0;
        } else {
            return 0;
        }
    }
    return dots == 3 && digits;
}

static void apply_network(void) {
    char text[512];
    if (net_choice == 0) {
        snprintf(text, sizeof(text), "net.mode=dhcp\n");
    } else {
        for (int i = 0; i < NET_FIELDS; i++) {
            if (i != NET_FIELDS - 1 && (i == 0 || net_field[i].len) && !is_address(net_field[i].text)) {
                char m[96];
                snprintf(m, sizeof(m), "%s: \"%s\" is not an address like 192.168.1.20", NET_LABELS[i], net_field[i].text);
                say(C_BAD, m);
                focus = i;
                return;
            }
        }
        snprintf(text, sizeof(text), "net.mode=fixed\nnet.address=%s\nnet.mask=%s\nnet.gateway=%s\nnet.dns=%s\n", net_field[0].text,
                 net_field[1].len ? net_field[1].text : "255.255.255.0", net_field[2].text, net_field[3].text);
    }
    if (settings_write(text) < 0) {
        char m[120];
        snprintf(m, sizeof(m), "Not changed: %s", last_error());
        say(C_BAD, m);
        return;
    }
    say(C_GOOD, net_choice ? "The fixed address is in use (and kept for the next boot)" : "Using DHCP (kept for the next boot)");
    focus = -1;
    read_netinfo();
    fill_net_fields();
}

static void renew(void) {
    const char *text = "net.renew=1\n";
    if (settings_write(text) < 0) say(C_BAD, "Could not renew the address");
    else say(C_ACCENT, "Asking the DHCP server for an address...");
    read_netinfo();
}

/* Test connection: the gateway answers a ping; a name can be looked up;
   a web server can be reached. Each step is shown as it finishes. */
static void draw(void);

static void test_step(int i, int ok, const char *text) {
    snprintf(test_result[i], sizeof(test_result[i]), "%s: %s", ok ? "OK" : "Failed", text);
    test_color[i] = ok ? C_GOOD : C_BAD;
    draw();
}

static void test_connection(void) {
    memset(test_result, 0, sizeof(test_result));
    snprintf(test_result[0], sizeof(test_result[0]), "testing...");
    test_color[0] = C_DIM;
    draw();
    unsigned char cfg[16];
    if (net_info(cfg) != 0) {
        test_step(0, 0, "no address yet (is a DHCP server there, or the fixed address right?)");
        return;
    }
    char what[80];
    /* 1: the gateway */
    unsigned char *gw = cfg + 8;
    snprintf(what, sizeof(what), "the gateway %d.%d.%d.%d answers a ping", gw[0], gw[1], gw[2], gw[3]);
    int got = 0;
    if (gw[0] || gw[1] || gw[2] || gw[3]) {
        for (int attempt = 0; attempt < 20 && !got; attempt++) {
            int seq = 7000 + attempt;
            ping_send(gw, seq);
            u64 until = uptime_ms() + 150;
            while (uptime_ms() < until && !got) {
                if (ping_reply(seq) >= 0) got = 1;
                else sleep_ms(10);
            }
        }
        test_step(0, got, what);
    } else {
        test_step(0, 0, "there is no gateway: only this network can be reached");
    }
    /* 2: a name */
    unsigned char ip[4];
    int found = net_resolve("example.com", ip) == 0;
    snprintf(what, sizeof(what), found ? "example.com was looked up: %d.%d.%d.%d" : "example.com could not be looked up (DNS)", ip[0], ip[1], ip[2], ip[3]);
    test_step(1, found, what);
    /* 3: a web server */
    if (found) {
        int fd = tcp_connect(ip, 80);
        test_step(2, fd >= 0, fd >= 0 ? "a web server on the internet was reached" : "the web server could not be reached");
        if (fd >= 0) close(fd);
    }
}

static void draw_network(canvas *c) {
    char v[96], line[160];
    value_of(netinfo, "adapter", v, sizeof(v));
    heading(c, 22, "Adapter");
    if (strcmp(v, "none") == 0 || !v[0]) {
        put(c, LEFT, 52, "No network adapter that RDX has a driver for was found.", C_TEXT);
        put(c, LEFT, 72, "(RDX drives Intel e1000 adapters; see the Devices page.)", C_DIM);
        return;
    }
    char mac[32], link[16], driver[16];
    value_of(netinfo, "mac", mac, sizeof(mac));
    value_of(netinfo, "link", link, sizeof(link));
    value_of(netinfo, "driver", driver, sizeof(driver));
    put(c, LEFT, 52, v, C_TEXT);
    snprintf(line, sizeof(line), "Hardware address %s, driver %s, link", mac, driver);
    int lx = LEFT + put(c, LEFT, 72, line, C_DIM) + 8;
    int up = strcmp(link, "up") == 0;
    ui_box(c, lx, 76, 9, 9, 4, up ? C_GOOD : C_BAD, up ? C_GOOD : C_BAD);
    put(c, lx + 14, 72, up ? "up" : "down (no cable?)", up ? C_GOOD : C_BAD);

    heading(c, 104, "Address");
    tick(c, LEFT, 134, "Automatic (DHCP)", net_choice == 0, 1, ID_DHCP);
    tick(c, LEFT + 170, 134, "Fixed address", net_choice == 1, 1, ID_FIXED);
    char state[16];
    value_of(netinfo, "state", state, sizeof(state));
    value_of(netinfo, "address", v, sizeof(v));
    if (strcmp(state, "ready") == 0) snprintf(line, sizeof(line), "In use: %s", v);
    else snprintf(line, sizeof(line), "Waiting for an address...");
    put(c, LEFT + 340, 135, line, strcmp(state, "ready") == 0 ? C_GOOD : C_DIM);
    for (int i = 0; i < NET_FIELDS; i++) {
        int y = 164 + i * 32;
        put(c, LEFT, y + 5, NET_LABELS[i], C_TEXT);
        draw_field(c, LEFT + 110, y, 200, &net_field[i], i, net_choice == 1);
    }
    button(c, LEFT + 340, 164, 150, "Apply", ID_APPLY, 1);
    button(c, LEFT + 340, 196, 150, "Renew address", ID_RENEW, net_choice == 0);
    ui_paragraph(c, LEFT + 340, 234, ROOM - 340, net_choice ? "The gateway and the DNS server may be left empty." : "The DHCP server fills these in.", UI_SIZE, C_DIM);

    heading(c, 300, "Traffic");
    char sp[24], rp[24], sb[24], rb[24], ri[24], ro[24];
    value_of(netinfo, "sent_packets", sp, sizeof(sp));
    value_of(netinfo, "received_packets", rp, sizeof(rp));
    value_of(netinfo, "sent_bytes", v, sizeof(v));
    human_bytes((u64)atoi(v), sb, sizeof(sb));
    value_of(netinfo, "received_bytes", v, sizeof(v));
    human_bytes((u64)atoi(v), rb, sizeof(rb));
    human_bytes((u64)rate_out, ro, sizeof(ro));
    human_bytes((u64)rate_in, ri, sizeof(ri));
    snprintf(line, sizeof(line), "%s packets, %s (now %s/s)", sp, sb, ro);
    fact(c, 330, "Sent", line);
    snprintf(line, sizeof(line), "%s packets, %s (now %s/s)", rp, rb, ri);
    fact(c, 350, "Received", line);
    int neighbours = 0;
    for (const char *p = strstr(netinfo, "arp="); p; p = strstr(p + 4, "arp=")) neighbours++;
    value_of(netinfo, "sockets", v, sizeof(v));
    snprintf(line, sizeof(line), "%s open, %d machines known nearby", v, neighbours);
    fact(c, 370, "Connections", line);

    heading(c, 404, "Test connection");
    button(c, LEFT, 434, 120, "Test", ID_TEST, 1);
    for (int i = 0; i < 3; i++)
        if (test_result[i][0]) put(c, LEFT + 136, 438 + i * 20, test_result[i], test_color[i]);
}

/* ---------------------------------------------------------------- Devices */

#define MAX_DEVICES 64
typedef struct {
    char slot[12], ids[12], cls[8], driver[24], maker[24], name[48], kind[32];
} Device;
static Device devices[MAX_DEVICES];
static int device_count, device_pick = -1, device_scroll;
#define DEVICE_ROW 24
#define DEVICE_TOP 74
#define DEVICE_ROWS 14

static void read_devices(void) {
    char *text = slurp("/proc/pci");
    device_count = 0;
    for (char *line = text; line && *line && device_count < MAX_DEVICES;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        char *field[7] = {0};
        int n = 0;
        for (char *p = line; n < 7;) {
            field[n++] = p;
            char *tab = strchr(p, '\t');
            if (!tab) break;
            *tab = 0;
            p = tab + 1;
        }
        if (n == 7) {
            Device *d = &devices[device_count++];
            snprintf(d->slot, sizeof(d->slot), "%s", field[0]);
            snprintf(d->ids, sizeof(d->ids), "%s", field[1]);
            snprintf(d->cls, sizeof(d->cls), "%s", field[2]);
            snprintf(d->driver, sizeof(d->driver), "%s", field[3]);
            snprintf(d->maker, sizeof(d->maker), "%s", field[4]);
            snprintf(d->name, sizeof(d->name), "%s", field[5]);
            snprintf(d->kind, sizeof(d->kind), "%s", field[6]);
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
}

static void draw_devices(canvas *c) {
    char line[160];
    int driven = 0;
    for (int i = 0; i < device_count; i++) driven += strcmp(devices[i].driver, "none") != 0;
    snprintf(line, sizeof(line), "PCI devices: %d, of which RDX uses %d", device_count, driven);
    heading(c, 22, line);
    put(c, LEFT, 52, "Kind", C_DIM);
    put(c, LEFT + 200, 52, "Device", C_DIM);
    put(c, LEFT + 464, 52, "Driver", C_DIM);
    for (int r = 0; r < DEVICE_ROWS && device_scroll + r < device_count; r++) {
        int i = device_scroll + r, y = DEVICE_TOP + r * DEVICE_ROW;
        const Device *d = &devices[i];
        if (i == device_pick || lit(ID_DEVICE + i)) ui_pick(c, LEFT - 6, y - 4, ROOM + 6, DEVICE_ROW, i == device_pick);
        ui_text_fit(c, LEFT, y, 190, d->kind, UI_SIZE, 0, C_TEXT);
        char name[80];
        snprintf(name, sizeof(name), "%s %s", d->maker, d->name);
        ui_text_fit(c, LEFT + 200, y, 260, name, UI_SIZE, 0, C_TEXT);
        int none = strcmp(d->driver, "none") == 0;
        put(c, LEFT + 464, y, none ? "no driver" : d->driver, none ? C_DIM : C_GOOD);
        hit(LEFT - 6, y - 4, ROOM + 6, DEVICE_ROW, ID_DEVICE + i);
    }
    ui_scrollbar(c, LEFT + ROOM + 4, DEVICE_TOP - 4, 12, DEVICE_ROWS * DEVICE_ROW, device_scroll, DEVICE_ROWS, device_count);
    int y = 448;
    rule(c, y - 10);
    if (device_pick < 0) {
        put(c, LEFT, y, "Click a device to see more about it.", C_DIM);
        return;
    }
    const Device *d = &devices[device_pick];
    snprintf(line, sizeof(line), "%s %s", d->maker, d->name[0] ? d->name : "(a device RDX has no name for)");
    put(c, LEFT, y, line, C_TEXT);
    snprintf(line, sizeof(line), "Slot %s, vendor:device %s, class %s", d->slot, d->ids, d->cls);
    put(c, LEFT, y + 20, line, C_DIM);
    if (strcmp(d->driver, "none") == 0) snprintf(line, sizeof(line), "RDX has no driver for this %s.", d->kind);
    else if (strcmp(d->driver, "framebuffer") == 0) snprintf(line, sizeof(line), "RDX draws on the screen the firmware set up (no driver of its own).");
    else snprintf(line, sizeof(line), "Run by RDX's %s driver.", d->driver);
    put(c, LEFT, y + 40, line, strcmp(d->driver, "none") == 0 ? C_DIM : C_GOOD);
}

/* ---------------------------------------------------------------- USB and Storage */

/* Split a line at tabs, in place. Returns how many fields. */
static int split_tabs(char *line, char **field, int max) {
    int n = 0;
    for (char *p = line; n < max;) {
        field[n++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = 0;
        p = tab + 1;
    }
    return n;
}

/* Is the RDX disk on a USB drive, and in use? (from /proc/disks) */
static int usb_disk_in_use(const char *disks) {
    for (const char *p = disks; (p = strstr(p, "USB\t")) != NULL; p++) {
        const char *end = strchr(p, '\n');
        const char *use = strstr(p, "\tin use\t");
        if (use && (!end || use < end)) return 1;
    }
    return 0;
}

static void eject(void) {
    const char *text = "disk.eject=1\n";
    if (settings_write(text) < 0) {
        char m[120];
        snprintf(m, sizeof(m), "Not ejected: %s", last_error());
        say(C_BAD, m);
    } else {
        say(C_GOOD, "Ejected: your files are saved on it, and it is safe to unplug");
    }
}

static unsigned kind_color(const char *kind) {
    if (strcmp(kind, "keyboard") == 0) return 0x3D7EDB;
    if (strcmp(kind, "mouse") == 0 || strcmp(kind, "tablet") == 0) return 0x8E5BD6;
    if (strcmp(kind, "drive") == 0) return 0xD9822B;
    if (strcmp(kind, "error") == 0) return C_BAD;
    return C_DIM;
}

static void draw_usb(canvas *c) {
    char *text = slurp("/proc/usbdevices");
    char *disks = slurp("/proc/disks");
    int count = 0;
    for (char *p = text; *p; p++) count += *p == '\n';
    char line[160];
    snprintf(line, sizeof(line), "USB devices plugged in: %d", count);
    heading(c, 22, line);
    int y = 58, in_use = usb_disk_in_use(disks), ejected = strstr(disks, "\tejected\t") != NULL;
    for (char *row = text; *row && y < H - 120;) {
        char *end = strchr(row, '\n');
        if (end) *end = 0;
        char *f[8];
        if (split_tabs(row, f, 8) == 8) {
            /* f: controller, port, speed, ids, maker, product, kind, state */
            ui_box(c, LEFT, y, 5, 54, 2, kind_color(f[6]), kind_color(f[6]));
            char name[96];
            if (strcmp(f[5], "-") == 0) snprintf(name, sizeof(name), "A USB device RDX has no name for");
            else if (strcmp(f[4], "-") == 0 || strncmp(f[5], f[4], strlen(f[4])) == 0) snprintf(name, sizeof(name), "%s", f[5]);
            else snprintf(name, sizeof(name), "%s %s", f[4], f[5]);
            ui_text_fit(c, LEFT + 16, y + 2, ROOM - 110, name, UI_SIZE, 0, C_TEXT);
            char kind[24];
            snprintf(kind, sizeof(kind), "%s", f[6]);
            kind[0] = (char)(kind[0] - 32 * (kind[0] >= 'a' && kind[0] <= 'z'));
            put(c, LEFT + ROOM - ui_text_width(kind, UI_SIZE, 0), y + 2, kind, kind_color(f[6]));
            snprintf(line, sizeof(line), "%s", f[7]);
            put(c, LEFT + 16, y + 20, line, strcmp(f[6], "error") == 0 ? C_BAD : C_GOOD);
            snprintf(line, sizeof(line), "Port %s, %s, %s, controller %s", f[1], f[2], f[3], f[0]);
            put(c, LEFT + 16, y + 38, line, C_DIM);
            if (strcmp(f[6], "drive") == 0 && in_use && strstr(f[7], "in use")) {
                button(c, LEFT + ROOM - 90, y + 26, 90, "Eject", ID_EJECT, 1);
            } else if (strcmp(f[6], "drive") == 0 && ejected) {
                put(c, LEFT + ROOM - ui_text_width("safe to unplug", UI_SIZE, 0), y + 30, "safe to unplug", C_GOOD);
            }
            y += 66;
        }
        if (!end) break;
        row = end + 1;
    }
    if (count == 0) put(c, LEFT, y, "Nothing is plugged in (or the USB driver is still starting).", C_DIM);
    rule(c, H - 112);
    ui_paragraph(c, LEFT, H - 100, ROOM, "RDX drives USB keyboards, mice, QEMU's tablet and drives (flash drives, external disks). Hubs are not supported yet: plug devices straight into the computer. The list follows plugging and unplugging.", UI_SIZE, C_DIM);
    free(text);
    free(disks);
}

/* Is searching inside files off (see indexer.c)? */
static int index_off(void) {
    char text[8];
    return gui_setting("index", text, sizeof(text)) == 0 && !strcmp(text, "off");
}

static void index_switch(void) {
    int on = index_off();
    if (gui_setting_set("index", on ? NULL : "off") < 0) {
        say(C_BAD, "Could not save that");
        return;
    }
    if (on) {
        int nothing = open("/dev/null", OPEN_CHANGE);
        spawn("indexer", nothing, nothing);
        close(nothing);
        return;
    }
    int fd = find_connect();
    if (fd < 0) return;
    fd_write(fd, "stop\n", 5);
    close(fd);
    say(C_GOOD, "The index is deleted");
}

static void draw_storage(canvas *c) {
    char *text = slurp("/proc/disks");
    sys_info info;
    if (sysinfo(&info) != 0) memset(&info, 0, sizeof(info));
    int count = 0;
    for (char *p = text; *p; p++) count += *p == '\n';
    char line[200];
    snprintf(line, sizeof(line), "Disks: %d", count);
    heading(c, 22, line);
    int y = 58;
    for (char *row = text; *row && y < H - 260;) {
        char *end = strchr(row, '\n');
        if (end) *end = 0;
        char *f[6];
        if (split_tabs(row, f, 6) == 6) {
            /* f: kind, place, model, bytes, state, layout */
            int in_use = strcmp(f[4], "in use") == 0;
            int rdx = in_use || strcmp(f[4], "RDX disk, not in use") == 0 || strcmp(f[4], "ejected") == 0;
            unsigned edge = in_use ? C_GOOD : rdx ? C_ACCENT : ui_theme(0xB9C5D4);
            ui_box(c, LEFT, y, 5, in_use ? 80 : 58, 2, edge, edge);
            char size[24];
            u64 bytes = 0;
            for (const char *d = f[3]; *d >= '0' && *d <= '9'; d++) bytes = bytes * 10 + (u64)(*d - '0');
            human_bytes(bytes, size, sizeof(size));
            snprintf(line, sizeof(line), "%s  (%s, %s)", f[2], f[1], size);
            put(c, LEFT + 16, y + 2, line, C_TEXT);
            snprintf(line, sizeof(line), "%s", f[5]);
            put(c, LEFT + 16, y + 20, line, C_DIM);
            const char *what = in_use ? "RDX's disk: your files are saved here"
                               : strcmp(f[4], "ejected") == 0 ? "RDX's disk, ejected: safe to unplug"
                               : rdx ? "An RDX disk, not in use (another one is)"
                                     : "Not an RDX disk: RDX only reads it, to show what is on it";
            put(c, LEFT + 16, y + 38, what, in_use ? C_GOOD : rdx ? C_ACCENT : C_DIM);
            if (in_use) {
                bar(c, LEFT + 16, y + 60, 220, info.disk_used, info.disk_capacity, C_ACCENT);
                char used[24], total[24];
                human_bytes(info.disk_used, used, sizeof(used));
                human_bytes(info.disk_capacity, total, sizeof(total));
                snprintf(line, sizeof(line), "%s of %s used", used, total);
                put(c, LEFT + 250, y + 56, line, C_TEXT);
                if (strcmp(f[0], "USB") == 0) button(c, LEFT + ROOM - 90, y + 50, 90, "Eject", ID_EJECT, 1);
            }
            y += in_use ? 98 : 74;
        }
        if (!end) break;
        row = end + 1;
    }
    if (count == 0) put(c, LEFT, y, "No disks were found.", C_DIM);
    static int known = -1, left;
    static u64 asked;
    if (!index_off() && uptime_ms() - asked > 1500) { /* (how far it is) */
        find_hit none;
        asked = uptime_ms();
        if (find_files("a", "/nowhere", &none, 1, 150, &known, &left) < 0) known = -1;
    }
    if (index_off()) snprintf(line, sizeof(line), "Searching finds files by their names only");
    else if (known < 0) snprintf(line, sizeof(line), "Searching finds files by what is in them, too");
    else if (left) snprintf(line, sizeof(line), "Searching looks inside files: %d are known, %d still to be read", known, left);
    else snprintf(line, sizeof(line), "Searching looks inside files: all %d are known", known);
    put(c, LEFT, H - 168, line, C_TEXT);
    button(c, LEFT + ROOM - 190, 14, 190, "What takes the space...", ID_SPACE_MAP, 1);
    button(c, LEFT + ROOM - 90, H - 174, 90, index_off() ? "Turn on" : "Turn off", ID_INDEX, 1);
    rule(c, H - 136);
    ui_paragraph(c, LEFT, H - 124, ROOM, "RDX only ever writes to a disk that starts with its own signature (RDXDISK); every other disk, like one with Windows or Linux on it, is left as it is. build.cmd makes the disk, \"run.cmd bigger\" makes it bigger. After a power cut it is checked by itself; \"fsck\" in a terminal does so at any time.", UI_SIZE, C_DIM);
    free(text);
}

/* ---------------------------------------------------------------- Display and Power */

#define MAX_MODES 32
static char modes[MAX_MODES][16];  /* "1280x800", smallest first */
static int mode_count, mode_current = -1;
static char mode_setting[24];      /* display.mode: "auto" or "WxH" */
static char mode_wanted[64];       /* the line about what the disk asked for, if any */

static void load_display(void) {
    char *text = slurp("/proc/displaymodes");
    mode_count = 0;
    mode_current = -1;
    mode_wanted[0] = 0;
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (strncmp(line, "wanted ", 7) == 0) {
            snprintf(mode_wanted, sizeof(mode_wanted), "%s", line + 7);
        } else if (*line && mode_count < MAX_MODES) {
            char *tab = strchr(line, '\t');
            if (tab) {
                *tab = 0;
                mode_current = mode_count;
            }
            snprintf(modes[mode_count++], sizeof(modes[0]), "%s", line);
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    char *settings = slurp("/proc/settings");
    value_of(settings, "display.mode", mode_setting, sizeof(mode_setting));
    free(settings);
    if (!mode_setting[0]) snprintf(mode_setting, sizeof(mode_setting), "auto");
}

static void choose_mode(const char *value) {
    char text[48];
    snprintf(text, sizeof(text), "display.mode=%s\n", value);
    if (settings_write(text) < 0) {
        char m[120];
        snprintf(m, sizeof(m), "Not changed: %s", last_error());
        say(C_BAD, m);
        return;
    }
    snprintf(mode_setting, sizeof(mode_setting), "%s", value);
    say(C_ACCENT, "Kept on the RDX disk: it takes effect at the next start");
}

static void draw_display(canvas *c) {
    char line[120];
    heading(c, 22, "Screen");
    snprintf(line, sizeof(line), "Now: %s", mode_current >= 0 ? modes[mode_current] : "no graphics mode");
    put(c, LEFT, 52, line, C_TEXT);
    if (mode_wanted[0]) {
        char wh[24];
        snprintf(wh, sizeof(wh), "%s", mode_wanted);
        char *space = strchr(wh, ' ');
        if (space) *space = 0;
        int missing = strstr(mode_wanted, "missing") != NULL;
        snprintf(line, sizeof(line), missing ? "The RDX disk asked for %s, which the firmware does not offer" : "(%s, as chosen here)", wh);
        put(c, LEFT + 180, 52, line, missing ? C_BAD : C_DIM);
    }

    heading(c, 84, "Mode from the next start");
    int auto_on = strcmp(mode_setting, "auto") == 0;
    ui_button(c, LEFT, 114, 270, 26, "The firmware's choice", (auto_on ? UI_ON : 0) | lit(ID_MODE_AUTO));
    hit(LEFT, 114, 270, 26, ID_MODE_AUTO);
    for (int i = 0; i < mode_count; i++) {
        int x = LEFT + (i % 4) * 142, y = 150 + (i / 4) * 32;
        int on = strcmp(modes[i], mode_setting) == 0;
        char label[32];
        snprintf(label, sizeof(label), i == mode_current ? "%s (now)" : "%s", modes[i]);
        ui_button(c, x, y, 134, 26, label, (on ? UI_ON : 0) | lit(ID_MODE + i));
        hit(x, y, 134, 26, ID_MODE + i);
    }
    if (mode_count == 0) put(c, LEFT, 152, "The firmware offered no modes RDX can use.", C_DIM);
    int y = 150 + ((mode_count + 3) / 4) * 32 + 14;
    button(c, LEFT, y, 140, "Restart now", ID_RESTART, 1);
    rule(c, H - 104);
    ui_paragraph(c, LEFT, H - 92, ROOM, "These are the modes the computer's firmware offers. RDX picks one before it starts, so a change needs a restart. The choice is kept in the RDX disk's first sector; nothing is written to the firmware.", UI_SIZE, C_DIM);
}

static int blank_after;
static const int BLANK[] = {0, 5, 10, 30};
static const char *BLANK_NAMES[] = {"Never", "5 min", "10 min", "30 min"};

static void load_power(void) {
    char v[16];
    blank_after = gui_setting("blank_after", v, sizeof(v)) == 0 ? atoi(v) : 0;
}

static void draw_power(canvas *c) {
    heading(c, 22, "Power");
    button(c, LEFT, 54, 120, "Shut down", ID_SHUT_DOWN, 1);
    button(c, LEFT + 132, 54, 120, "Restart", ID_RESTART, 1);
    button(c, LEFT + 264, 54, 120, "Lock", ID_LOCK_NOW, 1);
    ui_paragraph(c, LEFT, 92, ROOM, "A window with work that is not saved stops this and comes to the front, so nothing is lost.", UI_SIZE, C_DIM);

    heading(c, 144, "When the computer is not used");
    put(c, LEFT, 179, "Screen black after", C_TEXT);
    int chosen = 0;
    for (int i = 0; i < 4; i++)
        if (BLANK[i] == blank_after) chosen = i;
    for (int i = 0; i < 4; i++) {
        int x = LEFT + 150 + i * 92;
        ui_button(c, x, 174, 86, 26, BLANK_NAMES[i], (i == chosen ? UI_ON : 0) | lit(ID_BLANK + i));
        hit(x, 174, 86, 26, ID_BLANK + i);
    }
    ui_paragraph(c, LEFT, 212, ROOM, "A key or the mouse brings it back. Locking after a while is on the Desktop page.", UI_SIZE, C_DIM);

    heading(c, 266, "Battery");
    ui_paragraph(c, LEFT, 296, ROOM, "RDX cannot read a laptop's battery yet: that needs ACPI's own language (AML), which RDX does not run. When nothing is running, the processors halt until the next interrupt.", UI_SIZE, C_DIM);
}

/* ---------------------------------------------------------------- kernel settings */

static int kernel_setting(const char *name, int otherwise) {
    char *text = slurp("/proc/settings");
    char v[24];
    value_of(text ? text : "", name, v, sizeof(v));
    free(text);
    return v[0] ? atoi(v) : otherwise;
}

static int set_kernel(const char *name, long long value) {
    char text[64];
    snprintf(text, sizeof(text), "%s=%lld\n", name, value);
    if (settings_write(text) < 0) {
        char m[120];
        snprintf(m, sizeof(m), "Not changed: %s", last_error());
        say(C_BAD, m);
        return -1;
    }
    return 0;
}

static void set_desktop(const char *name, int value) {
    char text[16];
    snprintf(text, sizeof(text), "%d", value);
    if (gui_setting_set(name, text) < 0) say(C_BAD, "Could not save that");
    else gui_settings_changed();
}

/* [-] value [+] */
static void stepper(canvas *c, int x, int y, const char *value, int down, int up) {
    button(c, x, y, 30, "-", down, 1);
    ui_surface(c, x + 34, y, 130, 26, 3, 0xFFFFFF, 0xFFFFFF);
    ui_edge(c, x + 34, y, 130, 26, 3, 0x9FB2C8);
    int tw = ui_text_width(value, UI_SIZE, 0);
    put(c, x + 34 + (130 - tw) / 2, y + 5, value, C_TEXT);
    button(c, x + 168, y, 30, "+", up, 1);
}

/* Buttons for a few choices, the chosen one lit. */
static void choices(canvas *c, int x, int y, const char **names, int count, int chosen, int id) {
    for (int i = 0; i < count; i++) {
        ui_button(c, x + i * 92, y, 86, 26, names[i], (i == chosen ? UI_ON : 0) | lit(id + i));
        hit(x + i * 92, y, 86, 26, id + i);
    }
}

/* ---------------------------------------------------------------- Mouse and keyboard */

static int repeat_delay = 400, repeat_rate = 25, pointer_speed = 100;
static int dclick_ms = 450, wheel_speed = 1;
static u64 test_click_ms;   /* the double-click box: when it was last clicked */
static int test_click_seen; /* ...and whether a double click was seen */
static const int DCLICK_MS[] = {700, 450, 300};
static const char *DCLICK_NAMES[] = {"Slow", "Medium", "Fast"};
static const char *WHEEL_NAMES[] = {"Normal", "Faster", "Fastest"};
static key_layout all_layouts[LAYOUTS_MAX], used_layouts[LAYOUTS_USED];
static int all_count, used_count, layout_now;
static int layout_list; /* showing all layouts, to choose from */

static void load_input(void) {
    char *settings = slurp("/proc/settings");
    char v[16];
    free(settings);
    if (!all_count) all_count = key_layouts(all_layouts, LAYOUTS_MAX);
    used_count = key_layouts_used(used_layouts, &layout_now);
    repeat_delay = kernel_setting("input.repeat_delay", 400);
    repeat_rate = kernel_setting("input.repeat_rate", 25);
    pointer_speed = kernel_setting("input.pointer_speed", 100);
    dclick_ms = gui_setting("double_click_ms", v, sizeof(v)) == 0 ? atoi(v) : 450;
    wheel_speed = gui_setting("wheel_speed", v, sizeof(v)) == 0 ? atoi(v) : 1;
}

static int layout_used(const key_layout *l) {
    for (int i = 0; i < used_count; i++)
        if (!strcmp(used_layouts[i].name, l->name)) return i;
    return -1;
}

static void draw_layouts(canvas *c) {
    heading(c, 22, "Keyboard layouts");
    ui_paragraph(c, LEFT, 52, ROOM - 110, "Tick those you type with. Super+Space goes from one to the next.", UI_SIZE, C_DIM);
    button(c, LEFT + ROOM - 90, 48, 90, "Done", ID_LAYOUT_LIST, 1);
    int rows = (all_count + 2) / 3;
    for (int i = 0; i < all_count; i++) {
        int x = LEFT + i / rows * (ROOM / 3), y = 92 + i % rows * 25;
        char label[60];
        snprintf(label, sizeof(label), "%.*s", ui_text_break(all_layouts[i].title, ROOM / 3 - 34, UI_SIZE, 0), all_layouts[i].title);
        tick(c, x, y, label, layout_used(&all_layouts[i]) >= 0, 0, ID_LAYOUT_ALL + i);
    }
}

/* Take a layout into the list, or out of it. */
static void layout_toggle(const key_layout *l) {
    char text[200] = "input.layouts=";
    int out = layout_used(l), n = 0;
    if (out >= 0 && used_count == 1) return say(C_DIM, "One layout has to stay.");
    if (out < 0 && used_count == LAYOUTS_USED) return say(C_BAD, "Eight layouts are the most.");
    for (int i = 0; i < used_count; i++)
        if (i != out) snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%s", n++ ? "," : "", used_layouts[i].name);
    if (out < 0) snprintf(text + strlen(text), sizeof(text) - strlen(text), ",%s", l->name);
    strcat(text, "\n");
    if (settings_write(text) < 0) say(C_BAD, "Could not change the layouts");
    used_count = key_layouts_used(used_layouts, &layout_now);
}

static void draw_input(canvas *c) {
    char v[48];
    if (layout_list) return draw_layouts(c);
    heading(c, 22, "Keyboard");
    put(c, LEFT, 61, "Layout", C_TEXT);
    int lx = LEFT + 100, room = ROOM - 100 - 130;
    for (int i = 0; i < used_count; i++) { /* (by its short name where the long ones do not fit) */
        const char *name = used_count > 3 ? used_layouts[i].brief : used_layouts[i].title;
        int w = used_count > 3 ? room / used_count - 6 : ui_text_width(name, UI_SIZE, 0) + 24;
        if (w > room / used_count - 6) w = room / used_count - 6;
        snprintf(v, sizeof(v), "%.*s", ui_text_break(name, w - 8, UI_SIZE, 0), name);
        ui_button(c, lx, 56, w, 26, v, (i == layout_now ? UI_ON : 0) | lit(ID_LAYOUT + i));
        hit(lx, 56, w, 26, ID_LAYOUT + i);
        lx += w + 6;
    }
    button(c, LEFT + ROOM - 120, 56, 120, "More layouts...", ID_LAYOUT_LIST, 1);
    put(c, LEFT, 97, "Repeat delay", C_TEXT);
    snprintf(v, sizeof(v), "%d ms", repeat_delay);
    stepper(c, LEFT + 150, 92, v, ID_DELAY_DOWN, ID_DELAY_UP);
    put(c, LEFT + 370, 97, "then a held key repeats", C_DIM);
    put(c, LEFT, 133, "Repeat rate", C_TEXT);
    snprintf(v, sizeof(v), "%d a second", repeat_rate);
    stepper(c, LEFT + 150, 128, v, ID_RATE_DOWN, ID_RATE_UP);
    put(c, LEFT, 169, "Try it here", C_TEXT);
    draw_field(c, LEFT + 150, 164, 380, &try_box, FOCUS_TRY, 1);
    put(c, LEFT + 150, 196, "Click the box, then type or hold a key down", C_DIM);

    heading(c, 228, "Mouse");
    put(c, LEFT, 267, "Pointer speed", C_TEXT);
    snprintf(v, sizeof(v), "%d %%", pointer_speed);
    stepper(c, LEFT + 150, 262, v, ID_SPEED_DOWN, ID_SPEED_UP);
    ui_paragraph(c, LEFT + 370, 259, ROOM - 370, "for a mouse (a tablet says where it goes)", UI_SIZE, C_DIM);
    put(c, LEFT, 309, "Double-click", C_TEXT);
    int chosen = dclick_ms >= 600 ? 0 : dclick_ms >= 400 ? 1 : 2;
    choices(c, LEFT + 150, 304, DCLICK_NAMES, 3, chosen, ID_DCLICK);
    int bx = LEFT + 440, by = 298;
    ui_button(c, bx, by, 120, 38, test_click_seen ? "Seen! Try again" : "Double-click me", (test_click_seen ? UI_ON : 0) | lit(ID_DCLICK_TEST));
    hit(bx, by, 120, 38, ID_DCLICK_TEST);
    put(c, LEFT, 355, "Wheel", C_TEXT);
    choices(c, LEFT + 150, 350, WHEEL_NAMES, 3, wheel_speed - 1, ID_WHEEL);
    ui_paragraph(c, LEFT, 400, ROOM, "Changes take effect at once and are kept for the next boot. With several keyboard layouts, Super+Space goes to the next.", UI_SIZE, C_DIM);
    button(c, LEFT, 446, 180, "Keyboard shortcuts...", ID_SHORTCUTS, 1);
}

static void input_click(int id) {
    switch (id) {
    case ID_DELAY_DOWN:
    case ID_DELAY_UP: {
        int d = repeat_delay + (id == ID_DELAY_UP ? 50 : -50);
        if (d >= 200 && d <= 1000 && set_kernel("input.repeat_delay", d) == 0) repeat_delay = d;
        break;
    }
    case ID_RATE_DOWN:
    case ID_RATE_UP: {
        int r = repeat_rate + (id == ID_RATE_UP ? 1 : -1);
        if (r >= 2 && r <= 30 && set_kernel("input.repeat_rate", r) == 0) repeat_rate = r;
        break;
    }
    case ID_SPEED_DOWN:
    case ID_SPEED_UP: {
        int sp = pointer_speed + (id == ID_SPEED_UP ? 25 : -25);
        if (sp >= 25 && sp <= 400 && set_kernel("input.pointer_speed", sp) == 0) pointer_speed = sp;
        break;
    }
    case ID_DCLICK_TEST: {
        u64 now = uptime_ms();
        if (test_click_ms && now - test_click_ms <= (u64)dclick_ms) {
            test_click_seen = !test_click_seen;
            test_click_ms = 0;
        } else {
            test_click_ms = now;
        }
        break;
    }
    default:
        if (id >= ID_DCLICK && id < ID_DCLICK + 3) {
            dclick_ms = DCLICK_MS[id - ID_DCLICK];
            set_desktop("double_click_ms", dclick_ms);
        } else if (id >= ID_LAYOUT && id < ID_LAYOUT + used_count) {
            if (key_layout_use(used_layouts[id - ID_LAYOUT].name) < 0) say(C_BAD, "Could not change the layout");
            else layout_now = id - ID_LAYOUT;
        } else if (id >= ID_LAYOUT_ALL && id < ID_LAYOUT_ALL + all_count) {
            layout_toggle(&all_layouts[id - ID_LAYOUT_ALL]);
        } else if (id == ID_SHORTCUTS) {
            gui_launch("keys");
        } else if (id == ID_LAYOUT_LIST) {
            layout_list = !layout_list;
        } else if (id >= ID_WHEEL && id < ID_WHEEL + 3) {
            wheel_speed = id - ID_WHEEL + 1;
            set_desktop("wheel_speed", wheel_speed);
        }
    }
}

/* ---------------------------------------------------------------- Sound */

static int volume = 70, muted, volume_dragging;
static char sound_card[80]; /* empty: there is none */
static int microphone; /* 0: none, 1: programs may hear it, 2: they may not */
/* The programs that play something now, and those that are not at 100 %. */
#define SOUND_ROWS 4
static struct { char name[42]; int volume, muted, playing; } loud[SOUND_ROWS];
static int loud_count, loud_dragging = -1;

static void add_loud(const char *name, int to, int mute, int playing) {
    for (int i = 0; i < loud_count; i++) if (!strcmp(loud[i].name, name)) return;
    if (loud_count == SOUND_ROWS || strlen(name) >= sizeof(loud[0].name)) return;
    strcpy(loud[loud_count].name, name);
    loud[loud_count].volume = to, loud[loud_count].muted = mute, loud[loud_count++].playing = playing;
}

static void load_sound(void) { /* (each line: name, tab, value) */
    char *text = slurp("/proc/sound");
    sound_card[0] = 0;
    if (loud_dragging < 0) loud_count = 0;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n'), *f[5];
        if (end) *end = 0;
        int parts = split_tabs(line, f, 5);
        if (parts >= 2) {
            if (!strcmp(f[0], "card") && strncmp(f[1], "none", 4) && strcmp(f[1], "starting")) snprintf(sound_card, sizeof(sound_card), "%s", f[1]);
            if (!strcmp(f[0], "volume") && !volume_dragging) volume = atoi(f[1]);
            if (!strcmp(f[0], "muted")) muted = atoi(f[1]);
            if (!strcmp(f[0], "microphone")) microphone = !strcmp(f[1], "on") ? 1 : !strcmp(f[1], "off") ? 2 : 0;
            if (parts == 5 && !strcmp(f[0], "program") && loud_dragging < 0) add_loud(f[1], atoi(f[2]), atoi(f[3]), 1);
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    text = slurp("/proc/settings");
    char *kept = text ? strstr(text, "sound.programs=") : NULL;
    for (char *p = kept ? kept + 15 : NULL; p && *p && *p != '\n' && loud_dragging < 0;) {
        char *end = p, *colon = NULL;
        while (*end && *end != ',' && *end != '\n') if (*end++ == ':') colon = end - 1;
        int more = *end == ',', mute = end > p && end[-1] == 'm';
        *end = 0;
        if (colon) *colon = 0, add_loud(p, atoi(colon + 1), mute, 0);
        p = more ? end + 1 : NULL;
    }
    free(text);
}

static void set_loud(int i, int to, int mute) {
    char text[80];
    to = to < 0 ? 0 : to > 100 ? 100 : to;
    snprintf(text, sizeof(text), "sound.program=%s:%d%s\n", loud[i].name, to, mute ? "m" : "");
    if (file_write("/proc/settings", text, strlen(text)) == 0) loud[i].volume = to, loud[i].muted = mute;
}

static void set_sound(int to, int mute) {
    to = to < 0 ? 0 : to > 100 ? 100 : to;
    if (set_kernel("sound.volume", to) == 0) volume = to;
    if (mute != muted && set_kernel("sound.muted", mute) == 0) muted = mute;
}

#define SLIDER_X (LEFT + 100)
#define SLIDER_W 340
static void volume_to(int x) {
    int to = (x - SLIDER_X - 6) * 100 / (SLIDER_W - 12);
    if (loud_dragging >= 0) set_loud(loud_dragging, to, 0);
    else set_sound(to, 0);
}

/* Two soft notes, the first on the left and the second on the right. */
static void test_sound(void) {
    enum { RATE = 48000, NOTE = RATE / 2 };
    static short part[2 * 480];
    static const float TURN[2] = {1.9966836f, 1.9947365f}; /* 2 cos(2 pi f / RATE), for 440 and 554 Hz */
    static const float FIRST[2] = {0.0575640f, 0.0725025f}; /* sin(2 pi f / RATE) */
    int id = sound_open(RATE);
    if (id < 0) {
        say(C_BAD, "No sound: there is no sound card that RDX can use");
        return;
    }
    for (int note = 0; note < 2; note++) {
        float a = 0, b = FIRST[note]; /* (each sample of a sine from the two before) */
        for (int at = 0; at < NOTE; at += 480) {
            for (int i = 0; i < 480; i++) {
                int left = NOTE - at - i, loud = at + i < 480 ? (at + i) * 20 : left * 9600 / NOTE;
                float next = TURN[note] * b - a;
                a = b;
                b = next;
                short v = (short)(a * (float)loud);
                part[2 * i] = note ? v / 4 : v;
                part[2 * i + 1] = note ? v : v / 4;
            }
            int tries = 0;
            for (int done = 0; done < 480 && tries < 400;) {
                int took = sound_write(id, part + 2 * done, 480 - done);
                if (took < 0) break;
                done += took;
                if (!took) sleep_ms(5), tries++;
            }
        }
    }
    for (int tries = 0; sound_waiting(id) > 0 && tries < 300; tries++) sleep_ms(5);
    sound_close(id);
    say(C_GOOD, muted || !volume ? "Played, but the sound is off" : "That was two notes: left, then right");
}

static void draw_sound(canvas *c) {
    char line[40];
    int sounds = gui_setting("sounds", line, sizeof(line)) != 0 || atoi(line);
    heading(c, 22, "Volume");
    put(c, LEFT, 62, "How loud", C_TEXT);
    ui_slider(c, SLIDER_X, 60, SLIDER_W, volume, 100, !sound_card[0] || muted ? UI_OFF : lit(ID_VOLUME));
    hit(SLIDER_X, 56, SLIDER_W, 28, ID_VOLUME);
    snprintf(line, sizeof(line), "%d%%", volume);
    ui_text(c, SLIDER_X + SLIDER_W + 16, 58, line, 18, 0, muted ? C_DIM : UI_BLUE);
    tick(c, SLIDER_X, 96, "Mute", muted, 0, ID_MUTE);
    heading(c, 128, "Programs");
    if (!loud_count) put(c, LEFT, 158, "Nothing plays now. A program that does is here, with a volume of its own.", C_DIM);
    for (int i = 0; i < loud_count; i++) {
        int y = 156 + i * 30;
        ui_icon(c, LEFT, y, 20, !strcmp(loud[i].name, "desktop") ? ICON_RDX : ui_icon_for_command(loud[i].name));
        ui_text_fit(c, LEFT + 26, y + 2, 70, loud[i].name, UI_SIZE, 0, loud[i].playing ? C_TEXT : C_DIM);
        ui_slider(c, SLIDER_X, y, SLIDER_W, loud[i].volume, 100, loud[i].muted ? UI_OFF : lit(ID_LOUD + i));
        hit(SLIDER_X, y - 2, SLIDER_W, 26, ID_LOUD + i);
        snprintf(line, sizeof(line), "%d%%", loud[i].volume);
        ui_text(c, SLIDER_X + SLIDER_W + 16, y + 2, line, UI_SIZE, 0, loud[i].muted ? C_DIM : UI_BLUE);
        tick(c, SLIDER_X + SLIDER_W + 60, y + 1, "Mute", loud[i].muted, 0, ID_LOUD_MUTE + i);
    }

    heading(c, 284, "Microphone");
    if (microphone) tick(c, LEFT, 314, "Programs may hear the microphone (a sign in the taskbar shows when one does)", microphone == 1, 0, ID_MICROPHONE);
    else put(c, LEFT, 314, "None that RDX knows.", C_DIM);

    heading(c, 350, "Try it");
    button(c, LEFT, 380, 120, "Play a test", ID_SOUND_TEST, sound_card[0] != 0);
    put(c, LEFT + 134, 385, "Two soft notes: the left speaker, then the right", C_DIM);
    tick(c, LEFT, 418, "The desktop makes a sound at the start and with notifications", sounds, 0, ID_SOUNDS);
    put(c, LEFT, 448, sound_card[0] ? sound_card : "No sound card that RDX has a driver for (it drives Intel HD Audio).", C_DIM);
}

/* ---------------------------------------------------------------- Date and time */

static int zone, clock_24 = 1, sync_at_start;
static char sync_text[100];
static unsigned sync_color;

static void two_digits(char *out, int n) {
    out[0] = (char)('0' + n / 10 % 10);
    out[1] = (char)('0' + n % 10);
}

static void zone_text(char *out, int size, int minutes) {
    int a = minutes < 0 ? -minutes : minutes;
    snprintf(out, (size_t)size, "UTC%c%d%d:%d%d", minutes < 0 ? '-' : '+', a / 60 / 10, a / 60 % 10, a % 60 / 10, a % 60 % 10);
}

/* Days from 1970-01-01 to a date. */
static long long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void fill_time_boxes(void) {
    char now[20];
    format_time(local_time(), now);
    now[10] = 0;
    set_field(&date_box, now);
    now[16] = 0;
    set_field(&time_box, now + 11);
}

static void load_time(void) {
    zone = kernel_setting("clock.zone", 0);
    char v[16];
    clock_24 = gui_setting("clock24", v, sizeof(v)) == 0 ? atoi(v) != 0 : 1;
    char *rc = slurp("/startup.rc");
    sync_at_start = rc && strstr(rc, "timesync") != NULL;
    free(rc);
    fill_time_boxes();
}

/* Put "timesync -q &" first in startup.rc, or take it out. */
static void save_sync_at_start(void) {
    char *rc = slurp("/startup.rc");
    size_t n = rc ? strlen(rc) : 0;
    char *out = malloc(n + 64);
    if (!rc || !out) {
        free(rc);
        free(out);
        return;
    }
    size_t at = 0;
    if (sync_at_start) {
        const char *line = "timesync -q &\n";
        memcpy(out, line, strlen(line));
        at = strlen(line);
    }
    for (char *line = rc; *line;) {
        char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
        int ours = 0;
        for (size_t k = 0; k + 8 <= len; k++) ours |= memcmp(line + k, "timesync", 8) == 0;
        if (!ours) {
            memcpy(out + at, line, len);
            at += len;
        }
        line += len;
    }
    if (startup_write(out, at) < 0) say(C_BAD, "Could not change startup.rc");
    else say(C_ACCENT, sync_at_start ? "RDX will set its clock from the internet at each start-up" : "No more setting the clock at start-up");
    free(rc);
    free(out);
}

static void set_time_from_boxes(void) {
    int y = atoi(date_box.text), mo = date_box.len >= 7 ? atoi(date_box.text + 5) : 0, d = date_box.len >= 10 ? atoi(date_box.text + 8) : 0;
    int h = atoi(time_box.text), mi = time_box.len >= 4 ? atoi(strchr(time_box.text, ':') ? strchr(time_box.text, ':') + 1 : "x") : -1;
    if (date_box.len != 10 || date_box.text[4] != '-' || date_box.text[7] != '-' || y < 2020 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31) {
        say(C_BAD, "The date is written like 2026-12-31");
        focus = FOCUS_DATE;
        return;
    }
    if (!strchr(time_box.text, ':') || h < 0 || h > 23 || mi < 0 || mi > 59) {
        say(C_BAD, "The time is written like 14:05 (24-hour)");
        focus = FOCUS_TIME;
        return;
    }
    long long local = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60;
    if (set_kernel("clock.set", local - zone * 60) == 0) {
        say(C_GOOD, "The time is set (until the next boot; the hardware clock is not changed)");
        focus = -1;
    }
}

static void sync_now(void) {
    snprintf(sync_text, sizeof(sync_text), "Asking pool.ntp.org...");
    sync_color = C_DIM;
    draw();
    i64 off = 0;
    const char *why = "";
    if (ntp_sync("pool.ntp.org", 3000, &off, &why) != 0) {
        snprintf(sync_text, sizeof(sync_text), "Failed: %s", why);
        sync_color = C_BAD;
        return;
    }
    if (off == 0) snprintf(sync_text, sizeof(sync_text), "Set from pool.ntp.org: it was right");
    else snprintf(sync_text, sizeof(sync_text), "Set from pool.ntp.org: it was %lld s %s", off < 0 ? -off : off, off > 0 ? "ahead" : "behind");
    sync_color = C_GOOD;
    fill_time_boxes();
}

static void draw_time(canvas *c) {
    char now[20], shown[24], line[96];
    format_time(local_time(), now);
    int hour = atoi(now + 11);
    if (clock_24) {
        snprintf(shown, sizeof(shown), "%s", now + 11);
    } else {
        char hh[3] = {0};
        two_digits(hh, hour % 12 ? hour % 12 : 12);
        snprintf(shown, sizeof(shown), "%s%s %s", hh[0] == '0' ? hh + 1 : hh, now + 13, hour < 12 ? "am" : "pm");
    }
    ui_text(c, LEFT, 18, shown, 40, 0, UI_BLUE);
    now[10] = 0;
    char z[16], utc[20];
    zone_text(z, sizeof(z), zone);
    format_time(time_now(), utc);
    snprintf(line, sizeof(line), "%s (%s), and in UTC %s", now, z, utc + 11);
    put(c, LEFT, 78, line, C_DIM);

    heading(c, 110, "Time zone");
    stepper(c, LEFT, 140, z, ID_ZONE_DOWN, ID_ZONE_UP);
    ui_paragraph(c, LEFT + 220, 136, ROOM - 220, "Steps of half an hour. RDX takes the computer's hardware clock to be UTC.", UI_SIZE, C_DIM);

    heading(c, 184, "Clock");
    tick(c, LEFT, 214, "24-hour (14:05)", clock_24, 1, ID_CLOCK24);
    tick(c, LEFT + 220, 214, "12-hour (2:05 pm)", !clock_24, 1, ID_CLOCK12);

    heading(c, 250, "Set the date and time");
    put(c, LEFT, 285, "Date", C_TEXT);
    draw_field(c, LEFT + 50, 280, 120, &date_box, FOCUS_DATE, 1);
    put(c, LEFT + 190, 285, "Time", C_TEXT);
    draw_field(c, LEFT + 240, 280, 80, &time_box, FOCUS_TIME, 1);
    button(c, LEFT + 336, 280, 70, "Set", ID_TIME_SET, 1);
    put(c, LEFT, 314, "Like 2026-12-31 and 14:05, in the zone above; kept until the next boot.", C_DIM);

    heading(c, 346, "Internet time");
    button(c, LEFT, 376, 120, "Sync now", ID_SYNC, 1);
    if (sync_text[0]) put(c, LEFT + 136, 381, sync_text, sync_color);
    tick(c, LEFT, 418, "Set the time from the internet at each start-up", sync_at_start, 0, ID_SYNC_START);
    put(c, LEFT + 24, 440, "Runs timesync from startup.rc (pool.ntp.org, over UDP)", C_DIM);
}

static void time_click(int id) {
    switch (id) {
    case ID_ZONE_DOWN:
    case ID_ZONE_UP: {
        int z = zone + (id == ID_ZONE_UP ? 30 : -30);
        if (z >= -720 && z <= 840 && set_kernel("clock.zone", z) == 0) {
            zone = z;
            fill_time_boxes();
            gui_settings_changed(); /* (the desktop's clock) */
        }
        break;
    }
    case ID_CLOCK24:
    case ID_CLOCK12:
        clock_24 = id == ID_CLOCK24;
        set_desktop("clock24", clock_24);
        break;
    case ID_TIME_SET: set_time_from_boxes(); break;
    case ID_SYNC: sync_now(); break;
    case ID_SYNC_START:
        sync_at_start = !sync_at_start;
        save_sync_at_start();
        break;
    }
}

/* ---------------------------------------------------------------- Desktop */

static void draw(void);
static int background, autostart = 1, lock_after, has_password;
static char own_picture[200]; /* the background, if it is not one of these: */
static const unsigned BACKGROUNDS[DESKTOP_BACKGROUNDS][2] = {
    {0x121830, 0x3A2262}, {0x0F3B5F, 0x1C7C8C}, {0x13301F, 0x3E6B3A},
    {0x3B1E40, 0xC2664A}, {0x1E2024, 0x4A4F59}, {0x4C6EA8, 0xD9A9B8},
    {0x0A3C78, 0x3F9BD0},
};
static const char *BACKGROUND_NAMES[DESKTOP_BACKGROUNDS] = {"Midnight", "Ocean", "Forest", "Sunset", "Graphite", "Dawn", "Harmony"};
static const int AFTER[] = {0, 5, 15, 30};
static const char *AFTER_NAMES[] = {"Never", "5 min", "15 min", "30 min"};
#define AFTER_COUNT 4

static int session_on = 1; /* windows come back after a restart */
static int bar_hides, bar_icons, bar_first;

static void load_desktop(void) {
    char text[64];
    session_on = gui_setting("session", text, sizeof(text)) != 0 || atoi(text);
    bar_hides = gui_setting("taskbar_hides", text, sizeof(text)) == 0 && atoi(text);
    bar_icons = gui_setting("taskbar_icons", text, sizeof(text)) == 0 && atoi(text);
    bar_first = gui_setting("taskbar_top", text, sizeof(text)) == 0 && atoi(text);
    if (gui_setting("wallpaper", own_picture, sizeof(own_picture)) != 0) own_picture[0] = 0;
    background = gui_setting("background", text, sizeof(text)) == 0 ? atoi(text) : DESKTOP_BACKGROUND_FIRST;
    if (background < 0 || background >= DESKTOP_BACKGROUNDS) background = DESKTOP_BACKGROUND_FIRST;
    lock_after = gui_setting("lock_after", text, sizeof(text)) == 0 ? atoi(text) : 0;
    has_password = gui_lock_has_password();
    if (gui_setting("name", text, sizeof(text)) == 0) set_field(&name_box, text);
    /* startup.rc: is there a "set DESKTOP=off"? */
    char *rc = slurp("/startup.rc");
    autostart = 1;
    for (char *line = rc; line && *line;) {
        char *end = strchr(line, '\n');
        while (*line == ' ' || *line == '\t') line++;
        if (strncmp(line, "set DESKTOP=off", 15) == 0) autostart = 0;
        line = end ? end + 1 : NULL;
    }
    free(rc);
}

/* Rewrite startup.rc without its DESKTOP lines, adding "set DESKTOP=off"
   if the desktop should not start. */
static void save_autostart(void) {
    char *rc = slurp("/startup.rc");
    size_t n = rc ? strlen(rc) : 0;
    char *out = malloc(n + 64);
    if (!rc || !out) {
        free(rc);
        free(out);
        return;
    }
    size_t at = 0;
    for (char *line = rc; *line;) {
        char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
        const char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (strncmp(s, "set DESKTOP=", 12) != 0) {
            memcpy(out + at, line, len);
            at += len;
        }
        line += len;
    }
    if (at && out[at - 1] != '\n') out[at++] = '\n';
    if (!autostart) {
        memcpy(out + at, "set DESKTOP=off\n", 16);
        at += 16;
    }
    if (startup_write(out, at) < 0) say(C_BAD, "Could not change startup.rc");
    else say(C_ACCENT, autostart ? "The desktop will start when RDX boots" : "RDX will boot to the text console");
    free(rc);
    free(out);
}

static void set_name(void) {
    if (gui_setting_set("name", name_box.text) < 0) say(C_BAD, "Could not save the name");
    else say(C_GOOD, "That name is on the start menu and the lock screen now");
    gui_settings_changed();
}

static void set_password(void) {
    if (!password.len) {
        say(C_BAD, "Type a password in the box first");
        focus = FOCUS_PASSWORD;
        return;
    }
    if (gui_lock_set(password.text) < 0) {
        say(C_BAD, "Could not save the password");
    } else {
        has_password = 1;
        say(C_GOOD, "Password set: the lock screen asks for it");
        gui_settings_changed();
    }
    memset(password.text, 0, sizeof(password.text));
    password.len = 0;
}

static const char *const LIVING_NAMES[] = {"Nothing moves", "Moving light", "Stars", "Snow"};
static int living_now(void) {
    char text[8];
    int k = gui_setting("living", text, sizeof(text)) == 0 ? atoi(text) : 0;
    return k < 0 || k > 3 ? 0 : k;
}
static const char *living_name(void) { return LIVING_NAMES[living_now()]; }

static void draw_desktop(canvas *c) {
    heading(c, 22, "Background");
    int step = (ROOM + 10) / DESKTOP_BACKGROUNDS, bw = step - 10;
    for (int i = 0; i < DESKTOP_BACKGROUNDS; i++) {
        int x = LEFT + i * step, y = 54, on = i == background && !own_picture[0], over = lit(ID_BACKGROUND + i);
        if (on || over) ui_pick(c, x - 4, y - 4, bw + 8, 78, on);
        ui_box(c, x, y, bw, 48, 2, BACKGROUNDS[i][0], BACKGROUNDS[i][1]);
        ui_frame(c, x, y, bw, 48, 2, 0x5D6B80);
        const char *name = BACKGROUND_NAMES[i];
        ui_text(c, x + (bw - ui_text_width(name, 12, 0)) / 2, y + 54, name, 12, 0, on ? UI_BLUE : C_DIM);
        hit(x - 4, y - 4, bw + 8, 78, ID_BACKGROUND + i);
    }

    button(c, LEFT + ROOM - 284, 14, 150, living_name(), ID_LIVING_PLACE, 1);
    button(c, LEFT + ROOM - 130, 14, 130, own_picture[0] ? "Another picture" : "Your own picture", ID_OWN_PICTURE, 1);

    heading(c, 150, "Start-up");
    tick(c, LEFT, 182, "Start the desktop when RDX boots", autostart, 0, ID_AUTOSTART);
    tick(c, LEFT, 206, "Open the windows again that were open before a restart", session_on, 0, ID_SESSION);

    heading(c, 466, "Taskbar");
    tick(c, LEFT, 498, "It hides by itself, and comes when the pointer touches its edge", bar_hides, 0, ID_BAR_HIDES);
    tick(c, LEFT, 522, "Only icons, without the windows' titles", bar_icons, 0, ID_BAR_ICONS);
    tick(c, LEFT + 310, 522, "At the top of the screen", bar_first, 0, ID_BAR_TOP);

    heading(c, 240, "You and the lock screen");
    if (user_id()) {
        put(c, LEFT, 275, "Your name, picture and password belong to your account.", C_TEXT);
        button(c, LEFT, 304, 150, "Open Accounts", ID_PAGE + PAGE_ACCOUNTS, 1);
        put(c, LEFT, 369, "Lock after", C_TEXT);
        int now = 0;
        for (int i = 0; i < AFTER_COUNT; i++)
            if (lock_after == AFTER[i]) now = i;
        choices(c, LEFT + 100, 364, AFTER_NAMES, AFTER_COUNT, now, ID_AFTER);
        return;
    }
    put(c, LEFT, 275, "Your name", C_TEXT);
    draw_field(c, LEFT + 100, 270, 220, &name_box, FOCUS_NAME, 1);
    button(c, LEFT + 330, 270, 80, "Set", ID_NAME_SET, 1);
    put(c, LEFT, 309, "Password", C_TEXT);
    draw_field(c, LEFT + 100, 304, 220, &password, FOCUS_PASSWORD, 1);
    button(c, LEFT + 330, 304, 80, "Set", ID_LOCK_SET, 1);
    button(c, LEFT + 418, 304, 80, "Remove", ID_LOCK_REMOVE, has_password);
    put(c, LEFT + 100, 336, has_password ? "A password is set." : "No password: a click opens the lock screen.", C_DIM);
    put(c, LEFT, 369, "Lock after", C_TEXT);
    int chosen = 0;
    for (int i = 0; i < AFTER_COUNT; i++)
        if (lock_after == AFTER[i]) chosen = i;
    choices(c, LEFT + 100, 364, AFTER_NAMES, AFTER_COUNT, chosen, ID_AFTER);
    ui_paragraph(c, LEFT, 414, ROOM, "Only a salted hash of the password is kept. The lock guards the desktop, not the disk: the files on it are not encrypted.", UI_SIZE, C_DIM);
}

/* ---------------------------------------------------------------- Accounts */

static account *people;
static int people_count, person, new_admin, take_files = 1, just_made;
#define PEOPLE_SHOWN 5

static void load_accounts(void) {
    free(people);
    people_count = accounts_read(&people);
    if (person >= people_count) person = 0;
}

/* account ..., by way of sudo where there are accounts. */
static int account_command(const char *a, const char *b, const char *c, const char *d, const char *e, const char *f) {
    const char *all[] = {"/sudo.exe", "account", a, b, c, d, e, f, NULL};
    if (!user_id()) all[1] = "/account.exe";
    int code = run_program((char **)all + (user_id() ? 0 : 1));
    load_accounts();
    if (code) say(C_BAD, "Nothing was changed");
    return code;
}

static void draw_accounts(canvas *c) {
    int me = user_id();
    if (!people_count) {
        heading(c, 22, "One for each person");
        ui_paragraph(c, LEFT, 56, ROOM, "Now everybody who sits here can do everything. With accounts, RDX asks at the start who is there. Each person gets a home folder that only they can open, their own desktop and settings, and a password. Changes to the system are confirmed by an administrator, on a screen that no program can draw on or type into.", UI_SIZE, C_TEXT);
        heading(c, 170, "The first account");
        put(c, LEFT, 207, "Name", C_TEXT);
        draw_field(c, LEFT + 100, 202, 220, &account_box, FOCUS_ACCOUNT, 1);
        button(c, LEFT + 330, 202, 130, "Make it", ID_ACCOUNT_ADD, account_box.len > 0);
        tick(c, LEFT + 100, 240, "It gets the files, settings and icons that are here now", take_files, 0, ID_ACCOUNT_TAKE);
        put(c, LEFT + 100, 270, "It is an administrator's. Then you choose its password.", C_DIM);
        return;
    }
    heading(c, 22, "Who uses this computer");
    for (int i = 0; i < people_count && i < PEOPLE_SHOWN; i++) {
        const account *a = &people[i];
        int y = 52 + i * 54;
        char about[80];
        if (i == person || lit(ID_ACCOUNT + i)) ui_pick(c, LEFT, y, ROOM, 50, i == person);
        account_picture(c, LEFT + 6, y + 5, 40, a->picture);
        ui_text_fit(c, LEFT + 58, y + 8, ROOM - 70, a->full, 14, 1, C_TEXT);
        snprintf(about, sizeof(about), "%s%s%s", a->name, a->kind == ADMINISTRATOR ? ", administrator" : a->kind == GUEST ? ": no password, and the files go when they leave" : "", a->user == me ? " (this is you)" : "");
        put(c, LEFT + 58, y + 27, about, C_DIM);
        hit(LEFT, y, ROOM, 50, ID_ACCOUNT + i);
    }
    const account *a = &people[person];
    int administrators = 0;
    for (int i = 0; i < people_count; i++) administrators += people[i].kind == ADMINISTRATOR;
    int y = 62 + (people_count < PEOPLE_SHOWN ? people_count : PEOPLE_SHOWN) * 54, guest = a->kind == GUEST;
    button(c, LEFT, y, 130, "Change password", ID_ACCOUNT_PASSWORD, !guest);
    button(c, LEFT + 138, y, 110, "Next picture", ID_ACCOUNT_PICTURE, 1);
    button(c, LEFT + 256, y, 160, a->kind == ADMINISTRATOR ? "No administrator" : "Make administrator", ID_ACCOUNT_KIND, !guest && !(a->kind == ADMINISTRATOR && administrators == 1));
    button(c, LEFT + 424, y, 90, "Remove", ID_ACCOUNT_REMOVE, a->user != me);
    if (people_count > PEOPLE_SHOWN) put(c, LEFT, y + 32, "There are more: type account in a terminal.", C_DIM);
    y += 56;
    heading(c, y, "Somebody else");
    put(c, LEFT, y + 37, "Name", C_TEXT);
    draw_field(c, LEFT + 60, y + 32, 200, &account_box, FOCUS_ACCOUNT, 1);
    tick(c, LEFT + 276, y + 36, "Administrator", new_admin, 0, ID_ACCOUNT_ADMIN);
    button(c, LEFT + 410, y + 32, 104, "Make it", ID_ACCOUNT_ADD, account_box.len > 0);
    int has_guest = 0;
    for (int i = 0; i < people_count; i++) has_guest |= people[i].kind == GUEST;
    tick(c, LEFT, y + 74, "Guests may use this computer", has_guest, 0, ID_ACCOUNT_GUEST);
    if (just_made) button(c, LEFT + 330, y + 70, 184, "Restart and log in", ID_ACCOUNT_RESTART, 1);
}

static void account_add(void) {
    char name[NAME_MOST + 1], full[48];
    int n = 0, first = !people_count;
    for (const char *p = account_box.text; *p && n < NAME_MOST; p++) { /* "Anna Berg" is anna-berg */
        char k = (char)tolower((unsigned char)*p);
        if ((k >= 'a' && k <= 'z') || (n && k >= '0' && k <= '9')) name[n++] = k;
        else if (n && k == ' ' && p[1]) name[n++] = '-';
    }
    name[n] = 0;
    snprintf(full, sizeof(full), "%s", account_box.text);
    if (!n) {
        say(C_BAD, "A name needs letters");
        return;
    }
    for (int i = 0; i < people_count; i++)
        if (!strcmp(people[i].name, name)) {
            say(C_BAD, "There is an account with that name already");
            return;
        }
    const char *more = first ? (take_files ? "--take" : NULL) : new_admin ? "--admin" : NULL;
    if (account_command("add", name, "--full", full, "--password", more)) return;
    set_field(&account_box, "");
    focus = -1;
    new_admin = 0;
    just_made |= first;
    if (first && take_files) say(C_GOOD, "Your files are in your home folder now. Restart to log in.");
    else say(C_GOOD, first ? "From the next start on, RDX asks who is there" : "There is a new account");
}

static void account_click(int id) {
    if (id >= ID_ACCOUNT && id < ID_ACCOUNT + people_count) {
        person = id - ID_ACCOUNT;
        return;
    }
    const account *a = people_count ? &people[person] : NULL;
    char number[8];
    if (id == ID_ACCOUNT_TAKE) take_files = !take_files;
    else if (id == ID_ACCOUNT_ADMIN) new_admin = !new_admin;
    else if (id == ID_ACCOUNT_ADD) account_add();
    else if (id == ID_ACCOUNT_RESTART) gui_power(GUI_RESTART);
    else if (!a) return;
    else if (id == ID_ACCOUNT_PASSWORD) {
        char *own[] = {"/passwd.exe", (char *)a->name, NULL}, *others[] = {"/sudo.exe", "passwd", (char *)a->name, NULL};
        if (run_program(!user_id() || a->user == user_id() ? own : others) == 0) say(C_GOOD, "The password is changed");
        else say(C_DIM, "The password stays as it was");
    } else if (id == ID_ACCOUNT_PICTURE) {
        snprintf(number, sizeof(number), "%d", (a->picture + 1) % ACCOUNT_PICTURES);
        if (!account_command("picture", a->name, number, NULL, NULL, NULL)) gui_settings_changed();
    } else if (id == ID_ACCOUNT_KIND) account_command("admin", a->name, a->kind == ADMINISTRATOR ? "no" : "yes", NULL, NULL, NULL);
    else if (id == ID_ACCOUNT_REMOVE) {
        if (!account_command("remove", a->name, NULL, NULL, NULL, NULL)) say(C_GOOD, "The account is gone; its files are still in /home");
    } else if (id == ID_ACCOUNT_GUEST) {
        int has = 0;
        for (int i = 0; i < people_count; i++) has |= people[i].kind == GUEST;
        account_command("guest", has ? "off" : "on", NULL, NULL, NULL, NULL);
    }
}

/* ---------------------------------------------------------------- Programs */

#define PACKAGE_ROWS 7
static package *packages;
static int package_count, package_pick, package_top, package_sure; /* sure: asked once whether to remove it */

static void load_packages(void) {
    free(packages);
    package_count = packages_installed(&packages);
    if (package_pick >= package_count) package_pick = 0;
    if (package_top > package_count - PACKAGE_ROWS) package_top = package_count - PACKAGE_ROWS;
    if (package_top < 0) package_top = 0;
    package_sure = 0;
}

static void draw_programs(canvas *c) {
    char text[200], bytes[32];
    if (!package_count) {
        heading(c, 22, "Nothing was installed yet");
        ui_paragraph(c, LEFT, 56, ROOM, "Programs come as files that end in .rdxapp: open one, and RDX says who made it, what it uses and how large it is before anything is installed. In a terminal, pkg finds them by name in places you choose (pkg source add). What came with RDX is not listed here.", UI_SIZE, C_TEXT);
        return;
    }
    i64 total = 0;
    for (int i = 0; i < package_count; i++) total += packages[i].size;
    size_words(total, bytes, sizeof(bytes));
    snprintf(text, sizeof(text), "%d installed, %s", package_count, bytes);
    heading(c, 22, text);
    for (int i = package_top; i < package_count && i < package_top + PACKAGE_ROWS; i++) {
        const package *p = &packages[i];
        int y = 52 + (i - package_top) * 54;
        if (i == package_pick || lit(ID_PACKAGE + i)) ui_pick(c, LEFT, y, ROOM, 50, i == package_pick);
        ui_icon(c, LEFT + 8, y + 9, 32, ui_icon_for_command(p->name));
        snprintf(text, sizeof(text), "%s %s", p->title, p->version);
        ui_text_fit(c, LEFT + 52, y + 8, ROOM - 170, text, 14, 1, C_TEXT);
        snprintf(text, sizeof(text), "%s%s%s", p->about, p->about[0] && p->publisher[0] ? " - " : "", p->publisher);
        ui_text_fit(c, LEFT + 52, y + 27, ROOM - 170, text, UI_SIZE, 0, C_DIM);
        size_words(p->size, bytes, sizeof(bytes));
        ui_text(c, LEFT + ROOM - 10 - ui_text_width(bytes, UI_SIZE, 0), y + 8, bytes, UI_SIZE, 0, C_TEXT);
        if (user_id() && p->all) ui_text(c, LEFT + ROOM - 10 - ui_text_width("for everybody", 12, 0), y + 28, "for everybody", 12, 0, C_DIM);
        hit(LEFT, y, ROOM, 50, ID_PACKAGE + i);
    }
    const package *p = &packages[package_pick];
    int y = 62 + (package_count < PACKAGE_ROWS ? package_count : PACKAGE_ROWS) * 54;
    button(c, LEFT, y, 110, "Open", ID_PACKAGE_OPEN, p->program[0]);
    button(c, LEFT + 118, y, package_sure ? 190 : 110, package_sure ? "Yes, uninstall it" : "Uninstall", ID_PACKAGE_REMOVE, 1);
    if (package_sure) button(c, LEFT + 316, y, 110, "No, keep it", ID_PACKAGE_KEEP, 1);
    if (p->asks[0]) {
        snprintf(text, sizeof(text), "It says it uses: %s", p->asks);
        ui_text_fit(c, LEFT, y + 38, ROOM, text, UI_SIZE, 0, C_DIM);
    }
}

static void package_click(int id) {
    int sure = package_sure;
    package_sure = 0;
    if (id < ID_PACKAGE + package_count) package_pick = id - ID_PACKAGE;
    else if (id == ID_PACKAGE_OPEN && package_count) gui_launch(packages[package_pick].name);
    else if (id == ID_PACKAGE_REMOVE && package_count) {
        const package *p = &packages[package_pick];
        if (!sure) {
            package_sure = 1;
            return;
        }
        for (int i = 0; i < package_count; i++) { /* (said here, where it can be read) */
            const char *list = packages[i].needs;
            char name[33], version[24], text[200];
            while (package_need(&list, name, version))
                if (!strcmp(name, p->name)) {
                    snprintf(text, sizeof(text), "%.60s needs it: uninstall that first", packages[i].title);
                    say(C_BAD, text);
                    return;
                }
        }
        char title[64], text[100], *args[] = {"/sudo.exe", "pkg", "remove", "-y", (char *)p->name, NULL};
        int as_system = user_id() && p->all;
        strcpy(title, p->title);
        if (!as_system) args[1] = "/pkg.exe";
        int bad = run_program(args + !as_system);
        load_packages();
        snprintf(text, sizeof(text), bad ? "%.60s is still here" : "%.60s is gone; what you made with it is not", title);
        say(bad ? C_BAD : C_GOOD, text);
    }
}

/* ---------------------------------------------------------------- Services */

#define SERVICE_ROWS 8
static struct {
    char name[40], state[12], about[160];
    int on, pid;
    i64 seconds;
} services[48];
static int service_count, service_top;

static void load_services(void) {
    int fd = local_connect("services");
    service_count = 0;
    if (fd < 0) return;
    char *text = malloc(32768);
    size_t len = 0;
    i64 n;
    fd_write(fd, "table\n", 6);
    while (text && len < 32767 && (n = read(fd, text + len, 32767 - len)) > 0) len += (size_t)n;
    close(fd);
    if (text && len > 1 && text[0] == '+') {
        int count;
        text[len] = 0;
        char **lines = split_lines(text + 1, &count);
        for (int i = 0; i < count && service_count < 48; i++) {
            char *part[6] = {lines[i], "", "", "", "", ""};
            for (int k = 1; k < 6; k++) {
                char *tab = strchr(part[k - 1], '\t');
                if (!tab) break;
                *tab = 0;
                part[k] = tab + 1;
            }
            snprintf(services[service_count].name, sizeof(services[0].name), "%s", part[0]);
            snprintf(services[service_count].state, sizeof(services[0].state), "%s", part[1]);
            services[service_count].on = !strcmp(part[2], "on");
            services[service_count].pid = atoi(part[3]);
            services[service_count].seconds = atoi(part[4]);
            snprintf(services[service_count++].about, sizeof(services[0].about), "%s", part[5]);
        }
        free(lines);
    }
    free(text);
}

static void draw_services(canvas *c) {
    if (!service_count) {
        heading(c, 22, "There are none");
        ui_paragraph(c, LEFT, 56, ROOM, "The program that looks after them (services.exe) does not run, or knows of none.", UI_SIZE, C_TEXT);
        return;
    }
    heading(c, 22, "On: starts with RDX, and again if it fails");
    for (int i = service_top; i < service_count && i < service_top + SERVICE_ROWS; i++) {
        int y = 52 + (i - service_top) * 58, runs = services[i].pid > 0;
        char state[80];
        ui_box(c, LEFT, y, ROOM, 52, 4, ui_theme(0xFBFCFE), ui_theme(0xF3F7FB));
        ui_frame(c, LEFT, y, ROOM, 52, 4, ui_theme(0xD5DEE9));
        tick(c, LEFT + 12, y + 8, services[i].name, services[i].on, 0, ID_SERVICE + i);
        ui_text_fit(c, LEFT + 36, y + 29, ROOM - 50, services[i].about, 12, 0, C_DIM);
        if (runs && services[i].seconds >= 60) snprintf(state, sizeof(state), "%s for %lld min", services[i].state, services[i].seconds / 60);
        else snprintf(state, sizeof(state), "%s", services[i].state);
        ui_text(c, LEFT + ROOM - 110 - ui_text_width(state, UI_SIZE, 0), y + 9, state, UI_SIZE, 0, !strcmp(services[i].state, "failed") ? C_BAD : runs ? C_GOOD : C_DIM);
        button(c, LEFT + ROOM - 98, y + 6, 86, runs ? "Stop" : "Start", ID_SERVICE + 100 + i, 1);
    }
    put(c, LEFT, 60 + (service_count < SERVICE_ROWS ? service_count : SERVICE_ROWS) * 58, "What they print: sudo service log and the name, in a terminal.", C_DIM);
}

static void service_click(int id) {
    int i = (id - ID_SERVICE) % 100, now = id >= ID_SERVICE + 100;
    if (i >= service_count) return;
    char text[80], *args[] = {"/sudo.exe", "service", now ? (services[i].pid ? "stop" : "start") : services[i].on ? "off" : "on", services[i].name, NULL};
    if (!user_id()) args[1] = "/service.exe";
    if (run_program(args + !user_id())) {
        snprintf(text, sizeof(text), "%s stays as it was", services[i].name);
        say(C_BAD, text);
    }
    load_services();
}

/* ---------------------------------------------------------------- Easier to see */

/* Each a row of choices for one setting. */
static const struct { const char *name, *setting, *names[5]; int values[5], count, usual; } SEEING[] = {
    {"Text", "textsize", {"Usual", "Larger", "Largest"}, {0, 1, 2}, 3, 0},
    {"Desktop icons", "icons", {"Small", "Usual", "Large"}, {32, 48, 64}, 3, 48},
    {"Pointer", "pointer_size", {"Usual", "Large", "Larger"}, {1, 2, 3}, 3, 1},
    {"Its colour", "pointer_colour", {"White", "Black", "Yellow"}, {0, 1, 2}, 3, 0},
    {"Magnifier", "zoom", {"Off", "150%", "200%", "300%", "400%"}, {100, 150, 200, 300, 400}, 5, 100},
};
#define SEEING_COUNT (int)(sizeof(SEEING) / sizeof(SEEING[0]))
static int seeing[SEEING_COUNT];

static void load_seeing(void) {
    char text[32];
    for (int i = 0; i < SEEING_COUNT; i++) seeing[i] = gui_setting(SEEING[i].setting, text, sizeof(text)) == 0 ? atoi(text) : SEEING[i].usual;
}

static void draw_seeing(canvas *c) {
    heading(c, 22, "Sizes");
    for (int i = 0; i < SEEING_COUNT; i++) {
        const char *names[5];
        int chosen = -1, y = i == 4 ? 258 : 60 + i * 38;
        for (int k = 0; k < SEEING[i].count; k++) {
            names[k] = SEEING[i].names[k];
            if (SEEING[i].values[k] == seeing[i]) chosen = k;
        }
        if (i == 4) heading(c, 222, "Magnifier");
        put(c, LEFT, y + 5, i == 4 ? "Magnify" : SEEING[i].name, C_TEXT);
        choices(c, LEFT + 112, y, names, SEEING[i].count, chosen, ID_SEEING + 10 * i);
    }
    ui_paragraph(c, LEFT, 300, ROOM, "The whole screen gets larger, around the pointer: move it to look elsewhere. With the keyboard: Super and + for more, Super and - for less, Super and 0 to turn it off.", UI_SIZE, C_DIM);
    heading(c, 382, "In one program");
    ui_paragraph(c, LEFT, 414, ROOM, "The terminal and the text editor have a size of their own: Ctrl and + or -. For web pages there is the magnifier.", UI_SIZE, C_DIM);
}

/* ---------------------------------------------------------------- Themes */

#define THEMES UI_THEMES
#define THEME_COUNT UI_THEME_COUNT
static int window_motion = 1;
static int glass_own, glass_color, glass_clear = 50, clear_dragging; /* (glass_own: not the accent's colour) */

static void load_themes(void) {
    char text[32];
    load_desktop();
    window_motion = gui_setting("motion", text, sizeof(text)) != 0 || atoi(text);
    glass_own = gui_setting("glass", text, sizeof(text)) == 0;
    glass_color = glass_own ? atoi(text) : ui_theme_accent();
    if (!clear_dragging) glass_clear = gui_setting("clear", text, sizeof(text)) == 0 ? atoi(text) : 50;
    if (glass_clear < 0 || glass_clear > 100) glass_clear = 50;
}

/* One part of the look. -1: as RDX comes. The answer is MSG_THEME, if the
   windows' colours change. */
static void look_set(const char *name, int value) {
    char text[16];
    snprintf(text, sizeof(text), "%d", value);
    if (gui_setting_set(name, value < 0 ? NULL : text) < 0) say(C_BAD, "Could not save that");
    else gui_settings_changed();
    ui_theme_read();
    load_themes();
}

#define CLEAR_X (LEFT + 100)
#define CLEAR_W 300
static void clear_to(int x) {
    glass_clear = (x - CLEAR_X - 6) * 100 / (CLEAR_W - 12);
    glass_clear = glass_clear < 0 ? 0 : glass_clear > 100 ? 100 : glass_clear;
}

static void open_theme(const char *path) {
    size_t len;
    char *text = read_all(path, &len);
    if (!text) say(C_BAD, "That file cannot be read");
    else if (ui_theme_apply(text) < 0) say(C_BAD, "That is not a theme (or it could not be saved)");
    else say(C_GOOD, "That theme is in use now");
    free(text);
    ui_theme_read();
    load_themes();
}

static void theme_click(int id) {
    if (id >= ID_THEME && id < ID_THEME + THEME_COUNT) {
        if (ui_theme_apply(THEMES[id - ID_THEME].set) < 0) say(C_BAD, "Could not save that");
        ui_theme_read();
        load_themes();
    } else if (id >= ID_ACCENT && id < ID_ACCENT + UI_COLORS) {
        look_set("accent", id - ID_ACCENT);
    } else if (id >= ID_GLASS && id < ID_GLASS + UI_COLORS) {
        look_set("glass", id - ID_GLASS);
    } else if (id == ID_DARK || id == ID_DARK + 1) {
        look_set("dark", id - ID_DARK);
    } else if (id >= ID_SEEING && id < ID_SEEING + 10 * SEEING_COUNT) {
        int row = (id - ID_SEEING) / 10, value = SEEING[row].values[(id - ID_SEEING) % 10];
        look_set(SEEING[row].setting, value == SEEING[row].usual ? -1 : value);
        load_seeing();
    } else if (id == ID_SESSION) {
        look_set("session", session_on ? 0 : -1);
    } else if (id == ID_BAR_HIDES || id == ID_BAR_ICONS || id == ID_BAR_TOP) {
        look_set(id == ID_BAR_HIDES ? "taskbar_hides" : id == ID_BAR_TOP ? "taskbar_top" : "taskbar_icons", (id == ID_BAR_HIDES ? bar_hides : id == ID_BAR_TOP ? bar_first : bar_icons) ? -1 : 1);
        load_desktop();
    } else if (id == ID_MOTION) {
        look_set("motion", !window_motion);
    } else if (id == ID_GLASS_SAME) {
        look_set("glass", glass_own ? -1 : ui_theme_accent());
    } else if (id == ID_THEME_SAVE) {
        char path[256];
        strcpy(path, home_path("Documents/My look.theme"));
        if (!gui_choose_file(win, draw, 1, " .theme", path, sizeof(path))) return;
        if (ui_theme_save(path) < 0) say(C_BAD, "Could not save the theme");
        else say(C_GOOD, "Saved. Opening that file brings this look back");
    } else if (id == ID_THEME_OPEN) {
        char path[256];
        strcpy(path, home_path("Documents/"));
        if (gui_choose_file(win, draw, 0, " .theme", path, sizeof(path))) open_theme(path);
    }
}

/* A row of colours to choose from. */
static void swatches(canvas *c, int y, int chosen, int id) {
    for (int i = 0; i < UI_COLORS; i++) {
        int x = CLEAR_X + i * 38;
        if (i == chosen || lit(id + i)) ui_pick(c, x - 4, y - 4, 34, 34, i == chosen);
        ui_box(c, x, y, 26, 26, 4, ui_tint(0x7DB8EA, i), ui_tint(0x1D5FA8, i));
        ui_frame(c, x, y, 26, 26, 4, ui_tint(0x174C85, i));
        hit(x - 4, y - 4, 34, 34, id + i);
    }
    ui_text(c, CLEAR_X + UI_COLORS * 38 + 8, y + 5, ui_color_name(chosen), UI_SIZE, 0, C_DIM);
}

static void draw_themes(canvas *c) {
    heading(c, 22, "Themes");
    int step = (ROOM + 10) / THEME_COUNT, bw = step - 10, accent = ui_theme_accent(), dark = ui_theme_dark();
    for (int i = 0; i < THEME_COUNT; i++) {
        int x = LEFT + i * step, y = 54, b = THEMES[i].background, a = THEMES[i].accent;
        int on = a == accent && THEMES[i].dark == dark && b == background && !own_picture[0] && !glass_own && glass_clear == 50;
        if (on || lit(ID_THEME + i)) ui_pick(c, x - 4, y - 4, bw + 8, 78, on);
        ui_theme_picture(c, x, y, bw, 48, &THEMES[i]);
        ui_text(c, x + (bw - ui_text_width(THEMES[i].name, 12, 0)) / 2, y + 54, THEMES[i].name, 12, 0, on ? UI_BLUE : C_DIM);
        hit(x - 4, y - 4, bw + 8, 78, ID_THEME + i);
    }

    heading(c, 150, "Windows and buttons");
    put(c, LEFT, 187, "Colour", C_TEXT);
    swatches(c, 182, accent, ID_ACCENT);
    static const char *SHADES[] = {"Light", "Dark"};
    put(c, LEFT, 229, "Shade", C_TEXT);
    choices(c, CLEAR_X, 224, SHADES, 2, dark, ID_DARK);
    tick(c, CLEAR_X + 190, 228, "Windows fade and slide", window_motion, 0, ID_MOTION);

    heading(c, 272, "Glass");
    put(c, LEFT, 309, "Colour", C_TEXT);
    swatches(c, 304, glass_color, ID_GLASS);
    tick(c, CLEAR_X, 344, "The same colour as windows and buttons", !glass_own, 0, ID_GLASS_SAME);
    put(c, LEFT, 379, "Clearness", C_TEXT);
    ui_slider(c, CLEAR_X, 377, CLEAR_W, glass_clear, 100, lit(ID_CLEAR));
    hit(CLEAR_X, 373, CLEAR_W, 28, ID_CLEAR);
    char text[16];
    snprintf(text, sizeof(text), "%d%%", glass_clear);
    put(c, CLEAR_X + CLEAR_W + 14, 379, text, C_DIM);

    heading(c, 422, "Your own");
    button(c, LEFT, 452, 130, "Save this look", ID_THEME_SAVE, 1);
    button(c, LEFT + 140, 452, 130, "Open a theme", ID_THEME_OPEN, 1);
    ui_paragraph(c, LEFT, 490, ROOM, "A theme is one small file with the colours, the glass and the background. Websites that have dark colours use them when this is dark.", UI_SIZE, C_DIM);
}

/* ---------------------------------------------------------------- searching */

/* Does a word of the text start with this one? */
static int contains_word(const char *text, const char *word, int len) {
    for (const char *from = text; *text; text++) {
        if (text > from && text[-1] != ' ' && text[-1] != '(' && text[-1] != '-') continue;
        int i = 0;
        while (i < len && tolower((unsigned char)text[i]) == tolower((unsigned char)word[i])) i++;
        if (i == len) return 1;
    }
    return 0;
}

/* Every word typed must be in the setting's name, its words or its page's
   name; those with the first word in their name come first. */
static void search(void) {
    found_count = found_pick = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < SETTING_COUNT && found_count < FOUND_ROWS; i++) {
            int all = 1, any = 0, named = 0;
            for (const char *p = search_box.text; *p && all;) {
                while (*p == ' ') p++;
                int n = 0;
                while (p[n] && p[n] != ' ') n++;
                if (!n) break;
                int in_name = contains_word(SETTINGS[i].name, p, n);
                if (!any) named = in_name;
                any = 1;
                all = in_name || contains_word(SETTINGS[i].words, p, n) || contains_word(PAGE_NAMES[SETTINGS[i].page], p, n);
                p += n;
            }
            if (any && all && named == !pass) found[found_count++] = i;
        }
    }
}

/* ---------------------------------------------------------------- the window */

static void draw_side(canvas *c) {
    ui_surface(c, 0, 0, SIDE, WH, 0, 0xF4F8FC, 0xDFE9F4);
    ui_surface(c, SIDE - 1, 0, 1, WH, 0, 0xB4C5D8, 0xB4C5D8);
    ui_field(c, 12, 15, SIDE - 24, 26, search_box.text, focus == FOCUS_SEARCH ? search_box.len : -1, "Find a setting");
    if (!search_box.len) ui_icon(c, SIDE - 34, 20, 16, ICON_SEARCH);
    hit(12, 15, SIDE - 24, 26, ID_FIELD + FOCUS_SEARCH);
    if (search_box.len) {
        for (int i = 0; i < found_count; i++) {
            int y = HEAD + i * 44;
            if (i == found_pick || lit(ID_FOUND + i)) ui_pick(c, 8, y, SIDE - 17, 42, i == found_pick);
            ui_icon(c, 14, y + 9, 24, PAGE_ICONS[SETTINGS[found[i]].page]);
            ui_text_fit(c, 46, y + 5, SIDE - 58, SETTINGS[found[i]].name, UI_SIZE, 0, C_TEXT);
            ui_text_fit(c, 46, y + 21, SIDE - 58, PAGE_NAMES[SETTINGS[found[i]].page], 12, 0, C_DIM);
            hit(8, y, SIDE - 17, 42, ID_FOUND + i);
        }
        if (!found_count) ui_paragraph(c, 16, HEAD + 8, SIDE - 32, "Nothing is called that. Try another word.", UI_SIZE, C_DIM);
        return;
    }
    for (int i = 0; i < PAGES; i++) {
        int y = HEAD - 4 + i * 36;
        if (i == page || lit(ID_PAGE + i)) ui_pick(c, 8, y, SIDE - 17, 34, i == page);
        ui_icon(c, 14, y + 5, 24, PAGE_ICONS[i]);
        ui_text(c, 46, y + 9, PAGE_NAMES[i], UI_SIZE, 0, i == page ? UI_BLUE : C_TEXT);
        hit(8, y, SIDE - 17, 36, ID_PAGE + i);
    }
}

static void draw(void) {
    canvas *all = &win->pixels;
    hit_count = 0;
    page_top = 0;
    fill_rect(all, 0, 0, W, WH, UI_PAPER);
    draw_side(all);
    ui_toolbar(all, SIDE, 0, W - SIDE, HEAD);
    ui_icon(all, LEFT, 8, 40, PAGE_ICONS[page]);
    ui_text(all, LEFT + 52, 6, PAGE_NAMES[page], 18, 0, UI_BLUE);
    ui_text(all, LEFT + 52, 31, PAGE_ABOUT[page], 12, 0, C_DIM);
    /* The page draws on the part below its name. */
    page_top = HEAD;
    canvas below = {all->pixels + (size_t)HEAD * (size_t)all->stride, all->width, all->height - HEAD, all->stride}, *c = &below;
    static void (*const DRAW[PAGES])(canvas *) = {draw_system, draw_network, draw_devices, draw_usb, draw_storage, draw_display,
                                                  draw_power, draw_input, draw_sound, draw_time, draw_desktop, draw_themes, draw_seeing, draw_accounts, draw_programs, draw_services};
    DRAW[page](c);
    if (note[0]) {
        ui_surface(c, SIDE, H - 34, W - SIDE, 34, 0, 0xF8FBFE, 0xE4EDF6);
        ui_surface(c, SIDE, H - 34, W - SIDE, 1, 0, 0xB4C5D8, 0xB4C5D8);
        ui_icon(c, LEFT, H - 26, 18, note_color == C_BAD ? ICON_WARNING : ICON_INFO);
        put(c, LEFT + 26, H - 25, note, note_color);
    }
    page_top = 0;
    gui_update(win, 0, 0, W, WH);
}

static void show_page(int p) {
    page = p;
    gui_session(PAGE_ARGS[p]);
    focus = -1;
    note[0] = 0;
    if (p == PAGE_NETWORK) {
        read_netinfo();
        fill_net_fields();
    } else if (p == PAGE_DEVICES) {
        read_devices();
    } else if (p == PAGE_DESKTOP) {
        load_desktop();
    } else if (p == PAGE_SEEING) {
        load_seeing();
    } else if (p == PAGE_THEMES) {
        load_themes();
    } else if (p == PAGE_DISPLAY) {
        load_display();
    } else if (p == PAGE_POWER) {
        load_power();
    } else if (p == PAGE_INPUT) {
        load_input();
    } else if (p == PAGE_SOUND) {
        load_sound();
    } else if (p == PAGE_ACCOUNTS) {
        load_accounts();
    } else if (p == PAGE_PROGRAMS) {
        load_packages();
    } else if (p == PAGE_SERVICES) {
        load_services();
    } else if (p == PAGE_TIME) {
        load_time();
    }
}

static void open_found(int i) {
    if (i < 0 || i >= found_count) return;
    int p = SETTINGS[found[i]].page;
    set_field(&search_box, "");
    show_page(p);
}

static void click(int x, int y) {
    note[0] = 0;
    int id = hit_at(x, y);
    if (id == ID_VOLUME) {
        focus = -1;
        volume_dragging = 1;
        volume_to(x);
    } else if (id >= ID_LOUD && id < ID_LOUD + SOUND_ROWS) {
        focus = -1;
        volume_dragging = 1;
        loud_dragging = id - ID_LOUD;
        volume_to(x);
    } else if (id >= ID_LOUD_MUTE && id < ID_LOUD_MUTE + SOUND_ROWS) {
        set_loud(id - ID_LOUD_MUTE, loud[id - ID_LOUD_MUTE].volume, !loud[id - ID_LOUD_MUTE].muted);
    } else if (id == ID_MICROPHONE) {
        if (set_kernel("sound.microphone", microphone == 2) == 0) load_sound();
    } else if (id == ID_MUTE) {
        set_sound(volume, !muted);
    } else if (id == ID_SOUND_TEST) {
        test_sound();
    } else if (id == ID_SOUNDS) {
        char text[8];
        int on = gui_setting("sounds", text, sizeof(text)) != 0 || atoi(text);
        if (gui_setting_set("sounds", on ? "0" : "1") == 0) gui_settings_changed();
    } else if (id == ID_SPACE_MAP) {
        gui_launch("space");
    } else if (id == ID_LIVING_PLACE) {
        gui_menu_item items[4];
        for (int i = 0; i < 4; i++) items[i] = (gui_menu_item){.label = LIVING_NAMES[i], .keys = i == living_now() ? "\xE2\x9C\x93" : NULL, .off = i == 1 && own_picture[0]};
        int k = gui_menu(win, LEFT + ROOM - 284, HEAD + 42, items, 4);
        if (k >= 0) look_set("living", k ? k : -1);
    } else if (id == ID_OWN_PICTURE) {
        char path[256], now[20];
        if (own_picture[0]) { /* there is one: what about it? */
            static const int MINUTES[] = {0, 1, 10, 60, 1440};
            static const char *const NAMES[] = {"Only this one", "Another of its folder every minute", "... every ten minutes", "... every hour", "... every day"};
            int minutes = gui_setting("wallpaper_minutes", now, sizeof(now)) == 0 ? atoi(now) : 0, each = gui_setting("wallpaper_each", now, sizeof(now)) == 0 && atoi(now);
            gui_menu_item items[9] = {{"Another picture...", NULL, ICON_PICTURE, 0}, {NULL, NULL, 0, 0}};
            for (int i = 0; i < 5; i++) items[2 + i] = (gui_menu_item){NAMES[i], minutes == MINUTES[i] ? "\xE2\x9C\x93" : NULL, 0, 0};
            items[7] = (gui_menu_item){NULL, NULL, 0, 0};
            items[8] = (gui_menu_item){"A different one on each desktop", each ? "\xE2\x9C\x93" : NULL, 0, 0};
            int k = gui_menu(win, LEFT + ROOM - 270, HEAD + 42, items, 9);
            if (k >= 2 && k <= 6) look_set("wallpaper_minutes", k == 2 ? -1 : MINUTES[k - 2]);
            if (k == 8) look_set("wallpaper_each", each ? -1 : 1);
            if (k) return;
        }
        strcpy(path, home_path("Pictures/"));
        if (!gui_choose_file(win, draw, 0, " .png .jpg .jpeg .gif .bmp .ppm .webp", path, sizeof(path))) return;
        if (strlen(path) >= sizeof(own_picture) || gui_setting_set("wallpaper", path) < 0) {
            say(C_BAD, "Could not use that picture");
        } else {
            strcpy(own_picture, path);
            gui_settings_changed();
        }
    } else if (id == ID_CLEAR) {
        clear_dragging = 1;
        clear_to(x);
    } else if (id >= ID_SERVICE) {
        focus = -1;
        id < ID_PACKAGE ? service_click(id) : package_click(id);
    } else if (id >= ID_LAYOUT && id < ID_SEEING) {
        input_click(id);
    } else if (id >= ID_ACCOUNT && id < ID_SEEING) {
        focus = -1;
        account_click(id);
    } else if (id >= ID_THEME) {
        focus = -1;
        theme_click(id);
    } else if (id >= ID_FOUND) {
        open_found(id - ID_FOUND);
    } else if (id >= ID_MODE) {
        if (id - ID_MODE < mode_count) choose_mode(modes[id - ID_MODE]);
    } else if (id >= ID_DEVICE) {
        device_pick = id - ID_DEVICE;
    } else if (id >= ID_PAGE) {
        show_page(id - ID_PAGE);
    } else if (id >= ID_AFTER && id < ID_AFTER + AFTER_COUNT) {
        int minutes = AFTER[id - ID_AFTER];
        char text[16];
        snprintf(text, sizeof(text), "%d", minutes);
        if (gui_setting_set("lock_after", minutes ? text : NULL) == 0) {
            lock_after = minutes;
            gui_settings_changed();
        }
    } else if (id >= ID_BLANK && id < ID_BLANK + 4) {
        blank_after = BLANK[id - ID_BLANK];
        char text[16];
        snprintf(text, sizeof(text), "%d", blank_after);
        if (gui_setting_set("blank_after", blank_after ? text : NULL) == 0) gui_settings_changed();
    } else if (id >= ID_BACKGROUND && id < ID_BACKGROUND + DESKTOP_BACKGROUNDS) {
        background = id - ID_BACKGROUND;
        char text[16];
        snprintf(text, sizeof(text), "%d", background);
        if (gui_setting_set("background", text) < 0) say(C_BAD, "Could not save the background");
        else {
            own_picture[0] = 0;
            gui_setting_set("wallpaper", NULL);
            gui_settings_changed();
        }
    } else if (id >= ID_FIELD && id < ID_FIELD + 10) {
        focus = id - ID_FIELD;
    } else if (page == PAGE_INPUT && id != ID_NONE) {
        focus = -1;
        input_click(id);
    } else if (page == PAGE_TIME && id != ID_NONE) {
        focus = -1;
        time_click(id);
    } else {
        focus = -1;
        switch (id) {
        case ID_DHCP: net_choice = 0; break;
        case ID_FIXED:
            net_choice = 1;
            focus = 0;
            break;
        case ID_APPLY: apply_network(); break;
        case ID_RENEW: renew(); break;
        case ID_TEST: test_connection(); break;
        case ID_AUTOSTART:
            autostart = !autostart;
            save_autostart();
            break;
        case ID_NAME_SET: set_name(); break;
        case ID_LOCK_SET: set_password(); break;
        case ID_EJECT: eject(); break;
        case ID_INDEX: index_switch(); break;
        case ID_MODE_AUTO: choose_mode("auto"); break;
        case ID_RESTART: gui_power(GUI_RESTART); break;
        case ID_SHUT_DOWN: gui_power(GUI_SHUT_DOWN); break;
        case ID_LOCK_NOW: gui_power(GUI_LOCK); break;
        case ID_KLOG: gui_launch("logview"); break;
        case ID_LOCK_REMOVE:
            if (gui_lock_set("") == 0) {
                has_password = 0;
                say(C_ACCENT, "No password: a click opens the lock screen");
                gui_settings_changed();
            }
            break;
        }
    }
}

static void type_in(Field *f, int k) {
    if (k == '\b' || k == 127 || key_types(k)) text_edit(f->text, sizeof(f->text), &f->len, k);
}

/* Returns 0 to close the window. */
static int key(int k) {
    Field *f = focused_field();
    if (k == CTRL('Q')) return 0;
    if (k == '\t') { /* the next box on this page */
        if (page == PAGE_NETWORK && net_choice == 1) focus = focus < 0 || focus >= NET_FIELDS - 1 ? 0 : focus + 1;
        else if (page == PAGE_DESKTOP) focus = focus == FOCUS_PASSWORD ? FOCUS_NAME : FOCUS_PASSWORD;
        else if (page == PAGE_TIME) focus = focus == FOCUS_DATE ? FOCUS_TIME : FOCUS_DATE;
        else if (page == PAGE_INPUT) focus = FOCUS_TRY;
        else if (page == PAGE_ACCOUNTS) focus = FOCUS_ACCOUNT;
        return 1;
    }
    if (k == CTRL('F')) {
        focus = FOCUS_SEARCH;
        return 1;
    }
    if (focus < 0 && k != ' ' && key_types(k)) focus = FOCUS_SEARCH, f = &search_box; /* typing finds a setting */
    if (focus == FOCUS_SEARCH) {
        if (k == KEY_DOWN && found_count) found_pick = (found_pick + 1) % found_count;
        else if (k == KEY_UP && found_count) found_pick = (found_pick + found_count - 1) % found_count;
        else if (k == '\n' || k == '\r') open_found(found_pick);
        else if (k == KEY_ESCAPE) {
            set_field(&search_box, "");
            focus = -1;
        } else {
            type_in(f, k);
            search();
        }
        return 1;
    }
    if (k == KEY_ESCAPE) {
        if (focus < 0) return 0;
        focus = -1;
        return 1;
    }
    if (k == '\n' || k == '\r') {
        if (focus == FOCUS_NAME) set_name();
        else if (focus == FOCUS_PASSWORD) set_password();
        else if (focus == FOCUS_ACCOUNT) account_add();
        else if (page == PAGE_NETWORK) apply_network();
        else if (page == PAGE_TIME) set_time_from_boxes();
        return 1;
    }
    if (page == PAGE_DEVICES && device_count) {
        if (k == KEY_DOWN) device_pick = device_pick + 1 < device_count ? device_pick + 1 : device_count - 1;
        if (k == KEY_UP) device_pick = device_pick > 0 ? device_pick - 1 : 0;
        if (device_pick >= device_scroll + DEVICE_ROWS) device_scroll = device_pick - DEVICE_ROWS + 1;
        if (device_pick >= 0 && device_pick < device_scroll) device_scroll = device_pick;
        return 1;
    }
    if (!f) {
        if (k == KEY_DOWN) show_page((page + 1) % PAGES);
        if (k == KEY_UP) show_page((page + PAGES - 1) % PAGES);
        return 1;
    }
    note[0] = 0;
    type_in(f, k);
    return 1;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("control: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, WH, "Control panel");
    if (!win) return 1;
    gui_want_hover(win);
    int first = PAGE_SYSTEM;
    for (int i = 0; argc > 1 && i < PAGES; i++)
        if (strcmp(argv[1], PAGE_ARGS[i]) == 0) first = i;
    if (argc > 1 && argv[1][0] == '/') first = PAGE_THEMES; /* (a theme's file: use it) */
    sample();
    show_page(first);
    if (first == PAGE_THEMES && argc > 1 && argv[1][0] == '/') open_theme(argv[1]);
    draw();
    int buttons = 0;
    u64 last = uptime_ms();
    for (;;) {
        gui_message m;
        int got = gui_next(&m, 1000);
        if (got < 0) return 0;
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_THEME) {
                load_themes();
                draw();
            }
            if (m.type == MSG_KEY) {
                if (!key(m.a)) break;
                draw();
            } else if (m.type == MSG_MOUSE) {
                int down = m.c & ~buttons;
                buttons = m.c;
                int over = m.a < 0 ? ID_NONE : hit_at(m.a, m.b);
                if (down & MOUSE_LEFT) {
                    click(m.a, m.b);
                    if (focus != FOCUS_SEARCH) set_field(&search_box, ""); /* (done searching: the pages again) */
                    hovered = ID_NONE;
                    draw();
                    hovered = hit_at(m.a, m.b); /* (what is there now) */
                    draw();
                } else if (clear_dragging && buttons & MOUSE_LEFT) {
                    clear_to(m.a);
                    draw();
                } else if (volume_dragging && buttons & MOUSE_LEFT) {
                    volume_to(m.a);
                    draw();
                } else {
                    volume_dragging = 0;
                    loud_dragging = -1;
                    if (clear_dragging) { /* (let go: now it counts) */
                        clear_dragging = 0;
                        look_set("clear", glass_clear);
                    }
                    if (over != hovered) {
                        hovered = over;
                        draw();
                    }
                }
            } else if (m.type == MSG_WHEEL && (page == PAGE_PROGRAMS || page == PAGE_SERVICES)) {
                int *top = page == PAGE_PROGRAMS ? &package_top : &service_top, most = page == PAGE_PROGRAMS ? package_count - PACKAGE_ROWS : service_count - SERVICE_ROWS;
                *top += m.c;
                if (*top > most) *top = most;
                if (*top < 0) *top = 0;
                draw();
            } else if (m.type == MSG_WHEEL && page == PAGE_DEVICES) {
                device_scroll += m.c;
                if (device_scroll > device_count - DEVICE_ROWS) device_scroll = device_count - DEVICE_ROWS;
                if (device_scroll < 0) device_scroll = 0;
                draw();
            }
        }
        if (uptime_ms() - last >= 1000) { /* once a second: the graphs and the counters */
            last = uptime_ms();
            sample();
            if (page == PAGE_SOUND) load_sound();
            if (page == PAGE_SERVICES) load_services();
            if (page == PAGE_NETWORK) {
                read_netinfo();
                if (net_choice == 0) fill_net_values(); /* (what DHCP gave, once it has) */
            }
            if (page == PAGE_SYSTEM || page == PAGE_NETWORK || page == PAGE_TIME || page == PAGE_SOUND || page == PAGE_USB || page == PAGE_STORAGE || page == PAGE_SERVICES) draw();
        }
    }
    gui_window_close(win);
    return 0;
}
