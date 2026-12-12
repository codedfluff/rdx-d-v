/* ntp.h - asking an internet time server (NTP) for the time. */
#ifndef RDX_NTP_H
#define RDX_NTP_H
#include "rdx.h"

/* The time from `server` ("host" or "host:port"; port 123 if none), as
   seconds since 1970 UTC, in *now. Waits up to `wait_ms` for the network
   to have an address first. Returns 0, or -1 with a reason in *why. */
int ntp_time(const char *server, int wait_ms, u64 *now, const char **why);

/* The same, then set RDX's clock with it (clock.set in /proc/settings).
   *off: how far the clock was out, in seconds (positive: it was ahead). */
int ntp_sync(const char *server, int wait_ms, i64 *off, const char **why);

#endif
