/* desktop/record.c - lending the picture of the screen to a program that
   makes a video of it (part of desktop.c). The program (record) asks with
   MSG_RECORD; from then on every part that is drawn is also copied to memory
   both can see. As long as that is so, a red dot and the time are in the
   taskbar, whoever asked; a click there ends it. */

static int rec_client = -1; /* who asked */
static ScreenShare *rec;
static char rec_name[40];
static u64 rec_since;

static void share_part(int x, int y, int w, int h) {
    if (!rec) return;
    unsigned *to = (unsigned *)((char *)rec + SHARE_PIXELS);
    for (int row = y; row < y + h; row++)
        memcpy(to + (size_t)row * (size_t)screen.width + x, frame.pixels + (size_t)row * (size_t)frame.stride + x, (size_t)w * 4);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (int i = y / 16; i <= (y + h - 1) / 16 && i < SHARE_ROWS; i++) rec->changed[i]++;
}

static void share_pointer(int shape) {
    if (!rec) return;
    if (rec->pointer_x == pointer_x && rec->pointer_y == pointer_y && rec->pointer == shape) return;
    rec->pointer_x = pointer_x;
    rec->pointer_y = pointer_y;
    rec->pointer = shape;
    rec->pointer_size = pointer_size;
    rec->pointer_moves++;
}

static void record_over(void) {
    if (rec_client < 0) return;
    rec_client = -1;
    if (rec) {
        rec->over = 1;
        shm_unlink(rec_name);
        shm_close(rec);
        rec = NULL;
    }
    touch_taskbar();
}

/* Click on the dot, or the same keys again: the program is told, saves its
   file and then says itself that it is done. */
static void record_stop(void) {
    if (rec_client < 0) return;
    int client = rec_client;
    record_over();
    send_to(client, MSG_RECORD, 0, 0, 0, 0, NULL);
}

static void record_asked(int client, int on) {
    if (!on) {
        if (client == rec_client) record_over();
        return;
    }
    size_t size = SHARE_PIXELS + (size_t)screen.width * (size_t)screen.height * 4;
    if (rec_client < 0) {
        static int number;
        snprintf(rec_name, sizeof(rec_name), "screen-%d-%d", getpid(), ++number);
        rec = shm_open(rec_name, size);
    }
    if (!rec || rec_client >= 0) { /* (there is one already, or no memory) */
        send_to(client, MSG_RECORD, 0, 0, 0, 1, NULL);
        return;
    }
    rec->width = screen.width;
    rec->height = screen.height;
    rec_client = client;
    rec_since = uptime_ms();
    share_part(0, 0, screen.width, screen.height);
    share_pointer(1);
    send_to(client, MSG_RECORD, 0, screen.width, screen.height, 0, rec_name);
    tray_refresh();
    touched(0, 0, screen.width, screen.height);
}

/* ---- in the taskbar ---- */

static void draw_record(canvas *v, int x, int y, int lit) {
    char text[16];
    int s = (int)((uptime_ms() - rec_since) / 1000);
    if (lit) draw_glow(v, x, y + 3, TRAY_RECORD_W - 4, TASKBAR_H - 6, 0);
    ui_box(v, x + 8, y + TASKBAR_H / 2 - 5, 10, 10, lit ? 1 : 5, 0xFF6A5A, 0xD8281C); /* (a square, as on every recorder: stop) */
    snprintf(text, sizeof(text), "%d:%02d", s / 60, s % 60);
    text_on_glass(v, x + 24, y + TASKBAR_H / 2 - 8, TRAY_RECORD_W - 26, text, UI_LIGHT);
}
