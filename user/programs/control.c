/* control - the Control panel.

   Usage: control [system | network | devices | usb | storage | display | power | input | time | desktop]

   Pages, chosen down the left side:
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
     Date and time - time zone, 12/24-hour clock, setting the date and
                time, and the time from the internet (NTP), now or at
                every start-up.
     Desktop  - background, start-up and the lock screen (what Settings
                had).
   The network settings go to the kernel through /proc/settings, which
   keeps them in /system.cfg; the desktop's in /desktop.cfg. Tab moves
   between boxes, Enter applies, Esc (or Ctrl+Q) closes. */
#include "gui.h"
#include "ntp.h"

#define W 820
#define H 580
#define SIDE 190
#define LEFT (SIDE + 26)

#define C_BG 0xF4F6FA
#define C_SIDE 0x232A3B
#define C_SIDE_ON 0x3D5A99
#define C_TEXT 0x1E2230
#define C_DIM 0x5D6578
#define C_HEAD 0x2D3A5C
#define C_LINE 0xD5DAE3
#define C_ACCENT 0x3D5A99
#define C_GOOD 0x2E8B57
#define C_BAD 0xC0392B

static gui_window *win;
static char note[120];       /* a message at the bottom, until the next click or key */
static unsigned note_color = C_ACCENT;

enum { PAGE_SYSTEM, PAGE_NETWORK, PAGE_DEVICES, PAGE_USB, PAGE_STORAGE, PAGE_DISPLAY, PAGE_POWER, PAGE_INPUT, PAGE_TIME, PAGE_DESKTOP, PAGES };
static const char *PAGE_NAMES[PAGES] = {"System", "Network", "Devices", "USB", "Storage", "Display", "Power", "Mouse and keyboard", "Date and time", "Desktop"};
static const char *PAGE_ARGS[PAGES] = {"system", "network", "devices", "usb", "storage", "display", "power", "input", "time", "desktop"};
static int page;

/* ---------------------------------------------------------------- small helpers */

/* Where clicks go: rectangles drawn this time, each with what it does. */
typedef struct {
    int x, y, w, h, id;
} Hit;
#define MAX_HITS 128
static Hit hits[MAX_HITS];
static int hit_count;

enum {
    ID_NONE,
    ID_DHCP, ID_FIXED, ID_APPLY, ID_RENEW, ID_TEST,
    ID_AUTOSTART, ID_LOCK_SET, ID_LOCK_REMOVE, ID_NAME_SET,
    ID_DELAY_DOWN, ID_DELAY_UP, ID_RATE_DOWN, ID_RATE_UP, ID_SPEED_DOWN, ID_SPEED_UP, ID_DCLICK_TEST,
    ID_ZONE_DOWN, ID_ZONE_UP, ID_CLOCK24, ID_CLOCK12, ID_TIME_SET, ID_SYNC, ID_SYNC_START, ID_EJECT,
    ID_RESTART, ID_SHUT_DOWN, ID_LOCK_NOW, ID_MODE_AUTO, ID_KLOG,
    ID_FIELD = 30,       /* + field number */
    ID_BACKGROUND = 40,  /* + background number */
    ID_AFTER = 60,       /* + choice */
    ID_DCLICK = 70,      /* + choice */
    ID_WHEEL = 80,       /* + choice */
    ID_LAYOUT = 90,      /* + layout */
    ID_BLANK = 95,       /* + choice */
    ID_PAGE = 100,       /* + page */
    ID_DEVICE = 200,     /* + row */
    ID_MODE = 300,       /* + screen mode */
};

static void hit(int x, int y, int w, int h, int id) {
    if (hit_count < MAX_HITS) hits[hit_count++] = (Hit){x, y, w, h, id};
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

static void heading(canvas *c, int y, const char *text) {
    draw_text(c, LEFT, y, text, C_HEAD);
    fill_rect(c, LEFT, y + CHAR_HEIGHT + 4, W - LEFT - 24, 1, C_LINE);
}

static void button(canvas *c, int x, int y, int w, const char *label, int id, int enabled) {
    fill_rect(c, x, y, w, 26, enabled ? C_ACCENT : C_LINE);
    int tw = (int)strlen(label) * CHAR_WIDTH;
    draw_text(c, x + (w - tw) / 2, y + 5, label, enabled ? 0xFFFFFF : C_DIM);
    if (enabled) hit(x, y, w, 26, id);
}

static void radio(canvas *c, int x, int y, const char *label, int on, int id) {
    fill_rect(c, x, y + 1, 14, 14, C_DIM);
    fill_rect(c, x + 1, y + 2, 12, 12, 0xFFFFFF);
    if (on) fill_rect(c, x + 4, y + 5, 6, 6, C_ACCENT);
    draw_text(c, x + 22, y, label, C_TEXT);
    hit(x - 2, y - 3, 26 + (int)strlen(label) * CHAR_WIDTH, 22, id);
}

/* A bar showing used out of total. */
static void bar(canvas *c, int x, int y, int w, u64 used, u64 total, unsigned color) {
    fill_rect(c, x, y, w, 12, C_LINE);
    if (total) fill_rect(c, x, y, (int)((u64)w * (used > total ? total : used) / total), 12, color);
}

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
static const char *NET_LABELS[NET_FIELDS] = {"Address", "Mask", "Gateway", "DNS server"};
static Field password = {"", 0, 1};
static Field date_box, time_box, try_box, name_box;
static int focus = -1; /* a field number (ID_FIELD + n), or -1 */
#define FOCUS_DATE 5
#define FOCUS_TIME 6
#define FOCUS_TRY 7
#define FOCUS_NAME 8
#define FOCUS_PASSWORD 9

static Field *focused_field(void) {
    if (focus == FOCUS_PASSWORD) return &password;
    if (focus == FOCUS_NAME) return &name_box;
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
    fill_rect(c, x, y, w, 26, on ? C_ACCENT : C_LINE);
    fill_rect(c, x + 1, y + 1, w - 2, 24, enabled ? 0xFFFFFF : 0xECEFF4);
    if (f->secret) {
        for (int i = 0; i < f->len && 10 + i * 12 < w - 12; i++) fill_rect(c, x + 8 + i * 12, y + 9, 8, 8, C_TEXT);
    } else {
        draw_text(c, x + 8, y + 5, f->text, enabled ? C_TEXT : C_DIM);
    }
    if (on) fill_rect(c, x + 8 + (f->secret ? f->len * 12 : f->len * CHAR_WIDTH), y + 5, 2, 16, C_ACCENT);
    if (enabled) hit(x, y, w, 26, ID_FIELD + which);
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
    fill_rect(c, x, y, w, h, 0x1B2130);
    for (int k = 1; k < 4; k++) fill_rect(c, x, y + h * k / 4, w, 1, 0x2A3144);
    int step = w / HISTORY;
    for (int i = 0; i < HISTORY; i++) {
        int v = history[i], bh = v * (h - 2) / 100;
        if (bh) fill_rect(c, x + i * step, y + h - 1 - bh, step > 1 ? step - 1 : 1, bh, color);
    }
    char label[48];
    snprintf(label, sizeof(label), "%s  %d%%", title, history[HISTORY - 1]);
    draw_text(c, x + 8, y + 6, label, 0xFFFFFF);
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
    draw_text_scaled(c, LEFT, 22, "RDX", 3, C_HEAD);
    char line[160], a[32], b[32];
    snprintf(line, sizeof(line), "version %s - a from-scratch x86_64 kernel in Rust", info.version);
    draw_text(c, LEFT + 92, 36, line, C_DIM);

    heading(c, 90, "This computer");
    int y = 120;
    u64 up = info.uptime_ms / 1000;
    snprintf(line, sizeof(line), "Processors: %d        Up for %dh %02dm %02ds", (int)info.cpus, (int)(up / 3600), (int)(up / 60 % 60), (int)(up % 60));
    draw_text(c, LEFT, y, line, C_TEXT);
    y += 24;
    human_bytes(info.mem_used, a, sizeof(a));
    human_bytes(info.mem_total, b, sizeof(b));
    snprintf(line, sizeof(line), "Memory: %s used of %s", a, b);
    draw_text(c, LEFT, y, line, C_TEXT);
    bar(c, LEFT + 330, y + 2, 230, info.mem_used, info.mem_total, C_ACCENT);
    y += 24;
    if (info.disk_capacity) {
        human_bytes(info.disk_used, a, sizeof(a));
        human_bytes(info.disk_capacity, b, sizeof(b));
        snprintf(line, sizeof(line), "RDX disk: %s used of %s", a, b);
        draw_text(c, LEFT, y, line, C_TEXT);
        bar(c, LEFT + 330, y + 2, 230, info.disk_used, info.disk_capacity, C_GOOD);
    } else {
        draw_text(c, LEFT, y, "RDX disk: none (new files are lost when RDX restarts)", C_TEXT);
    }
    y += 24;
    human_bytes(info.file_bytes, a, sizeof(a));
    snprintf(line, sizeof(line), "Files: %d, %s", (int)info.file_count, a);
    draw_text(c, LEFT, y, line, C_TEXT);
    y += 24;
    line_of("/proc/display", NULL, line, sizeof(line));
    draw_text(c, LEFT, y, line, C_TEXT);
    y += 24;
    line_of("/proc/cpu", "model:", line, sizeof(line));
    if (strncmp(line, "model:", 6) == 0) {
        char *m = line + 6;
        while (*m == ' ') m++;
        char shown[80];
        snprintf(shown, sizeof(shown), "Processor: %s", m);
        draw_text(c, LEFT, y, shown, C_TEXT);
    }

    heading(c, 300, "The last minute");
    graph(c, LEFT, 332, 270, 130, cpu_history, 0x5B8DEF, "Processors busy");
    graph(c, LEFT + 300, 332, 270, 130, mem_history, 0x4CAF7A, "Memory used");
    draw_text(c, LEFT, 474, "(one bar a second; the newest on the right)", C_DIM);
    button(c, LEFT, 500, 140, "Kernel log", ID_KLOG, 1);
    draw_text(c, LEFT + 156, 505, "what RDX itself reported, since it started", C_DIM);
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
            if ((i == 0 || net_field[i].len) && !is_address(net_field[i].text)) {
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
    if (file_write("/proc/settings", text, strlen(text)) < 0) {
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
    if (file_write("/proc/settings", text, strlen(text)) < 0) say(C_BAD, "Could not renew the address");
    else say(C_ACCENT, "Asking the DHCP server for an address...");
    read_netinfo();
}

/* Test connection: the gateway answers a ping; a name can be looked up;
   a web server can be reached. Each step is shown as it finishes. */
static void draw(void);

static void test_step(int i, int ok, const char *text) {
    snprintf(test_result[i], sizeof(test_result[i]), "%s  %s", ok ? "ok    " : "failed", text);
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
        draw_text(c, LEFT, 52, "No network adapter that RDX has a driver for was found.", C_TEXT);
        draw_text(c, LEFT, 72, "(RDX drives Intel e1000 adapters; see the Devices page.)", C_DIM);
        return;
    }
    char mac[32], link[16], driver[16];
    value_of(netinfo, "mac", mac, sizeof(mac));
    value_of(netinfo, "link", link, sizeof(link));
    value_of(netinfo, "driver", driver, sizeof(driver));
    draw_text(c, LEFT, 52, v, C_TEXT);
    snprintf(line, sizeof(line), "Hardware address %s    driver %s    link", mac, driver);
    draw_text(c, LEFT, 72, line, C_DIM);
    int lx = LEFT + (int)strlen(line) * CHAR_WIDTH + 8;
    int up = strcmp(link, "up") == 0;
    fill_rect(c, lx, 76, 9, 9, up ? C_GOOD : C_BAD);
    draw_text(c, lx + 14, 72, up ? "up" : "down (no cable?)", up ? C_GOOD : C_BAD);

    heading(c, 104, "Address");
    radio(c, LEFT, 134, "Automatic (DHCP)", net_choice == 0, ID_DHCP);
    radio(c, LEFT + 200, 134, "Fixed address", net_choice == 1, ID_FIXED);
    char state[16];
    value_of(netinfo, "state", state, sizeof(state));
    value_of(netinfo, "address", v, sizeof(v));
    if (strcmp(state, "ready") == 0) snprintf(line, sizeof(line), "In use: %s", v);
    else snprintf(line, sizeof(line), "Waiting for an address...");
    draw_text(c, LEFT + 380, 134, line, strcmp(state, "ready") == 0 ? C_GOOD : C_DIM);
    for (int i = 0; i < NET_FIELDS; i++) {
        int y = 164 + i * 32;
        draw_text(c, LEFT, y + 5, NET_LABELS[i], C_TEXT);
        draw_field(c, LEFT + 110, y, 200, &net_field[i], i, net_choice == 1);
    }
    button(c, LEFT + 340, 164, 150, "Apply", ID_APPLY, 1);
    button(c, LEFT + 340, 196, 150, "Renew address", ID_RENEW, net_choice == 0);
    draw_text(c, LEFT + 340, 234, net_choice ? "Gateway and DNS may" : "DHCP fills these in.", C_DIM);
    draw_text(c, LEFT + 340, 252, net_choice ? "be left empty." : "", C_DIM);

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
    snprintf(line, sizeof(line), "Sent:     %s packets, %s   (now %s/s)", sp, sb, ro);
    draw_text(c, LEFT, 330, line, C_TEXT);
    snprintf(line, sizeof(line), "Received: %s packets, %s   (now %s/s)", rp, rb, ri);
    draw_text(c, LEFT, 350, line, C_TEXT);
    int neighbours = 0;
    for (const char *p = strstr(netinfo, "arp="); p; p = strstr(p + 4, "arp=")) neighbours++;
    value_of(netinfo, "sockets", v, sizeof(v));
    snprintf(line, sizeof(line), "Open connections: %s    Known machines nearby: %d", v, neighbours);
    draw_text(c, LEFT, 370, line, C_DIM);

    heading(c, 404, "Test connection");
    button(c, LEFT, 434, 120, "Test", ID_TEST, 1);
    for (int i = 0; i < 3; i++)
        if (test_result[i][0]) draw_text(c, LEFT + 136, 438 + i * 20, test_result[i], test_color[i]);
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
    draw_text(c, LEFT, 52, "Kind", C_DIM);
    draw_text(c, LEFT + 208, 52, "Device", C_DIM);
    draw_text(c, LEFT + 464, 52, "Driver", C_DIM);
    for (int r = 0; r < DEVICE_ROWS && device_scroll + r < device_count; r++) {
        int i = device_scroll + r, y = DEVICE_TOP + r * DEVICE_ROW;
        const Device *d = &devices[i];
        if (i == device_pick) fill_rect(c, LEFT - 6, y - 3, W - LEFT - 12, DEVICE_ROW, 0xCFE0FF);
        draw_text(c, LEFT, y, d->kind, C_TEXT);
        char name[80];
        snprintf(name, sizeof(name), "%s %s", d->maker, d->name);
        if (strlen(name) > 31) strcpy(name + 29, "..");
        draw_text(c, LEFT + 208, y, name, C_TEXT);
        int none = strcmp(d->driver, "none") == 0;
        draw_text(c, LEFT + 464, y, none ? "no driver" : d->driver, none ? C_DIM : C_GOOD);
        hit(LEFT - 6, y - 3, W - LEFT - 12, DEVICE_ROW, ID_DEVICE + i);
    }
    if (device_count > DEVICE_ROWS) draw_text(c, LEFT, DEVICE_TOP + DEVICE_ROWS * DEVICE_ROW, "(the wheel scrolls)", C_DIM);
    int y = 448;
    fill_rect(c, LEFT, y - 10, W - LEFT - 24, 1, C_LINE);
    if (device_pick < 0) {
        draw_text(c, LEFT, y, "Click a device to see more about it.", C_DIM);
        return;
    }
    const Device *d = &devices[device_pick];
    snprintf(line, sizeof(line), "%s %s", d->maker, d->name[0] ? d->name : "(a device RDX has no name for)");
    draw_text(c, LEFT, y, line, C_TEXT);
    snprintf(line, sizeof(line), "Slot %s    vendor:device %s    class %s", d->slot, d->ids, d->cls);
    draw_text(c, LEFT, y + 20, line, C_DIM);
    if (strcmp(d->driver, "none") == 0) snprintf(line, sizeof(line), "RDX has no driver for this %s.", d->kind);
    else if (strcmp(d->driver, "framebuffer") == 0) snprintf(line, sizeof(line), "RDX draws on the screen the firmware set up (no driver of its own).");
    else snprintf(line, sizeof(line), "Run by RDX's %s driver.", d->driver);
    draw_text(c, LEFT, y + 40, line, strcmp(d->driver, "none") == 0 ? C_DIM : C_GOOD);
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

/* Text cut to fit `chars` characters, with ".." at the end if cut. */
static void fit(char *text, int chars) {
    if ((int)strlen(text) > chars) strcpy(text + chars - 2, "..");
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
    if (file_write("/proc/settings", text, strlen(text)) < 0) {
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
            fill_rect(c, LEFT, y, 6, 54, kind_color(f[6]));
            char name[96];
            if (strcmp(f[5], "-") == 0) snprintf(name, sizeof(name), "A USB device RDX has no name for");
            else if (strcmp(f[4], "-") == 0 || strncmp(f[5], f[4], strlen(f[4])) == 0) snprintf(name, sizeof(name), "%s", f[5]);
            else snprintf(name, sizeof(name), "%s %s", f[4], f[5]);
            fit(name, 52);
            draw_text(c, LEFT + 16, y + 2, name, C_TEXT);
            char kind[24];
            snprintf(kind, sizeof(kind), "%s", f[6]);
            kind[0] = (char)(kind[0] - 32 * (kind[0] >= 'a' && kind[0] <= 'z'));
            draw_text(c, W - 24 - (int)strlen(kind) * CHAR_WIDTH, y + 2, kind, kind_color(f[6]));
            snprintf(line, sizeof(line), "%s", f[7]);
            fit(line, 60);
            draw_text(c, LEFT + 16, y + 20, line, strcmp(f[6], "error") == 0 ? C_BAD : C_GOOD);
            snprintf(line, sizeof(line), "Port %s    %s    %s    controller %s", f[1], f[2], f[3], f[0]);
            draw_text(c, LEFT + 16, y + 38, line, C_DIM);
            if (strcmp(f[6], "drive") == 0 && in_use && strstr(f[7], "in use")) {
                button(c, W - 120, y + 26, 96, "Eject", ID_EJECT, 1);
            } else if (strcmp(f[6], "drive") == 0 && ejected) {
                draw_text(c, W - 130, y + 30, "safe to unplug", C_GOOD);
            }
            y += 66;
        }
        if (!end) break;
        row = end + 1;
    }
    if (count == 0) draw_text(c, LEFT, y, "Nothing is plugged in (or the USB driver is still starting).", C_DIM);
    fill_rect(c, LEFT, H - 112, W - LEFT - 24, 1, C_LINE);
    draw_text(c, LEFT, H - 100, "RDX drives USB keyboards, mice, QEMU's tablet and drives (flash", C_DIM);
    draw_text(c, LEFT, H - 84, "drives, external disks). Hubs are not supported yet: plug devices", C_DIM);
    draw_text(c, LEFT, H - 68, "straight into the computer. The list follows plugging and unplugging.", C_DIM);
    free(text);
    free(disks);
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
    for (char *row = text; *row && y < H - 150;) {
        char *end = strchr(row, '\n');
        if (end) *end = 0;
        char *f[6];
        if (split_tabs(row, f, 6) == 6) {
            /* f: kind, place, model, bytes, state, layout */
            int in_use = strcmp(f[4], "in use") == 0;
            int rdx = in_use || strcmp(f[4], "RDX disk, not in use") == 0 || strcmp(f[4], "ejected") == 0;
            fill_rect(c, LEFT, y, 6, in_use ? 80 : 58, in_use ? C_GOOD : rdx ? C_ACCENT : C_LINE);
            char size[24];
            u64 bytes = 0;
            for (const char *d = f[3]; *d >= '0' && *d <= '9'; d++) bytes = bytes * 10 + (u64)(*d - '0');
            human_bytes(bytes, size, sizeof(size));
            snprintf(line, sizeof(line), "%s  (%s, %s)", f[2], f[1], size);
            draw_text(c, LEFT + 16, y + 2, line, C_TEXT);
            snprintf(line, sizeof(line), "%s", f[5]);
            fit(line, 70);
            draw_text(c, LEFT + 16, y + 20, line, C_DIM);
            const char *what = in_use ? "RDX's disk: your files are saved here"
                               : strcmp(f[4], "ejected") == 0 ? "RDX's disk, ejected: safe to unplug"
                               : rdx ? "An RDX disk, not in use (another one is)"
                                     : "Not an RDX disk: RDX only reads it, to show what is on it";
            draw_text(c, LEFT + 16, y + 38, what, in_use ? C_GOOD : rdx ? C_ACCENT : C_DIM);
            if (in_use) {
                bar(c, LEFT + 16, y + 60, 220, info.disk_used, info.disk_capacity, C_ACCENT);
                char used[24], total[24];
                human_bytes(info.disk_used, used, sizeof(used));
                human_bytes(info.disk_capacity, total, sizeof(total));
                snprintf(line, sizeof(line), "%s of %s used", used, total);
                draw_text(c, LEFT + 250, y + 56, line, C_TEXT);
                if (strcmp(f[0], "USB") == 0) button(c, W - 120, y + 50, 96, "Eject", ID_EJECT, 1);
            }
            y += in_use ? 98 : 74;
        }
        if (!end) break;
        row = end + 1;
    }
    if (count == 0) draw_text(c, LEFT, y, "No disks were found.", C_DIM);
    fill_rect(c, LEFT, H - 136, W - LEFT - 24, 1, C_LINE);
    draw_text(c, LEFT, H - 124, "RDX only ever writes to a disk that starts with its own signature", C_DIM);
    draw_text(c, LEFT, H - 108, "(RDXDISK1); every other disk, like one with Windows or Linux on it,", C_DIM);
    draw_text(c, LEFT, H - 92, "is left as it is. run.cmd and build.cmd make RDX disks. Half of an", C_DIM);
    draw_text(c, LEFT, H - 76, "RDX disk holds your files; the other half the copy before the last save.", C_DIM);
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
    if (file_write("/proc/settings", text, strlen(text)) < 0) {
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
    draw_text(c, LEFT, 52, line, C_TEXT);
    if (mode_wanted[0]) {
        char wh[24];
        snprintf(wh, sizeof(wh), "%s", mode_wanted);
        char *space = strchr(wh, ' ');
        if (space) *space = 0;
        int missing = strstr(mode_wanted, "missing") != NULL;
        snprintf(line, sizeof(line), missing ? "The RDX disk asked for %s, which the firmware does not offer" : "(%s, as chosen here)", wh);
        draw_text(c, LEFT + 180, 52, line, missing ? C_BAD : C_DIM);
    }

    heading(c, 84, "Mode from the next start");
    int auto_on = strcmp(mode_setting, "auto") == 0;
    fill_rect(c, LEFT, 114, 270, 26, auto_on ? C_ACCENT : C_LINE);
    draw_text(c, LEFT + 10, 119, "The firmware's choice", auto_on ? 0xFFFFFF : C_TEXT);
    hit(LEFT, 114, 270, 26, ID_MODE_AUTO);
    for (int i = 0; i < mode_count; i++) {
        int x = LEFT + (i % 4) * 142, y = 150 + (i / 4) * 32;
        int on = strcmp(modes[i], mode_setting) == 0;
        fill_rect(c, x, y, 134, 26, on ? C_ACCENT : i == mode_current ? 0xCFE0FF : C_LINE);
        int tw = (int)strlen(modes[i]) * CHAR_WIDTH;
        draw_text(c, x + (134 - tw) / 2, y + 5, modes[i], on ? 0xFFFFFF : C_TEXT);
        hit(x, y, 134, 26, ID_MODE + i);
    }
    if (mode_count == 0) draw_text(c, LEFT, 152, "The firmware offered no modes RDX can use.", C_DIM);
    int y = 150 + ((mode_count + 3) / 4) * 32 + 14;
    button(c, LEFT, y, 140, "Restart now", ID_RESTART, 1);
    draw_text(c, LEFT + 156, y + 5, "(the light blue one is in use now)", C_DIM);
    fill_rect(c, LEFT, H - 104, W - LEFT - 24, 1, C_LINE);
    draw_text(c, LEFT, H - 92, "These are the modes the computer's firmware offers. RDX picks one", C_DIM);
    draw_text(c, LEFT, H - 76, "before it starts, so a change needs a restart. The choice is kept in", C_DIM);
    draw_text(c, LEFT, H - 60, "the RDX disk's first sector; nothing is written to the firmware.", C_DIM);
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
    draw_text(c, LEFT, 92, "Windows are closed first, as with the start menu. Files are saved", C_DIM);
    draw_text(c, LEFT, 108, "as they change, so nothing is lost.", C_DIM);

    heading(c, 144, "When the computer is not used");
    draw_text(c, LEFT, 179, "Screen black after", C_TEXT);
    int chosen = 0;
    for (int i = 0; i < 4; i++)
        if (BLANK[i] == blank_after) chosen = i;
    for (int i = 0; i < 4; i++) {
        int on = i == chosen, x = LEFT + 170 + i * 92;
        fill_rect(c, x, 174, 86, 26, on ? C_ACCENT : C_LINE);
        int tw = (int)strlen(BLANK_NAMES[i]) * CHAR_WIDTH;
        draw_text(c, x + (86 - tw) / 2, 179, BLANK_NAMES[i], on ? 0xFFFFFF : C_TEXT);
        hit(x, 174, 86, 26, ID_BLANK + i);
    }
    draw_text(c, LEFT, 214, "(a key or the mouse brings it back; locking after a while is on the", C_DIM);
    draw_text(c, LEFT, 230, "Desktop page)", C_DIM);

    heading(c, 266, "Battery");
    draw_text(c, LEFT, 296, "RDX cannot read a laptop's battery yet: that needs ACPI's own", C_DIM);
    draw_text(c, LEFT, 312, "language (AML), which RDX does not run.", C_DIM);
    draw_text(c, LEFT, 340, "When nothing is running, the processors halt until the next interrupt.", C_DIM);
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
    if (file_write("/proc/settings", text, strlen(text)) < 0) {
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
    fill_rect(c, x + 34, y, 130, 26, 0xFFFFFF);
    fill_rect(c, x + 34, y + 25, 130, 1, C_LINE);
    int tw = (int)strlen(value) * CHAR_WIDTH;
    draw_text(c, x + 34 + (130 - tw) / 2, y + 5, value, C_TEXT);
    button(c, x + 168, y, 30, "+", up, 1);
}

/* Buttons for a few choices, the chosen one lit. */
static void choices(canvas *c, int x, int y, const char **names, int count, int chosen, int id) {
    for (int i = 0; i < count; i++) {
        int on = i == chosen;
        fill_rect(c, x + i * 92, y, 86, 26, on ? C_ACCENT : C_LINE);
        int tw = (int)strlen(names[i]) * CHAR_WIDTH;
        draw_text(c, x + i * 92 + (86 - tw) / 2, y + 5, names[i], on ? 0xFFFFFF : C_TEXT);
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
#define LAYOUTS 5
static const char *LAYOUT_ARGS[LAYOUTS] = {"us", "uk", "de", "fr", "dvorak"};
static const char *LAYOUT_NAMES[LAYOUTS] = {"US", "UK", "German", "French", "Dvorak"};
static int layout;

static void load_input(void) {
    char *settings = slurp("/proc/settings");
    char v[16];
    value_of(settings, "input.layout", v, sizeof(v));
    free(settings);
    layout = 0;
    for (int i = 0; i < LAYOUTS; i++)
        if (strcmp(v, LAYOUT_ARGS[i]) == 0) layout = i;
    repeat_delay = kernel_setting("input.repeat_delay", 400);
    repeat_rate = kernel_setting("input.repeat_rate", 25);
    pointer_speed = kernel_setting("input.pointer_speed", 100);
    dclick_ms = gui_setting("double_click_ms", v, sizeof(v)) == 0 ? atoi(v) : 450;
    wheel_speed = gui_setting("wheel_speed", v, sizeof(v)) == 0 ? atoi(v) : 1;
}

static void draw_input(canvas *c) {
    char v[48];
    heading(c, 22, "Keyboard");
    draw_text(c, LEFT, 61, "Layout", C_TEXT);
    choices(c, LEFT + 100, 56, LAYOUT_NAMES, LAYOUTS, layout, ID_LAYOUT);
    draw_text(c, LEFT, 97, "Repeat delay", C_TEXT);
    snprintf(v, sizeof(v), "%d ms", repeat_delay);
    stepper(c, LEFT + 150, 92, v, ID_DELAY_DOWN, ID_DELAY_UP);
    draw_text(c, LEFT + 370, 97, "(then a held key repeats)", C_DIM);
    draw_text(c, LEFT, 133, "Repeat rate", C_TEXT);
    snprintf(v, sizeof(v), "%d a second", repeat_rate);
    stepper(c, LEFT + 150, 128, v, ID_RATE_DOWN, ID_RATE_UP);
    draw_text(c, LEFT, 169, "Try it here", C_TEXT);
    draw_field(c, LEFT + 150, 164, 380, &try_box, FOCUS_TRY, 1);
    draw_text(c, LEFT + 150, 196, "(click the box, then type or hold a key down)", C_DIM);

    heading(c, 228, "Mouse");
    draw_text(c, LEFT, 267, "Pointer speed", C_TEXT);
    snprintf(v, sizeof(v), "%d %%", pointer_speed);
    stepper(c, LEFT + 150, 262, v, ID_SPEED_DOWN, ID_SPEED_UP);
    draw_text(c, LEFT + 370, 260, "(for a mouse; a tablet", C_DIM);
    draw_text(c, LEFT + 370, 276, "says where it goes)", C_DIM);
    draw_text(c, LEFT, 309, "Double-click", C_TEXT);
    int chosen = dclick_ms >= 600 ? 0 : dclick_ms >= 400 ? 1 : 2;
    choices(c, LEFT + 150, 304, DCLICK_NAMES, 3, chosen, ID_DCLICK);
    int bx = LEFT + 440, by = 298;
    fill_rect(c, bx, by, 130, 38, test_click_seen ? C_GOOD : C_DIM);
    draw_text(c, bx + 10, by + 3, test_click_seen ? "Seen! Again" : "Double-click", 0xFFFFFF);
    draw_text(c, bx + 10, by + 19, test_click_seen ? "to reset." : "this box", 0xFFFFFF);
    hit(bx, by, 130, 38, ID_DCLICK_TEST);
    draw_text(c, LEFT, 355, "Wheel", C_TEXT);
    choices(c, LEFT + 150, 350, WHEEL_NAMES, 3, wheel_speed - 1, ID_WHEEL);
    draw_text(c, LEFT, 400, "Changes take effect at once and are kept for the next boot.", C_DIM);
    draw_text(c, LEFT, 418, "Letters outside ASCII (like the German umlauts) do not type yet.", C_DIM);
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
        } else if (id >= ID_LAYOUT && id < ID_LAYOUT + LAYOUTS) {
            char text[32];
            snprintf(text, sizeof(text), "input.layout=%s\n", LAYOUT_ARGS[id - ID_LAYOUT]);
            if (file_write("/proc/settings", text, strlen(text)) < 0) say(C_BAD, "Could not change the layout");
            else layout = id - ID_LAYOUT;
        } else if (id >= ID_WHEEL && id < ID_WHEEL + 3) {
            wheel_speed = id - ID_WHEEL + 1;
            set_desktop("wheel_speed", wheel_speed);
        }
    }
}

/* ---------------------------------------------------------------- Date and time */

static int zone, clock_24 = 1, sync_at_start;
static char sync_text[100];
static unsigned sync_color = C_DIM;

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
    if (file_write("/startup.rc", out, at) < 0) say(C_BAD, "Could not change startup.rc");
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
    draw_text_scaled(c, LEFT, 22, shown, 3, C_HEAD);
    now[10] = 0;
    char z[16], utc[20];
    zone_text(z, sizeof(z), zone);
    format_time(time_now(), utc);
    snprintf(line, sizeof(line), "%s (%s)    UTC: %s", now, z, utc + 11);
    draw_text(c, LEFT, 78, line, C_DIM);

    heading(c, 110, "Time zone");
    stepper(c, LEFT, 140, z, ID_ZONE_DOWN, ID_ZONE_UP);
    draw_text(c, LEFT + 220, 136, "Steps of half an hour. RDX takes the computer's", C_DIM);
    draw_text(c, LEFT + 220, 152, "hardware clock to be UTC.", C_DIM);

    heading(c, 184, "Clock");
    radio(c, LEFT, 214, "24-hour (14:05)", clock_24, ID_CLOCK24);
    radio(c, LEFT + 220, 214, "12-hour (2:05 pm)", !clock_24, ID_CLOCK12);

    heading(c, 250, "Set the date and time");
    draw_text(c, LEFT, 285, "Date", C_TEXT);
    draw_field(c, LEFT + 50, 280, 120, &date_box, FOCUS_DATE, 1);
    draw_text(c, LEFT + 190, 285, "Time", C_TEXT);
    draw_field(c, LEFT + 240, 280, 80, &time_box, FOCUS_TIME, 1);
    button(c, LEFT + 336, 280, 70, "Set", ID_TIME_SET, 1);
    draw_text(c, LEFT, 314, "Like 2026-12-31 and 14:05, in the zone above; kept until the next boot.", C_DIM);

    heading(c, 346, "Internet time");
    button(c, LEFT, 376, 120, "Sync now", ID_SYNC, 1);
    if (sync_text[0]) draw_text(c, LEFT + 136, 381, sync_text, sync_color);
    fill_rect(c, LEFT, 418, 18, 18, C_DIM);
    fill_rect(c, LEFT + 1, 419, 16, 16, 0xFFFFFF);
    if (sync_at_start) fill_rect(c, LEFT + 4, 422, 10, 10, C_ACCENT);
    draw_text(c, LEFT + 28, 419, "Set the time from the internet at each start-up", C_TEXT);
    hit(LEFT - 2, 416, 30 + 48 * CHAR_WIDTH, 22, ID_SYNC_START);
    draw_text(c, LEFT + 28, 439, "(runs timesync from startup.rc; pool.ntp.org, over UDP)", C_DIM);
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

static int background, autostart = 1, lock_after, has_password;
static const unsigned BACKGROUNDS[DESKTOP_BACKGROUNDS][2] = {
    {0x121830, 0x3A2262}, {0x0F3B5F, 0x1C7C8C}, {0x13301F, 0x3E6B3A},
    {0x3B1E40, 0xC2664A}, {0x1E2024, 0x4A4F59}, {0x4C6EA8, 0xD9A9B8},
    {0x0A3C78, 0x3F9BD0},
};
static const char *BACKGROUND_NAMES[DESKTOP_BACKGROUNDS] = {"Midnight", "Ocean", "Forest", "Sunset", "Graphite", "Dawn", "Harmony"};
static const int AFTER[] = {0, 5, 15, 30};
static const char *AFTER_NAMES[] = {"Never", "5 min", "15 min", "30 min"};
#define AFTER_COUNT 4

static void load_desktop(void) {
    char text[64];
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
    if (file_write("/startup.rc", out, at) < 0) say(C_BAD, "Could not change startup.rc");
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

static unsigned mix(unsigned a, unsigned b, int t) {
    unsigned out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int x = (int)(a >> shift & 255), y = (int)(b >> shift & 255);
        out |= (unsigned)(x + (y - x) * t / 255) << shift;
    }
    return out;
}

static void draw_desktop(canvas *c) {
    heading(c, 22, "Background");
    for (int i = 0; i < DESKTOP_BACKGROUNDS; i++) {
        int x = LEFT + i * 82, y = 56;
        if (i == background) fill_rect(c, x - 3, y - 3, 78, 54, C_ACCENT);
        for (int k = 0; k < 48; k++) fill_rect(c, x, y + k, 72, 1, mix(BACKGROUNDS[i][0], BACKGROUNDS[i][1], k * 255 / 48));
        int tw = (int)strlen(BACKGROUND_NAMES[i]) * CHAR_WIDTH;
        draw_text(c, x + (72 - tw) / 2, y + 56, BACKGROUND_NAMES[i], i == background ? C_ACCENT : C_DIM);
        hit(x, y, 72, 72, ID_BACKGROUND + i);
    }

    heading(c, 150, "Start-up");
    fill_rect(c, LEFT, 184, 18, 18, C_DIM);
    fill_rect(c, LEFT + 1, 185, 16, 16, 0xFFFFFF);
    if (autostart) fill_rect(c, LEFT + 4, 188, 10, 10, C_ACCENT);
    draw_text(c, LEFT + 28, 185, "Start the desktop when RDX boots", C_TEXT);
    draw_text(c, LEFT + 28, 205, "(off: RDX starts in the text console; type desktop there)", C_DIM);
    hit(LEFT - 2, 182, 30 + 33 * CHAR_WIDTH, 22, ID_AUTOSTART);

    heading(c, 244, "Lock screen");
    draw_text(c, LEFT, 279, "Password:", C_TEXT);
    draw_field(c, LEFT + 90, 274, 220, &password, FOCUS_PASSWORD, 1);
    button(c, LEFT + 320, 274, 60, "Set", ID_LOCK_SET, 1);
    button(c, LEFT + 390, 274, 80, "Remove", ID_LOCK_REMOVE, has_password);
    draw_text(c, LEFT, 308, has_password ? "A password is set." : "No password: a click opens the lock screen.", C_DIM);
    draw_text(c, LEFT, 341, "Lock after:", C_TEXT);
    for (int i = 0; i < AFTER_COUNT; i++) {
        int x = LEFT + 100 + i * 88, on = lock_after == AFTER[i];
        fill_rect(c, x, 336, 80, 26, on ? C_ACCENT : C_LINE);
        int tw = (int)strlen(AFTER_NAMES[i]) * CHAR_WIDTH;
        draw_text(c, x + (80 - tw) / 2, 341, AFTER_NAMES[i], on ? 0xFFFFFF : C_TEXT);
        hit(x, 336, 80, 26, ID_AFTER + i);
    }
    draw_text(c, LEFT, 379, "Your name:", C_TEXT);
    draw_field(c, LEFT + 100, 374, 210, &name_box, FOCUS_NAME, 1);
    button(c, LEFT + 320, 374, 60, "Set", ID_NAME_SET, 1);
    draw_text(c, LEFT, 414, "Only a salted hash of the password is kept. The lock guards the", C_DIM);
    draw_text(c, LEFT, 432, "desktop, not the disk: the files on it are not encrypted.", C_DIM);
}

/* ---------------------------------------------------------------- the window */

static void draw(void) {
    canvas *c = &win->pixels;
    hit_count = 0;
    fill_rect(c, 0, 0, W, H, C_BG);
    fill_rect(c, 0, 0, SIDE, H, C_SIDE);
    draw_text(c, 20, 18, "Control panel", 0xFFFFFF);
    for (int i = 0; i < PAGES; i++) {
        int y = 56 + i * 40;
        if (i == page) fill_rect(c, 0, y, SIDE, 36, C_SIDE_ON);
        draw_text(c, 24, y + 10, PAGE_NAMES[i], i == page ? 0xFFFFFF : 0xB8C2D8);
        hit(0, y, SIDE, 36, ID_PAGE + i);
    }
    if (page == PAGE_SYSTEM) draw_system(c);
    else if (page == PAGE_NETWORK) draw_network(c);
    else if (page == PAGE_DEVICES) draw_devices(c);
    else if (page == PAGE_USB) draw_usb(c);
    else if (page == PAGE_STORAGE) draw_storage(c);
    else if (page == PAGE_DISPLAY) draw_display(c);
    else if (page == PAGE_POWER) draw_power(c);
    else if (page == PAGE_INPUT) draw_input(c);
    else if (page == PAGE_TIME) draw_time(c);
    else draw_desktop(c);
    if (note[0]) {
        fill_rect(c, SIDE, H - 34, W - SIDE, 34, 0xE6EAF2);
        draw_text(c, LEFT, H - 25, note, note_color);
    }
    gui_update(win, 0, 0, W, H);
}

static void show_page(int p) {
    page = p;
    focus = -1;
    note[0] = 0;
    if (p == PAGE_NETWORK) {
        read_netinfo();
        fill_net_fields();
    } else if (p == PAGE_DEVICES) {
        read_devices();
    } else if (p == PAGE_DESKTOP) {
        load_desktop();
    } else if (p == PAGE_DISPLAY) {
        load_display();
    } else if (p == PAGE_POWER) {
        load_power();
    } else if (p == PAGE_INPUT) {
        load_input();
    } else if (p == PAGE_TIME) {
        load_time();
    }
}

static void click(int x, int y) {
    note[0] = 0;
    int id = hit_at(x, y);
    if (id >= ID_MODE) {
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
        else gui_settings_changed();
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

/* Returns 0 to close the window. */
static int key(int k) {
    Field *f = focused_field();
    if (k == CTRL('Q')) return 0;
    if (k == '\t') { /* the next box on this page */
        if (page == PAGE_NETWORK && net_choice == 1) focus = focus < 0 || focus >= NET_FIELDS - 1 ? 0 : focus + 1;
        else if (page == PAGE_DESKTOP) focus = focus == FOCUS_PASSWORD ? FOCUS_NAME : FOCUS_PASSWORD;
        else if (page == PAGE_TIME) focus = focus == FOCUS_DATE ? FOCUS_TIME : FOCUS_DATE;
        else if (page == PAGE_INPUT) focus = FOCUS_TRY;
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
    if (!f) return 1;
    note[0] = 0;
    if (k == '\b' || k == 127) {
        if (f->len) f->text[--f->len] = 0;
    } else if (k >= 32 && k < 127 && f->len < (int)sizeof(f->text) - 1) {
        f->text[f->len++] = (char)k;
        f->text[f->len] = 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (gui_connect() < 0) {
        printf("control: the desktop is not running (start it with: desktop)\n");
        return 1;
    }
    win = gui_window_new(W, H, "Control panel");
    if (!win) return 1;
    int first = PAGE_SYSTEM;
    for (int i = 0; argc > 1 && i < PAGES; i++)
        if (strcmp(argv[1], PAGE_ARGS[i]) == 0) first = i;
    sample();
    show_page(first);
    draw();
    int buttons = 0;
    u64 last = uptime_ms();
    for (;;) {
        gui_message m;
        int got = gui_next(&m, 1000);
        if (got < 0) return 0;
        if (got > 0) {
            if (m.type == MSG_CLOSE) break;
            if (m.type == MSG_KEY) {
                if (!key(m.a)) break;
                draw();
            } else if (m.type == MSG_MOUSE) {
                int down = m.c & ~buttons;
                buttons = m.c;
                if (down & MOUSE_LEFT) {
                    click(m.a, m.b);
                    draw();
                }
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
            if (page == PAGE_NETWORK) {
                read_netinfo();
                if (net_choice == 0) fill_net_values(); /* (what DHCP gave, once it has) */
            }
            if (page == PAGE_SYSTEM || page == PAGE_NETWORK || page == PAGE_TIME || page == PAGE_USB || page == PAGE_STORAGE) draw();
        }
    }
    gui_window_close(win);
    return 0;
}
