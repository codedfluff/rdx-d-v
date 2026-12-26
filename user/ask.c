/* ask.c - questions by the system itself (see ask.h). */
#include "ask.h"

int stage_open(stage *s, int above) {
    memset(s, 0, sizeof(*s));
    s->events = above ? display_open_above(&s->screen) : display_open(&s->screen);
    if (s->events < 0) return -1;
    int w = s->screen.width, h = s->screen.height;
    s->frame = canvas_new(w, h);
    if (above) {
        s->before = canvas_new(w, h);
        /* (as it is on the screen: only copied, and darkened) */
        for (int y = 0; s->before.pixels && y < h; y++) memcpy(s->before.pixels + (size_t)y * (size_t)s->before.stride, s->screen.pixels + (size_t)y * (size_t)s->screen.stride, (size_t)w * 4);
    }
    if (!s->frame.pixels || (above && !s->before.pixels)) {
        stage_close(s);
        return -1;
    }
    s->x = s->screen.mouse_x, s->y = s->screen.mouse_y;
    return 0;
}

void stage_close(stage *s) {
    if (s->events < 0) return;
    for (int y = 0; s->before.pixels && y < s->screen.height; y++)
        memcpy(s->screen.pixels + (size_t)y * (size_t)s->screen.stride, s->before.pixels + (size_t)y * (size_t)s->before.stride, (size_t)s->screen.width * 4);
    close(s->events);
    s->events = -1;
    free(s->frame.pixels), free(s->before.pixels);
    s->frame.pixels = s->before.pixels = NULL;
}

/* The arrow, on the screen itself. */
static void show_arrow(stage *s) {
    static const char *ARROW[] = {"1", "11", "121", "1221", "12221", "122221", "1222221", "12222221", "122222221", "1222222221", "12222211111", "1221221", "121 1221", "11  1221", "1    1221", "     1221", "      11"};
    for (int j = 0; j < 17; j++)
        for (int i = 0; ARROW[j][i]; i++)
            if (ARROW[j][i] != ' ' && s->x + i < s->screen.width && s->y + j < s->screen.height)
                s->screen.pixels[(size_t)(s->y + j) * (size_t)s->screen.stride + (size_t)(s->x + i)] = ARROW[j][i] == '1' ? 0 : 0xFFFFFF;
}

void stage_show(stage *s) {
    present(&s->screen, &s->frame, 0, 0, s->screen.width, s->screen.height);
    show_arrow(s);
}

int stage_wait(stage *s, int ms) {
    u64 end = uptime_ms() + (u64)(ms < 0 ? 0 : ms);
    for (;;) {
        pollfd p = {s->events, POLLIN, 0};
        u64 now = uptime_ms();
        if (ms >= 0 && now >= end) return STAGE_NOTHING;
        int got = poll(&p, 1, ms < 0 ? 1000 : (int)(end - now));
        if (got <= 0) continue;
        input_event e;
        int n = read_events(s->events, &e, 1);
        if (n < 0 && n != EINTR) return STAGE_GONE;
        if (n < 1) continue;
        if (e.kind == EVENT_KEY && e.code) return (int)e.code;
        if (e.kind != EVENT_MOUSE) continue;
        int moved = e.x != s->x || e.y != s->y, was = s->buttons;
        if (moved) { /* only the arrow goes: the rest is as it was */
            present(&s->screen, &s->frame, s->x, s->y, s->x + 12 > s->screen.width ? s->screen.width - s->x : 12, s->y + 18 > s->screen.height ? s->screen.height - s->y : 18);
            s->x = e.x, s->y = e.y;
            show_arrow(s);
        }
        s->buttons = (int)(e.code & 7);
        if (!(was & 1) && s->buttons & 1) return STAGE_CLICK;
        if (moved) return STAGE_MOVED;
    }
}

/* ---- the question ---- */

#define BOX_W 460

int ask_box(stage *s, const char *title, const char *text, const account *who, ask_field *fields, int count, const char *yes, const char *wrong) {
    canvas *c = &s->frame;
    int at = 0, lit = 0, lines = 1;
    for (const char *p = text; *p; p++) lines += *p == '\n';
    int text_x = who ? 112 : 24, body = 62 + lines * 18 + 12;
    if (who && body < 62 + 84) body = 62 + 84;
    int h = body + count * 56 + (wrong ? 26 : 0) + 58, x = (c->width - BOX_W) / 2, y = (c->height - h) / 2;
    for (;;) {
        /* What was there, dark. (Its colours may be the other way round; in the dark it does not matter.) */
        for (int j = 0; j < c->height; j++)
            for (int i = 0; i < c->width; i++) {
                unsigned p = s->before.pixels ? s->before.pixels[(size_t)j * (size_t)s->before.stride + (size_t)i] : 0x203050;
                c->pixels[(size_t)j * (size_t)c->stride + (size_t)i] = (p >> 2 & 0x3F3F3F) + 0x04080F;
            }
        ui_shadow(c, x, y, BOX_W, h, 18, 200);
        ui_box(c, x, y, BOX_W, h, 7, 0xFFFFFF, 0xEFF4FA);
        ui_box(c, x, y, BOX_W, 44, 7, 0x3F86C9, 0x1F5B9E);
        fill_rect(c, x, y + 36, BOX_W, 8, 0x235FA3);
        ui_icon(c, x + 12, y + 8, 28, ICON_LOCK);
        ui_text_fit(c, x + 50, y + 13, BOX_W - 62, title, 16, 1, 0xFFFFFF);
        if (who) account_picture(c, x + 24, y + 62, 72, who->picture);
        int ty = y + 62;
        for (const char *p = text; *p;) {
            const char *end = strchr(p, '\n');
            char line[200];
            snprintf(line, sizeof(line), "%.*s", end ? (int)(end - p) : (int)strlen(p), p);
            ui_text_fit(c, x + text_x, ty, BOX_W - text_x - 20, line, 14, 0, 0x1B2A3D);
            ty += 18;
            p = end ? end + 1 : p + strlen(p);
        }
        int fy = y + body;
        for (int i = 0; i < count; i++, fy += 56) {
            ui_text(c, x + 24, fy, fields[i].label, 13, 0, 0x44566C);
            ui_box(c, x + 24, fy + 19, BOX_W - 48, 28, 4, 0xFFFFFF, 0xFFFFFF);
            ui_frame(c, x + 24, fy + 19, BOX_W - 48, 28, 4, i == at ? 0x3C7FB1 : 0xB4C1D0);
            int n = (int)strlen(fields[i].text);
            for (int k = 0; k < n && k < 30; k++) ui_box(c, x + 34 + k * 12, fy + 29, 8, 8, 4, 0x1B2A3D, 0x1B2A3D);
            if (i == at) fill_rect(c, x + 34 + (n < 30 ? n : 30) * 12, fy + 24, 1, 18, 0x1B2A3D);
        }
        if (wrong) ui_text_fit(c, x + 24, fy, BOX_W - 48, wrong, 13, 1, 0xB03020), fy += 26;
        int by = y + h - 44, yx = x + BOX_W - 24 - 200 - 10, nx = x + BOX_W - 24 - 95;
        ui_box(c, yx, by, 100, 30, 4, lit == 1 ? 0x6FB4F0 : 0x5A9BDC, lit == 1 ? 0x2A72C0 : 0x235FA3);
        ui_text(c, yx + (100 - ui_text_width(yes, 13, 1)) / 2, by + 7, yes, 13, 1, 0xFFFFFF);
        ui_box(c, nx, by, 95, 30, 4, 0xFFFFFF, lit == 2 ? 0xCFE3F6 : 0xDDE5EE);
        ui_frame(c, nx, by, 95, 30, 4, 0x9DB0C6);
        ui_text(c, nx + (95 - ui_text_width("Cancel", 13, 0)) / 2, by + 7, "Cancel", 13, 0, 0x1B2A3D);
        stage_show(s);

        for (;;) {
            int key = stage_wait(s, -1), on = s->y >= by && s->y < by + 30 ? s->x >= yx && s->x < yx + 100 ? 1 : s->x >= nx && s->x < nx + 95 ? 2 : 0 : 0;
            if (key == STAGE_GONE || key == KEY_ESCAPE) return 0;
            if (key == STAGE_CLICK) {
                if (on) return on == 1;
                for (int i = 0; i < count; i++)
                    if (s->x >= x + 24 && s->x < x + BOX_W - 24 && s->y >= y + body + i * 56 + 19 && s->y < y + body + i * 56 + 47) at = i;
                break;
            }
            if (key == STAGE_MOVED) {
                if (on == lit) continue;
                lit = on;
                break;
            }
            if (key == '\r') key = '\n';
            if (key == '\n' && at + 1 < count) key = '\t';
            else if (key == '\n') return 1;
            if (!count) continue;
            size_t n = strlen(fields[at].text);
            if (key == '\t') at = (at + 1) % count;
            else if (key == '\b' || key == 127) {
                while (n && (fields[at].text[n - 1] & 0xC0) == 0x80) fields[at].text[--n] = 0; /* (the rest of a letter) */
                if (n) fields[at].text[n - 1] = 0;
            } else if (key >= 32 && key < 127 && n + 1 < sizeof(fields[at].text)) {
                fields[at].text[n] = (char)key;
                fields[at].text[n + 1] = 0;
            }
            break;
        }
    }
}

/* ---- on the text console ---- */

int screen_in_use(void) {
    char text[400];
    i64 n = file_read("/proc/display", text, sizeof(text) - 1);
    if (n <= 0) return 0;
    text[n] = 0;
    return strstr(text, "in use by process") != NULL;
}

int ask_line(const char *prompt, char *out, size_t max, int hidden) {
    size_t n = 0;
    out[0] = 0;
    printf("%s", prompt);
    flush();
    for (;;) {
        int key = getchar();
        if (key < 0 || key == 3 || key == 4) {
            putchar('\n');
            return -1;
        }
        if (key == '\n' || key == '\r') break;
        if (key == '\b' || key == 127) {
            if (!n) continue;
            out[--n] = 0;
            if (!hidden) printf("\b \b");
        } else if (key >= 32 && key < 127 && n + 1 < max) {
            out[n++] = (char)key;
            out[n] = 0;
            if (!hidden) putchar(key);
        }
        flush();
    }
    putchar('\n');
    return 0;
}

void ask_forget(void *data, size_t len) {
    volatile char *p = data;
    while (len--) *p++ = 0;
}
