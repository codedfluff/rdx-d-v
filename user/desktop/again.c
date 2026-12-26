/* desktop/again.c - the desktop comes back after it has crashed, with the
   programs still open; and programs that do not answer (part of desktop.c).

   What was started as "desktop" only watches: the desktop itself is a
   second program. When that crashes it is started again. Where the windows
   were is kept in shared memory, which outlives it, and so are the windows'
   pixels. The programs notice that their connection is gone and connect
   anew (gui.c); each window then goes back to where it was, under the same
   number. A locked screen stays locked. */

#define PLACES "desktop-places"
#define PLACES_MOST (2 * MAX_WINDOWS)
#define COME_BACK_MS 15000 /* windows not asked for by then belonged to programs that are gone */

typedef struct {
    unsigned next_id, focused; /* (the number of the window with the keyboard) */
    int locked, desk, count;
    Window windows[PLACES_MOST]; /* from the back to the front */
} Places;

static Places *places; /* as it is now, noted before each wait */
static Places before;  /* as it was when the last one crashed; used = not back yet */
static u64 before_until;

static void places_note(void) {
    if (!places) return;
    int n = 0;
    for (int i = 0; i < window_count; i++) places->windows[n++] = windows[order[i]];
    for (int i = 0; i < before.count && n < PLACES_MOST; i++) /* (should this one crash too) */
        if (before.windows[i].used) places->windows[n++] = before.windows[i];
    places->count = n;
    places->next_id = next_id;
    places->focused = focused >= 0 ? windows[focused].id : before.focused;
    places->locked = locked;
    places->desk = desk;
}

static void places_begin(int again) {
    places = shm_open(PLACES, sizeof(Places));
    if (!places) return;
    if (again && places->count >= 0 && places->count <= PLACES_MOST) {
        before = *places;
        before_until = uptime_ms() + COME_BACK_MS;
        next_id = before.next_id;
        if (before.desk >= 0 && before.desk < DESKS) desk = before.desk;
        for (int i = 0; i < before.count; i++) before.windows[i].z = i;
        if (before.locked) lock_screen();
    }
    places_note();
}

static void places_tick(void) {
    if (!before.count || uptime_ms() < before_until) return;
    for (int i = 0; i < before.count; i++)
        if (before.windows[i].used) shm_unlink(before.windows[i].shm);
    before.count = 0;
    before.focused = 0;
}

/* A program asks for a window it had: m->d is its number, a and b its size
   and the text the name of its pixels. 0 if it is not known. */
static int window_again(int client, const gui_message *m) {
    Window *was = NULL;
    int slot = -1;
    for (int i = 0; i < before.count; i++)
        if (before.windows[i].used && before.windows[i].id == (unsigned)m->d) was = &before.windows[i];
    for (int i = 0; i < MAX_WINDOWS && slot < 0; i++)
        if (!windows[i].used) slot = i;
    char name[40];
    memcpy(name, m->text, 39);
    name[39] = 0;
    if (!was || slot < 0 || strncmp(name, "desktop-window-", 15) || m->a < 1 || m->b < 1 || m->a > screen.width || m->b > screen.height) return 0;
    unsigned *pixels = shm_open(name, (size_t)m->a * (size_t)m->b * 4);
    if (!pixels) return 0;
    Window *w = &windows[slot];
    *w = *was;
    was->used = 0;
    w->client = client;
    w->w = m->a;
    w->h = m->b;
    strcpy(w->shm, name);
    w->content = (canvas){pixels, w->w, w->h, w->w};
    /* Behind those that were in front of it. */
    int at = window_count++;
    while (at > 0 && windows[order[at - 1]].z > w->z) {
        order[at] = order[at - 1];
        at--;
    }
    order[at] = slot;
    send_to(client, MSG_CREATED, w->id, w->w, w->h, 0, w->shm);
    /* (it was getting another size, and the program had not seen that yet) */
    if (was->w != w->w || was->h != w->h) resize_window(slot, w->x, w->y, was->w, was->h);
    if (w->id == before.focused && shown(w)) set_focus(slot);
    touch_window(w);
    touch_taskbar();
    return 1;
}

/* Watch over the real desktop. Its exit code, once it is really over. */
static int watch_over(char **argv, int argc) {
    char *all[40] = {"desktop", "--itself"};
    u64 crashed[3] = {0};
    for (int i = 1; i < argc && i < 37; i++) all[i + 1] = argv[i];
    for (;;) {
        int pid = spawn_args(all, -1, -1, -1);
        if (pid < 0) {
            printf("desktop: %s\n", last_error());
            return 1;
        }
        int code = wait(pid);
        if (code != CRASHED) return code < 0 ? 1 : code;
        u64 now = uptime_ms();
        int often = crashed[0] && now - crashed[0] < 30000;
        crashed[0] = crashed[1];
        crashed[1] = crashed[2];
        crashed[2] = now;
        if (often) {
            /* Not back to the text console with a locked screen: whoever is
               there would be past the password. */
            Places *p = shm_open(PLACES, sizeof(Places));
            if (!p || !p->locked) {
                printf("desktop: it keeps crashing; the reports are in /crashes. \"desktop\" starts it again.\n");
                return 1;
            }
            sleep_ms(3000);
        }
        all[1] = "--again";
        all[2] = NULL;
    }
}

/* ---------------------------------------------------------------- programs that do not answer */

/* Whenever a program is sent something the person did, it is asked for a
   sign of life too (gui.c gives it without the program noticing). None for
   a while: its windows are greyed, and closing one offers to end it. */
#define ANSWER_MS 5000

static void offer_end(int client) {
    Client *c = &clients[client];
    if (!c->pid || (c->end_offered && uptime_ms() - c->end_offered < 3000)) return;
    c->end_offered = uptime_ms();
    c->close_asked = 0;
    char line[120];
    snprintf(line, sizeof(line), "crashlog --stuck %d %s", c->pid, c->program[0] ? c->program : "program");
    gui_launch(line);
}

static void touch_client(int client) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].used && windows[i].client == client && shown(&windows[i])) touch_window(&windows[i]);
}

/* After something was sent. */
static void want_answer(int client, unsigned type, int held) {
    Client *c = &clients[client];
    if (type != MSG_KEY && type != MSG_CLOSE && type != MSG_WHEEL && !(type == MSG_MOUSE && held)) return;
    if (type == MSG_CLOSE) {
        if (c->stuck) {
            offer_end(client);
            return;
        }
        c->close_asked = 1;
    }
    if (c->asked || !c->pid) return;
    c->asked = c->asked_last = uptime_ms();
    send_to(client, MSG_PING, 0, 0, 0, 0, NULL);
}

static void answered(int client) {
    Client *c = &clients[client];
    c->asked = 0;
    c->close_asked = 0;
    if (!c->stuck) return;
    c->stuck = 0;
    touch_client(client);
}

/* ---------------------------------------------------------------- memory running low */

/* The kernel keeps some back (memory.rs, reserve), so the desktop goes on
   whatever programs do; but they are refused more. Before it comes to that
   the person is told which one has the most. Once there is none left, closing that one is
   offered. It is never ended without being asked: nothing stands still
   meanwhile, and there may be work in it. */
static void memory_tick(void) { /* (once a second) */
    static int told;
    static u64 full_since;
    sys_info sys;
    if (sysinfo(&sys) != 0 || sys.mem_used > sys.mem_total) return;
    u64 kept = sys.mem_total / 24, mb = 1 << 20, spare = sys.mem_total - sys.mem_used;
    kept = kept < 12 * mb ? 12 * mb : kept > 96 * mb ? 96 * mb : kept;
    spare = spare > kept ? spare - kept : 0;
    u64 low = sys.mem_total / 16 < 16 * mb ? 16 * mb : sys.mem_total / 16 > 256 * mb ? 256 * mb : sys.mem_total / 16;
    if (spare > 2 * low) told = 0;
    if (spare > low / 4) full_since = 0;
    if (spare > low) return;
    int most = -1;
    i64 size = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        i64 has = clients[i].fd >= 0 && clients[i].pid ? proc_memory(clients[i].pid) : -1;
        if (has > size) size = has, most = i;
    }
    if (!told) {
        told = 1;
        char text[200];
        if (most >= 0) snprintf(text, sizeof(text), "%s has the most: %lld MB. Closing it, or something in it, helps.", program_label(clients[most].program), size >> 20);
        add_notice("Memory is running low", most >= 0 ? text : "Close programs that are not needed.", ICON_WARNING, NULL);
    }
    if (spare > low / 4) return;
    u64 now = uptime_ms();
    if (!full_since) full_since = now;
    if (most < 0 || now < full_since || now - full_since < 8000) return;
    full_since = now + 60000 - 8000; /* (again in a minute, if it still is) */
    char line[120];
    snprintf(line, sizeof(line), "crashlog --full %d %s %lld", clients[most].pid, clients[most].program, size >> 20);
    gui_launch(line);
}

static void stuck_tick(void) {
    u64 now = uptime_ms();
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *c = &clients[i];
        if (c->fd < 0 || !c->asked || now - c->asked < ANSWER_MS) continue;
        if (!c->stuck) {
            c->stuck = 1;
            touch_client(i);
            if (c->close_asked) offer_end(i);
        }
        if (now - c->asked_last > 1000) { /* (the first question may not have fitted in) */
            c->asked_last = now;
            send_to(i, MSG_PING, 0, 0, 0, 0, NULL);
        }
    }
}
