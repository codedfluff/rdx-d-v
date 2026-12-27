/* desktop/slides.c - the background, if it is a picture of one's own (part
   of desktop.c): the same for good, or going through the pictures of its
   folder, or another one on each desktop. Settings: wallpaper=PATH,
   wallpaper_minutes=N (another one after so long), wallpaper_each=1. */

static char own_path[200];  /* the picture that was chosen */
static canvas own_picture;  /* what is shown (one of kept[]); no pixels: a drawn background */
static int slide_minutes, slide_each;
static struct { char path[256]; canvas picture; } kept[DESKS];

static int is_background(const char *n) {
    static const char *const TAILS[] = {".jpg", ".jpeg", ".png", ".webp", ".bmp"};
    size_t len = strlen(n);
    for (int i = 0; i < 5; i++) { size_t k = strlen(TAILS[i]); if (len > k && !strncasecmp(n + len - k, TAILS[i], k)) return 1; }
    return 0;
}

/* The pictures beside the chosen one, by name; found again each time the
   settings are read, and with each new picture. */
static char (*slide_names)[128];
static int slide_count, slide_first;
static int slide_found(const char *path, int is_folder, void *arg) {
    const char *name = path_name(path);
    (void)arg;
    if (is_folder || name[0] == '.' || !is_background(name) || strlen(name) >= 128 || slide_count >= 500) return 0;
    int k = slide_count++;
    for (; k > 0 && text_order(slide_names[k - 1], name) > 0; k--) memcpy(slide_names[k], slide_names[k - 1], 128);
    strcpy(slide_names[k], name);
    return 0;
}
static void slides_list(void) {
    char folder[200];
    slide_count = slide_first = 0;
    if (!own_path[0] || !(slide_minutes || slide_each)) return;
    if (!slide_names && !(slide_names = malloc(500 * 128))) return;
    snprintf(folder, sizeof(folder), "%.*s", (int)(path_name(own_path) - own_path), own_path);
    size_t n = strlen(folder);
    if (n > 1) folder[n - 1] = 0;
    folder_each(folder, slide_found, NULL);
    for (int i = 0; i < slide_count; i++) if (!strcmp(slide_names[i], path_name(own_path))) slide_first = i;
}

/* Which picture belongs on a desktop now. The clock says it, not a counter:
   so it goes on where it was after a restart. */
static void slide_path(int which, char out[256]) {
    snprintf(out, 256, "%s", own_path);
    if (!own_path[0] || slide_count < 2) return;
    u64 at = (u64)slide_first + (slide_each ? (u64)which : 0) + (slide_minutes ? (local_time() / 60 / (u64)slide_minutes) * (u64)(slide_each ? DESKS : 1) : 0);
    snprintf(out, 256, "%.*s%s", (int)(path_name(own_path) - own_path), own_path, slide_names[at % (u64)slide_count]);
}

/* A picture that fills the screen, its middle if it has another shape. */
static canvas picture_for_screen(const char *path) {
    canvas c = {NULL, 0, 0, 0};
    size_t len;
    char why[120];
    image img, small;
    char *data = read_all(path, &len);
    if (data && image_decode((unsigned char *)data, len, &img, why) == 0) {
        int w = screen.width, h = (int)((i64)img.height * w / img.width);
        if (h < screen.height) h = screen.height, w = (int)((i64)img.width * h / img.height);
        if (img.width > w && photo_small(&img, w, h, &small) == 0) image_free(&img), img = small;
        c = canvas_new(screen.width, screen.height);
        if (c.pixels) {
            fill_rect(&c, 0, 0, screen.width, screen.height, 0x1D4F91);
            image_draw(&c, &img, (screen.width - w) / 2, (screen.height - h) / 2, w, h);
        }
        image_free(&img);
    }
    free(data);
    return c;
}

/* The next ones are read by a thread: a large photograph takes a moment. */
static struct { char path[256]; int which; canvas picture; volatile int state; } slide_work; /* state: 0 free, 1 being read, 2 there */
static void slide_reader(void *arg) {
    (void)arg;
    slide_work.picture = picture_for_screen(slide_work.path);
    __sync_synchronize();
    slide_work.state = 2;
    thread_exit();
}
static void keep_slide(int which, const char *path, canvas picture) {
    if (own_picture.pixels == kept[which].picture.pixels) own_picture.pixels = NULL;
    free(kept[which].picture.pixels);
    kept[which].picture = picture;
    snprintf(kept[which].path, sizeof(kept[which].path), "%s", path);
}

static int backgrounds_differ(void) { return slide_each && own_path[0]; }

/* own_picture for the desktop that is shown. */
static void load_own_picture(void) {
    char path[256];
    int which = slide_each ? desk : 0;
    slide_path(which, path);
    if (strcmp(kept[which].path, path)) {
        if (!path[0] || !kept[which].path[0]) keep_slide(which, path, path[0] ? picture_for_screen(path) : (canvas){NULL, 0, 0, 0}); /* (the first one: right now) */
        /* Otherwise the old one stays until slides_tick has the new one. */
    }
    own_picture = kept[which].picture;
}
static void slides_settings(void) {
    char text[20];
    slide_minutes = gui_setting("wallpaper_minutes", text, sizeof(text)) == 0 ? atoi(text) : 0;
    if (slide_minutes < 0 || slide_minutes > 100000) slide_minutes = 0;
    slide_each = gui_setting("wallpaper_each", text, sizeof(text)) == 0 && atoi(text);
    slides_list();
    char path[256];
    for (int i = 0; i < DESKS; i++) { /* chosen just now: shown at once, not when the thread comes to it */
        slide_path(i, path);
        if (strcmp(kept[i].path, path)) keep_slide(i, "", (canvas){NULL, 0, 0, 0});
    }
}
static void slides_tick(void) {
    static u64 next;
    if (slide_work.state == 2) {
        char path[256];
        slide_path(slide_work.which, path);
        if (!strcmp(path, slide_work.path)) { /* (it is still wanted; if it could not be read, the drawn background shows) */
            keep_slide(slide_work.which, path, slide_work.picture);
            if (slide_work.which == (slide_each ? desk : 0)) make_wallpaper(), touched(0, 0, screen.width, screen.height);
        } else free(slide_work.picture.pixels);
        slide_work.state = 0;
    }
    if (!own_path[0] || slide_work.state || slide_count < 2 || locked_now() || blanked || uptime_ms() < next) return;
    next = uptime_ms() + 1000;
    for (int k = 0; k < (slide_each ? DESKS : 1); k++) {
        int i = slide_each ? (desk + k) % DESKS : 0; /* (the one in front first) */
        slide_path(i, slide_work.path);
        if (!strcmp(slide_work.path, kept[i].path)) continue;
        slide_work.which = i, slide_work.state = 1;
        if (thread_create(slide_reader, NULL) < 0) slide_work.state = 0;
        return;
    }
}
