/* account - who may use this machine.
   Usage: account                          the accounts there are
          account add NAME [--admin] [--full "Full Name"] [--picture N]
                           [--password] [--take]
          account remove NAME [--files]    (without --files, they stay in /home)
          account admin NAME yes|no        may they change the system?
          account full NAME "Full Name"
          account picture NAME N           0 to 7
          account guest on|off             somebody without a password, whose
                                           files are gone when they leave
   The first account is an administrator's. With --take, it gets the files
   that are in / now. From then on RDX asks who is there when it starts.
   Changing anything needs the system: sudo account ... */
#include "accounts.h"
#include "fileops.h"
#include "tools.h"

static account *all;
static int count;

static int problem(const char *text) {
    eprintf("account: %s\n", text);
    return 1;
}

static int save(void) {
    return accounts_write(all, count) == 0 ? 0 : problem(last_error());
}

/* (for the log: which change of the accounts was made) */
static void noted(int argc, char **argv) {
    char line[400] = "accounts:";
    size_t n = strlen(line);
    for (int i = 1; i < argc && n < sizeof(line); i++) n += (size_t)snprintf(line + n, sizeof(line) - n, " %s", argv[i]);
    const char *who = getenv("SUDO_USER");
    security_note(who ? who : "system", line);
}

static int find(const char *name) {
    for (int i = 0; name && i < count; i++)
        if (!strcmp(all[i].name, name)) return i;
    return -1;
}

static int administrators(void) {
    int n = 0;
    for (int i = 0; i < count; i++) n += all[i].kind == ADMINISTRATOR;
    return n;
}

/* A number nobody has or had: files of old accounts may still be about. */
static int free_number(void) {
    int most = 999, n;
    for (int i = 0; i < count; i++)
        if (all[i].user > most) most = all[i].user;
    char **homes = folder_names("/home", &n);
    for (int i = 0; homes && i < n; i++) {
        char *path = path_join("/home", homes[i]);
        file_info f;
        if (file_look(path, &f, 1) == 0 && (int)f.owner > most) most = (int)f.owner;
        free(path);
    }
    return most + 1;
}

static int good_name(const char *name) {
    static const char *const TAKEN[] = {"system", "users", "guests", "root"};
    size_t n = strlen(name);
    if (!n || n > NAME_MOST || !(name[0] >= 'a' && name[0] <= 'z')) return 0;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) return 0;
    for (int i = 0; i < 4; i++)
        if (!strcmp(name, TAKEN[i])) return 0;
    return 1;
}

static int good_full(const char *full) {
    if (!*full || strlen(full) >= sizeof(all->full)) return 0;
    for (const char *p = full; *p; p++)
        if ((unsigned char)*p < 32) return 0;
    return 1;
}

/* What is in / and not the system's goes to the first account. */
static void take_files(const account *a) {
    static const char *const STAY[] = {"proc", "etc", "home", "tmp", "crashes", "Icons", "Fonts", "Apps", "bin", "system.cfg", "startup.rc", "lost+found"};
    int n, moved = 0;
    char home[64];
    account_home(a, home);
    char **names = folder_names("/", &n);
    for (int i = 0; names && i < n; i++) {
        size_t len = strlen(names[i]);
        int stays = 0;
        if (len && names[i][len - 1] == '/') names[i][len - 1] = 0;
        for (size_t k = 0; k < sizeof(STAY) / sizeof(STAY[0]); k++) stays |= !strcmp(names[i], STAY[k]);
        char *from = path_join("/", names[i]), *to = path_join(home, names[i]);
        file_info f;
        if (stays || !from || !to || file_look(from, &f, 0) != 0) continue;
        if (f.kind != KIND_LINK && file_set_owner(from, -1, -1) != 0) continue; /* (it is on the boot disk: a program) */
        if (len > 4 && !strcmp(names[i] + len - 4, ".exe")) continue; /* (a newer program, for everybody) */
        if (file_stat(to, NULL, NULL) == 1) rmdir(to); /* (the empty folder just made) */
        if (file_rename(from, to) != 0) eprintf("account: %s stays where it is: %s\n", from, last_error());
        else moved++;
        free(from), free(to);
    }
    tree_give(home, a->user, a->group);
    printf("%d files and folders moved from / to %s\n", moved, home);
}

static int add(int argc, char **argv, int kind) {
    int password = 0, take = 0;
    account a = {.kind = kind, .picture = count % ACCOUNT_PICTURES};
    if (argc < 1 || !good_name(argv[0])) return problem("a name has up to 20 small letters, digits, - and _, and begins with a letter");
    if (find(argv[0]) >= 0) return problem("there is an account with that name already");
    strcpy(a.name, argv[0]);
    snprintf(a.full, sizeof(a.full), "%s", a.name);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--admin")) a.kind = ADMINISTRATOR;
        else if (!strcmp(argv[i], "--password")) password = 1;
        else if (!strcmp(argv[i], "--take")) take = 1;
        else if (!strcmp(argv[i], "--picture") && i + 1 < argc) a.picture = (int)((unsigned)atoi(argv[++i]) % ACCOUNT_PICTURES);
        else if (!strcmp(argv[i], "--full") && i + 1 < argc) {
            if (!good_full(argv[++i])) return problem("that is no usable full name");
            strcpy(a.full, argv[i]);
        } else return problem("what is that? It can be --admin, --full, --picture, --password or --take");
    }
    if (!administrators()) {
        if (kind == GUEST) return problem("the first account has to be an administrator's");
        a.kind = ADMINISTRATOR;
    }
    a.user = free_number();
    a.group = a.kind == GUEST ? GROUP_GUESTS : GROUP_USERS;
    char home[64];
    account_home(&a, home);
    if (file_stat(home, NULL, NULL) >= 0) return problem("/home has a folder with that name already; move it away first");
    if (account_make_home(&a) != 0) return problem(last_error());
    account_set_password(a.name, NULL); /* (left from an old account of that name) */
    all = realloc(all, (size_t)(count + 1) * sizeof(account));
    if (!all) return problem("not enough memory");
    all[count++] = a;
    if (save()) return 1;
    if (password) {
        char *args[] = {"/passwd.exe", a.name, NULL};
        flush();
        int pid = spawn_args(args, 0, 1, 2);
        if (pid >= 0) set_foreground(&pid, 1);
        if (pid < 0 || wait(pid) != 0) {
            count--;
            save();
            tree_delete(home);
            return problem("it has no password, so it was not made");
        }
    }
    if (take) take_files(&a);
    printf("%s has an account now%s.\n", a.full, a.kind == ADMINISTRATOR ? ", as an administrator" : "");
    if (count == 1) printf("From the next start on, RDX asks who is there.\n");
    return 0;
}

static int remove_one(const char *name, int files) {
    int i = find(name);
    if (i < 0) return problem("there is no account with that name");
    if (all[i].kind == ADMINISTRATOR && administrators() == 1 && count > 1) return problem("that is the only administrator");
    account a = all[i];
    memmove(all + i, all + i + 1, (size_t)(--count - i) * sizeof(account));
    if (save()) return 1;
    if (count) account_set_password(a.name, NULL);
    user_end_programs(a.user);
    char home[64];
    account_home(&a, home);
    if (files) tree_delete(home);
    printf(files ? "%s has no account any more.\n" : "%s has no account any more. The files are still in %s.\n", a.full, home);
    if (!count) printf("That was the last one: from the next start on, nobody is asked.\n");
    return 0;
}

static int change(int argc, char **argv, const char *what);

int main(int argc, char **argv) {
    count = accounts_read(&all);
    const char *what = argc > 1 ? argv[1] : "list";
    if (!strcmp(what, "list")) {
        static const char *const KINDS[] = {"administrator", "", "guest"};
        if (!count) printf("There are no accounts: everybody here may do everything.\n");
        for (int i = 0; i < count; i++) printf("%-20s %5d  %-13s  %s\n", all[i].name, all[i].user, KINDS[all[i].kind % 3], all[i].full);
        return 0;
    }
    if (user_id() != 0) return problem("only the system can do that (sudo account ...)");
    int bad = change(argc, argv, what);
    if (!bad) noted(argc, argv);
    return bad;
}

static int change(int argc, char **argv, const char *what) {
    if (!strcmp(what, "add")) return add(argc - 2, argv + 2, STANDARD);
    if (!strcmp(what, "remove") && argc > 2) return remove_one(argv[2], argc > 3 && !strcmp(argv[3], "--files"));
    if (!strcmp(what, "guest") && argc > 2) {
        if (!strcmp(argv[2], "off")) return remove_one("guest", 1);
        char *args[] = {"guest", "--full", "Guest", "--picture", "6"};
        return add(5, args, GUEST);
    }
    int i = argc > 3 ? find(argv[2]) : -1;
    if (argc < 4) return problem("usage: account [add|remove|admin|full|picture|guest] ... ");
    if (i < 0) return problem("there is no account with that name");
    if (!strcmp(what, "admin")) {
        int yes = !strcmp(argv[3], "yes");
        if (all[i].kind == GUEST) return problem("a guest cannot be an administrator");
        if (!yes && all[i].kind == ADMINISTRATOR && administrators() == 1) return problem("that is the only administrator");
        all[i].kind = yes ? ADMINISTRATOR : STANDARD;
    } else if (!strcmp(what, "full")) {
        if (!good_full(argv[3])) return problem("that is no usable full name");
        strcpy(all[i].full, argv[3]);
    } else if (!strcmp(what, "picture")) all[i].picture = (int)((unsigned)atoi(argv[3]) % ACCOUNT_PICTURES);
    else return problem("usage: account [add|remove|admin|full|picture|guest] ... ");
    return save();
}
