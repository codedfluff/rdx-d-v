/* netlook.c - reading /proc/sockets and /proc/packets, and packets in words. */
#include "netlook.h"

int connections(connection *out, int most) {
    char *text = read_all("/proc/sockets", NULL);
    int n = 0;
    for (char *line = text; line && *line && n < most;) {
        char *end = strchr(line, '\n'), *f[7];
        if (end) *end = 0;
        int k = 0;
        for (char *p = line; p && k < 7; k++) {
            f[k] = p;
            p = strchr(p, '\t');
            if (p) *p++ = 0;
        }
        if (k == 7) {
            connection *c = &out[n++];
            snprintf(c->protocol, sizeof(c->protocol), "%s", f[0]), snprintf(c->remote, sizeof(c->remote), "%s", f[2]);
            snprintf(c->state, sizeof(c->state), "%s", f[3]);
            c->port = atoi(f[1]), c->pid = (unsigned)atoi(f[4]);
            c->in = c->out = 0;
            for (const char *d = f[5]; *d; d++) c->in = c->in * 10 + (u64)(*d - '0');
            for (const char *d = f[6]; *d; d++) c->out = c->out * 10 + (u64)(*d - '0');
        }
        if (!end) break;
        line = end + 1;
    }
    free(text);
    return n;
}

void program_called(unsigned pid, char *out, size_t max) {
    proc_info p;
    for (int i = 0; proc_list(i, &p) == 0; i++) if (p.pid == pid) { snprintf(out, max, "%s", p.name); return; }
    snprintf(out, max, "-");
}

static int hex(char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; }

int packets_since(u64 *seen, void (*each)(const packet *p, void *arg), void *arg) {
    char *text = read_all("/proc/packets", NULL);
    if (!text) return -1;
    if (*text && (*text < '0' || *text > '9')) { free(text); return -1; }
    static packet p;
    for (char *at = text; *at;) {
        p.number = p.us = 0, p.length = p.have = 0;
        while (*at >= '0' && *at <= '9') p.number = p.number * 10 + (u64)(*at++ - '0');
        if (*at == ' ') at++;
        while (*at >= '0' && *at <= '9') p.us = p.us * 10 + (u64)(*at++ - '0');
        if (*at == ' ') at++;
        p.out = *at == 'o';
        while (*at && *at != ' ' && *at != '\n') at++;
        if (*at == ' ') at++;
        while (*at >= '0' && *at <= '9') p.length = p.length * 10 + (*at++ - '0');
        if (*at == ' ') at++;
        while (at[0] && at[0] != '\n' && at[1] && at[1] != '\n') {
            if (p.have < (int)sizeof(p.data)) p.data[p.have++] = (unsigned char)(hex(at[0]) << 4 | hex(at[1]));
            at += 2;
        }
        while (*at && *at != '\n') at++;
        if (*at) at++;
        if (p.number >= *seen) *seen = p.number + 1, each(&p, arg);
    }
    free(text);
    return 0;
}

static int two(const unsigned char *p) { return p[0] << 8 | p[1]; }
static void ip_text(const unsigned char *p, char out[16]) { snprintf(out, 16, "%d.%d.%d.%d", p[0], p[1], p[2], p[3]); }

/* The first name in a question to a name server, or in its answer. */
static void name_in(const unsigned char *d, int n, char *out, size_t max) {
    size_t to = 0;
    for (int i = 12; i < n && d[i] && d[i] < 64;) {
        int end = i + 1 + d[i];
        if (to && to + 1 < max) out[to++] = '.';
        for (i++; i < end && i < n; i++) if (to + 1 < max) out[to++] = d[i] > 32 && d[i] < 127 ? (char)d[i] : '?';
    }
    out[to] = 0;
}

void packet_say(const packet *p, char *out, size_t max) {
    const unsigned char *d = p->data + 14;
    int n = p->have - 14, kind = p->have >= 14 ? two(p->data + 12) : 0;
    char a[16], b[16];
    if (kind == 0x0806 && n >= 28) {
        ip_text(d + 14, a), ip_text(d + 24, b);
        if (d[7] == 1) snprintf(out, max, "%s asks: who has %s?  (ARP)", a, b);
        else snprintf(out, max, "%s says: I am %02x:%02x:%02x:%02x:%02x:%02x  (ARP)", a, d[8], d[9], d[10], d[11], d[12], d[13]);
        return;
    }
    if (kind != 0x0800 || n < 20 || d[0] >> 4 != 4) {
        if (kind == 0x86DD) snprintf(out, max, "IPv6, not looked at");
        else snprintf(out, max, "something else (kind %04x)", kind);
        return;
    }
    int head = (d[0] & 15) * 4, all = two(d + 2);
    ip_text(d + 12, a), ip_text(d + 16, b);
    const unsigned char *s = d + head;
    n -= head;
    if (d[9] == 6 && n >= 20) {
        int data = all - head - (s[12] >> 4) * 4, f = s[13];
        char what[64];
        if (f & 4) strcpy(what, "refused or broken off");
        else if ((f & 18) == 2) strcpy(what, "start");
        else if ((f & 18) == 18) strcpy(what, "start, accepted");
        else if (data > 0) snprintf(what, sizeof(what), "%d bytes%s", data, f & 1 ? ", the last" : "");
        else strcpy(what, f & 1 ? "end" : "got it");
        snprintf(out, max, "%s:%d > %s:%d  TCP %s", a, two(s), b, two(s + 2), what);
    } else if (d[9] == 17 && n >= 8) {
        int from = two(s), to = two(s + 2);
        char name[80];
        if ((from == 53 || to == 53) && n > 20) {
            name_in(s + 8, n - 8, name, sizeof(name));
            snprintf(out, max, to == 53 ? "%s asks %s for the name %s  (DNS)" : "%s tells %s about the name %s  (DNS)", a, b, name);
        } else if (from == 67 || to == 67) snprintf(out, max, "%s > %s  about an address for a machine (DHCP)", a, b);
        else snprintf(out, max, "%s:%d > %s:%d  UDP %d bytes", a, from, b, to, two(s + 4) - 8);
    } else if (d[9] == 1 && n >= 8) {
        const char *what = s[0] == 8 ? "are you there? (ping)" : s[0] == 0 ? "I am here (ping)" : s[0] == 11 ? "on its way for too long" : s[0] == 3 ? "it cannot be reached" : "a message";
        snprintf(out, max, "%s > %s  %s", a, b, what);
    } else snprintf(out, max, "%s > %s  protocol %d", a, b, d[9]);
}
