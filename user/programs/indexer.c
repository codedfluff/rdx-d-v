/* indexer - knows what is in your files, so that searching is quick

   Started by the desktop (or by "search"), without a window; one for each
   user. It goes through the home folder once, then is told by the system what
   changes (file_watch), and keeps the index in ~/.index for the next time.
   finder.h says how it is asked. What begins with a dot is left alone. */
#include "../finder.h"
#include "../gui.h"

#define READ_MOST (4 << 20)      /* of a long file, so much is read */
#define SAY_MOST (1 << 20)
#define CLIENTS 24

static finder all;
static char home[300];
static int root_home;            /* no accounts: the home folder is / */
static unsigned round_now;       /* counts the times everything was looked at */
static int sweeping;             /* that is going on */
static int changed;              /* since it was saved */
static u64 save_at;
static volatile int stopping;

static void on_stop(int s) {
    (void)s;
    stopping = 1;
}

/* ---- what is to be looked at ---- */

typedef struct {
    char *path;
    u64 due;
} Task;

static Task *now_list, *later_list;
static unsigned now_count, now_room, later_count, later_room;
static u64 later_due;            /* the first of them */

static void push(Task **list, unsigned *count, unsigned *room, const char *path, u64 due) {
    if (*count == *room) {
        unsigned more = *room ? *room * 2 : 64;
        Task *bigger = realloc(*list, more * sizeof(Task));
        if (!bigger) return;
        *list = bigger;
        *room = more;
    }
    Task t = {malloc(strlen(path) + 1), due};
    if (!t.path) return;
    strcpy(t.path, path);
    (*list)[(*count)++] = t;
}

static void look_now(const char *path) { push(&now_list, &now_count, &now_room, path, 0); }

static void look_later(const char *path, u64 due) {
    /* (Often the same one as a moment ago.) */
    for (unsigned i = later_count; i > 0 && later_count - i < 64; i--)
        if (!strcmp(later_list[i - 1].path, path)) return;
    push(&later_list, &later_count, &later_room, path, due);
    if (later_count == 1 || due < later_due) later_due = due;
}

static void move_due(u64 now) {
    if (!later_count || now < later_due) return;
    unsigned kept = 0;
    later_due = ~0ull;
    for (unsigned i = 0; i < later_count; i++) {
        Task t = later_list[i];
        if (t.due <= now) {
            look_now(t.path);
            free(t.path);
            continue;
        }
        if (t.due < later_due) later_due = t.due;
        later_list[kept++] = t;
    }
    later_count = kept;
}

static void look_at_everything(void) {
    round_now++;
    sweeping = 1;
    look_now(home);
}

/* ---- looking ---- */

/* Is this left out? (`path`: a whole one, in the home folder.) */
static int left_out(const char *path) {
    static const char *const SYSTEM[] = {"proc", "crashes", "bin", "etc", "home", "tmp", "Fonts", "Icons", "lost+found"};
    size_t n = root_home ? 0 : strlen(home);
    if (strncmp(path, home, n) || path[n] != '/') return strcmp(path, home) != 0;
    const char *name = path + n + 1;
    if (!strncmp(name, "Trash", 5) && (!name[5] || name[5] == '/')) return 1;
    if (!strncmp(name, "Apps", 4) && (!name[4] || name[4] == '/')) return 1;
    for (int i = 0; root_home && i < (int)(sizeof(SYSTEM) / sizeof(SYSTEM[0])); i++) {
        size_t k = strlen(SYSTEM[i]);
        if (!strncmp(name, SYSTEM[i], k) && (!name[k] || name[k] == '/')) return 1;
    }
    for (const char *p = name; p; p = strchr(p, '/')) {
        if (*p == '/') p++;
        if (*p == '.') return 1;
    }
    return 0;
}

static int ends(const char *path, const char *ending) {
    size_t n = strlen(path), k = strlen(ending);
    return n >= k && !strncasecmp(path + n - k, ending, k);
}

/* The words of a file; NULL if it is not text. */
static char *text_of(const char *path, size_t most, size_t *len) {
    static const char *const NOT[] = {".exe", ".ttf", ".png", ".jpg", ".jpeg", ".gif", ".webp", ".mp4", ".mp3", ".wav", ".zip", ".gz", ".wad", ".bin"};
    for (int i = 0; i < (int)(sizeof(NOT) / sizeof(NOT[0])); i++)
        if (ends(path, NOT[i])) return NULL;
    int fd = open(path, OPEN_READ);
    if (fd < 0) return NULL;
    size_t n = 0, room = 8192;
    char *data = malloc(room + 1);
    while (data && n < most) {
        i64 got = read(fd, data + n, room - n);
        if (got <= 0) break;
        int first = !n;
        n += (size_t)got;
        if (first && !finder_is_text(data, n)) {
            n = 0;
            break;
        }
        if (n == room) {
            room = room * 4 < most ? room * 4 : most;
            if (n >= room) break;
            char *bigger = realloc(data, room + 1);
            if (!bigger) break;
            data = bigger;
        }
    }
    close(fd);
    if (!data || !n) {
        free(data);
        return NULL;
    }
    data[n] = 0;
    if (ends(path, ".html") || ends(path, ".htm") || ends(path, ".xml") || ends(path, ".svg")) n = finder_strip(data, n);
    *len = n;
    return data;
}

static void look_in(const char *folder) {
    char name[256], path[1024];
    if (chdir(folder) != 0) return;
    i64 size;
    for (int i = 0; (size = file_list(i, name, sizeof(name))) != -1; i++) {
        if (snprintf(path, sizeof(path), "%s/%s", strcmp(folder, "/") ? folder : "", name) >= (int)sizeof(path)) continue;
        if (!left_out(path)) look_now(path);
    }
    chdir("/");
}

static void look_at(const char *path) {
    file_info f;
    long known = finder_find(&all, path);
    if (file_look(path, &f, 0) != 0 || f.kind == KIND_LINK) {
        if (known >= 0 || f.kind != KIND_LINK) finder_remove(&all, path), changed = 1;
        return;
    }
    if (f.kind == KIND_FOLDER) {
        if (known < 0 || !all.docs[known].folder) {
            known = finder_add(&all, path, 1, 0, 0, NULL, 0);
            changed = 1;
        }
        if (known >= 0) all.docs[known].round = round_now;
        look_in(path);
        return;
    }
    if (known >= 0 && !all.docs[known].folder) {
        finder_doc *doc = &all.docs[known];
        doc->round = round_now;
        if (doc->modified == f.changed && doc->size == f.size && !doc->at) return; /* (as it was the last time) */
        /* One that changes all the time is not read all the time. */
        u64 again = doc->at + (f.size > 256 << 10 ? 60000 : f.size > 64 << 10 ? 5000 : 800);
        if (doc->at && uptime_ms() < again) {
            if (!sweeping || doc->modified != f.changed || doc->size != f.size) look_later(path, again);
            return;
        }
    }
    size_t len = 0;
    char *text = text_of(path, READ_MOST, &len);
    long d = finder_add(&all, path, 0, f.changed, f.size, text, len);
    free(text);
    if (d >= 0) {
        all.docs[d].round = round_now;
        all.docs[d].at = uptime_ms() | 1;
    }
    changed = 1;
}

/* Everything was looked at: what was not seen is not there any more. */
static void swept(void) {
    sweeping = 0;
    for (unsigned d = 0; d < all.doc_count; d++)
        if (!all.docs[d].gone && all.docs[d].round != round_now) {
            all.docs[d].gone = 1;
            all.gone++;
            changed = 1;
        }
}

/* ---- keeping it ---- */

static void save(void) {
    size_t len;
    char *data = finder_pack(&all, &len);
    save_at = uptime_ms() + 5 * 60000;
    if (!data) return;
    const char *path = home_path(".index");
    if (file_stat(path, NULL, NULL) != 0) { /* (nobody else is to read it, from the start) */
        file_write(path, "", 0);
        file_set_mode(path, 0600);
    }
    if (file_write(path, data, len) >= 0) changed = 0;
    file_set_mode(path, 0600);
    free(data);
}

/* ---- answering ---- */

static struct {
    int fd;
    size_t len;
    char line[1000];
} clients[CLIENTS];

static void answer(int fd, char *line) {
    char *under = strchr(line, '\t'), *words = under ? strchr(under + 1, '\t') : NULL;
    if (!strcmp(line, "stop")) stopping = 2; /* (searching inside files is off now) */
    if (!words) return;
    *under++ = 0;
    *words++ = 0;
    int most = atoi(line), exact = finder_exact(words), sent = 0;
    if (most < 1) most = 1;
    if (most > 100) most = 100;
    finder_match hits[400];
    int count = finder_ask(&all, words, *under ? under : NULL, hits, exact ? 400 : most + 20);
    char *out = malloc(64000);
    size_t n = 0;
    for (int i = 0; i < count && sent < most && out && n < 62000; i++) {
        const finder_doc *doc = &all.docs[hits[i].doc];
        char says[200] = "";
        if (file_stat(doc->path, NULL, NULL) < 0 || strchr(doc->path, '\t')) continue;
        if (!hits[i].by_name) {
            size_t len = 0;
            char *text = text_of(doc->path, exact ? READ_MOST : SAY_MOST, &len);
            int there = text && finder_says(text, words, says, sizeof(says));
            free(text);
            if (!there) continue;
        }
        n += (size_t)snprintf(out + n, 64000 - n, "%c\t%s\t%s\n", doc->folder ? 'd' : hits[i].by_name ? 'n' : 'i', doc->path, says);
        sent++;
    }
    if (out && n) fd_write(fd, out, n);
    free(out);
    char last[60];
    unsigned left = now_count;
    for (unsigned i = 0; i < later_count; i++) left += later_list[i].due < uptime_ms() + 1000;
    n = (size_t)snprintf(last, sizeof(last), ".%u\t%u\n", all.doc_count - all.gone, left);
    fd_write(fd, last, n);
}

static void heard(int i) {
    char buf[1000];
    i64 got = read(clients[i].fd, buf, sizeof(buf));
    if (got <= 0) {
        close(clients[i].fd);
        clients[i].fd = -1;
        return;
    }
    for (i64 k = 0; k < got; k++) {
        if (buf[k] != '\n') {
            if (clients[i].len < sizeof(clients[i].line) - 1) clients[i].line[clients[i].len++] = buf[k];
            continue;
        }
        clients[i].line[clients[i].len] = 0;
        clients[i].len = 0;
        answer(clients[i].fd, clients[i].line);
    }
}

/* ---- what the system says ---- */

static void told(int fd) {
    static char line[1100];
    static size_t len;
    char buf[8192], path[1400];
    i64 got = read(fd, buf, sizeof(buf));
    for (i64 i = 0; i < got; i++) {
        if (buf[i] != '\n') {
            if (len < sizeof(line) - 1) line[len++] = buf[i];
            continue;
        }
        line[len] = 0;
        len = 0;
        if (line[0] == '!') {
            look_at_everything();
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", root_home ? "" : home, line + 1);
        if (left_out(path)) continue;
        if (line[0] == '-') {
            finder_remove(&all, path);
            changed = 1;
        } else look_later(path, uptime_ms() + 400);
    }
}

int main(int argc, char **argv) {
    char name[40], setting[8];
    (void)argc;
    (void)argv;
    snprintf(home, sizeof(home), "%s", home_path(""));
    size_t n = strlen(home);
    if (n > 1 && home[n - 1] == '/') home[n - 1] = 0;
    root_home = !strcmp(home, "/");
    if (gui_setting("index", setting, sizeof(setting)) == 0 && !strcmp(setting, "off")) {
        file_delete(home_path(".index"));
        return 0;
    }
    snprintf(name, sizeof(name), "index-%d", user_id());
    int listener = local_listen(name);
    if (listener < 0) return 0; /* (one is running) */
    int watch = file_watch(home, 1);
    proc_nice_set(getpid(), 19);
    signal(SIGTERM, on_stop);
    signal(SIGHUP, on_stop);
    signal(SIGINT, SIG_IGN);
    chdir("/");

    size_t len = 0;
    char *data = read_all(home_path(".index"), &len);
    if (data) finder_unpack(&all, data, len);
    free(data);
    for (int i = 0; i < CLIENTS; i++) clients[i].fd = -1;
    look_at_everything();

    while (!stopping) {
        u64 now = uptime_ms();
        move_due(now);
        int timeout = now_count ? 0 : -1;
        if (!now_count && sweeping) {
            int first = !save_at;
            swept();
            if (first) save_at = now;
            finder_tidy(&all);
        }
        if (!now_count && changed && save_at && now >= save_at) {
            finder_tidy(&all);
            save();
        }
        if (!now_count && later_count) timeout = later_due > now ? (int)(later_due - now) : 0;
        if (!now_count && changed && save_at) {
            int left = save_at > now ? (int)(save_at - now) : 0;
            if (timeout < 0 || left < timeout) timeout = left;
        }
        pollfd p[CLIENTS + 2];
        int who[CLIENTS + 2], count = 2;
        p[0] = (pollfd){listener, POLLIN, 0};
        p[1] = (pollfd){watch, POLLIN, 0};
        for (int i = 0; i < CLIENTS; i++)
            if (clients[i].fd >= 0) who[count] = i, p[count++] = (pollfd){clients[i].fd, POLLIN, 0};
        int ready = poll(p, count, timeout);
        if (ready > 0) {
            for (int k = 2; k < count; k++)
                if (p[k].revents) heard(who[k]);
            if (p[1].revents) told(watch);
            if (p[0].revents) {
                int fd = local_accept(listener), i = 0, peer = local_peer(fd);
                while (i < CLIENTS && clients[i].fd >= 0) i++;
                if (i == CLIENTS || (peer != user_id() && peer != 0)) close(fd);
                else clients[i].fd = fd, clients[i].len = 0;
            }
        }
        if (now_count) {
            Task t = now_list[--now_count];
            look_at(t.path);
            free(t.path);
        }
    }
    if (stopping == 2) file_delete(home_path(".index"));
    else if (changed && !sweeping) save();
    return 0;
}
