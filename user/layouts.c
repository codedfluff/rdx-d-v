/* layouts.c - the keyboard layouts, for the programs that show them. */
#include "tools.h"

int key_layouts(key_layout *out, int max) {
    char *text = read_all("/proc/layouts", NULL);
    int n = 0;
    for (char *line = text; line && *line && n < max;) {
        char *end = strchr(line, '\n'), *brief = strchr(line, '\t'), *title = brief ? strchr(brief + 1, '\t') : NULL;
        if (end) *end = 0;
        if (title && (!end || title < end)) {
            *brief++ = *title++ = 0;
            snprintf(out[n].name, sizeof(out[n].name), "%s", line);
            snprintf(out[n].brief, sizeof(out[n].brief), "%s", brief);
            snprintf(out[n++].title, sizeof(out[0].title), "%s", title);
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    return n;
}

int key_layouts_used(key_layout *out, int *now) {
    static key_layout all[LAYOUTS_MAX];
    static int count;
    if (!count) count = key_layouts(all, LAYOUTS_MAX);
    char *text = read_all("/proc/settings", NULL), *list = text ? strstr(text, "input.layouts=") : NULL, *one = text ? strstr(text, "input.layout=") : NULL;
    int n = 0;
    *now = 0;
    if (list && one) {
        list += 14, one += 13;
        list[strcspn(list, "\n")] = one[strcspn(one, "\n")] = 0;
        while (*list && n < LAYOUTS_USED) {
            char *end = list + strcspn(list, ","), last = *end;
            *end = 0;
            for (int i = 0; i < count; i++) {
                if (strcmp(all[i].name, list)) continue;
                if (!strcmp(list, one)) *now = n;
                out[n++] = all[i];
                break;
            }
            list = last ? end + 1 : end;
        }
    }
    free(text);
    return n;
}

int key_layout_use(const char *name) {
    char text[40];
    snprintf(text, sizeof(text), "input.layout=%s\n", name);
    return file_write("/proc/settings", text, strlen(text)) < 0 ? -1 : 0;
}
