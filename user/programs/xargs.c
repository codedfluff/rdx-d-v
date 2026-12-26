/* xargs - words from the input become arguments: ls | grep tmp | xargs rm
   Usage: xargs [-n N] [-I {}] [-0] [-r] [-t] [PROGRAM [arguments]]
     -n N   at most N at a time      -I {}  one line at a time, put where {} stands
     -0     the words end with a 0 (for names with spaces)
     -r     nothing at all if there are none      -t  say what is run */
#include "tools.h"

static char **args;
static int count, room, status, tell;

static void add(char *word) {
    if (count + 1 >= room) args = must(realloc(args, (size_t)(room = 2 * room + 64) * sizeof(char *)));
    args[count++] = word;
    args[count] = NULL;
}

static void run(void) {
    if (tell) {
        for (int i = 0; i < count; i++) eprintf("%s%s", i ? " " : "", args[i]);
        eprintf("\n");
    }
    int none = open("/dev/null", OPEN_READ);
    int pid = spawn_args(args, none, 1, 2);
    close(none);
    if (pid < 0) {
        eprintf("xargs: %s: %s\n", args[0], pid == SPAWN_NO_PROGRAM ? "no such program" : last_error());
        exit(127);
    }
    set_foreground(&pid, 1);
    int code = wait(pid);
    if (code < 0) exit(125);
    if (code == 255) exit(124);
    if (code) status = 123;
}

static char *with(const char *text, const char *mark, const char *word) {
    size_t n = strlen(text) + 1, m = strlen(mark), w = strlen(word);
    for (const char *p = text; (p = strstr(p, mark)) != NULL; p += m) n += w;
    char *all = must(malloc(n)), *o = all;
    while (*text) {
        if (!strncmp(text, mark, m)) {
            strcpy(o, word);
            o += w;
            text += m;
        } else *o++ = *text++;
    }
    *o = 0;
    return all;
}

int main(int argc, char **argv) {
    int most = 0, zero = 0, need = 0, i = 1;
    const char *mark = NULL;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        char c = argv[i][1];
        if (c == '0') zero = 1;
        else if (c == 'r') need = 1;
        else if (c == 't') tell = 1;
        else if ((c == 'n' || c == 'I') && (argv[i][2] || i + 1 < argc)) {
            const char *word = argv[i][2] ? argv[i] + 2 : argv[++i];
            if (c == 'n') most = atoi(word);
            else mark = word;
        } else {
            eprintf("usage: xargs [-n N] [-I {}] [-0] [-r] [-t] [PROGRAM [arguments]]\n");
            return 1;
        }
    }
    char *echo[] = {"echo"};
    char **fixed = i < argc ? argv + i : echo;
    int fixed_count = i < argc ? argc - i : 1;
    size_t len;
    char *text = must(read_all(NULL, &len)), *p = text, *end = text + len;
    size_t used = 0;
    int ran = 0;
    for (int k = 0; !mark && k < fixed_count; k++) add(fixed[k]);
    while (p < end) {
        /* The next word: '...', "..." and \ work as in the shell, but not with -0 and -I. */
        char *word = p, *o = p;
        if (zero || mark) {
            char stop = zero ? 0 : '\n';
            if (mark && !zero)
                while (p < end && (*p == ' ' || *p == '\t')) p++;
            word = p;
            while (p < end && *p != stop) p++;
            *p = 0;
            p++;
            if (!*word && !zero) continue;
        } else {
            while (p < end && strchr(" \t\n", *p)) p++;
            if (p >= end) break;
            word = o = p;
            char quote = 0;
            for (; p < end && (quote || !strchr(" \t\n", *p)); p++) {
                if (quote ? *p == quote : *p == '\'' || *p == '"') quote = quote ? 0 : *p;
                else if (*p == '\\' && !quote && p + 1 < end) *o++ = *++p;
                else *o++ = *p;
            }
            if (quote) {
                eprintf("xargs: a %c without its other one (-0 or -I take words as they are)\n", quote);
                return 1;
            }
            p++;
            *o = 0;
        }
        if (mark) {
            count = 0;
            for (int k = 0; k < fixed_count; k++) add(with(fixed[k], mark, word));
            run();
            ran = 1;
            continue;
        }
        size_t n = strlen(word) + 1;
        if (count > fixed_count && ((most && count - fixed_count >= most) || used + n > 60000)) {
            run();
            ran = 1;
            count = fixed_count;
            used = 0;
        }
        add(word);
        used += n;
    }
    if (!mark && (count > fixed_count || (!ran && !need))) run();
    return status;
}
