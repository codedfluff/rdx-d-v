/* menu.c - the menu a right click opens in a program's window: gui_menu,
   in gui.h. */
#include "gui.h"
#include "ui.h"

#define ROW 25
#define LINE_ROW 9
#define EDGE 10 /* the card's shadow */

static int row_height(const gui_menu_item *item) { return item->label ? ROW : LINE_ROW; }

/* The item at y (from the menu's top) that can be chosen, or -1. */
static int item_at(const gui_menu_item *items, int count, int x, int y, int width) {
    int top = 4;
    if (x < 0 || x >= width) return -1;
    for (int i = 0; i < count; i++) {
        int h = row_height(&items[i]);
        if (y >= top && y < top + h) return items[i].label && !items[i].off ? i : -1;
        top += h;
    }
    return -1;
}

int gui_menu(gui_window *w, int x, int y, const gui_menu_item *items, int count) {
    int width = 120, height = 8, icons = 0;
    for (int i = 0; i < count; i++) {
        height += row_height(&items[i]);
        if (items[i].icon) icons = 1;
    }
    int left = icons ? 34 : 14;
    for (int i = 0; i < count; i++) {
        int need = items[i].label ? left + ui_text_width(items[i].label, UI_SIZE, 0) + 20 : 0;
        if (items[i].label && items[i].keys) need += ui_text_width(items[i].keys, UI_SIZE, 0) + 24;
        if (need > width) width = need;
    }
    if (x + width > w->width - 2) x = w->width - 2 - width;
    if (y + height > w->height - 2) y = y - height >= 0 ? y - height : w->height - 2 - height;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    /* What is under it is put back afterwards. */
    int bx = x - EDGE, by = y - EDGE, bw = width + 2 * EDGE, bh = height + 2 * EDGE;
    canvas under = canvas_new(bw, bh);
    if (!under.pixels) return -1;
    memset(under.pixels, 0, (size_t)under.stride * (size_t)bh * 4);
    blit(&under, 0, 0, &w->pixels, bx, by, bw, bh);

    int on = -1, chosen = -1, buttons = gui_held, moved = 0; /* (whichever opened it is still down: its movements are no clicks) */
    u64 opened = uptime_ms();
    for (int open = 1; open;) {
        blit(&w->pixels, bx, by, &under, 0, 0, bw, bh);
        ui_card(&w->pixels, x, y, width, height);
        int top = y + 4;
        for (int i = 0; i < count; i++) {
            const gui_menu_item *it = &items[i];
            if (!it->label) {
                ui_box(&w->pixels, x + 8, top + LINE_ROW / 2, width - 16, 1, 0, UI_RULE, UI_RULE);
            } else {
                unsigned ink = it->off ? ui_theme(0xA9B4C2) : UI_INK;
                if (i == on) ui_pick(&w->pixels, x + 3, top, width - 6, ROW, 1);
                if (it->icon) ui_icon(&w->pixels, x + 10, top + (ROW - 16) / 2, 16, it->icon);
                ui_text(&w->pixels, x + left, top + (ROW - 16) / 2, it->label, UI_SIZE, 0, ink);
                if (it->keys) ui_text(&w->pixels, x + width - 12 - ui_text_width(it->keys, UI_SIZE, 0), top + (ROW - 16) / 2, it->keys, UI_SIZE, 0, it->off ? ink : UI_FAINT);
            }
            top += row_height(it);
        }
        gui_update(w, bx, by, bw, bh);

        gui_message m;
        int got = gui_next(&m, -1);
        if (got < 0) break;
        if (got == 0) continue;
        if (m.window != w->id || m.type == MSG_CLOSE || m.type == MSG_RESIZED || m.type == MSG_THEME || (m.type == MSG_FOCUS && !m.a)) {
            gui_put_back(&m); /* (not the menu's: the program gets it once this is closed) */
            break;
        }
        if (m.type == MSG_WHEEL) break;
        if (m.type == MSG_KEY) {
            if (m.a == KEY_ESCAPE) break;
            if (m.a == '\r' || m.a == '\n') {
                chosen = on;
                break;
            }
            if (m.a == KEY_UP || m.a == KEY_DOWN) {
                int step = m.a == KEY_DOWN ? 1 : count - 1;
                for (int k = 0, i = on < 0 ? (step == 1 ? count - 1 : 0) : on; k < count; k++) {
                    i = (i + step) % count;
                    if (!items[i].label || items[i].off) continue;
                    on = i;
                    break;
                }
            }
        }
        if (m.type == MSG_MOUSE) {
            int pressed = m.c & ~buttons, released = buttons & ~m.c, at = item_at(items, count, m.a - x, m.b - y, width);
            int inside = m.a >= x && m.a < x + width && m.b >= y && m.b < y + height;
            buttons = m.c;
            if (at >= 0) moved = 1;
            on = at;
            if (pressed && !inside) open = 0;
            /* A press chooses; so does letting go of the button that opened
               it after moving onto an item. */
            if (at >= 0 && ((pressed & MOUSE_LEFT) || ((released & MOUSE_RIGHT) && moved && uptime_ms() - opened > 300))) {
                chosen = at;
                open = 0;
            }
        }
    }
    blit(&w->pixels, bx, by, &under, 0, 0, bw, bh);
    gui_update(w, bx, by, bw, bh);
    free(under.pixels);
    return chosen;
}
