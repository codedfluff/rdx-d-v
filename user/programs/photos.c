/* photos - your pictures by the month they were taken, albums, and
   corrections: crop, straighten, light and colours.
   Usage: photos [FILE]                    (without one: all in Pictures)
          photos --info FILE               what the camera wrote into it
          photos --edit FROM TO [NAME=NUMBER...]    for scripts; the names:
             light contrast highlights shadows warmth tint color sharp
             corners (-100 to 100), straighten (degrees), turn (quarters),
             flip (0 or 1), style (1 to 8), left top right bottom (percent),
             auto (0 or 1), size (its longer side at most)
   A click chooses, with Ctrl one more; a double click (or Enter) opens. f
   makes a favourite, Delete puts it in the Trash. Opened: Left and Right go
   on, e corrects it, F5 shows them all one after the other, Escape goes
   back. "Save" puts the picture as it was in the Trash. Pictures dropped on
   the window are copied to the folder Pictures. */
#include "fileops.h"
#include "gui.h"
#include "oneline.h"
#include "photo.h"
#include "png.h"
#include "tools.h"
#include "ui.h"

#define BAR 44
#define SIDE 176
#define PANEL 262
#define CELL 156
#define THUMB 148
#define KEPT home_path(".photos")
#define ALBUMS home_path("albums.cfg")
#define LARGEST 1400            /* what is shown of a picture, at most */

typedef struct {
    char path[200], taken[20];
    i64 size;
    u64 changed;
    int chosen, failed;
    unsigned *thumb;            /* THUMB x THUMB */
    u64 used;
} Photo;
static mutex_t lock;            /* for all[], count, wanted */
static cond_t work;
static Photo *all, *found;
static int count, found_count, found_room, scan_done, scanning, generation;
static int wanted[256], wanted_count;
static int wake[2];
static u64 clock_;

static gui_window *win;
static enum { GRID, ONE, EDIT } mode;
static int *shown, shown_count, *place_y, content_h, scroll, side_scroll, focus = -1, hot = -1, mouse_x, mouse_y;
static char album_name[40][48];
static int albums, view = -1;   /* view: -1 all, else an album (0: favourites) */
typedef struct { int album; char path[200]; } Member;
static Member *members;
static int member_count, member_room;

static image big;               /* the open picture, not larger than LARGEST */
static int full_w, full_h, sliding;
static u64 slide_at;
static image_exif about;
static char trouble[120];

/* ---------------------------------------------------------------- files */

static int is_picture(const char *n) {
    static const char *const TAILS[] = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".ppm", ".webp"};
    size_t len = strlen(n);
    for (int i = 0; i < 7; i++) { size_t k = strlen(TAILS[i]); if (len > k && !strncasecmp(n + len - k, TAILS[i], k)) return 1; }
    return 0;
}
static int ends(const char *n, const char *tail) { size_t a = strlen(n), b = strlen(tail); return a > b && !strncasecmp(n + a - b, tail, b); }

static int load(const char *path, image *out, image_exif *e, char *error) {
    size_t len;
    unsigned char *d = (unsigned char *)read_all(path, &len);
    if (!d) { snprintf(error, 120, "%s", last_error()); return -1; }
    int bad = image_decode(d, len, out, error);
    if (e) image_exif_read(d, len, e);
    free(d);
    return bad;
}
static const char *size_words(i64 n, char out[60]) {
    if (n < 1000000) snprintf(out, 60, "%d kB", (int)((n + 999) / 1000));
    else snprintf(out, 60, "%d.%d MB", (int)(n / 1000000), (int)(n % 1000000 / 100000));
    return out;
}
static void on_white(image *p) {
    size_t n = (size_t)p->width * (size_t)p->height;
    for (size_t i = 0; i < n; i++) {
        unsigned q = p->pixels[i], a = q >> 24, r = 0;
        if (a == 255) continue;
        for (int s = 0; s < 24; s += 8) r |= ((q >> s & 255) * a + 255 * (255 - a)) / 255 << s;
        p->pixels[i] = 0xFF000000 | r;
    }
}

/* ---------------------------------------------------------------- finding them (in a thread) */

static char *old_index;
static int one_file(const char *path, int is_folder, void *arg) {
    const char *name = path_name(path);
    file_info f;
    (void)arg;
    if (name[0] == '.') return 0;
    if (is_folder) return folder_each(path, one_file, NULL), 0;
    if (!is_picture(name) || strlen(path) >= sizeof(all[0].path) || file_look(path, &f, 1) != 0) return 0;
    if (found_count == found_room) {
        Photo *more = realloc(found, (size_t)(found_room * 2 + 64) * sizeof(Photo));
        if (!more) return 1;
        found = more, found_room = found_room * 2 + 64;
    }
    Photo *p = &found[found_count++];
    memset(p, 0, sizeof(*p));
    strcpy(p->path, path), p->size = f.size, p->changed = f.changed;
    char key[260];
    int n = snprintf(key, sizeof(key), "\n%lld %llu %s|", (long long)p->size, (unsigned long long)p->changed, path);
    const char *known = old_index ? strstr(old_index, key) : NULL;
    if (known && strlen(known + n) >= 19) { memcpy(p->taken, known + n, 19); return 0; }
    if (ends(path, ".jpg") || ends(path, ".jpeg")) { /* the camera's part is at the beginning */
        int fd = open(path, OPEN_READ);
        unsigned char *d = malloc(131072);
        size_t len = 0;
        image_exif e;
        for (i64 got; fd >= 0 && d && len < 131072 && (got = read(fd, d + len, 131072 - len)) > 0;) len += (size_t)got;
        if (fd >= 0) close(fd);
        if (d && image_exif_read(d, len, &e)) strcpy(p->taken, e.taken);
        free(d);
    }
    if (!p->taken[0]) format_time(f.changed + (u64)((i64)time_zone_minutes() * 60), p->taken);
    return 0;
}
static int newer(const void *a, const void *b) {
    const Photo *x = a, *y = b;
    int c = strcmp(y->taken, x->taken);
    return c ? c : text_order(x->path, y->path);
}
static void sort_photos(Photo *a, int n) { /* (heap sort) */
    Photo t;
    for (int end = n, start = n / 2; end > 1;) {
        if (start) start--;
        else end--, t = a[0], a[0] = a[end], a[end] = t;
        for (int i = start, k; (k = 2 * i + 1) < end; i = k) {
            if (k + 1 < end && newer(&a[k], &a[k + 1]) < 0) k++;
            if (newer(&a[i], &a[k]) >= 0) break;
            t = a[i], a[i] = a[k], a[k] = t;
        }
    }
}
static void thumb_name(const Photo *p, char *out) {
    char s[260];
    int n = snprintf(s, sizeof(s), "%s|%lld|%llu", p->path, (long long)p->size, (unsigned long long)p->changed);
    snprintf(out, 300, "%s/%08x%08x.jpg", KEPT, crc32_of(0, s, (size_t)n), crc32_of(0x5A17, s, (size_t)n));
}
static char (*keep_names)[24], gone[500][24]; /* (at most so many a time) */
static int keep_count, gone_count;
static int is_gone(const char *path, int is_folder, void *arg) {
    const char *n = path_name(path);
    int low = 0, high = keep_count;
    (void)arg;
    if (is_folder || strlen(n) != 20 || strcmp(n + 16, ".jpg")) return 0;
    while (low < high) { int mid = (low + high) / 2, c = strcmp(keep_names[mid], n); if (!c) return 0; if (c < 0) low = mid + 1; else high = mid; }
    strcpy(gone[gone_count++], n);
    return gone_count == 500;
}
static void scan(void *arg) {
    (void)arg;
    old_index = read_all(home_path(".photos/index"), NULL);
    folder_each(home_path("Pictures"), one_file, NULL);
    sort_photos(found, found_count);
    size_t room = 64, at = 1;
    for (int i = 0; i < found_count; i++) room += strlen(found[i].path) + 80;
    char *text = malloc(room);
    if (text) {
        text[0] = '\n';
        for (int i = 0; i < found_count; i++) at += (size_t)snprintf(text + at, room - at, "%lld %llu %s|%s\n", (long long)found[i].size, (unsigned long long)found[i].changed, found[i].path, found[i].taken);
        mkdir(KEPT);
        if (!old_index || strcmp(old_index, text)) file_put(home_path(".photos/index"), text, at);
        free(text);
    }
    /* Small ones of pictures that are gone. */
    keep_names = malloc((size_t)(found_count + 1) * sizeof(keep_names[0])), keep_count = 0, gone_count = 0;
    if (keep_names) {
        char name[300];
        for (int i = 0; i < found_count; i++) thumb_name(&found[i], name), snprintf(keep_names[keep_count++], 24, "%s", path_name(name));
        for (int gap = keep_count / 2; gap; gap /= 2) for (int i = gap; i < keep_count; i++) for (int k = i; k >= gap && strcmp(keep_names[k - gap], keep_names[k]) > 0; k -= gap) { char s[24]; memcpy(s, keep_names[k], 24), memcpy(keep_names[k], keep_names[k - gap], 24), memcpy(keep_names[k - gap], s, 24); }
        folder_each(KEPT, is_gone, NULL);
        for (int i = 0; i < gone_count; i++) snprintf(name, sizeof(name), "%s/%s", KEPT, gone[i]), file_delete(name);
        free(keep_names), keep_names = NULL;
    }
    free(old_index), old_index = NULL;
    scan_done = 1;
    fd_write(wake[1], "s", 1);
    thread_exit();
}
static void start_scan(void) {
    if (scanning) return;
    scanning = 1, scan_done = 0, found = NULL, found_count = found_room = 0;
    if (thread_create(scan, NULL) < 0) scanning = 0;
}

/* ---------------------------------------------------------------- the small ones (in threads) */

static void cover(const image *p, unsigned *out) { /* its middle, as a square */
    int side = p->width < p->height ? p->width : p->height;
    image part = {side, side, NULL}, small;
    if (!(part.pixels = malloc((size_t)side * (size_t)side * 4))) return;
    for (int y = 0; y < side; y++) memcpy(part.pixels + (size_t)y * (size_t)side, p->pixels + (size_t)(y + (p->height - side) / 2) * (size_t)p->width + (p->width - side) / 2, (size_t)side * 4);
    if (photo_small(&part, THUMB, THUMB, &small) == 0) {
        canvas c = {out, THUMB, THUMB, THUMB};
        on_white(&small);
        fill_rect(&c, 0, 0, THUMB, THUMB, 0xFFFFFF);
        image_draw(&c, &small, (THUMB - small.width) / 2, (THUMB - small.height) / 2, small.width, small.height);
        for (int i = 0; i < THUMB * THUMB; i++) out[i] |= 0xFF000000; /* (a canvas knows nothing of being seen through) */
        free(small.pixels);
    }
    free(part.pixels);
}
static void helper(void *arg) {
    (void)arg;
    for (;;) {
        Photo p;
        mutex_lock(&lock);
        while (!wanted_count) cond_wait(&work, &lock);
        int i = wanted[0], g = generation;
        memmove(wanted, wanted + 1, (size_t)--wanted_count * sizeof(int));
        if (i >= count || all[i].thumb || all[i].failed) { mutex_unlock(&lock); continue; }
        p = all[i], all[i].failed = 2; /* (being made) */
        mutex_unlock(&lock);
        char kept[300], why[120];
        unsigned *t = malloc(THUMB * THUMB * 4);
        image im;
        thumb_name(&p, kept);
        int good = 0;
        if (t && load(kept, &im, NULL, why) == 0) {
            if (im.width == THUMB && im.height == THUMB) memcpy(t, im.pixels, THUMB * THUMB * 4), good = 1;
            free(im.pixels);
        }
        if (t && !good && load(p.path, &im, NULL, why) == 0) {
            size_t len;
            cover(&im, t), free(im.pixels), good = 1;
            unsigned char *j = jpeg_encode(t, THUMB, THUMB, THUMB, 85, NULL, 0, &len);
            if (j) file_write(kept, j, len), free(j);
        }
        mutex_lock(&lock);
        if (g != generation) for (i = 0; i < count && strcmp(all[i].path, p.path); i++) {}
        if (i < count && good && !all[i].thumb) all[i].thumb = t, all[i].failed = 0, t = NULL;
        else if (i < count) all[i].failed = !good;
        mutex_unlock(&lock);
        free(t);
        fd_write(wake[1], "t", 1);
    }
}

/* ---------------------------------------------------------------- albums */

static int in_album(int album, const char *path) { for (int i = 0; i < member_count; i++) if (members[i].album == album && !strcmp(members[i].path, path)) return i + 1; return 0; }
static void add_member(int album, const char *path) {
    if (in_album(album, path) || strlen(path) >= sizeof(members[0].path)) return;
    if (member_count == member_room) {
        Member *more = realloc(members, (size_t)(member_room * 2 + 32) * sizeof(Member));
        if (!more) return;
        members = more, member_room = member_room * 2 + 32;
    }
    members[member_count].album = album, strcpy(members[member_count++].path, path);
}
static void drop_member(int album, const char *path) { int k = in_album(album, path); if (k) memmove(&members[k - 1], &members[k], (size_t)(member_count - k) * sizeof(Member)), member_count--; }
static void read_albums(void) {
    char *text = read_all(ALBUMS, NULL);
    int n, now = 0;
    albums = 1, strcpy(album_name[0], "Favourites");
    if (!text) return;
    char **lines = split_lines(text, &n);
    for (int i = 0; lines && i < n; i++) {
        size_t len = strlen(lines[i]);
        if (lines[i][0] == '[' && len > 2 && lines[i][len - 1] == ']') {
            lines[i][len - 1] = 0;
            for (now = 0; now < albums && strcmp(album_name[now], lines[i] + 1); now++) {}
            if (now == albums) { if (albums == 40 || len > 49) { now = -1; continue; } strcpy(album_name[albums++], lines[i] + 1); }
        } else if (lines[i][0] == '/' && now >= 0) add_member(now, lines[i]);
    }
    free(lines), free(text);
}
static void write_albums(void) {
    size_t room = 64 + (size_t)albums * 60, at = 0;
    for (int i = 0; i < member_count; i++) room += strlen(members[i].path) + 2;
    char *t = malloc(room);
    if (!t) return;
    for (int a = 0; a < albums; a++) {
        at += (size_t)snprintf(t + at, room - at, "[%s]\n", album_name[a]);
        for (int i = 0; i < member_count; i++) if (members[i].album == a) at += (size_t)snprintf(t + at, room - at, "%s\n", members[i].path);
    }
    if (file_put(ALBUMS, t, at) != 0) gui_notify("The albums could not be saved");
    free(t);
}

/* ---------------------------------------------------------------- the grid */

static int grid_w(void) { return win->width - SIDE; }
static int columns(void) { int n = (grid_w() - 24) / CELL; return n < 1 ? 1 : n; }
static int new_month(int k) { return k == 0 || strncmp(all[shown[k]].taken, all[shown[k - 1]].taken, 7); }
static void arrange(void) {
    int y = 8, col = 0, per = columns();
    for (int k = 0; k < shown_count; k++) {
        if (new_month(k)) { if (col) y += CELL; y += 34, col = 0; }
        else if (col == per) y += CELL, col = 0;
        place_y[k] = y << 8 | col++;
    }
    content_h = shown_count ? y + CELL + 8 : 0;
    int most = content_h - (win->height - BAR);
    if (scroll > most) scroll = most;
    if (scroll < 0) scroll = 0;
}
static void choose_shown(void) { /* which belong to this view */
    char open_path[200] = "";
    if (focus >= 0 && focus < shown_count) strcpy(open_path, all[shown[focus]].path);
    free(shown), free(place_y);
    shown = malloc((size_t)(count + 1) * sizeof(int)), place_y = malloc((size_t)(count + 1) * sizeof(int));
    shown_count = 0, focus = -1;
    if (!shown || !place_y) return;
    for (int i = 0; i < count; i++) {
        if (view >= 0 && !in_album(view, all[i].path)) { all[i].chosen = 0; continue; }
        if (!strcmp(all[i].path, open_path)) focus = shown_count;
        shown[shown_count++] = i;
    }
    arrange();
}
static void take_scan(void) {
    mutex_lock(&lock);
    for (int i = 0; i < found_count; i++)
        for (int k = 0; k < count; k++)
            if (!strcmp(found[i].path, all[k].path)) {
                if (found[i].changed == all[k].changed && found[i].size == all[k].size) found[i].thumb = all[k].thumb, all[k].thumb = NULL;
                found[i].chosen = all[k].chosen;
                break;
            }
    char open_path[200] = "";
    if (focus >= 0 && focus < shown_count) strcpy(open_path, all[shown[focus]].path);
    for (int i = 0; i < count; i++) free(all[i].thumb);
    free(all);
    all = found, count = found_count, found = NULL, generation++, wanted_count = 0;
    focus = -1, choose_shown();
    for (int k = 0; k < shown_count; k++) if (!strcmp(all[shown[k]].path, open_path)) focus = k;
    mutex_unlock(&lock);
    scanning = scan_done = 0;
}

static int month_title(const char *taken, char *out) {
    static const char *const M[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    int m = (taken[5] - '0') * 10 + taken[6] - '0';
    return snprintf(out, 40, "%s %.4s", m >= 1 && m <= 12 ? M[m - 1] : "", taken);
}
static int cell_at(int x, int y) {
    if (x < SIDE || y < BAR) return -1;
    for (int k = 0; k < shown_count; k++) {
        int cx = SIDE + 12 + (place_y[k] & 255) * CELL, cy = BAR + (place_y[k] >> 8) - scroll;
        if (x >= cx && x < cx + THUMB && y >= cy && y < cy + THUMB) return k;
    }
    return -1;
}
static int chosen_count(void) { int n = 0; for (int k = 0; k < shown_count; k++) n += all[shown[k]].chosen; return n; }

static const struct { const char *label; int x, w; } GRID_BUTTONS[] = {{"Slide show", 12, 88}, {"New album", 106, 86}, {"Look again", 198, 86}};
static void draw_side(canvas *c) {
    char s[60];
    ui_surface(c, 0, BAR, SIDE, win->height - BAR, 0, 0xF1F5FA, 0xF1F5FA);
    fill_rect(c, SIDE - 1, BAR, 1, win->height - BAR, UI_RULE);
    for (int i = -1; i < albums; i++) {
        int y = BAR + 10 + (i + 1) * 28 + (i > 0 ? 26 : 0) - side_scroll, n = 0;
        if (y < BAR || y > win->height) continue;
        if (i == 1) ui_text(c, 14, y - 20, "ALBUMS", 11, 1, UI_FAINT);
        if (view == i) ui_pick(c, 6, y, SIDE - 13, 26, 1);
        else if (mode == GRID && mouse_x < SIDE - 6 && mouse_y >= y && mouse_y < y + 26) ui_pick(c, 6, y, SIDE - 13, 26, 0);
        ui_icon(c, 12, y + 4, 18, i < 0 ? ICON_PICTURES : i == 0 ? ICON_PICTURE : ICON_FOLDER);
        if (i < 0) n = count;
        else for (int k = 0; k < member_count; k++) n += members[k].album == i;
        snprintf(s, sizeof(s), "%d", n);
        int w = ui_text_width(s, 11, 0);
        ui_text(c, SIDE - 16 - w, y + 7, s, 11, 0, UI_FAINT);
        ui_text_fit(c, 36, y + 5, SIDE - 60 - w, i < 0 ? "All pictures" : album_name[i], UI_SIZE, 0, UI_INK);
    }
}
static void heart(canvas *c, int x, int y) {
    ui_box(c, x, y, 20, 20, 10, 0x50000000, 0x50000000);
    ui_letters(c, x + 5, y + 15, "\xE2\x99\xA5", 3, 3, 12 * 64, 0xFF6B81);
}
static void draw_grid(void) {
    canvas *c = &win->pixels;
    char s[90];
    int ww = win->width, wh = win->height, n = chosen_count(), kept = 0;
    ui_surface(c, SIDE, BAR, ww - SIDE, wh - BAR, 0, 0xFFFFFF, 0xFFFFFF);
    canvas area = {c->pixels + (size_t)BAR * (size_t)c->stride + SIDE, ww - SIDE, wh - BAR, c->stride};
    clock_++;
    mutex_lock(&lock);
    wanted_count = 0;
    for (int k = 0; k < shown_count; k++) {
        int x = 12 + (place_y[k] & 255) * CELL, y = (place_y[k] >> 8) - scroll;
        Photo *p = &all[shown[k]];
        if (y + CELL < -CELL || y > area.height + CELL) continue;
        if (new_month(k)) month_title(p->taken, s), ui_text(&area, 14, y - 26, s, 16, 1, UI_INK);
        p->used = clock_;
        if (p->thumb) {
            image im = {THUMB, THUMB, p->thumb};
            image_draw(&area, &im, x, y, THUMB, THUMB);
        } else {
            ui_surface(&area, x, y, THUMB, THUMB, 2, 0xE6ECF3, 0xD9E1EB);
            if (p->failed == 1) ui_text(&area, x + (THUMB - ui_text_width("cannot be read", 11, 0)) / 2, y + 66, "cannot be read", 11, 0, UI_FAINT);
            else if (!p->failed && wanted_count < 256) wanted[wanted_count++] = shown[k];
        }
        if (p->chosen) for (int i = 0; i < 4; i++) ui_frame(&area, x - 2 + i, y - 2 + i, THUMB + 4 - 2 * i, THUMB + 4 - 2 * i, 0, i == 3 ? 0xFFFFFF : ui_accent(0x2F7BD0));
        else if (k == hot) ui_frame(&area, x - 1, y - 1, THUMB + 2, THUMB + 2, 0, ui_accent(0x2F7BD0));
        if (in_album(0, p->path)) heart(&area, x + THUMB - 26, y + THUMB - 26);
    }
    if (wanted_count) cond_wake(&work);
    for (int i = 0; i < count; i++) kept += all[i].thumb != NULL;
    for (int i = 0; i < count && kept > 400; i++) if (all[i].thumb && all[i].used + 3 < clock_) free(all[i].thumb), all[i].thumb = NULL, kept--;
    mutex_unlock(&lock);
    if (!shown_count) {
        const char *t = scanning && !count ? "Looking for pictures..." : view < 0 ? "No pictures yet" : "Nothing in here yet", *h = view < 0 ? "Drop some on this window, or put them into the folder Pictures." : "Choose pictures and right-click them to put them here.";
        ui_text(c, SIDE + (ww - SIDE - ui_text_width(t, 20, 1)) / 2, wh / 2 - 30, t, 20, 1, UI_FAINT);
        if (!scanning || count) ui_text(c, SIDE + (ww - SIDE - ui_text_width(h, UI_SIZE, 0)) / 2, wh / 2 + 4, h, UI_SIZE, 0, UI_FAINT);
    }
    if (content_h > wh - BAR) ui_scrollbar(c, ww - 14, BAR, 14, wh - BAR, scroll, wh - BAR, content_h);
    draw_side(c);
    ui_toolbar(c, 0, 0, ww, BAR);
    for (int i = 0; i < 3; i++) ui_button(c, GRID_BUTTONS[i].x, 9, GRID_BUTTONS[i].w, 26, GRID_BUTTONS[i].label, (mouse_y >= 9 && mouse_y < 35 && mouse_x >= GRID_BUTTONS[i].x && mouse_x < GRID_BUTTONS[i].x + GRID_BUTTONS[i].w ? UI_LIT : 0) | (i == 0 && !shown_count ? UI_OFF : 0));
    if (n) snprintf(s, sizeof(s), "%d of %d chosen", n, shown_count);
    else snprintf(s, sizeof(s), shown_count == 1 ? "1 picture" : "%d pictures", shown_count);
    ui_text(c, ww - 16 - ui_text_width(s, UI_SIZE, 0), 14, s, UI_SIZE, 0, UI_FAINT);
}

/* ---------------------------------------------------------------- one picture */

static void open_one(int k) {
    image im;
    if (k < 0 || k >= shown_count) return;
    focus = k, trouble[0] = 0;
    image_free(&big), full_w = full_h = 0;
    if (load(all[shown[k]].path, &im, &about, trouble) == 0) {
        full_w = im.width, full_h = im.height;
        on_white(&im);
        if (im.width > LARGEST || im.height > LARGEST) {
            if (photo_small(&im, LARGEST, LARGEST, &big) != 0) big.pixels = NULL, strcpy(trouble, "not enough memory");
            free(im.pixels);
        } else big = im;
    }
    mode = ONE;
    char s[120];
    snprintf(s, sizeof(s), "%.90s - Photos", path_name(all[shown[k]].path)), gui_set_title(win, s);
}
static void to_grid(void) {
    if (sliding) sliding = 0, gui_full(win, 0);
    mode = GRID, image_free(&big), gui_set_title(win, "Photos");
    if (focus >= 0 && focus < shown_count) { int y = place_y[focus] >> 8, h = win->height - BAR; if (y < scroll || y + CELL > scroll + h) scroll = y - h / 3; arrange(); }
}
static void fit(int w, int h, int room_w, int room_h, int *ow, int *oh) {
    double k = (double)room_w / w, m = (double)room_h / h;
    if (m < k) k = m;
    if (k > 1) k = 1;
    *ow = (int)(w * k + 0.5), *oh = (int)(h * k + 0.5);
    if (*ow < 1) *ow = 1;
    if (*oh < 1) *oh = 1;
}
/* Shown smooth: made smaller with the mean of its pixels, and kept as long as the size is the same. */
static image fitted;
static const unsigned *fitted_of;
static void draw_smooth(canvas *c, const image *im, int x, int y, int w, int h) {
    if (fitted_of != im->pixels || fitted.width != w || fitted.height != h || !fitted.pixels) {
        image_free(&fitted);
        if (photo_small(im, w, h, &fitted) != 0 || fitted.width != w || fitted.height != h) { image_draw(c, im, x, y, w, h); return; }
        fitted_of = im->pixels;
    }
    image_draw(c, &fitted, x, y, w, h);
}
static const struct { const char *label; int w; } ONE_BUTTONS[] = {{"\xE2\x97\x84  All", 62}, {"Correct", 70}, {"Favourite", 82}, {"Slide show", 88}, {"Delete", 64}};
static int one_x(int i) { int x = 12; while (i--) x += ONE_BUTTONS[i].w + 6; return x; }
static void draw_one(void) {
    canvas *c = &win->pixels;
    int ww = win->width, wh = win->height, top = sliding ? 0 : BAR, foot = sliding ? 0 : 28, w, h;
    char s[300], t[60];
    fill_rect(c, 0, top, ww, wh - top, sliding ? 0 : ui_theme_dark() ? 0x14181E : 0x23282F);
    if (big.pixels) {
        fit(big.width, big.height, ww - (sliding ? 0 : 24), wh - top - foot - (sliding ? 0 : 20), &w, &h);
        draw_smooth(c, &big, (ww - w) / 2, top + (wh - top - foot - h) / 2, w, h);
    } else ui_text(c, (ww - ui_text_width(trouble, 15, 0)) / 2, wh / 2, trouble, 15, 0, 0xC8D0DA);
    if (sliding) return;
    const Photo *p = &all[shown[focus]];
    if (mouse_y > BAR && mouse_y < wh - foot) for (int i = 0; i < 2; i++) { /* the arrows at the sides */
        int x = i ? ww - 52 : 12;
        if ((i ? focus + 1 >= shown_count : !focus) || (i ? mouse_x < ww - 120 : mouse_x > 120)) continue;
        ui_box(c, x, wh / 2 - 20, 40, 40, 20, 0x40000000, 0x40000000);
        ui_letters(c, x + 14, wh / 2 + 6, i ? "\xE2\x96\xBA" : "\xE2\x97\x84", 3, 3, 16 * 64, 0xFFFFFF);
    }
    int n = snprintf(s, sizeof(s), "%s    %d x %d    %.16s", size_words(p->size, t), full_w, full_h, p->taken);
    if (about.camera[0]) n += snprintf(s + n, sizeof(s) - (size_t)n, "    %s", about.camera);
    if (about.aperture > 0) n += snprintf(s + n, sizeof(s) - (size_t)n, "    f/%d.%d", (int)(about.aperture + 0.05), (int)(about.aperture * 10 + 0.5) % 10);
    if (about.exposure > 0) n += about.exposure < 0.4 ? snprintf(s + n, sizeof(s) - (size_t)n, "    1/%d s", (int)(1 / about.exposure + 0.5)) : snprintf(s + n, sizeof(s) - (size_t)n, "    %d.%d s", (int)about.exposure, (int)(about.exposure * 10 + 0.5) % 10);
    if (about.iso) n += snprintf(s + n, sizeof(s) - (size_t)n, "    ISO %d", about.iso);
    if (about.focal > 0) snprintf(s + n, sizeof(s) - (size_t)n, "    %d mm", (int)(about.focal + 0.5));
    ui_text_fit(c, 14, wh - 22, ww - 28, s, 12, 0, 0xB8C2CE);
    ui_toolbar(c, 0, 0, ww, BAR);
    for (int i = 0; i < 5; i++) { int x = one_x(i); ui_button(c, x, 9, ONE_BUTTONS[i].w, 26, ONE_BUTTONS[i].label, (mouse_y >= 9 && mouse_y < 35 && mouse_x >= x && mouse_x < x + ONE_BUTTONS[i].w ? UI_LIT : 0) | (i == 1 && !big.pixels ? UI_OFF : 0) | (i == 2 && in_album(0, p->path) ? UI_ON : 0)); }
    snprintf(s, sizeof(s), "%s   (%d of %d)", path_name(p->path), focus + 1, shown_count);
    int room = ww - one_x(5) - 24, sw = ui_text_width(s, UI_SIZE, 0);
    ui_text_fit(c, sw < room ? ww - 16 - sw : one_x(5) + 8, 14, room, s, UI_SIZE, 0, UI_INK);
}
static void slide_show(void) {
    if (!shown_count) return;
    open_one(focus >= 0 ? focus : 0);
    sliding = 1, slide_at = uptime_ms() + 4000, gui_full(win, 1);
}

/* ---------------------------------------------------------------- corrections */

static PhotoEdit edit, undo[60];
static int undo_count, cropping, ratio, before, slider = -1, corner = -1, grab_x, grab_y, made_ok;
static float crop[4], crop_was[4];
static image made;              /* how it looks now */
static const struct { const char *name; size_t at; float low, high; } SLIDERS[] = {
#define S(n, f) {n, __builtin_offsetof(PhotoEdit, f), -100, 100}
    S("Light", light), S("Contrast", contrast), S("Bright parts", highlights), S("Dark parts", shadows), S("Warmth", warmth), S("Tint", tint), S("Colour", color), S("Sharpness", sharp), S("Corners", corners), {"Straighten", __builtin_offsetof(PhotoEdit, straighten), -15, 15}};
#define SLIDER_COUNT 10
#define VALUE(i) (*(float *)((char *)&edit + SLIDERS[i].at))
static const struct { const char *label; int x, y, w; } EDIT_BUTTONS[] = {{"By itself", 12, 10, 76}, {"Undo", 92, 10, 52}, {"As it was", 148, 10, 102}, {"\xE2\x86\xBA", 12, 42, 40}, {"\xE2\x86\xBB", 56, 42, 40}, {"Mirror", 100, 42, 62}, {"Crop", 166, 42, 84}, {"Style", 12, 74, 238}};
enum { AUTO, UNDO, RESET, LEFT, RIGHT, MIRROR, CROP, STYLE, EDIT_COUNT };
static const char *const RATIOS[] = {"Any shape", "Square", "4 : 3", "3 : 2", "16 : 9", "3 : 4", "2 : 3", "9 : 16"};
static const float RATIO[] = {0, 1, 4 / 3.0f, 1.5f, 16 / 9.0f, 0.75f, 2 / 3.0f, 9 / 16.0f};
#define SLIDER_Y(i) (BAR + 112 + (i) * 38)

static void remake(void) {
    PhotoEdit e = edit;
    if (cropping) e.left = e.top = e.right = e.bottom = 0;
    if (before) memset(&e, 0, sizeof(e));
    image_free(&made), fitted_of = NULL;
    made_ok = big.pixels && photo_make(&big, &e, 1000, &made) == 0;
}
static void keep(void) {
    if (undo_count && !memcmp(&undo[undo_count - 1], &edit, sizeof(edit))) return;
    if (undo_count == 60) memmove(undo, undo + 1, sizeof(undo) - sizeof(undo[0])), undo_count--;
    undo[undo_count++] = edit;
}
static void begin_edit(void) {
    if (!big.pixels) return;
    mode = EDIT, memset(&edit, 0, sizeof(edit)), undo_count = cropping = before = 0, slider = corner = -1;
    remake();
}
static void leave_edit(void) { mode = ONE, image_free(&made), made_ok = 0, fitted_of = NULL, gui_unsaved(win, 0); }

static void picture_place(int *x, int *y, int *w, int *h) {
    int rw = win->width - PANEL, rh = win->height - BAR;
    fit(made.width, made.height, rw - 40, rh - 40, w, h);
    *x = (rw - *w) / 2, *y = BAR + (rh - *h) / 2;
}
static void shape_crop(void) { /* the chosen shape, as large as fits in what is there */
    if (ratio <= 0) return;
    float full = (float)made.width / (float)made.height, w = crop[2] - crop[0], h = crop[3] - crop[1], want = RATIO[ratio] / full, mx = (crop[0] + crop[2]) / 2, my = (crop[1] + crop[3]) / 2;
    if (w / h > want) w = h * want;
    else h = w / want;
    crop[0] = mx - w / 2, crop[2] = mx + w / 2, crop[1] = my - h / 2, crop[3] = my + h / 2;
}
static void crop_on(void) {
    cropping = 1, ratio = 0;
    int all_of_it = edit.right <= edit.left;
    crop[0] = all_of_it ? 0 : edit.left, crop[1] = all_of_it ? 0 : edit.top, crop[2] = all_of_it ? 1 : edit.right, crop[3] = all_of_it ? 1 : edit.bottom;
    remake();
}
static void crop_off(int use) {
    cropping = 0;
    if (use) {
        keep();
        int all_of_it = crop[0] <= 0.001f && crop[1] <= 0.001f && crop[2] >= 0.999f && crop[3] >= 0.999f;
        edit.left = all_of_it ? 0 : crop[0], edit.top = all_of_it ? 0 : crop[1], edit.right = all_of_it ? 0 : crop[2], edit.bottom = all_of_it ? 0 : crop[3];
    }
    remake();
}
/* A quarter turn of what is seen, with what was cut. */
static void turn(int right) {
    float l = edit.left, t = edit.top, r = edit.right, b = edit.bottom;
    int cut = r > l;
    edit.turn = (edit.turn + (right != edit.flip ? 1 : 3)) % 4;
    if (cut && right) edit.left = 1 - b, edit.top = l, edit.right = 1 - t, edit.bottom = r;
    if (cut && !right) edit.left = t, edit.top = 1 - r, edit.right = b, edit.bottom = 1 - l;
}
static void does(int i) {
    if (cropping && i != CROP) crop_off(1);
    if (i == UNDO) { if (undo_count) edit = undo[--undo_count]; remake(); return; }
    if (i == CROP) { if (cropping) crop_off(1); else crop_on(); return; }
    keep();
    if (i == AUTO) photo_auto(&big, &edit);
    if (i == RESET) memset(&edit, 0, sizeof(edit));
    if (i == LEFT || i == RIGHT) turn(i == RIGHT);
    if (i == MIRROR) { float l = edit.left; edit.flip = !edit.flip, edit.straighten = -edit.straighten; if (edit.right > l) edit.left = 1 - edit.right, edit.right = 1 - l; }
    if (i == STYLE) {
        gui_menu_item items[12];
        int n = 0;
        for (; PHOTO_STYLES[n]; n++) items[n] = (gui_menu_item){PHOTO_STYLES[n], NULL, 0, 0};
        int k = gui_menu(win, win->width - PANEL + 12, BAR + 102, items, n);
        if (k >= 0) edit.style = k;
    }
    remake();
}
static void draw_edit(void) {
    canvas *c = &win->pixels;
    int ww = win->width, wh = win->height, x, y, w, h, px = ww - PANEL;
    char s[80];
    fill_rect(c, 0, BAR, px, wh - BAR, ui_theme_dark() ? 0x14181E : 0x23282F);
    if (made_ok) {
        picture_place(&x, &y, &w, &h);
        draw_smooth(c, &made, x, y, w, h);
        if (cropping) {
            int l = x + (int)(crop[0] * w + 0.5f), t = y + (int)(crop[1] * h + 0.5f), r = x + (int)(crop[2] * w + 0.5f), b = y + (int)(crop[3] * h + 0.5f);
            unsigned dim = 0x60000000;
            ui_box(c, x, y, w, t - y, 0, dim, dim), ui_box(c, x, b, w, y + h - b, 0, dim, dim), ui_box(c, x, t, l - x, b - t, 0, dim, dim), ui_box(c, r, t, x + w - r, b - t, 0, dim, dim);
            ui_frame(c, l, t, r - l, b - t, 0, 0xFFFFFF);
            for (int i = 1; i < 3; i++) ui_box(c, l + (r - l) * i / 3, t, 1, b - t, 0, 0x90FFFFFF, 0x90FFFFFF), ui_box(c, l, t + (b - t) * i / 3, r - l, 1, 0, 0x90FFFFFF, 0x90FFFFFF);
            for (int i = 0; i < 4; i++) ui_box(c, (i & 1 ? r : l) - 5, (i & 2 ? b : t) - 5, 11, 11, 2, 0xFFFFFF, 0xE4EAF2);
            snprintf(s, sizeof(s), "%d x %d", (int)((edit.turn & 1 ? full_h : full_w) * (crop[2] - crop[0]) + 0.5f), (int)((edit.turn & 1 ? full_w : full_h) * (crop[3] - crop[1]) + 0.5f));
            ui_text(c, l + 6, t + 6, s, 12, 1, 0xFFFFFF);
        }
    }
    ui_surface(c, px, BAR, PANEL, wh - BAR, 0, 0xF1F5FA, 0xF1F5FA);
    for (int i = 0; i < EDIT_COUNT; i++) {
        int bx = px + EDIT_BUTTONS[i].x, by = BAR + EDIT_BUTTONS[i].y;
        snprintf(s, sizeof(s), i == STYLE ? "Style: %s" : "%s", i == STYLE ? PHOTO_STYLES[edit.style] : i == CROP && cropping ? "Done" : EDIT_BUTTONS[i].label);
        int state = (mouse_x >= bx && mouse_x < bx + EDIT_BUTTONS[i].w && mouse_y >= by && mouse_y < by + 26 ? UI_LIT : 0) | (i == CROP && cropping ? UI_ON : 0) | ((i == UNDO && !undo_count) || (i == RESET && !photo_changed(&edit)) ? UI_OFF : 0);
        if (i == LEFT || i == RIGHT) ui_button(c, bx, by, EDIT_BUTTONS[i].w, 26, "", state), ui_letters(c, bx + 12, by + 19, EDIT_BUTTONS[i].label, 3, 3, 17 * 64, UI_INK);
        else ui_button(c, bx, by, EDIT_BUTTONS[i].w, 26, s, state);
    }
    for (int i = 0; i < SLIDER_COUNT; i++) {
        int sy = SLIDER_Y(i), v = (int)(VALUE(i) * (i == 9 ? 10 : 1) + (VALUE(i) < 0 ? -0.5f : 0.5f));
        ui_text(c, px + 14, sy, SLIDERS[i].name, 12, 0, UI_INK);
        if (i == 9) snprintf(s, sizeof(s), "%s%d.%d\xC2\xB0", v < 0 ? "-" : "", (v < 0 ? -v : v) / 10, (v < 0 ? -v : v) % 10);
        else snprintf(s, sizeof(s), "%s%d", v > 0 ? "+" : "", v);
        ui_text(c, ww - 14 - ui_text_width(s, 12, 0), sy, s, 12, 0, v ? UI_BLUE : UI_FAINT);
        ui_slider(c, px + 14, sy + 14, PANEL - 28, (int)((VALUE(i) - SLIDERS[i].low) / (SLIDERS[i].high - SLIDERS[i].low) * 1000), 1000, slider == i ? UI_LIT : 0);
    }
    ui_toolbar(c, 0, 0, ww, BAR);
    static const struct { const char *label; int w; } TOP[] = {{"Save", 60}, {"Save a copy", 96}, {"Leave", 60}, {"Hold to compare", 122}};
    for (int i = 0, bx = 12; i < 4; bx += TOP[i++].w + 6) ui_button(c, bx, 9, TOP[i].w, 26, TOP[i].label, (mouse_y >= 9 && mouse_y < 35 && mouse_x >= bx && mouse_x < bx + TOP[i].w ? UI_LIT : 0) | (i != 2 && !photo_changed(&edit) && !cropping ? UI_OFF : 0) | (i == 3 && before ? UI_ON : 0));
    if (cropping) {
        snprintf(s, sizeof(s), "Shape: %s \xE2\x96\xBE", RATIOS[ratio]);
        ui_button(c, 374, 9, 150, 26, s, mouse_y >= 9 && mouse_y < 35 && mouse_x >= 374 && mouse_x < 524 ? UI_LIT : 0);
    } else if (full_w) {
        image whole = {full_w, full_h, NULL};
        photo_size(&whole, &edit, &w, &h), snprintf(s, sizeof(s), "%d x %d", w, h);
        ui_text(c, ww - 16 - ui_text_width(s, UI_SIZE, 0), 14, s, UI_SIZE, 0, UI_FAINT);
    }
}

/* Make it in full size and write it. 0, or -1 (then `error` says why). */
static int make_file(const char *from, const char *to, PhotoEdit *e, int by_itself, int size, char *error) {
    size_t len, n = 0;
    image im, out;
    unsigned char *d = (unsigned char *)read_all(from, &len), *file = NULL;
    if (!d) return snprintf(error, 120, "%s", last_error()), -1;
    if (image_decode(d, len, &im, error) != 0) return free(d), -1;
    if (by_itself) photo_auto(&im, e);
    int bad = photo_make(&im, e, size, &out);
    free(im.pixels);
    if (!bad) {
        if (ends(to, ".png")) {
            int clear = 0;
            for (size_t i = 0, all_px = (size_t)out.width * (size_t)out.height; i < all_px && !clear; i++) clear = out.pixels[i] >> 24 != 255;
            file = png_encode(out.pixels, out.width, out.height, out.width, clear, &n);
        } else on_white(&out), file = jpeg_encode(out.pixels, out.width, out.height, out.width, 92, d, len, &n);
        free(out.pixels);
    }
    free(d);
    if (!file) return strcpy(error, "not enough memory"), -1;
    bad = file_put(to, file, n);
    if (bad) snprintf(error, 120, "%s", last_error());
    free(file);
    return bad ? -1 : 0;
}
static void draw(void);
static void save(int copy) {
    char from[256], to[PATH_ROOM], trash[PATH_ROOM], why[160], s[300];
    if (cropping) crop_off(1);
    if (!photo_changed(&edit)) return;
    snprintf(from, sizeof(from), "%s", all[shown[focus]].path), snprintf(to, sizeof(to), "%s", from);
    int same_kind = ends(from, ".png") || ends(from, ".jpg") || ends(from, ".jpeg");
    if (copy || !same_kind) {
        char *dot = strrchr(to, '.');
        snprintf(dot, sizeof(to) - (size_t)(dot - to), " (corrected)%s", ends(from, ".png") ? ".png" : ".jpg");
        path_make_free(to);
    }
    fill_rect(&win->pixels, 0, BAR, win->width - PANEL, 30, 0x1D5FA8), ui_text(&win->pixels, 14, BAR + 7, "Saving...", UI_SIZE, 1, 0xFFFFFF), gui_update(win, 0, 0, win->width, win->height);
    trash[0] = 0;
    if (!strcmp(from, to)) { /* the new one is made first, beside it: nothing is lost if that fails */
        snprintf(s, sizeof(s), "%.*s.new%s", (int)(strrchr(to, '.') - to), to, strrchr(to, '.'));
        if (make_file(from, s, &edit, 0, 0, why) != 0) { snprintf(to, sizeof(to), "Not saved: %.200s", why), gui_notify(to); return; }
        if (trash_put(from, trash) != 0 || file_rename(s, to) != 0) {
            snprintf(why, sizeof(why), "Not saved: %s", last_error()), gui_notify(why);
            if (trash[0]) trash_restore(trash, NULL);
            file_delete(s);
            return;
        }
    } else if (make_file(from, to, &edit, 0, 0, why) != 0) { snprintf(s, sizeof(s), "Not saved: %s", why), gui_notify(s); return; }
    if (strcmp(from, to)) for (int a = 0; a < albums; a++) if (in_album(a, from)) add_member(a, to), write_albums();
    snprintf(s, sizeof(s), trash[0] ? "Saved\nThe picture as it was is in the Trash." : "Saved as\n%s", path_name(to)), gui_notify(s);
    leave_edit();
    if (!strcmp(from, to)) open_one(focus);
    start_scan();
}
static int may_leave(void) {
    if (mode != EDIT || (!photo_changed(&edit) && !cropping)) return 1;
    static const gui_menu_item ITEMS[] = {{"Save", NULL, 0, 0}, {"Save a copy", NULL, 0, 0}, {"Forget the corrections", NULL, 0, 0}, {"Go on correcting", NULL, 0, 0}};
    int k = gui_menu(win, 144, BAR - 4, ITEMS, 4);
    if (k == 0 || k == 1) { save(k); return mode != EDIT; }
    return k == 2;
}

/* ---------------------------------------------------------------- what can be done with them */

static oneline asked;
static int asking;              /* 1: a new album's name; 2: another name for this one */
static void new_album(const char *name) {
    char s[48];
    int k = 0;
    for (const char *p = name; *p && k < 46; p++) if (*p != '[' && *p != ']' && (unsigned char)*p >= 32) s[k++] = *p;
    while (k && s[k - 1] == ' ') k--;
    s[k] = 0;
    if (!k) return;
    for (int i = 0; i < albums; i++) if (!strcmp(album_name[i], s)) { gui_notify("There is an album of this name already"); return; }
    if (asking == 2 && view > 0) strcpy(album_name[view], s);
    else if (albums < 40) {
        strcpy(album_name[albums], s);
        for (int i = 0; i < shown_count; i++) if (all[shown[i]].chosen) add_member(albums, all[shown[i]].path);
        view = albums++;
    } else gui_notify("There are 40 albums; no more fit");
    write_albums(), scroll = 0, choose_shown();
}
static void each_chosen(int what, int album) { /* 0 into the album, 1 out of it, 2 to the Trash, 3 favourite or not */
    int n = 0, on = 0;
    char why[200] = "";
    if (what == 3) for (int k = 0; k < shown_count; k++) if (all[shown[k]].chosen && !in_album(0, all[shown[k]].path)) on = 1;
    for (int k = 0; k < shown_count; k++) {
        Photo *p = &all[shown[k]];
        if (!p->chosen) continue;
        if (what == 0 || (what == 3 && on)) add_member(album, p->path);
        else if (what == 1 || what == 3) drop_member(album, p->path);
        else if (trash_put(p->path, NULL) == 0) n++;
        else snprintf(why, sizeof(why), "%s: %s", path_name(p->path), last_error());
    }
    if (why[0]) gui_notify(why);
    if (what == 2) { if (n) start_scan(); }
    else write_albums();
    if (what == 1 || (what == 3 && view == 0)) choose_shown();
}
static void only(int k) { for (int i = 0; i < count; i++) all[i].chosen = 0; if (k >= 0) all[shown[k]].chosen = 1; }
static void picture_menu(int x, int y) {
    gui_menu_item items[52];
    int n = 0, one = chosen_count() == 1;
    const char *path = all[shown[focus]].path;
    enum { OPEN_, CORRECT, FAVOURITE, VIEWER, BACKGROUND, SHOW, OUT, AWAY, NEW, FIRST };
    int does_[52];
#define ITEM(l, k, i, o, d) items[n] = (gui_menu_item){l, k, i, o}, does_[n++] = d
    ITEM("Open", "Enter", ICON_PICTURE, !one, OPEN_);
    ITEM("Correct", "e", 0, !one, CORRECT);
    ITEM(in_album(0, path) ? "No favourite any more" : "Favourite", "f", 0, 0, FAVOURITE);
    ITEM(NULL, NULL, 0, 0, -1);
    for (int a = 1; a < albums && n < 40; a++) if (a != view) {
        static char labels[40][64];
        snprintf(labels[a], sizeof(labels[a]), "Into \"%s\"", album_name[a]);
        ITEM(labels[a], NULL, ICON_FOLDER, 0, FIRST + a);
    }
    ITEM("Into a new album...", NULL, 0, 0, NEW);
    if (view > 0) ITEM("Out of this album", NULL, 0, 0, OUT);
    ITEM(NULL, NULL, 0, 0, -1);
    ITEM("Open in the picture viewer", NULL, 0, !one, VIEWER);
    ITEM("Use as the background", NULL, 0, !one, BACKGROUND);
    ITEM("Show in Files", NULL, ICON_FILES, !one, SHOW);
    ITEM("Put in the Trash", "Delete", ICON_TRASH, 0, AWAY);
    int k = gui_menu(win, x, y, items, n), what = k < 0 ? -1 : does_[k];
    char line[260];
    if (what == OPEN_ || what == CORRECT) { open_one(focus); if (what == CORRECT) begin_edit(); }
    if (what == FAVOURITE) each_chosen(3, 0);
    if (what == VIEWER) gui_open_with("imgview", path);
    if (what == BACKGROUND && gui_setting_set("wallpaper", path) == 0) gui_settings_changed();
    if (what == SHOW) snprintf(line, sizeof(line), "%.*s", (int)(path_name(path) - path - 1), path), gui_open(line);
    if (what == OUT) each_chosen(1, view);
    if (what == AWAY) each_chosen(2, 0);
    if (what == NEW) asking = 1, oneline_set(&asked, "");
    if (what >= FIRST) each_chosen(0, what - FIRST);
}
static void album_menu(int a, int x, int y) {
    static const gui_menu_item ITEMS[] = {{"Another name...", NULL, 0, 0}, {"Forget this album (the pictures stay)", NULL, 0, 0}};
    view = a, scroll = 0, choose_shown(), draw();
    int k = gui_menu(win, x, y, ITEMS, 2);
    if (k == 0) asking = 2, oneline_set(&asked, album_name[a]);
    if (k == 1) {
        for (int i = member_count - 1; i >= 0; i--) {
            if (members[i].album == a) members[i] = members[--member_count];
            else if (members[i].album > a) members[i].album--;
        }
        for (int i = a; i + 1 < albums; i++) strcpy(album_name[i], album_name[i + 1]);
        albums--, view = -1, write_albums(), choose_shown();
    }
}
static void take_dropped(void) {
    char *list = gui_dropped_files(), to[PATH_ROOM], why[200] = "";
    int n = 0, lines_n;
    char **lines = list ? split_lines(list, &lines_n) : NULL;
    for (int i = 0; lines && i < lines_n; i++) {
        file_info f;
        if (!strncmp(lines[i], home_path("Pictures/"), strlen(home_path("Pictures/")))) continue; /* (it is there) */
        if (file_look(lines[i], &f, 1) != 0 || (f.kind != KIND_FOLDER && !is_picture(lines[i])) || snprintf(to, sizeof(to), "%s%s", home_path("Pictures/"), path_name(lines[i])) >= PATH_ROOM) continue;
        path_make_free(to);
        if (tree_copy(lines[i], to) == 0) n++;
        else snprintf(why, sizeof(why), "%s: %s", path_name(lines[i]), last_error());
    }
    free(lines), free(list);
    if (why[0]) gui_notify(why);
    if (n) start_scan();
}

/* ---------------------------------------------------------------- the window */

static void draw(void) {
    canvas *c = &win->pixels;
    if (mode == GRID) draw_grid();
    else if (mode == ONE) draw_one();
    else draw_edit();
    if (asking) {
        int x = win->width / 2 - 170, y = win->height / 2 - 60;
        ui_card(c, x, y, 340, 112);
        ui_text(c, x + 18, y + 14, asking == 1 ? "The new album's name" : "Another name for this album", 15, 1, UI_BLUE);
        ui_field(c, x + 18, y + 42, 304, 28, asked.text, asked.caret, "Holidays");
        ui_text(c, x + 18, y + 82, "Enter makes it, Escape does not.", 12, 0, UI_FAINT);
    }
    gui_update(win, 0, 0, win->width, win->height);
}
static void redraw(void) { if (mode == GRID) arrange(); draw(); }

static void step(int by) {
    if (!shown_count) return;
    int k = focus < 0 ? 0 : focus + by;
    if (sliding) k = (k + shown_count) % shown_count;
    if (k >= 0 && k < shown_count) open_one(k);
}
static void grid_key(int key, int mods) {
    int k = focus, per = columns();
    if (key == KEY_LEFT) k--;
    else if (key == KEY_RIGHT) k++;
    else if (key == KEY_HOME) k = 0;
    else if (key == KEY_END) k = shown_count - 1;
    else if (key == KEY_UP || key == KEY_DOWN) { /* the one above or below it */
        int col = k >= 0 ? place_y[k] & 255 : 0, y = k >= 0 ? place_y[k] >> 8 : 0, best = -1;
        if (k < 0) k = 0;
        else if (key == KEY_UP) { for (int i = k; i >= 0; i--) if (place_y[i] >> 8 < y) { if (best < 0) best = place_y[i] >> 8; if (place_y[i] >> 8 != best) break; k = i; if ((place_y[i] & 255) <= col) break; } }
        else for (int i = k; i < shown_count; i++) if (place_y[i] >> 8 > y) { if (best < 0) best = place_y[i] >> 8; if (place_y[i] >> 8 != best) break; k = i; if ((place_y[i] & 255) >= col) break; }
    } else if (key == KEY_PAGE_DOWN || key == KEY_PAGE_UP) { scroll += (win->height - BAR - 60) * (key == KEY_PAGE_DOWN ? 1 : -1), arrange(); return; }
    else if (key == '\n' || key == '\r') { if (focus >= 0) open_one(focus); return; }
    else if (key == 'e' && focus >= 0) { open_one(focus), begin_edit(); return; }
    else if (key == 'f') { each_chosen(3, 0); return; }
    else if (key == KEY_DELETE) { each_chosen(2, 0); return; }
    else if (key == 1) { for (int i = 0; i < shown_count; i++) all[shown[i]].chosen = 1; return; } /* Ctrl+A */
    else if (key == KEY_ESCAPE) { only(-1); return; }
    else return;
    (void)per, (void)mods;
    if (k < 0 || k >= shown_count) return;
    focus = k, only(k);
    int y = place_y[k] >> 8, h = win->height - BAR;
    if (y - 36 < scroll) scroll = y - 36;
    if (y + CELL > scroll + h) scroll = y + CELL - h;
    arrange();
}

static int press_x, press_y, press_k = -1, dragging, scrolling;
static u64 click_at;
static int click_k = -1;
static void grid_mouse(const gui_message *m, int pressed, int right, int released) {
    int x = m->a, y = m->b, k = cell_at(x, y);
    hot = k;
    if (scrolling) { if (released) scrolling = 0; else scroll = (y - BAR) * content_h / (win->height - BAR) - (win->height - BAR) / 2, arrange(); return; }
    if (press_k >= 0 && !dragging && (m->c & MOUSE_LEFT) && ((x - press_x) * (x - press_x) + (y - press_y) * (y - press_y) > 40 || x < 0)) { /* into another program */
        size_t room = 1, at = 0;
        if (press_k < shown_count && !all[shown[press_k]].chosen) only(press_k);
        for (int i = 0; i < shown_count; i++) if (all[shown[i]].chosen) room += strlen(all[shown[i]].path) + 1;
        char *list = malloc(room);
        if (list) {
            for (int i = 0; i < shown_count; i++) if (all[shown[i]].chosen) at += (size_t)snprintf(list + at, room - at, "%s%s", at ? "\n" : "", all[shown[i]].path);
            gui_drag_files(win, list, ICON_PICTURE), free(list);
        }
        dragging = 1;
    }
    if (released) {
        if (press_k >= 0 && !dragging && !(m->d & MOD_CTRL) && press_k < shown_count) only(press_k);
        press_k = -1, dragging = 0;
    }
    if (!pressed && !right) return;
    if (y < BAR) {
        for (int i = 0; pressed && i < 3; i++) if (y >= 9 && y < 35 && x >= GRID_BUTTONS[i].x && x < GRID_BUTTONS[i].x + GRID_BUTTONS[i].w) {
            if (i == 0) slide_show();
            if (i == 1) asking = 1, oneline_set(&asked, "");
            if (i == 2) start_scan();
        }
        return;
    }
    if (x < SIDE) {
        for (int i = -1; i < albums; i++) {
            int iy = BAR + 10 + (i + 1) * 28 + (i > 0 ? 26 : 0) - side_scroll;
            if (y < iy || y >= iy + 26) continue;
            if (right && i > 0) album_menu(i, x, y);
            else view = i, scroll = 0, focus = -1, only(-1), choose_shown();
        }
        return;
    }
    if (pressed && content_h > win->height - BAR && x >= win->width - 14) { scrolling = 1; return; }
    if (k < 0) { if (!(m->d & MOD_CTRL)) only(-1); return; }
    focus = k;
    if (right) { if (!all[shown[k]].chosen) only(k); draw(), picture_menu(x, y); return; }
    if (m->d & MOD_CTRL) { all[shown[k]].chosen = !all[shown[k]].chosen; return; }
    if (k == click_k && uptime_ms() - click_at < 450) { click_k = -1, press_k = -1; open_one(k); return; }
    click_k = k, click_at = uptime_ms(), press_k = k, press_x = x, press_y = y, dragging = 0;
    if (!all[shown[k]].chosen) only(k);
}
static void one_mouse(const gui_message *m, int pressed) {
    if (!pressed) return;
    if (sliding) { to_grid(); return; }
    for (int i = 0; i < 5; i++) if (m->b >= 9 && m->b < 35 && m->a >= one_x(i) && m->a < one_x(i) + ONE_BUTTONS[i].w) {
        only(focus);
        if (i == 0) to_grid();
        if (i == 1) begin_edit();
        if (i == 2) each_chosen(3, 0);
        if (i == 3) slide_show();
        if (i == 4) each_chosen(2, 0), to_grid();
        return;
    }
    if (m->b > BAR && m->a < 120) step(-1);
    else if (m->b > BAR && m->a > win->width - 120) step(1);
}
static int edit_mouse(const gui_message *m, int pressed, int released) { /* 1: draw again */
    int x = m->a, y = m->b, px = win->width - PANEL, ix, iy, iw, ih;
    if (before && released) { before = 0, remake(); return 1; }
    if (slider >= 0) {
        float v = (float)(x - px - 20) / (PANEL - 40), was = VALUE(slider);
        v = SLIDERS[slider].low + (v < 0 ? 0 : v > 1 ? 1 : v) * (SLIDERS[slider].high - SLIDERS[slider].low);
        if (v > -SLIDERS[slider].high * 0.03f && v < SLIDERS[slider].high * 0.03f) v = 0; /* (it likes the middle) */
        VALUE(slider) = v;
        if (released) slider = -1;
        if (v != was) remake();
        return 1;
    }
    if (corner >= 0) {
        picture_place(&ix, &iy, &iw, &ih);
        float dx = (float)(x - grab_x) / iw, dy = (float)(y - grab_y) / ih, least = 0.03f;
        memcpy(crop, crop_was, sizeof(crop));
        if (corner == 15) { /* all of it */
            if (dx < -crop[0]) dx = -crop[0];
            if (dy < -crop[1]) dy = -crop[1];
            if (dx > 1 - crop[2]) dx = 1 - crop[2];
            if (dy > 1 - crop[3]) dy = 1 - crop[3];
            crop[0] += dx, crop[2] += dx, crop[1] += dy, crop[3] += dy;
        } else {
            for (int i = 0; i < 4; i++) if (corner >> i & 1) {
                float v = crop[i] + (i & 1 ? dy : dx);
                v = v < 0 ? 0 : v > 1 ? 1 : v;
                if (i < 2 && v > crop[i + 2] - least) v = crop[i + 2] - least;
                if (i >= 2 && v < crop[i - 2] + least) v = crop[i - 2] + least;
                crop[i] = v;
            }
            if (ratio) { /* the side that was not taken hold of follows */
                float want = RATIO[ratio] / ((float)made.width / (float)made.height), w = crop[2] - crop[0], h = crop[3] - crop[1];
                if (!(corner & 5) || ((corner & 10) && w / h > want)) w = h * want;
                else h = w / want;
                float room_w = corner & 1 ? crop[2] : 1 - crop[0], room_h = corner & 2 ? crop[3] : 1 - crop[1];
                if (w > room_w) h *= room_w / w, w = room_w;
                if (h > room_h) w *= room_h / h, h = room_h;
                if (corner & 1) crop[0] = crop[2] - w; else crop[2] = crop[0] + w;
                if (corner & 2) crop[1] = crop[3] - h; else crop[3] = crop[1] + h;
            }
        }
        if (released) corner = -1;
        return 1;
    }
    if (!pressed) return 1;
    if (y < BAR) {
        if (y < 9 || y >= 35) return 0;
        if (x >= 12 && x < 72) save(0);
        else if (x >= 78 && x < 174) save(1);
        else if (x >= 180 && x < 240) { if (may_leave() && mode == EDIT) leave_edit(); }
        else if (x >= 246 && x < 368) before = 1, remake();
        else if (cropping && x >= 374 && x < 524) {
            gui_menu_item items[8];
            for (int i = 0; i < 8; i++) items[i] = (gui_menu_item){RATIOS[i], NULL, 0, 0};
            int k = gui_menu(win, 374, 38, items, 8);
            if (k >= 0) ratio = k, shape_crop();
        }
        return 1;
    }
    if (x >= px) {
        for (int i = 0; i < EDIT_COUNT; i++) if (x >= px + EDIT_BUTTONS[i].x && x < px + EDIT_BUTTONS[i].x + EDIT_BUTTONS[i].w && y >= BAR + EDIT_BUTTONS[i].y && y < BAR + EDIT_BUTTONS[i].y + 26) { does(i); return 1; }
        for (int i = 0; i < SLIDER_COUNT; i++) if (y >= SLIDER_Y(i) + 10 && y < SLIDER_Y(i) + 36) {
            keep();
            if (uptime_ms() - click_at < 400 && click_k == 1000 + i) VALUE(i) = 0, click_k = -1, remake(); /* twice: none */
            else slider = i, click_k = 1000 + i, click_at = uptime_ms(), edit_mouse(m, 0, 0);
            return 1;
        }
        return 0;
    }
    if (cropping && made_ok) {
        picture_place(&ix, &iy, &iw, &ih);
        int l = ix + (int)(crop[0] * iw), t = iy + (int)(crop[1] * ih), r = ix + (int)(crop[2] * iw), b = iy + (int)(crop[3] * ih), g = 0;
#define NEAR(a, b) ((a) - (b) < 10 && (b) - (a) < 10)
        if (y > t - 10 && y < b + 10) g |= NEAR(x, l) ? 1 : NEAR(x, r) ? 4 : 0;
        if (x > l - 10 && x < r + 10) g |= NEAR(y, t) ? 2 : NEAR(y, b) ? 8 : 0;
        if (!g && x > l && x < r && y > t && y < b) g = 15;
        if (g) corner = g, grab_x = x, grab_y = y, memcpy(crop_was, crop, sizeof(crop));
    }
    return 1;
}

static int for_scripts(int argc, char **argv) {
    char why[160];
    size_t len;
    if (!strcmp(argv[1], "--info") && argc == 3) {
        unsigned char *d = (unsigned char *)read_all(argv[2], &len);
        image im;
        image_exif e;
        if (!d) return eprintf("photos: %s: %s\n", argv[2], last_error()), 1;
        if (image_decode(d, len, &im, why) != 0) return eprintf("photos: %s: %s\n", argv[2], why), 1;
        printf("%d x %d\n", im.width, im.height);
        if (image_exif_read(d, len, &e)) {
            if (e.taken[0]) printf("taken   %s\n", e.taken);
            if (e.camera[0]) printf("camera  %s\n", e.camera);
            if (e.exposure > 0) printf("exposed %g s\n", e.exposure);
            if (e.aperture > 0) printf("opening f/%g\n", e.aperture);
            if (e.iso) printf("iso     %d\n", e.iso);
            if (e.focal > 0) printf("lens    %g mm\n", e.focal);
            if (e.has_place) printf("place   %.4f, %.4f\n", e.north, e.east);
        }
        return 0;
    }
    if (!strcmp(argv[1], "--edit") && argc > 3) {
        PhotoEdit e;
        int by_itself = 0, size = 0;
        memset(&e, 0, sizeof(e));
        static const struct { const char *name; size_t at; } NAMES[] = {{"light", __builtin_offsetof(PhotoEdit, light)}, {"contrast", __builtin_offsetof(PhotoEdit, contrast)}, {"highlights", __builtin_offsetof(PhotoEdit, highlights)}, {"shadows", __builtin_offsetof(PhotoEdit, shadows)}, {"warmth", __builtin_offsetof(PhotoEdit, warmth)}, {"tint", __builtin_offsetof(PhotoEdit, tint)}, {"color", __builtin_offsetof(PhotoEdit, color)}, {"sharp", __builtin_offsetof(PhotoEdit, sharp)}, {"corners", __builtin_offsetof(PhotoEdit, corners)}, {"straighten", __builtin_offsetof(PhotoEdit, straighten)}, {"left", __builtin_offsetof(PhotoEdit, left)}, {"top", __builtin_offsetof(PhotoEdit, top)}, {"right", __builtin_offsetof(PhotoEdit, right)}, {"bottom", __builtin_offsetof(PhotoEdit, bottom)}};
        for (int i = 4; i < argc; i++) {
            char *is = strchr(argv[i], '=');
            int k = 0, v = is ? atoi(is + 1) : 0;
            if (!is) return eprintf("photos: %s: NAME=NUMBER is needed\n", argv[i]), 2;
            *is = 0;
            while (k < 14 && strcmp(NAMES[k].name, argv[i])) k++;
            if (k < 14) *(float *)((char *)&e + NAMES[k].at) = k >= 10 ? (float)v / 100 : (float)(v < -100 ? -100 : v > 100 ? 100 : v);
            else if (!strcmp(argv[i], "turn")) e.turn = v & 3;
            else if (!strcmp(argv[i], "flip")) e.flip = v != 0;
            else if (!strcmp(argv[i], "style") && v >= 0 && v <= 8) e.style = v;
            else if (!strcmp(argv[i], "auto")) by_itself = v;
            else if (!strcmp(argv[i], "size") && v > 0) size = v;
            else return eprintf("photos: there is no %s=%d\n", argv[i], v), 2;
        }
        if (e.straighten > 45) e.straighten = 45;
        if (e.straighten < -45) e.straighten = -45;
        if (e.left < 0 || e.top < 0 || e.right < 0 || e.bottom < 0 || e.left > 1 || e.top > 1 || e.right > 1 || e.bottom > 1) return eprintf("photos: left, top, right and bottom are 0 to 100\n"), 2;
        if (make_file(argv[2], argv[3], &e, by_itself, size, why) != 0) return eprintf("photos: %s\n", why), 1;
        return 0;
    }
    return eprintf("usage: photos [FILE], photos --info FILE, photos --edit FROM TO [NAME=NUMBER...]\n"), 2;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    if (argc > 1 && !strncmp(argv[1], "--", 2)) return for_scripts(argc, argv);
    win = gui_window_new_resizable(1000, 640, "Photos");
    if (!win) { eprintf("photos: the desktop is not running\n"); return 1; }
    gui_want_hover(win), gui_want_files(win, "Add to Pictures");
    if (pipe(wake) != 0) return 1;
    read_albums(), start_scan();
    for (int i = 0; i < 2; i++) thread_create(helper, NULL);
    gui_also(wake, 1), draw();
    int buttons = 0, asked_for = argc > 1;
    gui_message m;
    for (;;) {
        u64 now = uptime_ms();
        int got = gui_next(&m, sliding ? slide_at > now ? (int)(slide_at - now) : 0 : -1);
        if (got < 0) break;
        if (!got) {
            if (sliding) step(1), slide_at = uptime_ms() + 4000, draw();
            continue;
        }
        if (got == 2) {
            char s[64];
            read(wake[0], s, sizeof(s));
            if (scan_done) {
                take_scan();
                if (mode != GRID && focus < 0) { if (mode == EDIT) leave_edit(); to_grid(); }
                if (asked_for) {
                    asked_for = 0;
                    for (int k = 0; k < shown_count; k++) if (!strcmp(all[shown[k]].path, argv[1])) open_one(k);
                    if (mode == GRID) gui_open_with("imgview", argv[1]); /* (not one of the library) */
                }
            }
            if (mode == GRID) draw();
            continue;
        }
        if (m.type == MSG_CLOSE) {
            if (may_leave()) break;
            gui_stay(win), draw();
            continue;
        }
        if (m.type == MSG_RESIZED) { gui_resized(win, &m), fitted_of = NULL, redraw(); continue; }
        if (m.type == MSG_THEME) { redraw(); continue; }
        if (m.type == MSG_DROP) { take_dropped(), draw(); continue; }
        if (m.type == MSG_WHEEL) {
            if (mode == GRID) scroll += m.c * 60, arrange();
            else if (mode == ONE) step(m.c > 0 ? 1 : -1);
            draw();
            continue;
        }
        if (m.type == MSG_KEY) {
            int a = m.a;
            if (asking) {
                if (a == '\n' || a == '\r') new_album(asked.text), asking = 0;
                else if (a == KEY_ESCAPE) asking = 0;
                else oneline_key(&asked, a, m.d);
            } else if (mode == GRID) { if (a == (KEY_F1 + 4)) slide_show(); else grid_key(a, m.d); }
            else if (mode == ONE) {
                if (a == KEY_ESCAPE || a == '\b') to_grid();
                else if (a == KEY_RIGHT || a == KEY_PAGE_DOWN || a == ' ') step(1), slide_at = uptime_ms() + 4000;
                else if (a == KEY_LEFT || a == KEY_PAGE_UP) step(-1), slide_at = uptime_ms() + 4000;
                else if (sliding) continue;
                else if (a == 'e') begin_edit();
                else if (a == 'f') only(focus), each_chosen(3, 0);
                else if (a == (KEY_F1 + 4)) slide_show();
                else if (a == KEY_DELETE) only(focus), each_chosen(2, 0), to_grid();
            } else {
                if (a == KEY_ESCAPE) { if (cropping) crop_off(0); else if (may_leave() && mode == EDIT) leave_edit(); }
                else if ((a == '\n' || a == '\r') && cropping) crop_off(1);
                else if (a == 26) does(UNDO);
                else if (a == 19) save(0);
                else if (a == 'c') does(CROP);
                else if (a == 'r') does(RIGHT);
            }
        } else if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons & MOUSE_LEFT, right = m.c & ~buttons & MOUSE_RIGHT, released = buttons & ~m.c & MOUSE_LEFT;
            buttons = m.c, mouse_x = m.a, mouse_y = m.b;
            if (asking) continue;
            if (mode == GRID) grid_mouse(&m, pressed, right, released);
            else if (mode == ONE) one_mouse(&m, pressed);
            else if (!edit_mouse(&m, pressed, released)) continue;
            if (gui_waiting() && !pressed && !released && !right) continue; /* (draw once for many movements) */
        } else continue;
        if (mode == EDIT) gui_unsaved(win, photo_changed(&edit));
        draw();
    }
    gui_window_close(win);
    exit(0);
}
