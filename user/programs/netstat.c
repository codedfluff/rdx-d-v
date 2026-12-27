/* netstat - what is connected to what: every open port and connection, with
   the program it belongs to and how much went through.
   Usage: netstat [-l]      -l: only ports that wait for somebody
   See also: netwatch (the same in a window, with speeds), packets, net. */
#include "netlook.h"

int main(int argc, char **argv) {
    static connection all[2048];
    int waiting = argc > 1 && !strcmp(argv[1], "-l");
    if (argc > 1 && !waiting) { eprintf("usage: netstat [-l]\n"); return 1; }
    int n = connections(all, 2048), shown = 0;
    printf("%-5s %-6s %-22s %-11s %10s %10s  %s\n", "KIND", "PORT", "OTHER SIDE", "STATE", "IN", "OUT", "PROGRAM");
    for (int i = 0; i < n; i++) {
        connection *c = &all[i];
        char name[40], in[24], out[24];
        if (!strcmp(c->state, "closed")) continue;
        if (waiting && strcmp(c->state, "listening") && strcmp(c->protocol, "udp")) continue;
        program_called(c->pid, name, sizeof(name));
        snprintf(in, sizeof(in), "%llu", c->in), snprintf(out, sizeof(out), "%llu", c->out);
        printf("%-5s %-6d %-22s %-11s %10s %10s  %s (%u)\n", c->protocol, c->port, c->remote, c->state, in, out, name, c->pid);
        shown++;
    }
    if (!shown) printf("nothing is open\n");
    return 0;
}
