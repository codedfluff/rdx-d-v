/* env - the environment variables this program was started with, or a
   program started with others.
   Usage: env                    all of them
          env NAME               just that one (exit code 1 if it is not set)
          env NAME=VALUE... PROGRAM [arguments]    (-u NAME: without that one) */
#include "rdx.h"

int main(int argc, char **argv) {
    static char entry[65536];
    int i = 1, changed = 0;
    for (; i < argc; i++) {
        char *equals = strchr(argv[i], '=');
        if (!strcmp(argv[i], "-u") && i + 1 < argc) unsetenv(argv[++i]);
        else if (equals && equals != argv[i]) {
            *equals = 0;
            setenv(argv[i], equals + 1);
        } else break;
        changed = 1;
    }
    if (i < argc && !changed && i == argc - 1) {
        const char *value = getenv(argv[i]);
        if (value) {
            printf("%s\n", value);
            return 0;
        }
        const char *c = argv[i];
        while ((*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_') c++;
        if (!*c) return 1; /* (it looks like a variable's name) */
    }
    if (i < argc) {
        int pid = spawn_args(argv + i, 0, 1, 2);
        if (pid < 0) {
            eprintf("env: %s: %s\n", argv[i], pid == SPAWN_NO_PROGRAM ? "no such program" : last_error());
            return 127;
        }
        set_foreground(&pid, 1);
        int code = wait(pid);
        return code < 0 ? 143 : code;
    }
    for (int k = 0; env_entry(k, entry, sizeof(entry)) >= 0; k++) printf("%s\n", entry);
    return 0;
}
