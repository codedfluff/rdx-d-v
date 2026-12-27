/* desktop/session.c - the windows that were open come back after a restart
   (part of desktop.c).

   When the computer is restarted or shut down from the desktop, each
   program with a window is noted with what it had open (it says so with
   gui_session) and where its window was. The next start opens them again.
   The note is removed before that, so a program that brings the computer
   down is not started over and over. The "session" setting turns it off
   (Control panel, Desktop). */

#define SESSION_FILE home_path("desktop-session.cfg")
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
        if (y > work_bottom() - 20) y = work_bottom() - 20;
        if (y < work_top() + TITLE_H + BORDER) y = work_top() + TITLE_H + BORDER;
        resize_window(slot, x, y, w->resizable ? awaited[i].w : w->w, w->resizable ? awaited[i].h : w->h);
        if (awaited[i].zone != ZONE_NONE) put_in_zone(slot, awaited[i].zone);
        if (awaited[i].minimized) minimize(slot);
        if (awaited[i].desk != desk) move_to_desk(slot, awaited[i].desk);
        return;
    }
}

/* Leaving would throw away work: the programs that have some are asked to
   close, so each asks whether to save it. Once none is left it goes on; if
   the person would rather stay (gui_stay), or does not answer, it does not. */
#define LEAVE_WAIT 60000

static int leaving; /* what `quit` is going to be */
static u64 leaving_until;

static int windows_unsaved(void) {
    int n = 0;
    for (int i = 0; i < window_count; i++) n += windows[order[i]].unsaved != 0;
    return n;
}

static int unsaved_work(void) {
    if (!windows_unsaved()) return 0;
    const char *what = quit == 1 ? "RDX logs out" : quit == 2 ? "RDX restarts" : "RDX shuts down";
    leaving = quit;
    leaving_until = uptime_ms() + LEAVE_WAIT;
    quit = 0;
    for (int i = 0; i < window_count; i++) { /* (each comes to the front, so not in this order) */
        int slot = order[i];
        if (windows[slot].unsaved) send_to(windows[slot].client, MSG_CLOSE, windows[slot].id, 0, 0, 0, NULL);
    }
    int slot = -1;
    for (int i = window_count - 1; i >= 0 && slot < 0; i--)
        if (windows[order[i]].unsaved) slot = order[i];
    if (windows[slot].desk != desk) show_desk(windows[slot].desk);
    raise_window(slot);
    char text[200];
    snprintf(text, sizeof(text), "Not saved yet\n%s has work that is not saved. Once you have answered it, %s.", program_label(window_program(&windows[slot])), what);
    add_toast(text);
    return 1;
}

/* A program's window stays open. */
static void leave_not(void) {
    if (!leaving) return;
    add_toast(leaving == 1 ? "Still here\nLogging out was called off." : leaving == 2 ? "Still here\nThe restart was called off." : "Still here\nShutting down was called off.");
    leaving = 0;
}

static void leave_tick(void) {
    static int left;
    if (!leaving) return;
    int now = windows_unsaved();
    if (!now) {
        quit = leaving;
        leaving = 0;
    } else if (uptime_ms() > leaving_until) {
        leave_not();
    } else if (now != left) { /* (the next one) */
        for (int i = window_count - 1; i >= 0; i--) {
            if (!windows[order[i]].unsaved) continue;
            int slot = order[i];
            if (windows[slot].desk != desk) show_desk(windows[slot].desk);
            raise_window(slot);
            break;
        }
    }
    left = now;
}
