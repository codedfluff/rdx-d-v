/* sudo - run a program as the system, which may do everything.
   Usage: sudo <program> [words]
   Asks first, on a screen no other program can draw on or type into: an
   administrator for their own password (or, without one, just whether it is
   all right), anybody else for an administrator's.
   It always runs as the system itself (see TRUSTED in src/exec.rs). */
#include "ask.h"

int main(int argc, char **argv) {
    account me, admin, *all = NULL;
    if (argc < 2) return eprintf("usage: sudo <program> [words]\n"), 1;

    /* From / only, whatever is in the folder this was typed in. */
    char program[300], line[400] = "";
    if (strchr(argv[1], '/')) snprintf(program, sizeof(program), "%s", argv[1]);
    else {
        static const char *const PLACES[] = {"/%s", "/%s.exe", "/Apps/bin/%s", "/Apps/bin/%s.exe"}; /* (the last two: installed for everybody) */
        int found = 0;
        for (int i = 0; i < 4 && !found; i++) {
            snprintf(program, sizeof(program), PLACES[i], argv[1]);
            found = file_stat(program, NULL, NULL) == 0;
        }
        if (!found) snprintf(program, sizeof(program), "/%s", argv[1]);
    }
    size_t n = 0;
    for (int i = 1; i < argc && n < sizeof(line); i++) {
        n += (size_t)snprintf(line + n, sizeof(line) - n, "%s%s", i > 1 ? " " : "", argv[i]);
    }
    if (n >= sizeof(line)) return eprintf("sudo: that command is too long to show; put it into a script\n"), 1;
    for (char *p = line; *p; p++)
        if ((unsigned char)*p < 32) *p = '?'; /* (it is shown as it is) */

    int origin = user_origin();
    if (origin != 0) {
        if (user_id() != 0) return eprintf("sudo: this is not the sudo that came with RDX\n"), 1;
        if (account_of(origin, &me) != 0) return eprintf("sudo: there is no such account\n"), 1;
        if (me.kind == GUEST) return eprintf("sudo: a guest cannot change the system\n"), 1;
        admin = me;
        if (me.kind != ADMINISTRATOR) { /* the first administrator with a password */
            int count = accounts_read(&all), found = 0;
            for (int i = 0; i < count && !found; i++)
                if (all[i].kind == ADMINISTRATOR && account_has_password(all[i].name)) admin = all[i], found = 1;
            if (!found) return eprintf("sudo: this needs an administrator with a password, and there is none\n"), 1;
        }
        int asks = account_has_password(admin.name), yes = 0;
        ask_field field = {.label = asks ? "Password" : ""};
        if (screen_in_use()) {
            char text[900], shown[500] = "";
            stage s;
            size_t len = strlen(line);
            for (size_t k = 0, m = 0; k < len; k += 42) m += (size_t)snprintf(shown + m, sizeof(shown) - m, "%.42s\n", line + k); /* (all of it) */
            snprintf(text, sizeof(text), "A program wants to change the system:\n%s\n%s%s%s", shown,
                     asks ? "Type the password of " : "Is that all right, ", admin.full, asks ? " to let it." : "?");
            if (stage_open(&s, 1) != 0) return eprintf("sudo: %s\n", last_error()), 1;
            const char *wrong = NULL;
            for (int tries = 0; tries < 3 && !yes; tries++) {
                if (!ask_box(&s, "Allow a change to the system?", text, &admin, &field, asks, "Allow", wrong)) break;
                yes = account_check(admin.name, field.text);
                ask_forget(field.text, sizeof(field.text));
                if (!yes) security_note(me.name, "wrong password at sudo"), sleep_ms(1200);
                wrong = "That is not the password.";
            }
            stage_close(&s);
        } else {
            if (!isatty(0)) return eprintf("sudo: there is nobody to ask\n"), 1;
            char prompt[120];
            snprintf(prompt, sizeof(prompt), asks ? "Password of %s: " : "%s, is that all right (y/n)? ", admin.full);
            for (int tries = 0; tries < 3 && !yes; tries++) {
                if (ask_line(prompt, field.text, sizeof(field.text), asks) < 0) break;
                yes = asks ? account_check(admin.name, field.text) : field.text[0] == 'y' || field.text[0] == 'Y';
                ask_forget(field.text, sizeof(field.text));
                if (!yes && !asks) break;
                if (!yes) security_note(me.name, "wrong password at sudo"), sleep_ms(1200), eprintf("That is not the password.\n");
            }
        }
        char said[500];
        snprintf(said, sizeof(said), "%s: sudo %s", yes ? "allowed" : "refused", line);
        security_note(me.name, said);
        if (!yes) return eprintf("sudo: not allowed\n"), 1;
        setenv("SUDO_USER", me.name);
    }
    argv[1] = program;
    flush();
    int pid = spawn_args(argv + 1, 0, 1, 2);
    if (pid < 0) return eprintf("sudo: %s: %s\n", argv[1], last_error()), 127;
    set_foreground(&pid, 1);
    return wait(pid);
}
