/* desktop/mixer.c - the volume of each program that plays something, in the
   panel over the speaker, and the sign in the taskbar while a program hears
   the microphone (part of desktop.c). The kernel keeps the volumes, by the
   programs' names, and says how loud each is just now (/proc/sound). */

#define MIX_MOST 8
#define MIX_ROW 46

typedef struct { char name[42]; int volume, muted, level, icon; } MixProgram;
static MixProgram mixing[MIX_MOST];
static int mix_count;
static char mic_users[60]; /* who hears the microphone; "" nobody */

static const char *mix_title(const char *name) {
    if (!strcmp(name, "desktop")) return "The desktop's sounds";
    for (int i = 0; i < APP_COUNT; i++)
        if (!strcmp(APPS[i].command, name)) return APPS[i].label;
    return name;
}

/* Up to `max` parts of a line, with tabs between them. */
static int line_parts(char *line, char **part, int max) {
    int n = 0;
    while (n < max) {
        part[n++] = line;
        if (!(line = strchr(line, '\t'))) break;
        *line++ = 0;
    }
    return n;
}

/* Read them anew from the text of /proc/sound; 1 if there are others now. */
static int mix_read(const char *text) {
    char line[160], *part[5], who[60] = "";
    int n = 0, changed = 0;
    for (const char *p = text; p && *p;) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len < sizeof(line)) {
            memcpy(line, p, len);
            line[len] = 0;
            int parts = line_parts(line, part, 5);
            if (parts == 5 && !strcmp(part[0], "program") && n < MIX_MOST) {
                MixProgram *m = &mixing[n++];
                if (n > mix_count || strcmp(m->name, part[1])) {
                    changed = 1;
                    snprintf(m->name, sizeof(m->name), "%s", part[1]);
                    m->icon = !strcmp(m->name, "desktop") ? ICON_RDX : ui_icon_for_command(m->name);
                }
                m->volume = atoi(part[2]), m->muted = atoi(part[3]), m->level = atoi(part[4]);
            } else if (parts == 3 && !strcmp(part[0], "recording") && !strcmp(part[2], "microphone") && !strstr(who, mix_title(part[1])))
                snprintf(who + strlen(who), sizeof(who) - strlen(who), "%s%s", who[0] ? ", " : "", mix_title(part[1]));
        }
        p = end ? end + 1 : NULL;
    }
    changed |= n != mix_count;
    mix_count = n;
    if (strcmp(who, mic_users)) {
        int room = !who[0] != !mic_users[0];
        strcpy(mic_users, who);
        if (room) touched(0, work_height(), screen.width, TASKBAR_H); /* (everything there moves) */
        changed = 1;
    }
    return changed;
}

static void mix_set(int i, int volume, int mute) {
    char text[80];
    MixProgram *m = &mixing[i];
    m->volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    m->muted = mute;
    snprintf(text, sizeof(text), "sound.program=%s:%d%s\n", m->name, m->volume, mute ? "m" : "");
    file_write("/proc/settings", text, strlen(text));
}

static int mix_h(void) { return (mix_count ? 34 + mix_count * MIX_ROW : 0) + (mic_users[0] ? 28 : 0) + 44; }

static void draw_slider(canvas *v, int x, int y, int w, int percent, int off) {
    int at = w * percent / 100;
    ui_surface(v, x, y + 8, w, 6, 3, 0xC9D4E1, 0xE1E8F0);
    if (at > 5) ui_box(v, x, y + 8, at, 6, 3, ui_accent(off ? 0xAAB6C4 : 0x6DB4EE), ui_accent(off ? 0x93A1B2 : 0x2C78C4));
    ui_surface(v, x + at - 6, y, 12, 22, 3, 0xFFFFFF, 0xD0DAE6);
    ui_edge(v, x + at - 6, y, 12, 22, 3, 0x4F6F96);
}

/* Below the volume of everything. */
static void draw_mix(canvas *v, int x, int y, int w) {
    char text[100];
    if (mix_count) {
        ui_box(v, x + 12, y + 4, w - 24, 1, 0, UI_LINE, UI_LINE);
        text_at(v, x + 16, y + 12, "Programs", UI_GREY);
        y += 34;
    }
    for (int i = 0; i < mix_count; i++, y += MIX_ROW) {
        MixProgram *m = &mixing[i];
        ui_icon(v, x + 14, y + 6, 24, m->icon);
        if (m->muted) ui_icon(v, x + 27, y + 18, 14, ICON_WARNING);
        ui_text_fit(v, x + 48, y, w - 110, mix_title(m->name), UI_SIZE, 0, UI_DARK);
        snprintf(text, sizeof(text), m->muted ? "off" : "%d%%", m->volume);
        text_right(v, x + w - 16, y, text, UI_GREY);
        draw_slider(v, x + 54, y + 18, w - 76, m->volume, m->muted);
        /* How loud it is: ears hear the quiet better than a plain number says. */
        int loud = 0;
        while ((loud + 1) * (loud + 1) <= m->level * 100) loud++;
        if (loud && !m->muted) ui_box(v, x + 54, y + 41, (w - 76) * (loud > 100 ? 100 : loud) / 100, 2, 0, loud > 97 ? 0xD8453A : 0x46A758, loud > 97 ? 0xD8453A : 0x46A758);
    }
    if (mic_users[0]) {
        snprintf(text, sizeof(text), "Hears the microphone: %s", mic_users);
        ui_box(v, x + 16, y + 9, 8, 8, 4, 0xFF6A5A, 0xD8281C);
        ui_text_fit(v, x + 30, y + 5, w - 44, text, UI_SIZE, 0, UI_DARK);
        y += 28;
    }
    draw_card_button(v, x + 16, y + 6, w - 32, 28, "Sound settings", 0);
}

/* A press at (px, py) within that part, which is w wide: which slider is held now (-1: none). */
static int mix_press(int px, int py, int w) {
    int top = mix_count ? 34 : 0, i = (py - top) / MIX_ROW;
    if (py >= mix_h() - 40) {
        close_panel();
        launch("control sound");
        return -1;
    }
    if (py < top || i >= mix_count) return -1;
    if (px < 44) {
        mix_set(i, mixing[i].volume, !mixing[i].muted);
        return -1;
    }
    mix_set(i, (px - 54) * 100 / (w - 76), 0);
    return i;
}

#define TRAY_MIC_W 26
static void draw_mic(canvas *v, int x, int y, int lit) {
    int mid = y + TASKBAR_H / 2;
    if (lit) draw_glow(v, x, y + 3, TRAY_MIC_W, TASKBAR_H - 6, 0);
    ui_box(v, x + 10, mid - 8, 6, 10, 3, 0xFF8A7A, 0xE8382C);
    fill_rect(v, x + 7, mid - 2, 1, 4, UI_LIGHT), fill_rect(v, x + 18, mid - 2, 1, 4, UI_LIGHT);
    fill_rect(v, x + 8, mid + 2, 2, 1, UI_LIGHT), fill_rect(v, x + 16, mid + 2, 2, 1, UI_LIGHT);
    fill_rect(v, x + 10, mid + 3, 6, 1, UI_LIGHT);
    fill_rect(v, x + 12, mid + 4, 2, 3, UI_LIGHT), fill_rect(v, x + 9, mid + 7, 8, 1, UI_LIGHT);
}
