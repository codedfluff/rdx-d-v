/* sync - wait until everything changed in files is safely on the disk. */
#include "rdx.h"

int main(void) {
    if (sync() == 0) return 0;
    printf("sync: %s\n", last_error());
    return 1;
}
