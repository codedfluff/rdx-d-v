/* sh - the RDX shell: the program that reads what you type and runs it.

   It is an ordinary program. The kernel starts one on the console at boot
   (and again if it exits); you can also run `sh` yourself for a nested
   shell, `sh file words` to run a file of commands, or `sh -c "commands"`.

   It speaks the language of the POSIX shell: pipes, redirection, quotes,
   variables, $(...), $((...)), patterns, if/for/while/case, functions. The
   parts are in user/sh:
       text.c      memory and texts that grow
       parse.c     from text to commands
       vars.c      variables, functions, options
       expand.c    what words stand for
       run.c       running commands, programs and pipelines
       builtins.c  the commands that are part of the shell
       edit.c      the prompt and the line being typed

   RDX has no fork: where a Unix shell would copy itself - for (...), for a
   loop in a pipeline, for $(...) - this one starts another shell and tells
   it all it knows (state_text, start_shell).

   Two things are RDX's own: `set NAME=value` sets a variable for all
   programs, and `write FILE TEXT` takes the rest of the line as it is. */
#include "rdx.h"

#define LINE_MAX 4000 /* of a line typed at the prompt */

#define GREEN 0x5AF78E
#define BLUE 0x57C7FF
#define DIM 0x6C7380
#define RED 0xFF5C57
#define YELLOW 0xF3F99D

#include "../sh/text.c"
#include "../sh/parse.c"
#include "../sh/vars.c"
#include "../sh/expand.c"

static void locals_begin(void);
static void locals_end(void);
struct Job;
static int stopped_in_front(const int *pids, int count, struct Job *again);
static struct Job *add_job(const int *pids, int count, const Node *n);
static int job_number(const struct Job *j);
static void end_stopped_jobs(void);
static int do_history(char **argv, int argc);

#include "../sh/run.c"
#include "../sh/jobs.c"
#include "../sh/builtins.c"
#include "../sh/edit.c"

static int do_help(char **argv, int argc) {
    if (argc > 1) { /* about one of them */
        argv[0] = "man";
        return run_program(argv);
    }
    static const char *lines[][2] = {
        {"cd [dir]", "change directory (cd on its own goes to /)"},
        {"pwd", "print the working directory"},
        {"set NAME=value", "set a variable; use it as $NAME ($? = last exit code)"},
        {"unset NAME", "remove a variable"},
        {"source <file>", "run a file of commands (startup.rc runs at boot)"},
        {"exit", "leave this shell"},
        {"<program> [args]", "run a program (Ctrl+C stops it)"},
        {"<program> &", "run it in the background (see jobs; stop it with kill %1)"},
        {"Ctrl+Z, fg, bg, jobs", "stop a program for now; go on in front, or behind"},
        {"a | b, < in, > out", "connect programs with pipes; read or write files"},
        {"a ; b, a && b, a || b", "one after the other; b if a worked; b if it did not"},
        {"2> file, 2>&1", "the same for error messages; /dev/null swallows them"},
        {"*.txt, {a,b}, ~", "file names that fit; each of these; the home folder"},
        {"$(command), $((1+2))", "what a command prints; a sum"},
        {"if, for, while, case", "as in every Unix shell; name() { ... } makes a command"},
        {"alias ll='ls -l'", "a short name (keep them in /.shrc)"},
        {"type <name>", "what a name stands for"},
        {"Tab, Right, Ctrl+R", "finish a word; take the grey words; find an old command"},
        {"history, !!, !ls", "commands typed before; the last one; the last ls"},
        {"", ""},
        {"desktop", "the graphical desktop: windows, terminal, files, monitor"},
        {"paint, gfxtest", "full-screen graphics (outside the desktop)"},
        {"ls, tree, find, du", "look at files and folders"},
        {"cat, less, head, tail", "read files"},
        {"man <name>, help <name>", "what a program does, and its options; man alone lists all"},
        {"write <file> <text>", "create a file; edit <file> opens the editor"},
        {"cp, mv, rm, mkdir, rmdir", "copy, rename, delete, make and remove folders"},
        {"ln -s, readlink", "links: files that stand for another path"},
        {"chmod, chown, stat", "who may do what with a file, whose it is"},
        {"account, passwd", "who may use this computer, and with what password"},
        {"pkg", "install, remove, list, upgrade, search: programs from .rdxapp files"},
        {"service", "what works in the background: on, off, start, stop, log"},
        {"sudo, whoami, id", "do something as the system, and who this is"},
        {"grep, sort, uniq, wc, rev", "work on text, usually in a pipeline"},
        {"ps, top, kill", "see and stop what is running"},
        {"mem, free, df, disk", "memory and disk space"},
        {"cpu, usb, net, about", "what the machine has (all of /proc: ls /proc)"},
        {"date, uptime, uname", "time, and which system this is"},
        {"ping, wget, nc, httpd", "the network"},
        {"rx [script]", "run an RX script, or start the RX prompt"},
        {"c-comp <file.c>", "compile a C program into a .exe"},
        {"crash, panic, spawn", "tests of the kernel itself"},
        {"reboot, shutdown", "restart or power off"},
    };
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        screen_color(YELLOW);
        printf("  %s", lines[i][0]);
        for (size_t pad = strlen(lines[i][0]); pad < 26; pad++) putchar(' ');
        screen_color(COLOR_DEFAULT);
        printf("%s\n", lines[i][1]);
    }
    return 0;
}

/* A line that was typed, and those that belong to it. */
static void run_typed(void) {
    if (!old_command()) return;
    Text all = {0};
    text_put(&all, line);
    unfinished = 1;
    while (is_unfinished(all.s)) {
        text_char(&all, '\n');
        if (!read_line()) break;
        if (cancelled) {
            unfinished = 0;
            text_free(&all);
            return;
        }
        text_put(&all, line);
    }
    unfinished = 0;
    remember(all.s);
    interrupted = 0;
    to_foreground(NULL, 0);
    run_text(all.s, 1);
    set_foreground(NULL, 0);
    interrupted = 0;
    leaving = GOING;
    flush();
    text_free(&all);
}

static void run_if_there(const char *path) {
    run_file(path);
    interrupted = 0;
    leaving = GOING;
}

int main(int argc, char **argv) {
    vars_from_environment();
    shell_pid = getpid();
    set_params(NULL, 0);
    signal(SIGINT, on_signal);
    char path[256];
    getcwd(path, sizeof(path));
    set_var("PWD", path);

    if (argc == 4 && (!strcmp(argv[1], "--like") || !strcmp(argv[1], "--behind"))) { /* (start_shell) */
        in_background = argv[1][2] == 'b';
        shell_name = argv[2];
        depth = 1;
        leave_shell(run_text(argv[3], 0));
    }

    const char *commands = NULL;
    int at = 1, from_input = 0;
    while (at < argc && (argv[at][0] == '-' || argv[at][0] == '+') && argv[at][1]) {
        if (!strcmp(argv[at], "--")) {
            at++;
            break;
        }
        if (!strcmp(argv[at], "-c")) {
            if (at + 1 >= argc) return usage("sh -c COMMANDS [NAME] [WORDS]");
            commands = argv[at + 1];
            at += 2;
            break;
        }
        if (!strcmp(argv[at], "-s")) {
            from_input = 1;
            at++;
            break;
        }
        int end, two = argv[at][1] == 'o';
        char *some[] = {argv[at], two && at + 1 < argc ? argv[at + 1] : NULL, NULL};
        if (set_options(some, 1 + two, 0, &end) < 0) return 2;
        at += 1 + two;
    }
    if (commands) {
        if (at < argc) shell_name = argv[at++];
        set_params(argv + at, argc - at);
        leave_shell(run_text(commands, 0));
    }
    if (at < argc && !from_input) {
        shell_name = argv[at];
        set_params(argv + at + 1, argc - at - 1);
        int status = run_file(argv[at]);
        if (status == -1) {
            complain("sh: %s: no such file", argv[at]);
            return 127;
        }
        if (interrupted) leave_shell(130);
        leave_shell(status);
    }
    set_params(argv + at, argc - at);

    interactive = isatty(0) && !from_input;
    if (!interactive) {
        /* Commands arriving through a pipe or from a file. They are read
           one at a time: what follows may be for the program they start. */
        Text all = {0};
        for (int more = 1; more && !interrupted;) {
            more = read_line_from(0, &all);
            text_char(&all, '\n');
            if (more && is_unfinished(all.s)) continue;
            run_text(all.s, 0);
            all.n = 0;
        }
        leave_shell(interrupted ? 130 : last_status);
    }

    if (!user_id()) run_if_there("/startup.rc"); /* (for an account, login has run it already) */
    /* Then the desktop, unless startup.rc says `set DESKTOP=off`. (desktop
       --boot does nothing when the machine was started for the text console,
       when there is no screen, or when a desktop is already running: inside
       one, every terminal's shell gets here too.) */
    int in_desktop = get_var("RDX_DESKTOP") != NULL; /* (set by the desktop for the programs it starts) */
    const char *autostart = get_var("DESKTOP");
    if (!in_desktop && (!autostart || strcmp(autostart, "off") != 0)) run_text("desktop --boot", 0);
    snprintf(path, sizeof(path), "%s/.shrc", strcmp(home(), "/") ? home() : "");
    run_if_there(path); /* aliases, functions and a prompt of your own */
    printf("Type 'help' for a list of commands, 'ls' to see programs.\n\n");
    load_history();
    job_lead(1);
    set_foreground(NULL, 0);
    while (read_line() || !may_leave()) {
        if (!cancelled) run_typed();
        if (leave_warned) leave_warned--;
    }
    leave_shell(last_status);
}
