/* settings - opens the Control panel at its Desktop page (background,
   start-up and the lock screen), where these settings now live. */
#include "gui.h"

int main(void) {
    GUI_PROGRAM();
    if (gui_launch("control desktop") < 0) {
        printf("settings: cannot start the Control panel (control)\n");
        return 1;
    }
    return 0;
}
