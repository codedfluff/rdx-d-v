/* desktop/tips.c - what something is, shown when the pointer rests on it
   (part of desktop.c). */

#define TIP_AFTER 550 /* ms without moving */
#define TIP_ROOM 340

static char tip[320];                 /* what is shown; "" for nothing */
static int tip_x, tip_y, tip_w, tip_h;
static u64 tip_at;                    /* when to look what is under the pointer; 0: not until it moves */

static void touch_tip(void) { touched(tip_x - 6, tip_y - 6, tip_w + 12, tip_h + 12); }

static void hide_tip(void) {
    if (tip[0]) touch_tip();
    tip[0] = 0;
    tip_at = 0;
}

static void size_text(i64 size, char *out, int max) {
    if (size < 1024) snprintf(out, (size_t)max, size == 1 ? "%d byte" : "%d bytes", (int)size);
    else if (size < 1024 * 1024) snprintf(out, (size_t)max, "%d KB", (int)((size + 1023) / 1024));
    else snprintf(out, (size_t)max, "%d.%d MB", (int)(size >> 20), (int)((size & 0xFFFFF) * 10 >> 20));
}

static void file_tip(const char *path, char *out, int max) {
    i64 size = 0;
    u64 modified = 0;
    int kind = file_stat(path, &size, &modified);
    if (kind == 1) {
        snprintf(out, (size_t)max, "Folder\n%s", path);
        return;
    }
    if (kind < 0) {
        snprintf(out, (size_t)max, "%s\nThis file is not there any more", path);
        return;
    }
    char length[24], when[24] = "";
    size_text(size, length, sizeof(length));
    if (modified) format_time(modified, when);
    when[when[0] ? 16 : 0] = 0;
    snprintf(out, (size_t)max, "%s\nSize: %s%s%s", path, length, when[0] ? "\nChanged: " : "", when);
}

/* What is at a point, in words ("" for nothing worth saying). */
static void describe(int x, int y, char *out, int max) {
    out[0] = 0;
    if (locked || snipping || switching || help_open || popup_open || dragging >= 0 || sizing >= 0 || icon_dragging || buttons) return;
    int toast = toast_at(x, y);
    if (toast >= 0) {
        const Notice *n = notice_of(toasts[toast].number);
        if (n && n->open[0] && !toast_action(toast, x, y)) snprintf(out, (size_t)max, "Click to open it");
        return;
    }
    if (menu_open) {
        int mx, my, mw, mh;
        menu_rect(&mx, &my, &mw, &mh);
        if (inside(x, y, mx, my, mw, mh)) {
            int on = menu_at(x, y);
            if (on >= MENU_ON_PLACE) snprintf(out, (size_t)max, "%s", MENU_PLACES[on - MENU_ON_PLACE].about);
            else if (on == MENU_ON_POWER) snprintf(out, (size_t)max, "Close every program and turn the computer off");
            else if (on == MENU_ON_POWER_MORE) snprintf(out, (size_t)max, "Lock, log out or restart");
            else if (on == MENU_ON_ALL) snprintf(out, (size_t)max, menu_all ? "Back to the usual programs" : "Everything in the programs folder");
            else if (on >= 0) {
                const Found *f = &found[on];
                if (f->kind == FOUND_OPEN) file_tip(f->what, out, max);
                else if (f->kind == FOUND_RUN) {
                    for (int i = 0; i < APP_COUNT; i++)
                        if (!strcmp(APPS[i].command, f->what)) snprintf(out, (size_t)max, "%s", APPS[i].about);
                }
            }
            return;
        }
    }
    if (panel) {
        int px, py, pw, ph;
        panel_rect(&px, &py, &pw, &ph);
        if (inside(x, y, px, py, pw, ph)) return;
    }
    int cross;
    if (peek_window_at(x, y, &cross) >= 0) return;
    if (y >= work_height()) {
        int start;
        int task = taskbar_hit(x, &start);
        if (task >= 0) { /* (one with windows has pictures of them) */
            if (!tasks[task].count) snprintf(out, (size_t)max, "%s", program_label(tasks[task].program));
            return;
        }
        if (start) {
            if (!menu_open) snprintf(out, (size_t)max, "Start");
            return;
        }
        if (x < tray_x()) return;
        int what = tray_hit(x);
        if (what == TRAY_SHOW) snprintf(out, (size_t)max, "Show the desktop");
        else if (what == TRAY_QUICK && panel != TRAY_QUICK) snprintf(out, (size_t)max, "Quick settings (Super+A)");
        else if (what == TRAY_RECORD) snprintf(out, (size_t)max, "The screen is being recorded\nClick to stop and save the video");
        else if (what == TRAY_MIC) snprintf(out, (size_t)max, "Hears the microphone:\n%s", mic_users);
        else if (what == TRAY_LAYOUT) {
            if (panel != TRAY_LAYOUT) snprintf(out, (size_t)max, "Keyboard: %s\nSuper+Space for the next", layouts_used[layout_now].title);
        } else if (what == TRAY_CLOCK && panel != TRAY_CLOCK) {
            char now[20], clock[16];
            static const char *DAYS[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
            format_time(local_time(), now);
            clock_text(clock, sizeof(clock), 0);
            int year = atoi(now), month = atoi(now + 5), day = atoi(now + 8);
            if (month < 1 || month > 12) return;
            snprintf(out, (size_t)max, "%s, %d %s %d\n%s", DAYS[weekday(year, month, day)], day, MONTHS[month - 1], year, clock);
            if (notice_unread) snprintf(out + strlen(out), (size_t)max - strlen(out), notice_unread == 1 ? "\n%d new notification" : "\n%d new notifications", notice_unread);
        } else if (what == TRAY_VOLUME && panel != TRAY_VOLUME) {
            if (!sound_card) snprintf(out, (size_t)max, "No sound card");
            else snprintf(out, (size_t)max, muted ? "Volume: %d%% (muted)" : "Volume: %d%%\nTurn the wheel to change it", volume);
        } else if (what == TRAY_NETWORK && panel != TRAY_NETWORK) {
            for (int i = 0; i < net_lines; i++) snprintf(out + strlen(out), (size_t)max - strlen(out), "%s%s", i ? "\n" : "", net_text[i]);
        } else if (what >= TRAY_DESK) {
            int which = what - TRAY_DESK, n = 0;
            for (int k = 0; k < window_count; k++) n += windows[order[k]].desk == which;
            snprintf(out, (size_t)max, n == 1 ? "Desktop %d: %d window" : "Desktop %d: %d windows", which + 1, n);
        }
        return;
    }
    int slot = window_at(x, y);
    if (slot >= 0) {
        const Window *w = &windows[slot];
        if (y >= w->y) return;
        for (int b = 0; b < 3; b++) {
            int bx, by, bw, bh;
            if (!title_button(w, b, &bx, &by, &bw, &bh) || !inside(x, y, bx, by, bw, bh)) continue;
            snprintf(out, (size_t)max, "%s", b == 0 ? "Close (Alt+F4)" : b == 2 ? "Minimise" : w->maximized ? "Its own size again" : "Maximise (Super+Up)");
            return;
        }
        if (title_room(w) < text_w(w->title)) snprintf(out, (size_t)max, "%s", w->title); /* (cut short in the title bar) */
        return;
    }
    int icon = icon_at(x, y);
    if (icon >= APP_COUNT) file_tip(shortcut[icon - APP_COUNT], out, max);
    else if (icon >= 0) snprintf(out, (size_t)max, "%s", APPS[icon].about);
}

/* The pointer moved: what is shown stays while it is still true. */
static void tip_moved(void) {
    if (tip[0]) {
        char now[sizeof(tip)];
        describe(pointer_x, pointer_y, now, sizeof(now));
        if (!strcmp(now, tip)) return;
        hide_tip();
    }
    tip_at = uptime_ms() + TIP_AFTER;
}

static void tip_tick(void) {
    if (!tip_at || uptime_ms() < tip_at) return;
    tip_at = 0;
    describe(pointer_x, pointer_y, tip, sizeof(tip));
    if (!strncmp(tip, "Maximise (", 10)) { /* (more than a tip: the ways to share the screen) */
        tip[0] = 0;
        open_layouts(window_at(pointer_x, pointer_y));
    }
    if (!tip[0]) return;
    tip_w = tip_h = 0;
    for (const char *p = tip; *p;) {
        int n = ui_text_break(p, TIP_ROOM, 12, 0);
        char line[sizeof(tip)];
        snprintf(line, (size_t)n + 1, "%s", p);
        int w = ui_text_width(line, 12, 0);
        if (w > tip_w) tip_w = w;
        tip_h += 16;
        p += n;
        if (*p == '\n' || *p == ' ') p++;
    }
    tip_w += 16;
    tip_h += 8;
    tip_x = pointer_x + 6;
    tip_y = pointer_y + 22;
    if (tip_x + tip_w > screen.width - 4) tip_x = screen.width - 4 - tip_w;
    if (pointer_y >= work_height()) tip_y = work_height() - tip_h - 6;
    else if (tip_y + tip_h > screen.height - 4) tip_y = pointer_y - tip_h - 6;
    touch_tip();
}

static void draw_tip(canvas *v, int ox, int oy) {
    if (!tip[0]) return;
    int x = tip_x + ox, y = tip_y + oy, ly = y + 4;
    ui_shadow(v, x, y, tip_w, tip_h, 5, 80);
    ui_surface(v, x, y, tip_w, tip_h, 3, 0xFFFFFF, 0xE4EBF4);
    ui_edge(v, x, y, tip_w, tip_h, 3, 0x767F8C);
    for (const char *p = tip; *p; ly += 16) {
        int n = ui_text_break(p, TIP_ROOM, 12, 0);
        char line[sizeof(tip)];
        snprintf(line, (size_t)n + 1, "%s", p);
        ui_text(v, x + 8, ly, line, 12, 0, ui_theme(0x3C4A5E));
        p += n;
        if (*p == '\n' || *p == ' ') p++;
    }
}
