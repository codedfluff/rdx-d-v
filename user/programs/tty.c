/* tty - say whether this program is connected to a terminal (the console,
   or a terminal window) or to a pipe or file. Exit code 0 if a terminal.
   Usage: tty
          tty size     its columns and rows: 80 24 */
#include "rdx.h"

int main(int argc, char **argv) {
    int terminal = isatty(0), cols, rows;
    if (argc > 1 && !strcmp(argv[1], "size") && terminal) {
        screen_size(&cols, &rows);
        printf("%d %d\n", cols, rows);
        return 0;
    }
    printf(terminal ? "a terminal\n" : "not a terminal\n");
    return !terminal;
}
