/* record.c - makes a video of the screen, or of a part of it:

     record                          the whole screen, into Videos
     record FILE.mp4                 into that file
     record --part X Y W H [FILE]    only a part of the screen
     record --seconds N              ends by itself

   It ends with a click on the red dot in the taskbar, or Ctrl+C. The desktop
   lends its picture (desktop/record.c); what changed in it is written about
   thirty times a second as H.264. There is no sound in it. */
#include "gui.h"
#include "media/h264enc.h"
#include "media/mp4write.h"

static volatile int over;
static void on_signal(int n) {
    (void)n;
    over = 1;
}

static ScreenShare *share;
static const unsigned *pixels;
static int screen_w, screen_h, part_x, part_y, part_w, part_h;

/* The pointer is not in the picture (the desktop draws it last, on the
   screen alone): it is put into a row that has been copied. */
static const char *ARROW[17] = {"1",          "11",          "121",       "1221",      "12221",    "122221",   "1222221", "12222221", "122222221",
                                "1222222221", "12222211111", "1221221", "121 1221", "11  1221", "1    1221", "     1221", "      11"};

static void add_pointer(unsigned *row, int y, int px, int py, int size) {
    if (size < 1) size = 1;
    int line = y - py;
    if (line < 0 || line >= 17 * size) return;
    const char *p = ARROW[line / size];
    for (int i = 0; p[i]; i++) {
        if (p[i] == ' ') continue;
        for (int k = 0; k < size; k++) {
            int x = px + i * size + k - part_x;
            if (x >= 0 && x < part_w) row[x] = p[i] == '1' ? 0 : 0xFFFFFF;
        }
    }
}

/* 16 rows of the part into the encoder's picture; same[] says which blocks
   are as they were. Gives how many are not. */
static int take_rows(H264Input *in, int my, const int *k, int px, int py, int shape, int size) {
    static unsigned rows[16][8192 + 16];
    int w = in->blocks_w * 16, changed = 0;
    for (int j = 0; j < 16; j++) {
        int y = my * 16 + j;
        if (y >= part_h) y = part_h - 1;
        memcpy(rows[j], pixels + (size_t)(part_y + y) * (size_t)screen_w + part_x, (size_t)part_w * 4);
        if (shape) add_pointer(rows[j], part_y + y, px, py, size);
        for (int x = part_w; x < w; x++) rows[j][x] = rows[j][part_w - 1];
    }
    for (int mx = 0; mx < in->blocks_w; mx++) {
        unsigned char *to = in->y + my * 16 * in->y_stride + mx * 16;
        unsigned different = 0;
        for (int j = 0; j < 16; j++, to += in->y_stride) {
            const unsigned *p = rows[j] + mx * 16;
            for (int i = 0; i < 16; i++) {
                int r = (int)(p[i] >> 16 & 255), g = (int)(p[i] >> 8 & 255), b = (int)(p[i] & 255);
                unsigned char v = (unsigned char)(((k[0] * r + k[1] * g + k[2] * b + 32768) >> 16) + 16);
                different |= to[i] ^ v;
                to[i] = v;
            }
        }
        for (int j = 0; j < 8; j++) {
            const unsigned *p = rows[2 * j] + mx * 16, *q = rows[2 * j + 1] + mx * 16;
            size_t at = (size_t)(my * 8 + j) * (size_t)in->uv_stride + (size_t)(mx * 8);
            for (int i = 0; i < 8; i++) {
                unsigned a = p[2 * i], b2 = p[2 * i + 1], c = q[2 * i], d = q[2 * i + 1];
                int r = (int)((a >> 16 & 255) + (b2 >> 16 & 255) + (c >> 16 & 255) + (d >> 16 & 255));
                int g = (int)((a >> 8 & 255) + (b2 >> 8 & 255) + (c >> 8 & 255) + (d >> 8 & 255));
                int b = (int)((a & 255) + (b2 & 255) + (c & 255) + (d & 255));
                unsigned char u = (unsigned char)(((k[3] * r + k[4] * g + k[5] * b + 131072) >> 18) + 128);
                unsigned char v = (unsigned char)(((k[6] * r + k[7] * g + k[8] * b + 131072) >> 18) + 128);
                different |= (in->u[at + (size_t)i] ^ u) | (in->v[at + (size_t)i] ^ v);
                in->u[at + (size_t)i] = u;
                in->v[at + (size_t)i] = v;
            }
        }
        in->same[my * in->blocks_w + mx] = !different;
        changed += different != 0;
    }
    return changed;
}

/* Red, green and blue into brightness and two colours, times 65536 (BT.601
   for small pictures and BT.709 for large ones, as players take them). */
static const int SMALL[9] = {16829, 33039, 6416, -9714, -19070, 28784, 28784, -24103, -4681};
static const int LARGE[9] = {11966, 40254, 4064, -6596, -22189, 28784, 28784, -26145, -2639};

static int usage(void) {
    printf("usage: record [--seconds N] [--part X Y W H] [FILE.mp4]\n");
    return 1;
}

int main(int argc, char **argv) {
    GUI_PROGRAM();
    const char *file = NULL;
    int seconds = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
            seconds = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--part") && i + 4 < argc) {
            part_x = atoi(argv[i + 1]);
            part_y = atoi(argv[i + 2]);
            part_w = atoi(argv[i + 3]);
            part_h = atoi(argv[i + 4]);
            i += 4;
        } else if (argv[i][0] == '-' || file) {
            return usage();
        } else {
            file = argv[i];
        }
    }
    if (gui_connect() < 0) {
        printf("record: the desktop is not running\n");
        return 1;
    }
    char path[300];
    if (file) {
        snprintf(path, sizeof(path), "%s", file);
        if (file[0] != '/') { /* (the desktop is to find it, too) */
            char here[200];
            getcwd(here, sizeof(here));
            snprintf(path, sizeof(path), "%s/%s", strcmp(here, "/") ? here : "", file);
        }
    } else {
        char now[20];
        format_time(local_time(), now);
        for (int i = 0; now[i]; i++)
            if (now[i] == ':') now[i] = '.';
        now[10] = '-';
        mkdir(home_path("Videos"));
        snprintf(path, sizeof(path), "%s/Recording-%s.mp4", home_path("Videos"), now);
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    gui_message m;
    gui_record(1);
    int got = 0;
    for (u64 start = uptime_ms(); uptime_ms() - start < 5000 && !got && !over;) got = gui_next(&m, 200) > 0 && m.type == MSG_RECORD;
    if (!got || !m.a) {
        printf("record: %s\n", got ? "the screen is being recorded already" : "the desktop does not answer");
        return 1;
    }
    screen_w = m.a;
    screen_h = m.b;
    share = shm_open(m.text, SHARE_PIXELS + (size_t)screen_w * (size_t)screen_h * 4);
    if (!share) {
        printf("record: %s\n", last_error());
        return 1;
    }
    pixels = (const unsigned *)((const char *)share + SHARE_PIXELS);
    if (part_x < 0) part_x = 0;
    if (part_y < 0) part_y = 0;
    if (part_w <= 0 || part_x + part_w > screen_w) part_w = screen_w - part_x;
    if (part_h <= 0 || part_y + part_h > screen_h) part_h = screen_h - part_y;
    part_w &= ~1;
    part_h &= ~1;
    H264Enc *e = h264enc_new(part_w, part_h, 22);
    unsigned char config[64];
    Mp4Writer *out = NULL;
    if (e) out = mp4_write(path, part_w, part_h, config, h264enc_config(e, config));
    if (!out) {
        gui_record(0);
        printf("record: %s\n", !e ? "that part is too small, or there is no memory" : last_error());
        return 1;
    }

    H264Input *in = h264enc_input(e);
    const int *k = part_h >= 720 ? LARGE : SMALL;
    static unsigned seen[SHARE_ROWS];
    unsigned moves = share->pointer_moves - 1;
    int px = 0, py = 0, shape = 0, size = 1, first = 1, bad = 0, pictures = 0;
    u64 start = uptime_ms(), last_key = 0;
    while (!over && !bad) {
        u64 now = uptime_ms() - start;
        if (seconds && now >= (u64)seconds * 1000) break;
        /* The pointer: where it was and where it is have to be done again. */
        int old_y = py, old_shape = shape, old_size = size, moved = moves != share->pointer_moves;
        if (moved) {
            moves = share->pointer_moves;
            px = share->pointer_x;
            py = share->pointer_y;
            shape = share->pointer;
            size = share->pointer_size;
        }
        /* (Counted before the picture is read: what is drawn meanwhile is
           counted after it, and so seen the next time.) */
        static unsigned changes[SHARE_ROWS];
        for (int r = 0; r < SHARE_ROWS; r++) changes[r] = share->changed[r];
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        int changed = 0;
        for (int my = 0; my < in->blocks_h; my++) {
            int top = part_y + my * 16, again = first;
            for (int r = top / 16; r <= (top + 15) / 16 && r < SHARE_ROWS; r++) again |= seen[r] != changes[r];
            if (moved) {
                again |= old_shape && top + 16 > old_y && top < old_y + 17 * old_size;
                again |= shape && top + 16 > py && top < py + 17 * size;
            }
            if (again) changed += take_rows(in, my, k, px, py, shape, size);
            else memset(in->same + my * in->blocks_w, 1, (size_t)in->blocks_w);
        }
        memcpy(seen, changes, sizeof(seen));
        if (changed) {
            int key = first || now - last_key >= 10000;
            size_t len;
            const unsigned char *data = h264enc_picture(e, key, &len);
            if (!data || mp4_write_picture(out, data, len, key, (i64)now) < 0) bad = 1;
            if (key) last_key = now;
            pictures++;
            first = 0;
        }
        u64 took = uptime_ms() - start - now;
        if (gui_next(&m, took < 33 ? (int)(33 - took) : 0) != 0 && (m.type == MSG_RECORD || m.type == MSG_BYE)) over = 1;
        if (share->over) over = 1;
    }
    i64 length = (i64)(uptime_ms() - start);
    gui_record(0);
    h264enc_free(e);
    if (mp4_write_end(out, length) < 0 || bad) {
        char text[400];
        snprintf(text, sizeof(text), "Could not save the video\n%s", last_error());
        gui_notify(text);
        printf("record: %s\n", last_error());
        return 1;
    }
    i64 bytes = 0;
    file_stat(path, &bytes, NULL);
    printf("%s: %d.%d seconds, %d pictures, %lld bytes\n", path, (int)(length / 1000), (int)(length % 1000 / 100), pictures, (long long)bytes);
    char text[400];
    snprintf(text, sizeof(text), "Video saved\n%s", path);
    gui_notify(text);
    return 0;
}
