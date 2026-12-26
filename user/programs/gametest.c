/* gametest - what games need of the desktop: keys going down and up, the
   mouse for one window alone, the whole screen, pictures shown whole, and
   steps at a steady pace. Prints what it gets; q ends it, f is for the whole
   screen, g for the mouse. `gametest pace` only measures the pace. */
#include "gui.h"

static void pace(void) {
    u64 start = time_us(), worst = 0, late = 0;
    for (int i = 1; i <= 105; i++) {
        u64 due = start + (u64)i * 1000000 / 35;
        sleep_until_us(due);
        late = time_us() - due;
        if (late > worst) worst = late;
    }
    printf("pace: 105 steps of 1/35 s in %llu ms, the latest step by %llu us\n", (time_us() - start + 500) / 1000, worst);
    start = time_us();
    for (int i = 0; i < 100; i++) sleep_ms(1);
    printf("pace: 100 sleeps of 1 ms took %llu ms\n", (time_us() - start + 500) / 1000);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "pace")) {
        pace();
        return 0;
    }
    GUI_PROGRAM();
    gui_window *w = gui_window_new_resizable(320, 200, "Game test");
    if (!w) return 1;
    gui_want_keys(w);
    gui_message m;
    int full = 0, grab = 0, frames = 0, moved = 0;
    unsigned shade = 0;
    u64 since = time_us();
    printf("gametest: ready\n");
    flush();
    for (;;) {
        int got = gui_next(&m, 5);
        if (got < 0 || (got && m.type == MSG_CLOSE)) break;
        if (got && m.type == MSG_RAWKEY) {
            printf("gametest: key %x %s types %d\n", m.a, m.b ? "down" : "up", m.c);
            if (m.b && m.a == 'q') break;
            if (m.b && m.a == 'f') gui_full(w, full = !full);
            if (m.b && m.a == 'g') {
                gui_grab(w, grab = !grab);
                moved = 0;
            }
            if (m.b && m.a == 'm') printf("gametest: moved %d in all\n", moved);
            if (m.b && m.a == 'p') {
                printf("gametest: %llu pictures a second\n", (u64)frames * 1000000 / (time_us() - since));
                frames = 0;
                since = time_us();
            }
        }
        if (got && m.type == MSG_MOVED) moved += m.a;
        if (got && m.type == MSG_RESIZED && gui_resized(w, &m) == 0) printf("gametest: size %d x %d\n", w->width, w->height);
        flush();
        if (gui_frame_ready(w)) {
            shade += 0x010203;
            fill_rect(&w->pixels, 0, 0, w->width, w->height, shade & 0xFFFFFF);
            gui_frame(w);
            frames++;
        }
    }
    printf("gametest: done\n");
    return 0;
}
