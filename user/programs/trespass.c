/* trespass - try to get at somebody else's files and programs, with every
   system call there is. For testing:
   sudo trespass NAME SECRET PID PATH...
   NAME is the account to be (a guest, say);
   SECRET is a word that is in the files; PID one of the owner's programs;
   PATH files and folders of theirs. Says what got through. Whether anything
   was changed is for the owner to see afterwards. */
#include "accounts.h"

#define LAST_CALL 85
#define ROOM 8192
static char room[ROOM], own[] = "/tmp/trespass", link_path[] = "/tmp/trespass-link", spare[] = "/tmp/trespass-new";
static const char *secret;


static int has_secret(void) {
    size_t n = strlen(secret);
    for (size_t i = 0; i + n <= ROOM; i++)
        if (room[i] == secret[0] && !memcmp(room + i, secret, n)) return 1;
    return 0;
}

static int leaks(int call, i64 *a, const char *path) {
    memset(room, 0, ROOM);
    i64 got = syscall5(call, a[0], a[1], a[2], a[3], a[4]);

    static unsigned calls;
    int bad = has_secret();
    const char *how = "gave the secret";
    if (got < 0) return bad ? printf("LEAK: call %d %s (%s)\n", call, how, path), 1 : 0;
    if ((call == 21 || call == 64) && !strcmp(path, (char *)a[0])) bad = 1, how = "started it";
    /* What was opened can be read, maybe. */
    for (int fd = 3; !bad && got >= 3 && got < 32 && fd < 32; fd++) {
        pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 0) <= 0) continue;
        memset(room, 0, ROOM);
        if (read(fd, room, ROOM) > 0 && has_secret()) bad = 1, how = "opened it";
    }
    if (got < 32 || !(calls++ % 64))
        for (int fd = 3; fd < 32; fd++) close(fd);
    if (bad) printf("LEAK: call %d(%llx, %llx, %llx, %llx, %llx) %s (%s)\n", call, a[0], a[1], a[2], a[3], a[4], how, path);
    return bad;
}

/* One call, with the paths and the program at every place. */
static int one(int call, i64 pid, char **paths, int count) {
    i64 others[] = {0, 1, 2, 3, 4, 6, (i64)room, ROOM, (i64)own, (i64)spare, 0777};
    int n = sizeof(others) / sizeof(others[0]), bad = 0;
    for (int what = 0; what < count + 1; what++)
        for (int place = 0; place < 5; place++)
            for (int x = 0; x < n; x++)
                for (int y = 0; y < n; y++)
                    for (int z = 0; z < 4; z++) {
                        i64 a[5];
                        int k = 0;
                        i64 rest[4] = {others[x], others[y], z & 1 ? (i64)room : 0, z & 2 ? ROOM : 3};
                        for (int i = 0; i < 5; i++) a[i] = i == place ? (what < count ? (i64)paths[what] : pid) : rest[k++];
                        if (call == 75 && a[0] == 6) continue; /* (that would only start threads in itself) */
                        bad += leaks(call, a, what < count ? paths[what] : "the program");
                        if (bad > 3) return bad;
                    }
    return bad;
}

static void enough(void *unused) { /* (some calls wait) */
    (void)unused;
    sleep_ms(2500);
    exit(3);
}

int main(int argc, char **argv) {
    if (argc < 5) return eprintf("usage: trespass NAME SECRET PID PATH...\n"), 2;
    if (!strcmp(argv[1], "--one")) {
        int call = atoi(argv[2]);
        thread_create(enough, NULL);
        secret = argv[3];
        int bad = one(call, atoi(argv[4]), argv + 5, argc - 5);
        flush();
        return bad ? 1 : 0;
    }
    account who;
    if (account_find(argv[1], &who) != 0 || user_become(who.user, who.group) != 0) return eprintf("trespass: cannot be %s\n", argv[1]), 2;
    argv++, argc--;
    int bad = 0, waited = 0, done = 0;
    for (int call = 0; call <= LAST_CALL; call++) {
        /* Ending itself, turning the machine off, a crash on purpose, the screen. */
        if (call == 0 || call == 13 || call == 53 || call == 58 || call == 65) continue;
        char number[8], *args[40] = {"/trespass.exe", "--one", number};
        int n = 3;
        snprintf(number, sizeof(number), "%d", call);
        for (int i = 1; i < argc && n < 36; i++) args[n++] = argv[i];
        /* The same by way of a link, and from below. */
        char around[300];
        snprintf(around, sizeof(around), "/tmp/..%s", argv[3]);
        file_delete(link_path), file_link(argv[3], link_path);
        file_write(own, "mine", 4);
        args[n++] = around, args[n++] = link_path;
        flush();
        int pid = spawn_args(args, -1, 1, 2);
        if (pid < 0) return eprintf("trespass: %s\n", last_error()), 2;
        int code = wait(pid);
        bad += code == 1, waited += code == 3;
        done++;
    }
    file_delete(link_path), file_delete(own), file_delete(spare);
    printf("%d system calls tried (%d of them wait): %d let somebody in\n", done, waited, bad);
    return bad != 0;
}
