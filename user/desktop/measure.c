/* desktop/measure.c - how long drawing takes (part of desktop.c):

       desktop --measure [WIDTHxHEIGHT] files terminal ...

   (with a size: as if the screen were that large, into memory only)
   starts these programs, waits until they stand still, and then draws the
   same things many times over: once in the plain way (all in one piece, by
   one processor, with everything that is hidden) and once as usual. It
   also compares the two pictures: they must be the same to the last dot. */

static u64 measure_at;

static void measure_size(const char *size) {
    const char *x = strchr(size, 'x');
    int w = atoi(size), h = x ? atoi(x + 1) : 0;
    if (w < 640 || h < 480 || w > 7680 || h > 4320) return;
    unsigned *pixels = malloc((size_t)w * (size_t)h * 4);
    if (!pixels) return;
    memset(pixels, 0, (size_t)w * (size_t)h * 4);
    screen.width = screen.stride = w;
    screen.height = h;
    screen.pixels = pixels;
}

static void measure_start(void) { measure_at = uptime_ms() + 5000; }

static u64 measure_sum(void) {
    u64 h = 14695981039346656037ull;
    for (int y = 0; y < screen.height; y++)
        for (int x = 0; x < screen.width; x++) h = (h ^ (frame.pixels[(size_t)y * (size_t)frame.stride + x] & 0xFFFFFF)) * 1099511628211ull;
    return h;
}

static void measure_touch(int what, int turn) {
    const Window *w = window_count ? &windows[order[window_count - 1]] : NULL;
    int x = 0, y = 0, width = 0, height = 0;
    if (w) outer_rect(w, &x, &y, &width, &height);
    if (what == 0) touched(0, 0, screen.width, screen.height);
    if (what == 1) touched(x - WINDOW_SHADOW, y - WINDOW_SHADOW, width + 2 * WINDOW_SHADOW, height + 2 * WINDOW_SHADOW);
    if (what == 2 && w) touched(w->x, w->y, w->w, w->h);
    if (what == 3) touched(turn * 7 % 600, 20, 24, 24), touch_taskbar();
}

static int measure_tick(void) {
    static const char *const WHAT[] = {"the whole screen", "a window with its frame", "what is in a window", "the pointer, and the taskbar"};
    if (uptime_ms() < measure_at) return 0;
    u64 sums[2];
    redraw();
    printf("%d x %d, %d windows, %d processors\n%-30s %12s %12s\n", screen.width, screen.height, window_count, cpu_count(), "", "plain, us", "now, us");
    for (int what = 0; what < 4; what++) {
        u64 took[2];
        for (int way = 0; way < 2; way++) {
            plain_drawing = !way;
            gfx_alone(plain_drawing);
            u64 from = time_us();
            for (int turn = 0; turn < 40; turn++) {
                measure_touch(what, turn);
                redraw();
            }
            took[way] = (time_us() - from) / 40;
        }
        printf("%-30s %12llu %12llu\n", WHAT[what], took[0], took[1]);
    }
    /* (What the programs show may change between the two, a cursor that
       blinks for one: then once more. A mistake is there every time.) */
    int tries = 0;
    do {
        for (int way = 0; way < 2; way++) {
            plain_drawing = !way;
            gfx_alone(plain_drawing);
            memset(frame.pixels, 0, (size_t)frame.stride * (size_t)frame.height * 4);
            measure_touch(0, 0);
            redraw();
            sums[way] = measure_sum();
        }
    } while (sums[0] != sums[1] && ++tries < 8);
    if (tries) printf("(compared %d times)\n", tries + (sums[0] == sums[1]));
    plain_drawing = 0;
    printf(sums[0] == sums[1] ? "both draw the same picture\n" : "THE PICTURES ARE DIFFERENT\n");
    return 1;
}
