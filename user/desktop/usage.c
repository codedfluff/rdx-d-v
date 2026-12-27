/* desktop/usage.c - how long each program was in front, and focus time (part
   of desktop.c). ~/usage.cfg has a line for each day and program: the day
   (days since 1970, where the person is), seconds, program, its name. It
   never leaves the computer; "usage=0" turns it off. The program `usage`
   shows it. */
#define USAGE_FILE home_path("usage.cfg")
#define USAGE_DAYS 60
#define USAGE_IDLE 300000 /* nobody has touched anything for so long: it does not count (but a film over the whole screen does) */

static struct { char program[60]; int seconds; } used_now[40]; /* since it was last written */
static int used_count, usage_on = 1;
static u64 focus_until; /* (declared in desktop.c) time_now() at which the focus time ends; 0: there is none */

static int is_quiet(void) { return quiet || focus_until; }

static void usage_save(void) {
    if (!used_count) return;
    int today = (int)(local_time() / 86400);
    size_t len = 0, room, at = 0;
    char *old = read_all(USAGE_FILE, &len), *text = malloc(room = len + (size_t)used_count * 200 + 1);
    if (!text) { free(old); return; }
    text[0] = 0;
    for (char *line = old, *end; line && *line; line = end ? end + 1 : NULL) {
        if ((end = strchr(line, '\n'))) *end = 0;
        int day = atoi(line);
        char *p = strchr(line, ' '), *name = p ? strchr(p + 1, ' ') : NULL, *label = name ? strchr(name + 1, ' ') : NULL;
        if (!label || day <= today - USAGE_DAYS || day > today + 1) continue;
        int seconds = atoi(p + 1);
        *label++ = 0, name++;
        for (int i = 0; i < used_count && day == today; i++)
            if (!strcmp(used_now[i].program, name)) seconds += used_now[i].seconds, used_now[i] = used_now[--used_count], i--;
        at += (size_t)snprintf(text + at, room - at, "%d %d %s %s\n", day, seconds, name, label);
    }
    for (int i = 0; i < used_count; i++) at += (size_t)snprintf(text + at, room - at, "%d %d %s %.80s\n", today, used_now[i].seconds, used_now[i].program, program_label(used_now[i].program));
    file_put(USAGE_FILE, text, at);
    used_count = 0;
    free(text), free(old);
}

static void usage_settings(void) {
    char text[24];
    int was = usage_on;
    usage_on = gui_setting("usage", text, sizeof(text)) != 0 || atoi(text);
    if (was && !usage_on) used_count = 0;
    focus_until = gui_setting("focus_until", text, sizeof(text)) == 0 ? (u64)atoi(text) : 0;
    if (focus_until && (focus_until <= time_now() || focus_until > time_now() + 86400)) focus_until = 0; /* (over while nobody was here, or the clock was wrong) */
}

static void usage_tick(void) {
    static u64 last, saved;
    u64 now = uptime_ms();
    if (focus_until && time_now() >= focus_until) {
        focus_until = 0;
        gui_setting_set("focus_until", NULL);
        add_notice_with("The focus time is over", "Stretch your legs. What came meanwhile is in the clock's list.", ICON_CLOCK, "", NULL, NULL);
        touch_taskbar();
    }
    if (now - last < 1000) return;
    int seconds = last && now - last < 10000 ? (int)((now - last) / 1000) : 0;
    last = seconds ? last + (u64)seconds * 1000 : now;
    if (!usage_on) return;
    if (seconds && focused >= 0 && windows[focused].used && !locked_now() && !blanked && (now - last_input_ms < USAGE_IDLE || windows[focused].full)) {
        const char *program = window_program(&windows[focused]);
        int i = 0;
        if (program && *program && !strchr(program, ' ') && strlen(program) < sizeof(used_now[0].program)) {
            while (i < used_count && strcmp(used_now[i].program, program)) i++;
            if (i == used_count && used_count < 40) strcpy(used_now[used_count].program, program), used_now[used_count++].seconds = 0;
            if (i < used_count) used_now[i].seconds += seconds;
        }
    }
    if (now - saved > 60000) saved = now, usage_save();
}
