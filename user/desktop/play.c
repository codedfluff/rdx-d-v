/* desktop/play.c - what games need (part of desktop.c): keys as they go
   down and up, the mouse for one window alone, a window over the whole
   screen, and pictures that are shown whole.

   A window that holds the mouse gets movement without end and no pointer
   is shown. It lets go by itself (gui_grab), and has to whenever anything of
   the desktop's own is open or another window has the keyboard. */

/* Is something of the desktop's own in front of the windows? */
static int own_business(void) {
    return locked || menu_open || popup_open || panel || overview || clips_open || snipping || switching || help_open || lay_slot >= 0;
}

/* The window that has the mouse to itself, or -1. */
static int grabbed(void) {
    return focused >= 0 && windows[focused].grab && shown(&windows[focused]) && !own_business() ? focused : -1;
}

static void raw_event(const input_event *e) {
    int down = (e->code >> 8) & 1;
    if (focused < 0 || !windows[focused].keys || (down && own_business())) return; /* (up always: nothing stays held) */
    if (down && (mods & MOD_SUPER)) return;
    int key = (int)(e->code & 0xFF);
    if (key >= 0x80 && key < RAW_SHIFT) key |= KEY_SPECIAL; /* (the arrows and the like: as in other messages) */
    send_to(windows[focused].client, MSG_RAWKEY, windows[focused].id, key, down, e->dx, NULL);
}

/* A tablet, or a virtual machine's mouse, says where it is: at the edge of
   the screen it cannot say more. There it goes on turning by itself. */
static int push_x, push_y;
static u64 pushed_at;

static int grab_mouse(const input_event *e) {
    int slot = grabbed();
    push_x = push_y = 0;
    if (slot < 0) return 0;
    if (e->code & 0x100) {
        int near = screen.width / 50;
        push_x = e->x < near ? -1 : e->x >= screen.width - near ? 1 : 0;
        push_y = e->y < near ? -1 : e->y >= screen.height - near ? 1 : 0;
    }
    buttons = (int)e->code & 7;
    send_to(windows[slot].client, MSG_MOVED, windows[slot].id, e->dx, e->dy, buttons, NULL);
    return 1;
}

/* Each time around the main loop; how long it may wait. */
static int play_tick(int wait) {
    int slot = grabbed();
    if (slot < 0 || (!push_x && !push_y)) return wait;
    u64 now = uptime_ms();
    if (now - pushed_at >= 16) {
        pushed_at = now;
        send_to(windows[slot].client, MSG_MOVED, windows[slot].id, push_x * 12, push_y * 4, buttons, NULL);
    }
    return wait < 0 || wait > 16 ? 16 : wait;
}

static void set_grab(int slot, int on) {
    windows[slot].grab = on;
    push_x = push_y = 0;
    touch_pointer();
}

static void set_full(int slot, int on) {
    Window *w = &windows[slot];
    if (w->full == on || !w->resizable) return;
    if (on) {
        w->full_from = zone_of(w);
        put_in_zone(slot, ZONE_FULL); /* (which notes where it was) */
        w->full = 1;
        if (focused == slot) raise_window(slot); /* (above those that are always above) */
        resize_window(slot, 0, 0, screen.width, screen.height);
    } else {
        w->full = 0;
        put_in_zone(slot, ZONE_NONE);
        if (w->full_from != ZONE_NONE) put_in_zone(slot, w->full_from);
    }
    touched(0, 0, screen.width, screen.height);
}

/* After drawing: tell those who asked that their picture has been shown. */
static void frames_shown(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        Window *w = &windows[i];
        if (!w->used || !w->frame) continue;
        w->frame = 0;
        send_to(w->client, MSG_SHOWN, w->id, 0, 0, 0, NULL);
    }
}
