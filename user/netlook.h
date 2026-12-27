/* netlook.h - what goes on in the network, for netstat, packets and netwatch. */
#pragma once
#include "rdx.h"

typedef struct {
    char protocol[4], state[12], remote[24]; /* remote: "-" if there is none */
    int port;
    unsigned pid;
    u64 in, out;                             /* bytes its program has read and written */
} connection;
/* All open connections and ports; returns how many (at most `most`). */
int connections(connection *out, int most);
/* The name of a program, "-" if it is gone. */
void program_called(unsigned pid, char *out, size_t max);

typedef struct {
    u64 number, us;                          /* counted from the start of the log; time since the start of the machine */
    int out, length, have;
    unsigned char data[256];                 /* the first `have` bytes, from the hardware address on */
} packet;
/* The packets after number *seen, which moves on. `each` gets one after the
   other. -1: this user may not see them. */
int packets_since(u64 *seen, void (*each)(const packet *p, void *arg), void *arg);
/* What a packet says, in words: "10.0.2.15:50112 > 10.0.2.2:80  TCP start". */
void packet_say(const packet *p, char *out, size_t max);
