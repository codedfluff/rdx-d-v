/* music/library.c - what music there is: all sound files below ~/Music, what
   they say about themselves (kept in a file, so that only new ones are read
   again), and the playlists (part of music.c). */

typedef struct {
    int id;                      /* its number + 1 */
    const char *path, *title, *artist, *album, *album_artist, *genre;
    int year, track, disc, seconds;
    i64 size;
    u64 changed;
    int here;                    /* found by the last look (else: opened from elsewhere, or gone) */
    int mark;                    /* for whoever goes through them */
} Song;

#define SONGS_MOST 60000
static Song **songs;             /* never freed: others point to them */
static volatile int song_count;
static mutex_t songs_lock;       /* for adding; the scanner's thread does that too */
static int *song_table;          /* by path */
#define TABLE (1 << 17)
static volatile int library_changes, library_busy, library_done;

static char music_folder[200], library_file[200];

/* Text that stays, each only once (artists and albums come up often). */
static const char *keep(const char *s) {
    static const char **table;
    static char *block;
    static size_t left;
    if (!s[0]) return "";
    if (!table) table = calloc(TABLE, sizeof(char *));
    if (!table) return "";
    unsigned h = 2166136261u;
    size_t n = 0;
    for (; s[n]; n++) h = (h ^ (unsigned char)s[n]) * 16777619u;
    for (unsigned i = h, tries = 0; tries < 64; i++, tries++) {
        const char **slot = &table[i & (TABLE - 1)];
        if (*slot && strcmp(*slot, s)) continue;
        if (!*slot) {
            if (left < n + 1) {
                left = n + 1 > 65536 ? n + 1 : 65536;
                if (!(block = malloc(left))) return left = 0, "";
            }
            memcpy(block, s, n + 1);
            *slot = block;
            block += n + 1;
            left -= n + 1;
        }
        return *slot;
    }
    char *own = malloc(n + 1);
    if (own) memcpy(own, s, n + 1);
    return own ? own : "";
}

static unsigned path_hash(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h ^ h >> 15;
}

/* (With the lock held.) */
static Song *song_find(const char *path, int add) {
    if (!songs) songs = calloc(SONGS_MOST, sizeof(Song *));
    if (!song_table) song_table = calloc(TABLE, sizeof(int));
    if (!songs || !song_table) return NULL;
    unsigned i = path_hash(path);
    for (;; i++) {
        int id = song_table[i & (TABLE - 1)];
        if (!id) break;
        if (!strcmp(songs[id - 1]->path, path)) return songs[id - 1];
    }
    if (!add || song_count >= SONGS_MOST) return NULL;
    Song *s = calloc(1, sizeof(Song));
    if (!s) return NULL;
    s->path = keep(path);
    s->title = s->artist = s->album = s->album_artist = s->genre = "";
    s->id = song_count + 1;
    songs[song_count] = s;
    song_table[i & (TABLE - 1)] = s->id;
    song_count++;
    return s;
}

static Song *song_by_id(int id) { return id > 0 && id <= song_count ? songs[id - 1] : NULL; }

/* What to call a song without tags: "03 - Someone - Something.mp3". */
static void from_name(AudioInfo *info, const char *path) {
    char name[256], *at = name;
    const char *slash = strrchr(path, '/');
    snprintf(name, sizeof(name), "%s", slash ? slash + 1 : path);
    char *dot = strrchr(name, '.');
    if (dot && dot != name) *dot = 0;
    for (char *p = name; *p; p++)
        if (*p == '_') *p = ' ';
    int digits = 0;
    while (at[digits] >= '0' && at[digits] <= '9') digits++;
    if (digits && digits < 3 && (at[digits] == ' ' || at[digits] == '.' || at[digits] == '-')) {
        if (!info->track) info->track = atoi(at);
        char *rest = at + digits;
        while (*rest == ' ' || *rest == '.' || *rest == '-') rest++;
        if (*rest) at = rest;
    }
    char *dash = strstr(at, " - ");
    if (dash && !info->artist[0]) {
        *dash = 0;
        snprintf(info->artist, sizeof(info->artist), "%s", at);
        at = dash + 3;
    }
    snprintf(info->title, sizeof(info->title), "%s", at);
}

static void song_fill(Song *s, const char *path, i64 size, u64 changed) {
    static AudioInfo info; /* (large) */
    int known = audio_look(path, &info, 0) == 0;
    if (!info.title[0]) from_name(&info, path);
    mutex_lock(&songs_lock);
    s->title = keep(info.title);
    s->artist = keep(info.artist);
    s->album = keep(info.album);
    s->album_artist = keep(info.album_artist[0] ? info.album_artist : info.artist);
    s->genre = keep(info.genre);
    s->year = atoi(info.year);
    s->track = info.track;
    s->disc = info.disc;
    s->seconds = known && info.rate ? (int)((info.frames + info.rate / 2) / info.rate) : 0;
    s->size = size;
    s->changed = changed;
    mutex_unlock(&songs_lock);
}

/* A song from anywhere (dropped on the window, opened, in a playlist). */
static mutex_t fill_lock;
static Song *song_for(const char *path) {
    i64 size;
    u64 changed;
    mutex_lock(&songs_lock);
    Song *s = song_find(path, 1);
    mutex_unlock(&songs_lock);
    if (!s || s->title[0]) return s;
    if (file_stat(path, &size, &changed) != 0) {
        AudioInfo info;
        memset(&info, 0, sizeof(info));
        from_name(&info, path);
        s->title = keep(info.title);
        return s;
    }
    mutex_lock(&fill_lock);
    if (!s->title[0]) song_fill(s, path, size, changed);
    mutex_unlock(&fill_lock);
    return s;
}

/* ---------------------------------------------------------------- the file it is kept in */

static int library_save(void) {
    size_t room = 4096, n = 0;
    for (int i = 0; i < song_count; i++) {
        const Song *s = songs[i];
        room += strlen(s->path) + strlen(s->title) + strlen(s->artist) + strlen(s->album) + strlen(s->album_artist) + strlen(s->genre) + 120;
    }
    char *text = malloc(room);
    if (!text) return -1;
    n = (size_t)snprintf(text, room, "music 1\n");
    for (int i = 0; i < song_count; i++) {
        const Song *s = songs[i];
        if (!s->here) continue;
        n += (size_t)snprintf(text + n, room - n, "%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%lld\t%llu\n", s->path, s->title, s->artist, s->album, s->album_artist, s->genre, s->year, s->track, s->disc, s->seconds, s->size, s->changed);
    }
    int bad = file_write(library_file, text, n) < 0;
    free(text);
    return bad ? -1 : 0;
}

static u64 number(const char *s) {
    u64 v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (u64)(*s - '0');
    return v;
}

static void library_load(void) {
    size_t len;
    char *text = read_all(library_file, &len);
    if (!text) return;
    char *line = strchr(text, '\n');
    if (strncmp(text, "music 1\n", 8)) line = NULL;
    while (line && line[1]) {
        char *part[12], *end = strchr(++line, '\n');
        int n = 0;
        if (!end) break;
        *end = 0;
        for (char *p = line; p && n < 12;) {
            part[n++] = p;
            if ((p = strchr(p, '\t'))) *p++ = 0;
        }
        line = end;
        if (n < 12) continue;
        mutex_lock(&songs_lock);
        Song *s = song_find(part[0], 1);
        if (s) {
            s->title = keep(part[1]), s->artist = keep(part[2]), s->album = keep(part[3]), s->album_artist = keep(part[4]), s->genre = keep(part[5]);
            s->year = atoi(part[6]), s->track = atoi(part[7]), s->disc = atoi(part[8]), s->seconds = atoi(part[9]);
            s->size = (i64)number(part[10]), s->changed = number(part[11]);
            s->here = 1;
        }
        mutex_unlock(&songs_lock);
    }
    free(text);
}

/* ---------------------------------------------------------------- looking through the folder */

static volatile int library_stop;

static void look_in(const char *folder, int depth, int turn, int *news) {
    char name[256], path[400];
    int files_max = 0, count = 0;
    char **list = NULL;
    /* (Only this thread uses the working directory; all paths here are full
       ones.) */
    if (chdir(folder) != 0) return;
    for (int i = 0; !library_stop; i++) {
        i64 size = file_list(i, name, sizeof(name));
        if (size == -1) break;
        if (count == files_max) {
            char **more = realloc(list, sizeof(char *) * (size_t)(files_max = files_max ? files_max * 2 : 64));
            if (!more) break;
            list = more;
        }
        char *own = malloc(strlen(name) + 2);
        if (!own) break;
        own[0] = size == -2 ? 'd' : 'f';
        strcpy(own + 1, name);
        list[count++] = own;
    }
    for (int i = 0; i < count; i++) {
        i64 size;
        u64 changed;
        snprintf(path, sizeof(path), "%s/%s", folder, list[i] + 1);
        if (!library_stop && list[i][0] == 'd') {
            if (depth < 12 && list[i][1] != '.') look_in(path, depth + 1, turn, news);
        } else if (!library_stop && audio_is_name(path) && file_stat(path, &size, &changed) == 0) {
            mutex_lock(&songs_lock);
            Song *s = song_find(path, 1);
            mutex_unlock(&songs_lock);
            if (s) {
                if (s->size != size || s->changed != changed || !s->title[0]) {
                    mutex_lock(&fill_lock);
                    song_fill(s, path, size, changed);
                    mutex_unlock(&fill_lock);
                    ++*news;
                    if (*news % 50 == 0) library_changes++;
                }
                if (!s->here) ++*news;
                s->here = 1;
                s->mark = turn;
            }
        }
        free(list[i]);
    }
    free(list);
}

static void scan(void *unused) {
    (void)unused;
    static int turn;
    int news = 0;
    turn++;
    look_in(music_folder, 0, turn, &news);
    if (!library_stop) {
        for (int i = 0; i < song_count; i++)
            if (songs[i]->here && songs[i]->mark != turn) songs[i]->here = 0, news++;
        if (news) library_save();
    }
    if (news) library_changes++;
    library_done++;
    library_busy = 0;
}

static int scanner = -1;
static void library_scan(void) {
    if (library_busy) return;
    if (scanner >= 0) thread_join(scanner);
    library_busy = 1;
    scanner = thread_create(scan, NULL);
    if (scanner < 0) library_busy = 0;
}

static void library_open(void) {
    snprintf(music_folder, sizeof(music_folder), "%s", home_path("Music"));
    snprintf(library_file, sizeof(library_file), "%s", home_path("music.cfg"));
    mkdir(music_folder);
    library_load();
}

/* ---------------------------------------------------------------- lists of songs */

typedef struct {
    char name[80];
    Song **song;
    int count, room;
} List;

static int list_put(List *l, int at, Song *s) {
    if (!s) return -1;
    if (l->count == l->room) {
        int room = l->room ? l->room * 2 : 32;
        Song **more = realloc(l->song, sizeof(Song *) * (size_t)room);
        if (!more) return -1;
        l->song = more;
        l->room = room;
    }
    if (at < 0 || at > l->count) at = l->count;
    memmove(l->song + at + 1, l->song + at, sizeof(Song *) * (size_t)(l->count - at));
    l->song[at] = s;
    l->count++;
    return 0;
}

static void list_take(List *l, int at) {
    if (at < 0 || at >= l->count) return;
    memmove(l->song + at, l->song + at + 1, sizeof(Song *) * (size_t)(l->count - at - 1));
    l->count--;
}

#define LISTS_MOST 60
static List lists[LISTS_MOST];
static int list_count;

static void list_path(const char *name, char *out, size_t max) { snprintf(out, max, "%s/Playlists/%s.m3u", music_folder, name); }

static void list_save(const List *l) {
    size_t room = 64, n = 0, base = strlen(music_folder);
    char path[400];
    for (int i = 0; i < l->count; i++) room += strlen(l->song[i]->path) + strlen(l->song[i]->title) + strlen(l->song[i]->artist) + 60;
    char *text = malloc(room);
    if (!text) return;
    n = (size_t)snprintf(text, room, "#EXTM3U\n");
    for (int i = 0; i < l->count; i++) {
        const Song *s = l->song[i];
        int below = !strncmp(s->path, music_folder, base) && s->path[base] == '/';
        n += (size_t)snprintf(text + n, room - n, "#EXTINF:%d,%s%s%s\n%s%s\n", s->seconds, s->artist, s->artist[0] ? " - " : "", s->title, below ? ".." : "", below ? s->path + base : s->path);
    }
    snprintf(path, sizeof(path), "%s/Playlists", music_folder);
    mkdir(path);
    list_path(l->name, path, sizeof(path));
    if (file_write(path, text, n) < 0) gui_notify("Music\nThe playlist could not be written to the disk.");
    free(text);
}

static void list_read(List *l, const char *file) {
    size_t len;
    char *text = read_all(file, &len), folder[400], path[800];
    if (!text) return;
    snprintf(folder, sizeof(folder), "%s", file);
    char *slash = strrchr(folder, '/');
    if (slash) *slash = 0;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (!strncmp(line, "\357\273\277", 3)) line += 3;
        if (line[0] && line[0] != '#' && n < 390) {
            for (char *p = line; *p; p++)
                if (*p == '\\') *p = '/';
            char *rest = line, *base = folder;
            char here[400];
            strcpy(here, folder);
            while (!strncmp(rest, "../", 3) || !strncmp(rest, "./", 2)) {
                if (rest[1] == '.') {
                    char *up = strrchr(here, '/');
                    if (up) *up = 0;
                    rest += 3;
                } else rest += 2;
            }
            base = here;
            if (line[0] == '/') snprintf(path, sizeof(path), "%s", line);
            else snprintf(path, sizeof(path), "%s/%s", base, rest);
            if (strlen(path) < 390) list_put(l, -1, song_for(path));
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
}

static void lists_load(void) {
    char folder[400], name[128], path[600];
    snprintf(folder, sizeof(folder), "%s/Playlists", music_folder);
    if (file_stat(folder, NULL, NULL) != 1) return;
    char before[256];
    getcwd(before, sizeof(before));
    if (chdir(folder) != 0) return;
    for (int i = 0; list_count < LISTS_MOST; i++) {
        i64 size = file_list(i, name, sizeof(name));
        size_t n = strlen(name);
        if (size == -1) break;
        if (size < 0 || n < 5 || n > 80 || strcmp(name + n - 4, ".m3u")) continue;
        name[n - 4] = 0;
        int k = list_count++;
        for (; k > 0 && strcmp(name, lists[k - 1].name) < 0; k--) lists[k] = lists[k - 1];
        memset(&lists[k], 0, sizeof(List));
        strcpy(lists[k].name, name);
    }
    chdir(before);
    for (int i = 0; i < list_count; i++) {
        list_path(lists[i].name, path, sizeof(path));
        list_read(&lists[i], path);
    }
}
