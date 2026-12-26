/* panic - make the kernel panic on purpose, to see what that looks like.
   The machine stops; you will need to restart it.
   Usage: panic          just that
          panic stack    have the kernel use up its stack: what is below it
                         is not mapped, so that is noticed at once */
#include "rdx.h"

int main(int argc, char **argv) {
    kernel_debug(argc > 1 && !strcmp(argv[1], "stack") ? 3 : 2);
    return 1;
}
