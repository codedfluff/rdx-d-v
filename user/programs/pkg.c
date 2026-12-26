/* pkg - programs to install, and to make (see package.h).
   Usage: pkg install <file.rdxapp | address | name>...
          pkg remove <name>...          pkg list
          pkg upgrade [name]...         pkg search [words]
          pkg info <name | file>        pkg check [name]...   are its files as they were?
          pkg source [add | remove <address or folder>]       where names are looked up
          pkg keys, pkg distrust <key>
     to make some:
          pkg build <folder> [file]     from a folder with an app.cfg
          pkg index <folder>            makes a folder of packages a source
          pkg key                       who signs them: you
   -y: do not ask; --trust KEY: this key is all right.
   With accounts this is for oneself (~/Apps); sudo pkg ... for everybody (/Apps). */
#include "deflate.h"
#include "ed25519.h"
#include "fetch.h"
#include "fileops.h"
#include "package.h"
#include "tls.h"
#include "tools.h"

static int yes, force;
static unsigned char allowed[32];
static int allowed_set;

static const char *apps(const char *rest) { /* the folder this one installs into */
    static char path[4][256];
    static int at;
    at = (at + 1) % 4;
    snprintf(path[at], sizeof(path[at]), "%s%s%s", home_path("Apps"), rest[0] ? "/" : "", rest);
    return path[at];
}

static int fail(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    char text[700];
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    eprintf("pkg: %s\n", text);
    return -1;
}

static int agree(const char *question) {
    if (yes) return 1;
    if (!isatty(0)) return fail("there is nobody to ask (-y says yes)"), 0;
    printf("%s [y/N] ", question);
    flush();
    char answer[20];
    return readline(answer, sizeof(answer)) > 0 && (answer[0] == 'y' || answer[0] == 'Y');
}

/* ---------------------------------------------------------------- the folder */

static void folders_ready(void) {
    if (file_stat(apps(""), NULL, NULL) != 1) mkdir(apps(""));
    if (file_stat(apps("bin"), NULL, NULL) != 1) mkdir(apps("bin"));
    if (file_stat(apps(".pkg"), NULL, NULL) != 1) mkdir(apps(".pkg"));
}

static const char *ending(const char *program);
static int link_command(const package *p);

/* What an installation that was cut off left behind: .new-NAME was not
   finished; .old-NAME is the one before, and stays if there is no other.
   (services.exe has this done whenever RDX starts, too.) */
static void tidy(void) {
    int n;
    if (file_stat(apps(""), NULL, NULL) != 1) return;
    char **names = folder_names(apps(""), &n);
    for (int i = 0; names && i < n; i++) {
        size_t k = strlen(names[i]);
        if (k && names[i][k - 1] == '/') names[i][k - 1] = 0;
        if (!strncmp(names[i], ".new-", 5)) tree_delete(apps(names[i]));
        if (!strncmp(names[i], ".old-", 5)) {
            if (file_stat(apps(names[i] + 5), NULL, NULL) == 1) tree_delete(apps(names[i]));
            else file_rename(apps(names[i]), apps(names[i] + 5));
        }
        free(names[i]);
    }
    free(names);
    package *list;
    n = packages_installed(&list);
    for (int i = 0; i < n; i++) {
        char link[64];
        if (!list[i].program[0] || list[i].all != !strcmp(home_path("Apps"), "/Apps")) continue;
        snprintf(link, sizeof(link), "bin/%s%s", list[i].name, ending(list[i].program));
        if (file_stat(apps(link), NULL, NULL) < 0) link_command(&list[i]);
    }
    free(list);
}

static const char *ending(const char *program) { return program[0] ? strrchr(program, '.') : ""; }

static void unlink_command(const char *name) {
    char link[64];
    snprintf(link, sizeof(link), "bin/%s.exe", name);
    file_delete(apps(link));
    snprintf(link, sizeof(link), "bin/%s.sh", name);
    file_delete(apps(link));
}

static int link_command(const package *p) {
    char link[64], target[128];
    unlink_command(p->name);
    if (!p->program[0]) return 0;
    snprintf(link, sizeof(link), "bin/%s%s", p->name, ending(p->program));
    snprintf(target, sizeof(target), "../%s/%s", p->name, p->program);
    return file_link(target, apps(link));
}

/* The package of this name in the folder this one installs into. */
static int here(const char *name, package *out) {
    return package_installed(name, out) == 0 && out->all == !strcmp(home_path("Apps"), "/Apps") ? 0 : -1;
}

/* ---------------------------------------------------------------- keys */

static int trust(const unsigned char key[32], const char *who) {
    char hex[65], line[160];
    size_t len = 0;
    to_hex(key, 32, hex);
    if (key_trusted(key)) return 0;
    folders_ready();
    char *old = read_all(apps(".pkg/keys"), &len), *text = must(malloc(len + sizeof(line)));
    if (old) memcpy(text, old, len);
    snprintf(line, sizeof(line), "%s %.80s\n", hex, who);
    strcpy(text + len, line);
    int bad = file_write(apps(".pkg/keys"), text, strlen(text)) < 0;
    free(old);
    free(text);
    return bad ? fail("%s: %s", apps(".pkg/keys"), last_error()) : 0;
}

/* May what is signed with this key be installed? Asks if it is new. */
static int accept_key(const unsigned char key[32], const char *who, const char *what) {
    char brief[24], hex[65], question[300];
    if (key_trusted(key)) return 1;
    key_brief(key, brief);
    to_hex(key, 32, hex);
    if (allowed_set && !memcmp(allowed, key, 32)) return trust(key, who) == 0;
    printf("%s is signed by \"%s\", with the key %s.\n", what, who[0] ? who : "?", brief);
    printf("Nothing of theirs was installed before. Anybody can write any name there: compare the key.\n");
    if (yes || !isatty(0)) return fail("not installed: say that the key is all right with --trust %s", hex), 0;
    snprintf(question, sizeof(question), "Trust this key from now on?");
    return agree(question) && trust(key, who) == 0;
}

static int show_keys(void) {
    char *text = read_all(apps(".pkg/keys"), NULL);
    int count = 0, any = 0;
    char **lines = text ? split_lines(text, &count) : NULL;
    for (int i = 0; i < count; i++) {
        unsigned char key[32];
        char brief[24];
        if (from_hex(lines[i], key, 32) != 0) continue;
        key_brief(key, brief);
        printf("%s  %s\n    %.64s\n", brief, strlen(lines[i]) > 65 ? lines[i] + 65 : "?", lines[i]);
        any = 1;
    }
    if (!any) printf("No keys are trusted yet.\n");
    return 0;
}

static int distrust(const char *hex) {
    size_t len;
    char *text = read_all(apps(".pkg/keys"), &len);
    unsigned char key[32];
    if (strlen(hex) != 64 || from_hex(hex, key, 32) != 0) return fail("a key is 64 digits (see: pkg keys)");
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (!strncmp(line, hex, 64)) {
            if (end) memmove(line, end + 1, strlen(end + 1) + 1);
            else *line = 0;
            return file_write(apps(".pkg/keys"), text, strlen(text)) < 0 ? fail("%s", last_error()) : 0;
        }
        line = end ? end + 1 : NULL;
    }
    return fail("that key is not trusted anyway");
}

/* One's own key, made the first time. */
static int own_key(unsigned char seed[32]) {
    const char *path = home_path(".pkgkey");
    char hex[80] = "";
    if (file_read(path, hex, 64) == 64 && from_hex(hex, seed, 32) == 0) return 0;
    if (file_stat(path, NULL, NULL) >= 0) return fail("%s is no key", path);
    getrandom(seed, 32);
    to_hex(seed, 32, hex);
    if (file_write(path, "", 0) < 0 || file_set_mode(path, 0600) != 0 || file_write(path, hex, 64) < 0 || file_set_mode(path, 0600) != 0)
        return fail("%s: %s", path, last_error());
    eprintf("A new key was made: %s. Keep it to yourself, and keep a copy: only with it can your packages be upgraded.\n", path);
    return 0;
}

/* ---------------------------------------------------------------- sources */

/* A source is a folder or an address with an index.rdxidx in it. The file
   sources has a line for each: its key, the date of its newest index, where. */
typedef struct {
    char at[400];
    unsigned char key[32];
    u64 date;
    char *index;
} source;
static source *sources;
static int source_count, sources_read;

typedef struct { /* one package in an index */
    char name[33], version[24], title[64], about[200], needs[256], file[128], sha[65], key[65];
    const source *from;
} offer;
static offer *offers;
static int offer_count;

static unsigned char *get(const char *at, size_t *len, char why[200]) {
    if (strstr(at, "://")) {
        fetched got;
        if (fetch(at, &got, why) != 0) return NULL;
        if (got.code == 200) {
            *len = got.len;
            return got.body;
        }
        snprintf(why, 200, "the server says: %.80s", got.status);
        free(got.body);
        return NULL;
    }
    unsigned char *data = (unsigned char *)read_all(at, len);
    if (!data) snprintf(why, 200, "%s", last_error());
    return data;
}

static char *index_place(const char *at) {
    static char path[256];
    unsigned char h[32];
    char hex[17];
    sha256(at, strlen(at), h);
    to_hex(h, 8, hex);
    snprintf(path, sizeof(path), "%s/index-%s", apps(".pkg"), hex);
    return path;
}

static u64 index_date(const char *text) {
    u64 date = 0;
    if (strncmp(text, "date=", 5)) return 0;
    for (text += 5; *text >= '0' && *text <= '9'; text++) date = date * 10 + (u64)(*text - '0');
    return date;
}

/* The index of a source, checked; key: whose it has to be, or (new) whose it is. */
static char *index_get(const char *at, unsigned char key[32], int new, char why[200]) {
    char path[440];
    size_t len;
    snprintf(path, sizeof(path), "%s/index.rdxidx", at);
    unsigned char *data = get(path, &len, why);
    if (!data) return NULL;
    if (signed_check(INDEX_MAGIC, data, len) != 0) {
        free(data);
        snprintf(why, 200, "its list is not signed as it should be");
        return NULL;
    }
    if (new) memcpy(key, data + 8, 32);
    else if (memcmp(key, data + 8, 32)) {
        free(data);
        snprintf(why, 200, "its list is signed with another key than before");
        return NULL;
    }
    memmove(data, data + SIGNED_HEAD, len - SIGNED_HEAD);
    data[len - SIGNED_HEAD] = 0;
    return (char *)data;
}

static int sources_save(void) {
    char *text = must(malloc((size_t)source_count * 520 + 1)), hex[65];
    size_t at = 0;
    text[0] = 0;
    for (int i = 0; i < source_count; i++) {
        to_hex(sources[i].key, 32, hex);
        at += (size_t)snprintf(text + at, 520, "%s %llu %s\n", hex, sources[i].date, sources[i].at);
    }
    folders_ready();
    int bad = file_write(apps(".pkg/sources"), text, at) < 0;
    free(text);
    return bad ? fail("%s: %s", apps(".pkg/sources"), last_error()) : 0;
}

static void sources_from(const char *path) {
    char *text = read_all(path, NULL);
    int count = 0;
    char **lines = text ? split_lines(text, &count) : NULL;
    for (int i = 0; i < count; i++) {
        source s = {0};
        char *p = lines[i];
        if (strlen(p) < 68 || from_hex(p, s.key, 32) != 0) continue;
        for (p += 65; *p >= '0' && *p <= '9'; p++) s.date = s.date * 10 + (u64)(*p - '0');
        if (*p != ' ' || strlen(p + 1) >= sizeof(s.at)) continue;
        strcpy(s.at, p + 1);
        int known = 0;
        for (int k = 0; k < source_count; k++) known |= !strcmp(sources[k].at, s.at);
        if (known) continue;
        sources = must(realloc(sources, (size_t)(source_count + 1) * sizeof(source)));
        sources[source_count++] = s;
    }
    free(lines);
    free(text);
}

static void field(const char *entry, const char *end, const char *name, char *out, size_t room) {
    size_t n = strlen(name);
    out[0] = 0;
    for (const char *line = entry; line && line < end; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
        if (strncmp(line, name, n) || line[n] != '=') continue;
        size_t len = strcspn(line + n + 1, "\n");
        snprintf(out, room, "%.*s", (int)(len < room ? len : room - 1), line + n + 1);
        for (char *c = out; *c; c++)
            if ((unsigned char)*c < 32 || *c == 127) *c = '?';
        return;
    }
}

static void read_offers(const source *s) {
    for (const char *entry = strstr(s->index, "\nname="); entry;) {
        const char *next = strstr(entry + 1, "\nname="), *end = next ? next + 1 : entry + strlen(entry);
        offer o = {.from = s};
        entry++;
        field(entry, end, "name", o.name, sizeof(o.name));
        field(entry, end, "version", o.version, sizeof(o.version));
        field(entry, end, "title", o.title, sizeof(o.title));
        field(entry, end, "about", o.about, sizeof(o.about));
        field(entry, end, "needs", o.needs, sizeof(o.needs));
        field(entry, end, "file", o.file, sizeof(o.file));
        field(entry, end, "sha256", o.sha, sizeof(o.sha));
        field(entry, end, "key", o.key, sizeof(o.key));
        if (o.name[0] && o.version[0] && o.file[0] && !strchr(o.file, '/')) {
            offers = must(realloc(offers, (size_t)(offer_count + 1) * sizeof(offer)));
            offers[offer_count++] = o;
        }
        entry = next;
    }
}

/* Read the lists of all sources: as they are now, or as they were the last time. */
static void sources_ready(void) {
    if (sources_read) return;
    sources_read = 1;
    sources_from(apps(".pkg/sources"));
    int own = source_count, changed = 0;
    if (strcmp(apps(""), "/Apps")) sources_from("/Apps/.pkg/sources");
    for (int i = 0; i < source_count; i++) {
        source *s = &sources[i];
        char why[200];
        s->index = index_get(s->at, s->key, 0, why);
        u64 date = s->index ? index_date(s->index) : 0;
        if (s->index && date < s->date) {
            free(s->index);
            s->index = NULL;
            snprintf(why, sizeof(why), "its list is older than the last one");
        }
        if (s->index && i < own) {
            changed |= date != s->date;
            s->date = date;
            file_write(index_place(s->at), s->index, strlen(s->index));
        } else if (!s->index) {
            s->index = read_all(index_place(s->at), NULL);
            fail("%s: %s%s", s->at, why, s->index ? " (what it had the last time is used)" : "");
        }
    }
    if (changed) { /* (one's own only) */
        int all = source_count;
        source_count = own;
        sources_save();
        source_count = all;
    }
    for (int i = 0; i < source_count; i++)
        if (sources[i].index) read_offers(&sources[i]);
}

/* The newest there is, from version `least` on; signed by `key` if that is given. */
static const offer *offered(const char *name, const char *least, const char *key) {
    const offer *best = NULL;
    sources_ready();
    for (int i = 0; i < offer_count; i++) {
        const offer *o = &offers[i];
        if (strcmp(o->name, name) || version_compare(o->version, least) < 0 || (key && strcmp(o->key, key))) continue;
        if (!best || version_compare(o->version, best->version) > 0) best = o;
    }
    return best;
}

static int source_command(int argc, char **argv) {
    sources_from(apps(".pkg/sources"));
    if (argc == 0) {
        for (int i = 0; i < source_count; i++) {
            char brief[24];
            key_brief(sources[i].key, brief);
            printf("%s\n    key %s\n", sources[i].at, brief);
        }
        if (!source_count) printf("There are no sources yet: pkg source add <address or folder>\n");
        return 0;
    }
    if (argc != 2 || (strcmp(argv[0], "add") && strcmp(argv[0], "remove"))) return fail("usage: pkg source [add | remove <address or folder>]");
    char at[400];
    if (strlen(argv[1]) >= sizeof(at) - 100) return fail("that is too long");
    if (strstr(argv[1], "://") || argv[1][0] == '/') snprintf(at, sizeof(at), "%s", argv[1]);
    else {
        char cwd[256];
        getcwd(cwd, sizeof(cwd));
        snprintf(at, sizeof(at), "%s%s%s", cwd, cwd[1] ? "/" : "", argv[1]);
    }
    for (size_t n = strlen(at); n > 1 && at[n - 1] == '/'; n--) at[n - 1] = 0;
    int known = -1;
    for (int i = 0; i < source_count; i++)
        if (!strcmp(sources[i].at, at)) known = i;
    if (argv[0][0] == 'r') {
        if (known < 0) return fail("%s is no source", at);
        file_delete(index_place(at));
        memmove(&sources[known], &sources[known + 1], (size_t)(--source_count - known) * sizeof(source));
        return sources_save();
    }
    if (known >= 0) return printf("%s is a source already.\n", at), 0;
    source s = {0};
    char why[200], what[460], title[64];
    char *index = index_get(at, s.key, 1, why);
    if (!index) return fail("%s: %s", at, why);
    field(index, strstr(index, "\nname=") ? strstr(index, "\nname=") + 1 : index + strlen(index), "title", title, sizeof(title));
    snprintf(what, sizeof(what), "The list at %s", at);
    if (!accept_key(s.key, title, what)) return -1;
    strcpy(s.at, at);
    s.date = index_date(index);
    sources = must(realloc(sources, (size_t)(source_count + 1) * sizeof(source)));
    sources[source_count++] = s;
    if (sources_save() != 0) return -1;
    file_write(index_place(at), index, strlen(index));
    printf("%s is a source now.\n", at);
    return 0;
}

/* ---------------------------------------------------------------- installing */

typedef struct {
    package_open_t pack;
    int asked;       /* by name, not only because another one needs it */
    int from_source; /* a source vouches for it */
} job;
static job *jobs;
static int job_count;

static int plan(package_open_t *pack, int asked, int from_source, int depth);

static int plan_offer(const offer *o, int asked, int depth) {
    char at[540], why[200], hex[65];
    unsigned char h[32];
    size_t len;
    snprintf(at, sizeof(at), "%s/%s", o->from->at, o->file);
    unsigned char *data = get(at, &len, why);
    if (!data) return fail("%s: %s", at, why);
    sha256(data, len, h);
    to_hex(h, 32, hex);
    if (strcmp(hex, o->sha)) return free(data), fail("%s is not the file its source tells of", at);
    package_open_t pack;
    int bad = package_open(data, len, &pack, why);
    free(data);
    if (bad) return fail("%s: %s", at, why);
    to_hex(pack.about.key, 32, hex);
    if (strcmp(hex, o->key) || strcmp(pack.about.name, o->name) || strcmp(pack.about.version, o->version))
        return package_close(&pack), fail("%s is not the package its source tells of", at);
    return plan(&pack, asked, 1, depth);
}

/* Put it on the list, after what it needs. */
static int plan(package_open_t *pack, int asked, int from_source, int depth) {
    package old;
    const package *p = &pack->about;
    char name[33], version[24], path[80];
    if (depth > 20) return fail("%s: packages that need each other", p->name);
    for (int i = 0; i < job_count; i++)
        if (!strcmp(jobs[i].pack.about.name, p->name)) return package_close(pack), 0;
    if (p->program[0]) {
        snprintf(path, sizeof(path), "/%s.exe", p->name);
        if (file_stat(path, NULL, NULL) == 0) return fail("%s cannot be installed: there is a program of that name already (%s)", p->name, path);
    }
    if (here(p->name, &old) == 0) {
        int newer = version_compare(p->version, old.version);
        if (memcmp(old.key, p->key, 32))
            return fail("%s %s is installed, signed by somebody else than this one: it is refused. To have this one, remove the other first.", old.name, old.version);
        if (newer <= 0 && !force) {
            printf("%s %s is installed already%s.\n", p->name, old.version, newer ? ", which is newer (--force: take this one)" : "");
            package_close(pack);
            return 0;
        }
    }
    const char *list = p->needs;
    while (package_need(&list, name, version)) {
        package has;
        int there = package_installed(name, &has) == 0 && version_compare(has.version, version) >= 0 && (user_id() != 0 || has.all);
        for (int i = 0; i < job_count && !there; i++)
            there = !strcmp(jobs[i].pack.about.name, name) && version_compare(jobs[i].pack.about.version, version) >= 0;
        if (there) continue;
        const offer *o = offered(name, version, NULL);
        if (!o) return fail("%s needs %s%s%s, which no source has", p->name, name, version[0] ? " from version " : "", version);
        if (plan_offer(o, 0, depth + 1) != 0) return -1;
    }
    jobs = must(realloc(jobs, (size_t)(job_count + 1) * sizeof(job)));
    jobs[job_count++] = (job){*pack, asked, from_source};
    return 0;
}

static int write_file(const char *path, const void *data, size_t len, const char *name) {
    make_folders_for(path);
    if (file_write(path, data, len) >= 0 && file_set_mode(path, 0644) == 0) return 0;
    return fail("%s: %s", name, last_error());
}

static int put_in_place(const package_open_t *pack) {
    const package *p = &pack->about;
    char fresh[64], old[64], path[400], hex[65];
    unsigned char h[32];
    folders_ready();
    snprintf(fresh, sizeof(fresh), ".new-%s", p->name);
    snprintf(old, sizeof(old), ".old-%s", p->name);
    tree_delete(apps(fresh));
    if (mkdir(apps(fresh)) != 0) return fail("%s: %s", apps(fresh), last_error());
    char *list = must(malloc((size_t)pack->count * 200 + 1));
    size_t at = 0;
    int bad = 0;
    for (int i = 0; i < pack->count && !bad; i++) {
        const package_file *f = &pack->files[i];
        snprintf(path, sizeof(path), "%s/%s", apps(fresh), f->name);
        bad = write_file(path, f->data, f->len, f->name);
        sha256(f->data, f->len, h);
        to_hex(h, 32, hex);
        at += (size_t)snprintf(list + at, 200, "%llu %s %s\n", (u64)f->len, hex, f->name);
    }
    snprintf(path, sizeof(path), "%s/.files", apps(fresh));
    if (!bad) bad = write_file(path, list, at, ".files");
    to_hex(p->key, 32, hex);
    snprintf(path, sizeof(path), "%s/.key", apps(fresh));
    if (!bad) bad = write_file(path, hex, 64, ".key");
    free(list);
    if (bad) return tree_delete(apps(fresh)), -1;
    sync(); /* (all of it is on the disk before it takes the place of the old one) */
    if (file_stat(apps(p->name), NULL, NULL) >= 0 && file_rename(apps(p->name), apps(old)) != 0)
        return tree_delete(apps(fresh)), fail("%s: %s", p->name, last_error());
    if (file_rename(apps(fresh), apps(p->name)) != 0) {
        fail("%s: %s", p->name, last_error());
        file_rename(apps(old), apps(p->name));
        return -1;
    }
    if (link_command(p) != 0) fail("%s: no command could be made of it: %s", p->name, last_error());
    sync();
    tree_delete(apps(old));
    return 0;
}

static void tell_services(void) {
    if (user_id() != 0) return;
    char *args[] = {"/service.exe", "reload", NULL};
    int fd = open("/dev/null", OPEN_WRITE), pid = file_stat(args[0], NULL, NULL) == 0 ? spawn_args(args, -1, fd, fd) : -1;
    if (fd >= 0) close(fd);
    if (pid > 0) wait(pid);
}

static int do_jobs(void) {
    if (!job_count) return 0;
    for (int i = 0; i < job_count; i++) {
        const package *p = &jobs[i].pack.about;
        package old;
        char bytes[32];
        size_words(p->size, bytes, sizeof(bytes));
        printf("%s %s, %s%s", p->title, p->version, bytes, jobs[i].asked ? "" : " (needed)");
        if (here(p->name, &old) == 0) printf(", in place of %s", old.version);
        printf("\n");
        if (p->about[0]) printf("    %s\n", p->about);
        if (p->asks[0]) printf("    says it uses: %s\n", p->asks);
    }
    for (int i = 0; i < job_count; i++) {
        const package *p = &jobs[i].pack.about;
        char what[80];
        snprintf(what, sizeof(what), "%s %s", p->name, p->version);
        if (!jobs[i].from_source && !accept_key(p->key, p->publisher, what)) return -1;
    }
    if (!agree(job_count > 1 ? "Install them?" : "Install it?")) return fail("nothing was installed");
    for (int i = 0; i < job_count; i++) {
        const package *p = &jobs[i].pack.about;
        if (put_in_place(&jobs[i].pack) != 0) return -1;
        printf("%s %s is installed", p->name, p->version);
        if (p->program[0]) printf(": its command is %s", p->name);
        printf(".\n");
        if (p->service[0] && user_id() == 0) printf("It can run in the background: service on %s\n", p->name);
    }
    tell_services();
    return 0;
}

static int is_package_file(const char *what) {
    size_t n = strlen(what);
    return n > 7 && !strcmp(what + n - 7, ".rdxapp");
}

static int install(int count, char **what) {
    for (int i = 0; i < count; i++) {
        if (strstr(what[i], "://") || is_package_file(what[i])) {
            size_t len;
            char why[200];
            package_open_t pack;
            unsigned char *data = get(what[i], &len, why);
            if (!data) return fail("%s: %s", what[i], why);
            int bad = package_open(data, len, &pack, why);
            free(data);
            if (bad) return fail("%s: %s", what[i], why);
            if (plan(&pack, 1, 0, 0) != 0) return -1;
            continue;
        }
        const offer *o = offered(what[i], "", NULL);
        if (!o) return fail(source_count ? "%s: no source has a package of that name" : "%s: there is no source to look in (pkg source add ..., or give a file)", what[i]);
        if (plan_offer(o, 1, 0) != 0) return -1;
    }
    return do_jobs();
}

static int upgrade(int count, char **what) {
    package *all;
    int n = packages_installed(&all), some = 0;
    for (int i = 0; i < n; i++) {
        int meant = !count;
        char hex[65];
        package mine;
        for (int k = 0; k < count; k++) meant |= !strcmp(what[k], all[i].name);
        if (!meant || here(all[i].name, &mine) != 0) continue;
        to_hex(mine.key, 32, hex);
        const offer *o = offered(mine.name, mine.version, hex);
        some = 1;
        if (o && version_compare(o->version, mine.version) > 0 && plan_offer(o, 1, 0) != 0) return -1;
    }
    if (count && !some) return fail("%s is not installed", what[0]);
    if (!job_count) return printf("Everything is as new as it can be.\n"), 0;
    return do_jobs();
}

static int remove_them(int count, char **what) {
    package *all;
    int n = packages_installed(&all);
    for (int i = 0; i < count; i++) {
        package p;
        if (here(what[i], &p) != 0) {
            if (package_installed(what[i], &p) == 0) return fail("%s is installed for everybody: sudo pkg remove %s", what[i], what[i]);
            return fail("%s is not installed", what[i]);
        }
        for (int k = 0; k < n && !force; k++) {
            const char *list = all[k].needs;
            char name[33], version[24];
            int goes = 0;
            for (int j = 0; j < count; j++) goes |= !strcmp(what[j], all[k].name);
            while (!goes && package_need(&list, name, version))
                if (!strcmp(name, p.name)) return fail("%s needs %s (remove it first, or --force)", all[k].name, p.name);
        }
    }
    for (int i = 0; i < count; i++) {
        char question[120], old[64];
        package p;
        if (here(what[i], &p) != 0) continue;
        snprintf(question, sizeof(question), "Remove %s %s?", p.title, p.version);
        if (!agree(question)) return fail("%s was not removed", p.name);
        unlink_command(p.name);
        snprintf(old, sizeof(old), ".new-%s", p.name); /* (gone in one step, whatever happens next) */
        if (file_rename(apps(p.name), apps(old)) != 0 || tree_delete(apps(old)) != 0) return fail("%s: %s", p.name, last_error());
        printf("%s was removed.\n", p.name);
    }
    tell_services();
    return 0;
}

/* ---------------------------------------------------------------- looking */

static int list_them(void) {
    package *all;
    int n = packages_installed(&all);
    for (int i = 0; i < n; i++) {
        char bytes[32];
        size_words(all[i].size, bytes, sizeof(bytes));
        printf("%-16s %-10s %9s  %s%s\n", all[i].name, all[i].version, bytes, all[i].title, strcmp(home_path("Apps"), "/Apps") && all[i].all ? " (for everybody)" : "");
    }
    if (!n) printf("Nothing is installed.\n");
    return 0;
}

static int search(int count, char **words) {
    int any = 0;
    sources_ready();
    for (int i = 0; i < offer_count; i++) {
        const offer *o = &offers[i];
        int fits = offered(o->name, "", NULL) == o;
        for (int k = 0; k < count && fits; k++) fits = text_find(o->name, words[k]) || text_find(o->title, words[k]) || text_find(o->about, words[k]);
        if (!fits) continue;
        package has;
        printf("%-16s %-10s %s%s%s%s\n", o->name, o->version, o->title, o->about[0] ? ": " : "", o->about, package_installed(o->name, &has) == 0 ? " (installed)" : "");
        any = 1;
    }
    if (!any) return fail(source_count ? "nothing like that was found" : "there is no source to look in: pkg source add <address or folder>");
    return 0;
}

static void show(const package *p, int files) {
    char brief[24], bytes[32];
    key_brief(p->key, brief);
    size_words(p->size, bytes, sizeof(bytes));
    printf("%s %s (%s)\n", p->title, p->version, p->name);
    if (p->about[0]) printf("  %s\n", p->about);
    printf("  size:       %s, %d files\n", bytes, files);
    if (p->needs[0]) printf("  needs:      %s\n", p->needs);
    if (p->asks[0]) printf("  uses:       %s (it says; RDX does not hold it to that yet)\n", p->asks);
    printf("  signed by:  %s, key %s%s\n", p->publisher[0] ? p->publisher : "?", brief, key_trusted(p->key) ? " (trusted)" : " (not known here)");
    if (p->folder[0]) printf("  folder:     %s\n", p->folder);
}

static int info(const char *what) {
    package p;
    if (is_package_file(what)) {
        size_t len;
        char why[200];
        package_open_t pack;
        unsigned char *data = get(what, &len, why);
        if (!data || package_open(data, len, &pack, why) != 0) return fail("%s: %s", what, why);
        show(&pack.about, pack.count);
        for (int i = 0; i < pack.count; i++) printf("  %10lld  %s\n", (i64)pack.files[i].len, pack.files[i].name);
        return 0;
    }
    if (package_installed(what, &p) != 0) return fail("%s is not installed", what);
    int count = 0;
    char path[200];
    snprintf(path, sizeof(path), "%s/.files", p.folder);
    char *text = read_all(path, NULL);
    if (text) split_lines(text, &count);
    show(&p, count);
    return 0;
}

static int check_one(const package *p) {
    char path[256];
    int count = 0, bad = 0;
    snprintf(path, sizeof(path), "%s/.files", p->folder);
    char *text = read_all(path, NULL);
    char **lines = text ? split_lines(text, &count) : NULL;
    if (!text) bad = 1, printf("%s: its list of files is gone\n", p->name);
    for (int i = 0; i < count; i++) {
        char *sha = strchr(lines[i], ' '), hex[65];
        if (!sha || strlen(sha) < 67) continue;
        unsigned char h[32];
        size_t len;
        const char *name = sha + 66;
        snprintf(path, sizeof(path), "%s/%s", p->folder, name);
        char *data = read_all(path, &len);
        if (data) sha256(data, len, h), to_hex(h, 32, hex);
        if (!data || strncmp(sha + 1, hex, 64)) bad = 1, printf("%s: %s %s\n", p->name, name, data ? "was changed" : "is gone");
        free(data);
    }
    if (!bad) printf("%s %s: all %d files are as they were\n", p->name, p->version, count);
    return bad;
}

static int check_them(int count, char **what) {
    package *all, p;
    int bad = 0, n = count ? 0 : packages_installed(&all);
    for (int i = 0; i < count; i++) {
        if (package_installed(what[i], &p) != 0) return fail("%s is not installed", what[i]);
        bad |= check_one(&p);
    }
    for (int i = 0; i < n; i++) bad |= check_one(&all[i]);
    return bad ? -1 : 0;
}

/* ---------------------------------------------------------------- making */

static unsigned char *tar;
static size_t tar_len, tar_room;

static void tar_put(const void *data, size_t n, size_t fill) {
    if (tar_len + n + fill > tar_room) tar = must(realloc(tar, tar_room = 2 * (tar_len + n + fill)));
    if (n) memcpy(tar + tar_len, data, n);
    memset(tar + tar_len + n, 0, fill);
    tar_len += n + fill;
}

/* The files in a folder, in order, and with nothing in them (times, owners)
   that is not the same everywhere: the same files make the same package. */
static int tar_folder(const char *folder, const char *inside) {
    int n, bad = 0;
    char **names = folder_names(folder, &n);
    for (int i = 0; names && i < n && !bad; i++) {
        size_t k = strlen(names[i]);
        int is_folder = k && names[i][k - 1] == '/';
        if (is_folder) names[i][k - 1] = 0;
        if (names[i][0] == '.') continue; /* (hidden ones stay at home) */
        char path[256], name[256];
        snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
        snprintf(name, sizeof(name), "%s%s", inside, names[i]);
        if (strlen(name) > 99) return fail("%s: names have at most 99 letters", name);
        if (is_folder) {
            strcat(name, "/");
            bad = tar_folder(path, name);
            continue;
        }
        size_t len;
        char *data = read_all(path, &len);
        if (!data) return fail("%s: %s", path, last_error());
        unsigned char h[512] = {0};
        unsigned sum = 0;
        strcpy((char *)h, name);
        strcpy((char *)h + 100, "0000644");
        strcpy((char *)h + 108, "0000000");
        strcpy((char *)h + 116, "0000000");
        for (int d = 10, v = 0; d >= 0; d--, v += 3) h[124 + d] = (unsigned char)('0' + (len >> v & 7));
        strcpy((char *)h + 136, "00000000000");
        h[156] = '0';
        memcpy(h + 257, "ustar\00000", 8);
        for (int b = 0; b < 512; b++) sum += b >= 148 && b < 156 ? ' ' : h[b];
        for (int d = 5, v = 0; d >= 0; d--, v += 3) h[148 + d] = (unsigned char)('0' + (sum >> v & 7));
        h[155] = ' ';
        tar_put(h, 512, 0);
        tar_put(data, len, (512 - len % 512) % 512);
        free(data);
    }
    return bad;
}

static int build(const char *folder, const char *to) {
    unsigned char seed[32];
    char path[300], why[200];
    package_open_t made;
    if (file_stat(folder, NULL, NULL) != 1) return fail("%s is no folder", folder);
    if (own_key(seed) != 0 || tar_folder(folder, "") != 0) return -1;
    tar_put(NULL, 0, 1024);
    size_t packed_len, len;
    unsigned char *packed = must(gzip_compress(tar, tar_len, 9, &packed_len));
    unsigned char *all = must(signed_make(PACKAGE_MAGIC, packed, packed_len, seed, &len));
    if (package_open(all, len, &made, why) != 0) return fail("%s: %s", folder, why); /* (whatever would be refused later is said now) */
    if (to) snprintf(path, sizeof(path), "%s", to);
    else snprintf(path, sizeof(path), "%s-%s.rdxapp", made.about.name, made.about.version);
    if (file_write(path, all, len) < 0) return fail("%s: %s", path, last_error());
    trust(made.about.key, made.about.publisher[0] ? made.about.publisher : "me");
    printf("%s: %s %s, %d files, %lld bytes\n", path, made.about.name, made.about.version, made.count, (i64)len);
    return 0;
}

static int make_index(const char *folder) {
    unsigned char seed[32], h[32];
    char hex[65], key[65], path[300], why[200];
    int n, count = 0;
    if (own_key(seed) != 0) return -1;
    if (file_stat(folder, NULL, NULL) != 1) return fail("%s is no folder", folder);
    char **names = folder_names(folder, &n), *text = must(malloc((size_t)n * 1200 + 200));
    size_t at = (size_t)snprintf(text, 200, "date=%llu\ntitle=%s\n", time_now(), getenv("USER") ? getenv("USER") : "RDX");
    for (int i = 0; i < n; i++) {
        if (!is_package_file(names[i])) continue;
        size_t len;
        package_open_t p;
        snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
        unsigned char *data = (unsigned char *)read_all(path, &len);
        if (!data || package_open(data, len, &p, why) != 0) return fail("%s: %s", path, data ? why : last_error());
        sha256(data, len, h);
        to_hex(h, 32, hex);
        to_hex(p.about.key, 32, key);
        at += (size_t)snprintf(text + at, 1200, "name=%s\nversion=%s\ntitle=%s\nabout=%s\nneeds=%s\nfile=%s\nsize=%llu\nsha256=%s\nkey=%s\n", p.about.name,
                                 p.about.version, p.about.title, p.about.about, p.about.needs, names[i], (u64)len, hex, key);
        package_close(&p);
        free(data);
        count++;
    }
    size_t len;
    unsigned char *all = must(signed_make(INDEX_MAGIC, text, at, seed, &len));
    snprintf(path, sizeof(path), "%s/index.rdxidx", folder);
    if (file_write(path, all, len) < 0) return fail("%s: %s", path, last_error());
    trust(all + 8, "me");
    printf("%s: %d packages\n", path, count);
    return 0;
}

static int usage(void) {
    eprintf("usage: pkg install <file | address | name>...   pkg remove <name>...\n"
            "       pkg list    pkg upgrade [name]...    pkg search [words]\n"
            "       pkg info <name | file>    pkg check [name]...\n"
            "       pkg source [add | remove <address or folder>]    pkg keys    pkg distrust <key>\n"
            "       pkg build <folder> [file]    pkg index <folder>    pkg key\n"
            "       (-y: do not ask; --trust KEY; --force)\n");
    return 2;
}

int main(int argc, char **argv) {
    int n = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-y") || !strcmp(argv[i], "--yes")) yes = 1;
        else if (!strcmp(argv[i], "--force")) force = 1;
        else if (!strcmp(argv[i], "--trust") && i + 1 < argc) {
            if (strlen(argv[++i]) != 64 || from_hex(argv[i], allowed, 32) != 0) return fail("a key is 64 digits"), 2;
            allowed_set = 1;
        } else if (argv[i][0] == '-') return usage();
        else argv[++n] = argv[i];
    }
    if (n < 1) return usage();
    const char *what = argv[1];
    char **rest = argv + 2;
    int count = n - 1, is = -2;
    if (!strcmp(what, "install") || !strcmp(what, "remove") || !strcmp(what, "upgrade") || !strcmp(what, "tidy")) {
        if (local_listen(user_id() ? home_path("Apps") : "/Apps") < 0) return fail("another pkg is at work"), 1;
        tidy();
    }
    if (!strcmp(what, "tidy") && !count) is = 0;
    else if (!strcmp(what, "install") && count) is = install(count, rest);
    else if (!strcmp(what, "remove") && count) is = remove_them(count, rest);
    else if (!strcmp(what, "upgrade")) is = upgrade(count, rest);
    else if (!strcmp(what, "list") && !count) is = list_them();
    else if (!strcmp(what, "search")) is = search(count, rest);
    else if (!strcmp(what, "info") && count == 1) is = info(rest[0]);
    else if (!strcmp(what, "check")) is = check_them(count, rest);
    else if (!strcmp(what, "source")) is = source_command(count, rest);
    else if (!strcmp(what, "keys") && !count) is = show_keys();
    else if (!strcmp(what, "distrust") && count == 1) is = distrust(rest[0]);
    else if (!strcmp(what, "build") && (count == 1 || count == 2)) is = build(rest[0], count == 2 ? rest[1] : NULL);
    else if (!strcmp(what, "index") && count == 1) is = make_index(rest[0]);
    else if (!strcmp(what, "key") && !count) {
        unsigned char seed[32], key[32];
        char hex[65], brief[24];
        is = own_key(seed);
        if (!is) {
            ed25519_public(key, seed);
            to_hex(key, 32, hex);
            key_brief(key, brief);
            printf("%s\n    %s\n", brief, hex);
        }
    }
    return is == -2 ? usage() : is ? 1 : 0;
}
