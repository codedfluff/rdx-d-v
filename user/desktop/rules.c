/* desktop/rules.c - windows above the others, small ones in the corner, and
   programs whose windows always open at the same place (part of desktop.c).
   Setting window.PROGRAM=x y width height zone desktop above. */

static void set_above(int slot, int on) {
    windows[slot].above = on;
    raise_window(slot);
}

/* Small, in the corner, above the others, to go on looking at it: a video,
   a clock. And back. */
static void set_corner(int slot, int on) {
    Window *w = &windows[slot];
    if (!w->resizable || w->full || w->minimized || on == w->corner) return;
    if (on) {
        if (w->tiled) tile_free(slot);
        put_in_zone(slot, ZONE_NONE);
        w->back[0] = w->x, w->back[1] = w->y, w->back[2] = w->w, w->back[3] = w->h, w->back[4] = w->above, w->back[5] = w->floats;
        int width = screen.width / 4 < 320 ? 320 : screen.width / 4, height = width * w->h / (w->w ? w->w : 1), most = work_height() * 2 / 5;
        if (height > most) height = most;
        w->corner = w->floats = 1;
        resize_window(slot, 0, TITLE_H + BORDER, width, height);
        touch_window(w);
        w->x = screen.width - w->w - BORDER - 12, w->y = work_bottom() - w->h - BORDER - 12;
        set_above(slot, 1);
    } else {
        w->corner = 0, w->floats = w->back[5];
        resize_window(slot, w->back[0], w->back[1], w->back[2], w->back[3]);
        set_above(slot, w->back[4]);
    }
}

static int rule_name(int slot, char out[60]) {
    const char *program = window_program(&windows[slot]);
    if (!program || !*program || strlen(program) > 40 || strchr(program, ' ') || strchr(program, '=') || strchr(program, '/')) return 0;
    snprintf(out, 60, "window.%s", program);
    return 1;
}
static int has_rule(int slot) {
    char name[60], text[80];
    return rule_name(slot, name) && gui_setting(name, text, sizeof(text)) == 0;
}
static void set_rule(int slot, int on) {
    const Window *w = &windows[slot];
    char name[60], text[80];
    if (!rule_name(slot, name)) return;
    int zone = zone_of(w), own = zone == ZONE_NONE && !w->tiled;
    snprintf(text, sizeof(text), "%d %d %d %d %d %d %d", own ? w->x : w->tiled ? w->own[0] : w->saved_x, own ? w->y : w->tiled ? w->own[1] : w->saved_y,
             own ? w->w : w->tiled ? w->own[2] : w->saved_w, own ? w->h : w->tiled ? w->own[3] : w->saved_h, zone, w->desk, w->above);
    gui_setting_set(name, on ? text : NULL);
}

/* A new window: does its program have a place? (Only its first one: the
   others would lie exactly over it.) */
static void rule_place(int slot) {
    Window *w = &windows[slot];
    char name[60], text[80];
    if (!rule_name(slot, name) || gui_setting(name, text, sizeof(text)) != 0) return;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (i != slot && windows[i].used && !strcmp(window_program(&windows[i]), window_program(w))) return;
    int n[7] = {0};
    const char *p = text;
    for (int i = 0; i < 7; i++) {
        while (*p == ' ') p++;
        n[i] = atoi(p);
        while (*p && *p != ' ') p++;
    }
    int width = w->resizable && n[2] >= 40 ? clamp_w(n[2]) : w->w, height = w->resizable && n[3] >= 20 ? clamp_h(n[3]) : w->h;
    int x = n[0] > screen.width - 60 ? screen.width - 60 : n[0] < 60 - width ? 60 - width : n[0];
    int y = n[1] > work_bottom() - 20 ? work_bottom() - 20 : n[1] < work_top() + TITLE_H + BORDER ? work_top() + TITLE_H + BORDER : n[1];
    resize_window(slot, x, y, width, height);
    if (n[4] > ZONE_NONE && n[4] <= ZONE_TWO_RIGHT) put_in_zone(slot, n[4]);
    if (n[6]) set_above(slot, 1);
    if (n[5] >= 0 && n[5] < DESKS && n[5] != desk) move_to_desk(slot, n[5]);
}
