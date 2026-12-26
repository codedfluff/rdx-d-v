/* RDX: see stdio.h */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef long long time_t;
typedef long clock_t;
#define CLOCKS_PER_SEC 1000
time_t time(time_t *out);   /* seconds since 1970 */
clock_t clock(void);        /* milliseconds since RDX started */
#ifdef __cplusplus
}
#endif
