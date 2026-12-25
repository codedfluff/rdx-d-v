/* desktop/session.c - the windows that were open come back after a restart
   (part of desktop.c).

   When the computer is restarted or shut down from the desktop, each
   program with a window is noted with what it had open (it says so with
   gui_session) and where its window was. The next start opens them again.
   The note is removed before that, so a program that brings the computer
   down is not started over and over. The "session" setting turns it off
   (Control panel, Desktop). */

#define SESSION_FILE "/desktop-session.cfg"
#define SESSION_MOST 16
#define SESSION_WAIT 20000 /* ms: a window that comes later is a new one */

static struct { char program[32]; int x, y, w, h, zone, desk, minimized, used; } awaited[SESSION_MOST];
static int awaited_count;
static u64 awaited_until;

static void session_save(void) {
    char text[32], *out = NULL;
    file_delete(SESSION_FILE);
    if (gui_setting("session", text, sizeof(text)) == 0 && !atoi(text)) return;
    size_t room = SESSION_MOST * 340, at = 0;
    int count = 0;
    char done[MAX_CLIENTS] = {0};
    if (!(out = malloc(room))) return;
    for (int i = 0; i < window_count && count < SESSION_MOST; i++) { /* (from the back to the front) */
        const Window *w = &windows[order[i]];
        const Client *c = &clients[w->client];
        if (done[w->client] || !c->program[0]) continue; /* (a program's other windows are its own business) */
        done[w->client] = 1;
        int zone = zone_of(w), saved = zone != ZONE_NONE;
        at += (size_t)snprintf(out + at, room - at, "%d %d %d %d %d %d %d %s\t%s\n", saved ? w->saved_x : w->x, saved ? w->saved_y : w->y, saved ? w->saved_w : w->w,
                               saved ? w->saved_h : w->h, zone, w->desk, w->minimized, c->program, c->session);
        count++;
    }
    if (count) file_write(SESSION_FILE, out, at);
    free(out);
}

static void session_restore(void) {
    char *text = read_all(SESSION_FILE, NULL);
    if (!text) return;
    file_delete(SESSION_FILE);
    for (char *line = text; *line && awaited_count < SESSION_MOST;) {
        char *end = strchr(line, '\n'), *at = line;
        if (end) *end = 0;
        int n[7], good = 1;
        for (int i = 0; i < 7; i++) {
            n[i] = atoi(at);
            at = strchr(at, ' ');
            if (!at) {
                good = 0;
                break;
            }
            at++;
        }
        char *what = good ? strchr(at, '\t') : NULL;
        if (what && what - at < 32) {
            *what++ = 0;
            char command[300];
            snprintf(command, sizeof(command), what[0] ? "%s \"%s\"" : "%s", at, what);
            if (gui_launch(command) >= 0) {
                strcpy(awaited[awaited_count].program, at);
                awaited[awaited_count].x = n[0];
                awaited[awaited_count].y = n[1];
                awaited[awaited_count].w = n[2];
                awaited[awaited_count].h = n[3];
                awaited[awaited_count].zone = n[4] < 0 || n[4] > ZONE_TWO_RIGHT ? ZONE_NONE : n[4];
                awaited[awaited_count].desk = n[5] < 0 || n[5] >= DESKS ? 0 : n[5];
                awaited[awaited_count].minimized = n[6];
                awaited[awaited_count++].used = 1;
            }
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    awaited_until = uptime_ms() + SESSION_WAIT;
}

/* A new window: is it one that was open before? Then it goes where it was. */
static void session_place(int slot) {
    Window *w = &windows[slot];
    if (!awaited_count) return;
    if (uptime_ms() > awaited_until) {
        awaited_count = 0;
        return;
    }
    for (int i = 0; i < awaited_count; i++) {
        if (!awaited[i].used || strcmp(awaited[i].program, clients[w->client].program)) continue;
        awaited[i].used = 0;
        int x = awaited[i].x, y = awaited[i].y;
        if (x > screen.width - 60) x = screen.width - 60; /* (the screen may be smaller now) */
        if (y > work_height() - 20) y = work_height() - 20;
        if (y < TITLE_H + BORDER) y = TITLE_H + BORDER;
        resize_window(slot, x, y, w->resizable ? awaited[i].w : w->w, w->resizable ? awaited[i].h : w->h);
        if (awaited[i].zone != ZONE_NONE) put_in_zone(slot, awaited[i].zone);
        if (awaited[i].minimized) minimize(slot);
        if (awaited[i].desk != desk) move_to_desk(slot, awaited[i].desk);
        return;
    }
}

/* Leaving would throw away work: then nothing happens but that the window
   with it comes to the front. */
static int unsaved_work(void) {
    for (int i = window_count - 1; i >= 0; i--) {
        int slot = order[i];
        if (!windows[slot].unsaved) continue;
        const char *what = quit == 1 ? "log out" : quit == 2 ? "restart" : "shut down";
        char text[200];
        snprintf(text, sizeof(text), "Not saved yet\n%s has work that is not saved. Save it or close it, then %s again.", program_label(window_program(&windows[slot])), what);
        quit = 0;
        if (windows[slot].desk != desk) show_desk(windows[slot].desk);
        raise_window(slot);
        add_toast(text);
        return 1;
    }
    return 0;
}
