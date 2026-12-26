/* mkdir - make directories. -p: those that lead there too, and no complaint
   if it is there already. */
#include "tools.h"

int main(int argc, char **argv) {
    int whole = argc > 1 && !strcmp(argv[1], "-p"), failed = 0;
    if (argc < 2 + whole) {
        eprintf("usage: mkdir [-p] <directory>...\n");
        return 1;
    }
    for (int i = 1 + whole; i < argc; i++) {
        if (whole) {
            make_folders_for(argv[i]);
            if (file_stat(argv[i], NULL, NULL) == 1) continue;
        }
        if (mkdir(argv[i]) != 0) {
            eprintf("mkdir: %s: %s\n", argv[i], last_error());
            failed = 1;
        }
    }
    return failed;
}
