/* passwd - change a password.
   Usage: passwd            your own
          passwd NAME       somebody's (sudo passwd NAME)
          passwd -d [NAME]  take it away: then none is asked for
   It always runs as the system (see TRUSTED in src/exec.rs). */
#include "ask.h"

int main(int argc, char **argv) {
    int away = argc > 1 && !strcmp(argv[1], "-d"), origin = user_origin(), result = 1;
    const char *name = argc > 1 + away ? argv[1 + away] : NULL;
    account who;
    if (origin != 0 && user_id() != 0) return eprintf("passwd: this is not the passwd that came with RDX\n"), 1;
    if (name ? account_find(name, &who) : account_of(origin, &who)) return eprintf("passwd: there is no account%s%s\n", name ? " " : "", name ? name : " to change"), 1;
    if (origin != 0 && who.user != origin) return eprintf("passwd: that is somebody else's (sudo passwd %s)\n", who.name), 1;
    if (who.kind == GUEST) return eprintf("passwd: a guest has no password\n"), 1;

    ask_field f[3] = {{.label = "The password now"}, {.label = "The new password"}, {.label = "The new one again"}};
    int first = origin != 0 && account_has_password(who.name) ? 0 : 1, count = away ? 1 - first : 3 - first;
    const char *wrong = NULL;
    stage s;
    int on_screen = screen_in_use();
    if (on_screen && stage_open(&s, 1) != 0) return eprintf("passwd: %s\n", last_error()), 1;
    if (!on_screen && !isatty(0)) return eprintf("passwd: there is nobody to ask\n"), 1;
    for (int tries = 0; tries < 5; tries++) {
        if (on_screen) {
            char text[200];
            snprintf(text, sizeof(text), "%s\n%s", who.full, away ? "will need no password any more." : "gets a new password.");
            if (!ask_box(&s, away ? "Take the password away" : "Change the password", text, &who, f + first, count, away ? "Take away" : "Change", wrong)) break;
        } else {
            char prompt[80];
            int over = 0;
            if (wrong) eprintf("%s\n", wrong);
            for (int i = first; i < first + count && !over; i++) {
                snprintf(prompt, sizeof(prompt), "%s: ", f[i].label);
                over = ask_line(prompt, f[i].text, sizeof(f[i].text), 1) < 0;
            }
            if (over) break;
        }
        if (first == 0 && !account_check(who.name, f[0].text)) {
            wrong = "That is not the password it has now.";
            security_note(who.name, "wrong password at passwd");
            sleep_ms(1200);
        } else if (!away && strcmp(f[1].text, f[2].text)) wrong = "The two new ones are not the same.";
        else if (!away && strlen(f[1].text) < 4) wrong = "It should have at least 4 letters or digits.";
        else {
            result = account_set_password(who.name, away ? NULL : f[1].text) != 0;
            if (result) eprintf("passwd: %s\n", last_error());
            else security_note(who.name, away ? "password taken away" : "password changed");
            break;
        }
        for (int i = 0; i < 3; i++) ask_forget(f[i].text, sizeof(f[i].text));
    }
    for (int i = 0; i < 3; i++) ask_forget(f[i].text, sizeof(f[i].text));
    if (on_screen) stage_close(&s);
    if (!result) printf(away ? "%s needs no password now.\n" : "The password of %s is changed.\n", who.name);
    return result;
}
